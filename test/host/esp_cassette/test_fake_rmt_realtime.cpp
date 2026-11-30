// Issue #126: fake_idf's rmtRealTime, the RMT played in model time on UART2's clock (test bench only, off by
// default). These tests check the model itself: a known run lasts exactly its symbols, the memory is refilled when
// half of it has played, on_trans_done comes at its instant, UART2 and the RMT share one clock, EspDataIn never has
// both on DATA IN at once, rmt_disable() cuts a run, an encoder that runs dry ends it (underrun), and with the
// option off the RMT still plays only through play_all()/play_symbols(). What they cannot prove: that the real
// ESP32 RMT (ping-pong threshold, interrupt latency, end-of-transmission marker) behaves as this model.

#include <cstdint>
#include <new>
#include <vector>

#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "driver/uart.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "fakes/idf/fake_idf.hpp"
#include "rb/board/board_profile.hpp"
#include "rb/board/fujinet_atari_v1x.hpp"
#include "rb/cassette/cas_index.hpp"
#include "rb/cassette/cassette_player.hpp"
#include "rb/cassette/fsk_loader.hpp"
#include "rb/cassette/tape_source.hpp"
#include "rb/esp/esp_data_in.hpp"
#include "unity.h"

using rb::cassette::CasIndex;
using rb::cassette::CasIndexResult;
using rb::cassette::CasSegment;
using rb::cassette::CassettePlayer;
using rb::cassette::CasStatus;
using rb::cassette::FskLoader;
using rb::cassette::MemoryTapeSource;
using rb::cassette::MotorIn;
using rb::core::Span;
using rb::esp::EspDataIn;

namespace {

// --- A scripted encoder on the raw fake RMT ------------------------------------------------------

struct Script {
    std::size_t symbols = 0;      // symbols in the run
    uint32_t ticks0 = 100;        // each symbol: ticks0 high, ticks1 low (1 tick = 1 us at 1 MHz)
    uint32_t ticks1 = 150;
    std::size_t dryAfter = 0;     // > 0: after this many symbols the encoder gives nothing and never says done
    std::size_t given = 0;
    std::vector<int64_t> doneUs;  // model time of each on_trans_done
};

Script g_script;

size_t scripted(const void*, size_t, size_t, size_t symbolsFree, rmt_symbol_word_t* symbols, bool* done, void*)
{
    *done = false;
    std::size_t n = 0;
    const std::size_t limit = g_script.dryAfter > 0 ? g_script.dryAfter : g_script.symbols;
    while (n < symbolsFree && g_script.given < limit) {
        symbols[n].duration0 = static_cast<uint16_t>(g_script.ticks0);
        symbols[n].level0 = 1;
        symbols[n].duration1 = static_cast<uint16_t>(g_script.ticks1);
        symbols[n].level1 = 0;
        ++n;
        ++g_script.given;
    }
    *done = g_script.dryAfter == 0 && g_script.given == g_script.symbols;
    return n;
}

bool doneAt(rmt_channel_handle_t, const rmt_tx_done_event_data_t*, void*)
{
    g_script.doneUs.push_back(fake_idf::state().nowUs);
    return false;
}

rmt_channel_handle_t g_chan = nullptr;
rmt_encoder_handle_t g_enc = nullptr;

void openChannel(uint32_t resolutionHz = 1000000, std::size_t memSymbols = 512)
{
    rmt_tx_channel_config_t config{};
    config.gpio_num = static_cast<gpio_num_t>(21);
    config.resolution_hz = resolutionHz;
    config.mem_block_symbols = memSymbols;
    config.trans_queue_depth = 1;
    TEST_ASSERT_EQUAL(ESP_OK, rmt_new_tx_channel(&config, &g_chan));
    rmt_simple_encoder_config_t simple{};
    simple.callback = &scripted;
    TEST_ASSERT_EQUAL(ESP_OK, rmt_new_simple_encoder(&simple, &g_enc));
    rmt_tx_event_callbacks_t callbacks{};
    callbacks.on_trans_done = &doneAt;
    TEST_ASSERT_EQUAL(ESP_OK, rmt_tx_register_event_callbacks(g_chan, &callbacks, nullptr));
    TEST_ASSERT_EQUAL(ESP_OK, rmt_enable(g_chan));
}

void transmit()
{
    rmt_transmit_config_t config{};
    const uint8_t dummy = 0;
    TEST_ASSERT_EQUAL(ESP_OK, rmt_transmit(g_chan, g_enc, &dummy, sizeof dummy, &config));
}

int64_t runUs() { return static_cast<int64_t>(g_script.symbols) * (g_script.ticks0 + g_script.ticks1); }

}  // namespace

