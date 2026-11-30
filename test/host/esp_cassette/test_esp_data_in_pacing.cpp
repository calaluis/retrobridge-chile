// Issue #126, H5 / S1: whether a record's bytes are paced by the line depends on EspDataIn's mode. Shared mode
// (menu-sio: CassetteService -> attachShared) bounds what is in flight (sharedRoom, decision 3), so the player
// offers the record as fast as it is taken and the bytes leave back to back. Exclusive mode (configure: the
// cassette-only package and bench C8) has no such bound: there the player keeps its own clock, as before the fix,
// so it never tries to fill UART2's ring ahead of the line (uart_write_bytes() would block the cassette loop).
// CassettePlayer driving the real EspDataIn against fake_idf's TX model, in CassetteTick's order (player.tick(),
// then pump()), 2 ms turns. What it cannot prove: real UART2 timing or that the real IDF behaves as fake_idf.

#include <cstdint>
#include <new>
#include <vector>

#include "driver/uart.h"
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

using Bytes = std::vector<uint8_t>;

constexpr int64_t kTurnUs = 2000;     // cas_loop period
constexpr uint32_t kBaud = 600;
constexpr int64_t kByteUs = 16667;    // 10 bits at 600 baud, rounded up as fake_idf does
constexpr std::size_t kLength = 3000;  // more than the exclusive ring (2048) and FIFO (128) together

// A test-only copy with both gates signed: nothing here approves H4 or M3a.
rb::board::CassetteOutputAssignment granted()
{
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

Bytes record()
{
    Bytes out(kLength);
    for (std::size_t i = 0; i < kLength; ++i) {
        out[i] = static_cast<uint8_t>(i * 7 + 3);
    }
    return out;
}

class FakeMotor final : public MotorIn {
public:
    bool motor = true;
    bool on() const override { return motor; }
};

alignas(EspDataIn) unsigned char g_storage[sizeof(EspDataIn)];
CasSegment g_table[8];
uint8_t g_bank[4096];

enum class Mode { Exclusive, Shared };

struct Rig {
    Bytes file = chunk("FUJI", 0, {}) + chunk("baud", kBaud, {}) + chunk("data", 0, record());
    MemoryTapeSource source{Span<const uint8_t>(file.data(), file.size())};
    FskLoader loader;
    CassettePlayer player{loader};
    FakeMotor motor;
    EspDataIn* dataIn = nullptr;
    fake_idf::State& s;
    int64_t firstWriteUs = -1;  // the model time of the record's first accepted byte
    std::size_t aheadMax = 0;   // most bytes accepted beyond what the player's clock allows (exclusive)

    explicit Rig(Mode mode) : s(fake_idf::state())
    {
        s.txModel = true;
        s.uartBaud = kBaud;
        s.txLineLog = true;
        dataIn = new (g_storage) EspDataIn();
        if (mode == Mode::Exclusive) {
            TEST_ASSERT_TRUE(dataIn->configure(granted()));  // installs UART2 with its own 2048-byte ring
        } else {
            (void)uart_driver_install(UART_NUM_2, 1024, 2048, 0, nullptr, 0);  // as the disk installs it
            (void)uart_set_pin(UART_NUM_2, 21, 33, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
            TEST_ASSERT_TRUE(dataIn->attachShared(granted(), 2048));
        }
        const CasIndexResult index = CasIndex::build(source, Span<CasSegment>(g_table, 8));
        TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(index.status));
        loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
        player.load(source, Span<const CasSegment>(g_table, index.count), *dataIn);
    }

    // One cas_loop turn: the player, the line's pump, then 2 ms of line time.
    void turn()
    {
        player.tick(static_cast<uint64_t>(s.nowUs), motor, *dataIn, *dataIn);
        dataIn->pump();
        if (firstWriteUs < 0 && !s.written.empty()) {
            firstWriteUs = s.nowUs;
        }
        if (firstWriteUs >= 0) {
            // What the clock allows by now (one byte each kByteUs from the first), and what UART2 took.
            const std::size_t allowed = static_cast<std::size_t>((s.nowUs - firstWriteUs) / kByteUs) + 1;
            const std::size_t taken = s.written.size();
            if (taken > allowed && taken - allowed > aheadMax) {
                aheadMax = taken - allowed;
            }
        }
        fake_idf::tx_advance(kTurnUs);
    }

    void playToTheEnd()
    {
        for (int i = 0; i < 200000 && !player.ended(*dataIn, *dataIn); ++i) {
            turn();
        }
        TEST_ASSERT_TRUE(player.ended(*dataIn, *dataIn));
        TEST_ASSERT_TRUE(fake_idf::tx_empty());
    }

    // Idle time on the line between consecutive bytes of the record (the most, in us).
    int64_t longestInnerIdle() const
    {
        int64_t most = 0;
        for (std::size_t i = 1; i < s.txLine.size(); ++i) {
            const int64_t idle = s.txLine[i].startUs - (s.txLine[i - 1].startUs + s.txLine[i - 1].durUs);
            most = idle > most ? idle : most;
        }
        return most;
    }
};

}  // namespace