void setUp()
{
    fake_idf::reset();
    g_script = Script{};
}

void tearDown() {}

// A run of 1000 symbols of 250 us lasts 250 000 us: busy one microsecond before, done at that instant.
void test_a_known_run_lasts_exactly_its_symbols()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 1000;
    s.nowUs = 5000;
    openChannel();
    transmit();
    fake_idf::tx_advance(runUs() - 1);
    TEST_ASSERT_TRUE(s.rmtBusy);
    TEST_ASSERT_FALSE(fake_idf::line_released());
    TEST_ASSERT_EQUAL(0, static_cast<int>(g_script.doneUs.size()));
    fake_idf::tx_advance(1);
    TEST_ASSERT_FALSE(s.rmtBusy);
    TEST_ASSERT_TRUE(fake_idf::line_released());
    TEST_ASSERT_EQUAL(1, static_cast<int>(s.rmtRuns.size()));
    TEST_ASSERT_EQUAL_INT64(5000, s.rmtRuns[0].startUs);
    TEST_ASSERT_EQUAL_INT64(5000 + 250000, s.rmtRuns[0].endUs);
    TEST_ASSERT_EQUAL(1000, static_cast<int>(s.rmtRuns[0].symbols));
    TEST_ASSERT_TRUE(s.rmtRuns[0].encoderDone);
    TEST_ASSERT_FALSE(s.rmtRuns[0].underrun);
    TEST_ASSERT_FALSE(s.rmtRuns[0].aborted);
}

// The tick follows resolution_hz: at 2 MHz the same symbols last half as long.
void test_the_duration_follows_the_resolution()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 100;
    openChannel(2000000);
    transmit();
    fake_idf::tx_advance(1000000);
    TEST_ASSERT_EQUAL_INT64(100 * 250 / 2, s.rmtRuns[0].endUs - s.rmtRuns[0].startUs);
}

// Rounding (issue #126 review of 99a1784): each portion lasts ticks * 1e6 / resolution_hz us, truncated to a whole
// microsecond. Exact at 1 MHz (EspDataIn) and whenever that product is a whole number; otherwise each portion is
// short by less than 1 us and the error adds up over the run. At 3 MHz, 100 + 150 ticks give 33 + 50 = 83 us instead
// of 83.33: 300 symbols last 24 900 us instead of 25 000.
void test_other_resolutions_truncate_each_portion()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 300;
    openChannel(3000000);
    transmit();
    fake_idf::tx_advance(1000000);
    TEST_ASSERT_EQUAL_INT64(300 * 83, s.rmtRuns[0].endUs - s.rmtRuns[0].startUs);
}