void setUp() { fake_idf::reset(); }
void tearDown() {}

// The mode decides: paced by the line only where sharedRoom() bounds what is in flight.
void test_paced_follows_the_mode()
{
    {
        Rig rig(Mode::Shared);
        TEST_ASSERT_TRUE(rig.dataIn->paced());
    }
    fake_idf::reset();
    {
        Rig rig(Mode::Exclusive);
        TEST_ASSERT_FALSE(rig.dataIn->paced());
    }
}

// Shared mode: the record leaves back to back, never more than 32 bytes in flight (decision 3), all of it once.
void test_shared_mode_sends_the_record_back_to_back()
{
    Rig rig(Mode::Shared);
    rig.playToTheEnd();
    TEST_ASSERT_TRUE(rig.s.written == record());
    TEST_ASSERT_EQUAL_size_t(kLength, rig.s.txLine.size());
    TEST_ASSERT_EQUAL_INT64(0, rig.longestInnerIdle());
    TEST_ASSERT_TRUE(rig.s.txMaxInFlight <= static_cast<int>(EspDataIn::kSharedInFlight));
    TEST_ASSERT_EQUAL_INT64(0, rig.s.txWriteBlockedUs);
}

// Exclusive mode: the player's clock, as before the fix. UART2 never takes more than the clock allows plus the one
// byte of rounding, and the record lasts its length at the line's rate (it does not finish early, nor late by more
// than the turn and the clock's first byte).
void test_exclusive_mode_keeps_the_clock()
{
    Rig rig(Mode::Exclusive);
    rig.playToTheEnd();
    TEST_ASSERT_TRUE(rig.s.written == record());
    TEST_ASSERT_TRUE(rig.aheadMax <= 1);
    TEST_ASSERT_TRUE(rig.s.txMaxInFlight <= 3);
    const int64_t last = rig.s.txLine.back().startUs + rig.s.txLine.back().durUs;
    const int64_t lasted = last - rig.s.txLine.front().startUs;
    TEST_ASSERT_TRUE(lasted >= static_cast<int64_t>(kLength) * kByteUs - kByteUs);
    TEST_ASSERT_TRUE(lasted <= static_cast<int64_t>(kLength) * kByteUs + kByteUs + kTurnUs);
}

// Exclusive mode: the player never tries to fill UART2's ring ahead of the line, so no uart_write_bytes() call
// ever waits for room (it would block the cassette loop: no FSK, MOTOR or handover turns meanwhile).
void test_exclusive_mode_never_blocks_the_loop()
{
    Rig rig(Mode::Exclusive);
    rig.playToTheEnd();
    TEST_ASSERT_EQUAL_INT64(0, rig.s.txWriteBlockedUs);
    TEST_ASSERT_TRUE(rig.s.txMaxInFlight < 128);  // never past the FIFO: the 2048-byte ring is never needed
}

// MOTOR off mid-record, both modes: no new byte is taken while it is off; what UART2 already had leaves (at most
// 32 bytes in shared mode, the clock's 1-3 in exclusive mode); MOTOR on again finishes the record, every byte once.
void motorOffMidRecord(Mode mode, std::size_t mostAfterOff)
{
    Rig rig(mode);
    for (int i = 0; i < 200000 && rig.s.written.size() < kLength / 2; ++i) {
        rig.turn();
    }
    TEST_ASSERT_TRUE(rig.s.written.size() >= kLength / 2);
    rig.motor.motor = false;
    rig.turn();  // the player sees MOTOR off in this turn's tick
    const std::size_t takenAtOff = rig.s.written.size();
    const uint64_t outAtOff = rig.s.txBytesOut;
    for (int i = 0; i < 2000; ++i) {  // 4 s of MOTOR off
        rig.turn();
        TEST_ASSERT_EQUAL_size_t(takenAtOff, rig.s.written.size());  // nothing new taken
    }
    TEST_ASSERT_TRUE(fake_idf::tx_empty());  // what UART2 had left with MOTOR off
    TEST_ASSERT_TRUE(rig.s.txBytesOut - outAtOff <= mostAfterOff);
    rig.motor.motor = true;
    rig.playToTheEnd();
    TEST_ASSERT_TRUE(rig.s.written == record());  // no byte lost, none twice
}

void test_shared_mode_motor_off_mid_record() { motorOffMidRecord(Mode::Shared, EspDataIn::kSharedInFlight); }
void test_exclusive_mode_motor_off_mid_record() { motorOffMidRecord(Mode::Exclusive, 3); }

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_paced_follows_the_mode);
    RUN_TEST(test_shared_mode_sends_the_record_back_to_back);
    RUN_TEST(test_exclusive_mode_keeps_the_clock);
    RUN_TEST(test_exclusive_mode_never_blocks_the_loop);
    RUN_TEST(test_shared_mode_motor_off_mid_record);
    RUN_TEST(test_exclusive_mode_motor_off_mid_record);
    return UNITY_END();
}