// 512 symbols of memory: filled at the start, refilled each time 256 have played, at that instant.
void test_the_memory_is_refilled_when_half_of_it_has_played()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 1300;
    openChannel();
    transmit();
    TEST_ASSERT_EQUAL(1, static_cast<int>(s.rmtEncoderCallUs.size()));  // the first fill, at rmt_transmit()
    TEST_ASSERT_EQUAL(512, static_cast<int>(s.rmtMem.size()));
    fake_idf::tx_advance(256 * 250 - 1);
    TEST_ASSERT_EQUAL(1, static_cast<int>(s.rmtEncoderCallUs.size()));
    fake_idf::tx_advance(1);
    TEST_ASSERT_EQUAL(2, static_cast<int>(s.rmtEncoderCallUs.size()));
    TEST_ASSERT_EQUAL_INT64(256 * 250, s.rmtEncoderCallUs[1]);
    fake_idf::tx_advance(10000000);
    // Refills at 256, 512, 768 and 1024 symbols played; the last one gives the 20 left and done.
    const std::vector<int64_t> expected{0, 256 * 250, 512 * 250, 768 * 250, 1024 * 250};
    TEST_ASSERT_EQUAL(static_cast<int>(expected.size()), static_cast<int>(s.rmtEncoderCallUs.size()));
    for (std::size_t i = 0; i < expected.size(); ++i) {
        TEST_ASSERT_EQUAL_INT64(expected[i], s.rmtEncoderCallUs[i]);
    }
    TEST_ASSERT_EQUAL(4u, s.rmtRefills);
    TEST_ASSERT_EQUAL_INT64(1300 * 250, s.rmtRuns[0].endUs);
    TEST_ASSERT_FALSE(s.rmtRuns[0].underrun);
}

// on_trans_done comes at the run's end even when the clock moves in steps that do not land on it.
void test_on_trans_done_comes_at_its_instant()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 777;
    s.nowUs = 123;
    openChannel();
    transmit();
    for (int i = 0; i < 100 && s.rmtBusy; ++i) {
        fake_idf::tx_advance(7919);
    }
    TEST_ASSERT_EQUAL(1, static_cast<int>(g_script.doneUs.size()));
    TEST_ASSERT_EQUAL_INT64(123 + runUs(), g_script.doneUs[0]);
    TEST_ASSERT_EQUAL(1, static_cast<int>(s.rmtDoneUs.size()));
    TEST_ASSERT_EQUAL_INT64(123 + runUs(), s.rmtDoneUs[0]);
    // The steps went past it: the clock is where the steps put it, not at the run's end.
    TEST_ASSERT_TRUE(s.nowUs > 123 + runUs());
    TEST_ASSERT_EQUAL_INT64(0, (s.nowUs - 123) % 7919);
}

// One clock: UART2's bytes, the run and the delays all move the same nowUs. Here a byte is still in the shift
// register when a run starts (the conflict the next tests guard against): one tx_advance() ends both at their own
// instants, and esp_rom_delay_us()/vTaskDelay() play the run too.
void test_uart_and_rmt_share_one_clock()
{
    auto& s = fake_idf::state();
    s.txModel = true;
    s.txLineLog = true;
    s.uartBaud = 600;  // 16 667 us a byte
    s.rmtRealTime = true;
    TEST_ASSERT_EQUAL(ESP_OK, uart_driver_install(UART_NUM_2, 1024, 2048, 0, nullptr, 0));
    const uint8_t byte = 0x55;
    TEST_ASSERT_EQUAL(1, uart_write_bytes(UART_NUM_2, &byte, 1));
    TEST_ASSERT_EQUAL(1, static_cast<int>(s.txLine.size()));
    const int64_t byteEnd = s.txLine[0].startUs + s.txLine[0].durUs;
    fake_idf::tx_advance(1000);
    g_script.symbols = 40;  // 10 000 us: ends before the byte
    openChannel();
    transmit();
    const int64_t runStart = s.nowUs;
    fake_idf::tx_advance(20000);
    TEST_ASSERT_EQUAL_INT64(runStart + 10000, s.rmtRuns[0].endUs);
    TEST_ASSERT_EQUAL_INT64(1, static_cast<int64_t>(s.txBytesOut));
    TEST_ASSERT_TRUE(s.nowUs > byteEnd);
    TEST_ASSERT_EQUAL(1u, s.rmtTransmitWithUartBusy);

    // The delays play a second run on the same clock.
    g_script = Script{};
    g_script.symbols = 8;  // 2000 us
    transmit();
    const int64_t second = s.nowUs;
    esp_rom_delay_us(1999);
    TEST_ASSERT_TRUE(s.rmtBusy);
    esp_rom_delay_us(1);
    TEST_ASSERT_FALSE(s.rmtBusy);
    TEST_ASSERT_EQUAL_INT64(second + 2000, s.rmtRuns[1].endUs);
    g_script = Script{};
    g_script.symbols = 20;  // 5000 us
    transmit();
    const int64_t third = s.nowUs;
    vTaskDelay(10);
    TEST_ASSERT_EQUAL_INT64(third + 5000, s.rmtRuns[2].endUs);
    TEST_ASSERT_EQUAL_INT64(third + 10000, s.nowUs);
}

// The conflict detector can fire: a byte that enters the shift register while a run plays is counted.
void test_a_uart_byte_during_a_run_is_counted()
{
    auto& s = fake_idf::state();
    s.txModel = true;
    s.uartBaud = 600;
    s.rmtRealTime = true;
    TEST_ASSERT_EQUAL(ESP_OK, uart_driver_install(UART_NUM_2, 1024, 2048, 0, nullptr, 0));
    g_script.symbols = 400;  // 100 000 us
    openChannel();
    transmit();
    TEST_ASSERT_EQUAL(0u, s.rmtTransmitWithUartBusy);
    fake_idf::tx_advance(1000);
    const uint8_t bytes[2] = {1, 2};
    TEST_ASSERT_EQUAL(2, uart_write_bytes(UART_NUM_2, bytes, 2));
    fake_idf::tx_advance(50000);
    TEST_ASSERT_EQUAL(2u, s.uartByteDuringRmt);
}

// rmt_disable() cuts the run where it is: no on_trans_done, then or later; the run is marked aborted.
void test_rmt_disable_cuts_a_run()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 2000;
    openChannel();
    transmit();
    fake_idf::tx_advance(100000);
    TEST_ASSERT_TRUE(s.rmtBusy);
    TEST_ASSERT_EQUAL(ESP_OK, rmt_disable(g_chan));
    TEST_ASSERT_FALSE(s.rmtBusy);
    TEST_ASSERT_TRUE(s.rmtRuns[0].aborted);
    TEST_ASSERT_EQUAL_INT64(100000, s.rmtRuns[0].endUs);
    fake_idf::tx_advance(10000000);
    TEST_ASSERT_EQUAL(0, static_cast<int>(g_script.doneUs.size()));
    TEST_ASSERT_EQUAL(0, static_cast<int>(s.rmtDoneUs.size()));
    TEST_ASSERT_EQUAL_INT64(100000, s.rmtRuns[0].endUs);
}

// An encoder that stops giving symbols without saying done: the memory plays out and the run ends there
// (underrun), with on_trans_done, as play_all() ends such a run.
void test_an_encoder_that_runs_dry_ends_the_run()
{
    auto& s = fake_idf::state();
    s.rmtRealTime = true;
    g_script.symbols = 2000;
    g_script.dryAfter = 600;
    openChannel();
    transmit();
    fake_idf::tx_advance(10000000);
    TEST_ASSERT_FALSE(s.rmtBusy);
    TEST_ASSERT_TRUE(s.rmtRuns[0].underrun);
    TEST_ASSERT_FALSE(s.rmtRuns[0].encoderDone);
    TEST_ASSERT_EQUAL(600, static_cast<int>(s.rmtRuns[0].symbols));
    TEST_ASSERT_EQUAL_INT64(600 * 250, s.rmtRuns[0].endUs);
    TEST_ASSERT_EQUAL(1, static_cast<int>(g_script.doneUs.size()));
    TEST_ASSERT_EQUAL_INT64(600 * 250, g_script.doneUs[0]);
}

// Off (the default): time does not play a run; play_all() still plays it at once, as every older test expects.
// On: play_all() does nothing (the clock plays the run).
void test_off_by_default_the_run_plays_only_through_play_all()
{
    auto& s = fake_idf::state();
    TEST_ASSERT_FALSE(s.rmtRealTime);
    g_script.symbols = 1000;
    openChannel();
    transmit();
    fake_idf::tx_advance(10000000);
    TEST_ASSERT_TRUE(s.rmtBusy);
    TEST_ASSERT_EQUAL(0, static_cast<int>(s.rmtRuns.size()));
    TEST_ASSERT_EQUAL(1000, static_cast<int>(fake_idf::play_all()));
    TEST_ASSERT_FALSE(s.rmtBusy);
    TEST_ASSERT_EQUAL(1, static_cast<int>(g_script.doneUs.size()));
    TEST_ASSERT_EQUAL_INT64(10000000, g_script.doneUs[0]);

    fake_idf::reset();
    g_script = Script{};
    fake_idf::state().rmtRealTime = true;
    g_script.symbols = 1000;
    openChannel();
    transmit();
    TEST_ASSERT_EQUAL(0, static_cast<int>(fake_idf::play_all()));
    TEST_ASSERT_EQUAL(0, static_cast<int>(fake_idf::play_symbols(64)));
    TEST_ASSERT_TRUE(fake_idf::state().rmtBusy);
}

// --- The real CassettePlayer and EspDataIn on DATA IN ---------------------------------------------

namespace {

using Bytes = std::vector<uint8_t>;

constexpr uint32_t kBaud = 600;
constexpr int64_t kTurnUs = 2000;  // cas_loop period

rb::board::CassetteOutputAssignment granted()
{
    // A test-only copy with both gates signed: nothing here approves H4 or M3a.
    rb::board::BoardProfile p = rb::board::fujinet_atari_v1x_profile();
    p.sioGateApproved = true;
    p.motorGateApproved = true;
    return rb::board::validate_for_cassette_output(p).value();
}

Bytes chunk(const char* type, uint16_t aux, const Bytes& data)
{
    Bytes out(type, type + 4);
    out.push_back(static_cast<uint8_t>(data.size() & 0xFF));
    out.push_back(static_cast<uint8_t>(data.size() >> 8));
    out.push_back(static_cast<uint8_t>(aux & 0xFF));
    out.push_back(static_cast<uint8_t>(aux >> 8));
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

Bytes operator+(Bytes a, const Bytes& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// count FSK values of `units` x 100 us each.
Bytes values(std::size_t count, uint16_t units)
{
    Bytes out;
    for (std::size_t i = 0; i < count; ++i) {
        out.push_back(static_cast<uint8_t>(units & 0xFF));
        out.push_back(static_cast<uint8_t>(units >> 8));
    }
    return out;
}

class FakeMotor final : public MotorIn {
public:
    bool on() const override { return true; }
};

alignas(EspDataIn) unsigned char g_storage[sizeof(EspDataIn)];
CasSegment g_table[8];
uint8_t g_bank[64 * 1024];

void playTape(const Bytes& file, bool shared)
{
    auto& s = fake_idf::state();
    s.txModel = true;
    s.txLineLog = true;
    s.uartBaud = kBaud;
    s.rmtRealTime = true;
    auto* dataIn = new (g_storage) EspDataIn();
    if (shared) {
        (void)uart_driver_install(UART_NUM_2, 1024, 2048, 0, nullptr, 0);  // as the disk installs it
        (void)uart_set_pin(UART_NUM_2, 21, 33, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        TEST_ASSERT_TRUE(dataIn->attachShared(granted(), 2048));
    } else {
        TEST_ASSERT_TRUE(dataIn->configure(granted()));
    }
    MemoryTapeSource source{Span<const uint8_t>(file.data(), file.size())};
    const CasIndexResult index = CasIndex::build(source, Span<CasSegment>(g_table, 8));
    TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(index.status));
    FskLoader loader;
    loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
    CassettePlayer player{loader};
    FakeMotor motor;
    player.load(source, Span<const CasSegment>(g_table, index.count), *dataIn);
    for (int i = 0; i < 400000 && !player.ended(*dataIn, *dataIn); ++i) {
        while (loader.step() == rb::cassette::LoaderStep::Progress) {
        }
        player.tick(static_cast<uint64_t>(s.nowUs), motor, *dataIn, *dataIn);
        dataIn->pump();
        fake_idf::tx_advance(kTurnUs);
    }
    TEST_ASSERT_TRUE(player.ended(*dataIn, *dataIn));
    dataIn->~EspDataIn();
}

void checkNoOverlap(int64_t runUs)
{
    auto& s = fake_idf::state();
    TEST_ASSERT_EQUAL(1, static_cast<int>(s.rmtRuns.size()));
    const auto& run = s.rmtRuns[0];
    TEST_ASSERT_TRUE(run.encoderDone);
    TEST_ASSERT_FALSE(run.underrun);
    TEST_ASSERT_FALSE(run.aborted);
    TEST_ASSERT_EQUAL_INT64(runUs, run.endUs - run.startUs);
    TEST_ASSERT_EQUAL(0u, s.rmtTransmitWithUartBusy);
    TEST_ASSERT_EQUAL(0u, s.uartByteDuringRmt);
    // Every byte of the line is wholly before the run or wholly after it.
    TEST_ASSERT_EQUAL(6, static_cast<int>(s.txLine.size()));
    for (std::size_t i = 0; i < s.txLine.size(); ++i) {
        const int64_t from = s.txLine[i].startUs;
        const int64_t to = from + s.txLine[i].durUs;
        TEST_ASSERT_TRUE_MESSAGE(to <= run.startUs || from >= run.endUs, "a UART2 byte overlaps the RMT run");
    }
    TEST_ASSERT_TRUE(s.txLine[2].startUs + s.txLine[2].durUs <= run.startUs);
    TEST_ASSERT_TRUE(s.txLine[3].startUs >= run.endUs);
}

}  // namespace

// data -> FSK -> data through EspDataIn (exclusive and shared): the run plays its whole length in model time, with
// refills, and DATA IN never has UART2 and the RMT at once.
void test_esp_data_in_never_puts_uart2_and_the_rmt_on_data_in_together()
{
    // 3000 values of 0.5 ms: 1.5 s, more than one RMT memory and more than one feed fill.
    const Bytes file = chunk("FUJI", 0, {}) + chunk("baud", kBaud, {}) + chunk("data", 0, {1, 2, 3}) +
                       chunk("fsk ", 100, values(3000, 5)) + chunk("data", 50, {4, 5, 6});
    playTape(file, false);
    checkNoOverlap(3000 * 500);
    TEST_ASSERT_TRUE(fake_idf::state().rmtRefills > 0);
    fake_idf::reset();
    playTape(file, true);
    checkNoOverlap(3000 * 500);
}

// Gap 0 before the run: the run is queued while the record's last bytes may still be on the line. The RMT starts
// only once UART2 is empty (EspDataIn's txEmpty() gate, issue #125), in both modes.
void test_with_no_gap_the_run_waits_for_uart2_to_empty()
{
    const Bytes file = chunk("FUJI", 0, {}) + chunk("baud", kBaud, {}) + chunk("data", 0, {1, 2, 3}) +
                       chunk("fsk ", 0, values(3000, 5)) + chunk("data", 0, {4, 5, 6});
    playTape(file, false);
    checkNoOverlap(3000 * 500);
    fake_idf::reset();
    playTape(file, true);
    checkNoOverlap(3000 * 500);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_known_run_lasts_exactly_its_symbols);
    RUN_TEST(test_the_duration_follows_the_resolution);
    RUN_TEST(test_other_resolutions_truncate_each_portion);
    RUN_TEST(test_the_memory_is_refilled_when_half_of_it_has_played);
    RUN_TEST(test_on_trans_done_comes_at_its_instant);
    RUN_TEST(test_uart_and_rmt_share_one_clock);
    RUN_TEST(test_a_uart_byte_during_a_run_is_counted);
    RUN_TEST(test_rmt_disable_cuts_a_run);
    RUN_TEST(test_an_encoder_that_runs_dry_ends_the_run);
    RUN_TEST(test_off_by_default_the_run_plays_only_through_play_all);
    RUN_TEST(test_esp_data_in_never_puts_uart2_and_the_rmt_on_data_in_together);
    RUN_TEST(test_with_no_gap_the_run_waits_for_uart2_to_empty);
    return UNITY_END();
}
