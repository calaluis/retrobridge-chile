// menu-cinta T9a.7 (plan requirements 1 and 2): the cassette task's tick, CassetteTick, end to end on the
// host. The real CassettePlayer, PlayerOutputs, DataInHandover, HandoverTapeLine and DataInArbiter, with the
// firmware's adapters (main/cassette_ports.hpp). Requirement 1 with live outputs the test reads; requirement
// 2 (ended() -> TapeProgress -> arbiter) with the real EspDataIn in shared mode on fake_idf's TX model.

#include <cstdint>
#include <new>
#include <vector>

#include "cassette_ports.hpp"
#include "driver/uart.h"
#include "fakes/idf/fake_idf.hpp"
#include "rb/board/board_profile.hpp"
#include "rb/board/fujinet_atari_v1x.hpp"
#include "rb/cassette/cas_index.hpp"
#include "rb/cassette/cassette_tick.hpp"
#include "rb/cassette/discard_outputs.hpp"
#include "rb/cassette/fsk_loader.hpp"
#include "rb/esp/esp_data_in.hpp"
#include "rb/esp/esp_sio_uart.hpp"
#include "rb/menu/data_in_arbiter.hpp"
#include "rb/menu/data_in_handover.hpp"
#include "rb/menu/tape_progress.hpp"
#include "sio_disk_line.hpp"
#include "unity.h"

using rb::cassette::ByteOut;
using rb::cassette::CasIndex;
using rb::cassette::CasIndexResult;
using rb::cassette::CasSegment;
using rb::cassette::CassettePlayer;
using rb::cassette::CassetteTick;
using rb::cassette::FskLoader;
using rb::cassette::FskPortion;
using rb::cassette::LiveLine;
using rb::cassette::MemoryTapeSource;
using rb::cassette::MotorIn;
using rb::cassette::PlayerOutputs;
using rb::cassette::WaveOut;
using rb::core::Span;
using rb::host::DataInArbiter;
using rb::host::DataInChange;
using rb::host::DataInHandover;
using rb::host::DataInInputs;
using rb::host::DataInOwner;
using rb::host::HandoverTapeLine;
using rb::host::LineResult;

namespace {

using Bytes = std::vector<uint8_t>;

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

Bytes fuji() { return chunk("FUJI", 0, {}); }

Bytes units(std::initializer_list<uint16_t> list)
{
    Bytes out;
    for (uint16_t v : list) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>(v >> 8));
    }
    return out;
}

// A record with no gap (aux 0), then a short FSK run (5 portions), then a record.
Bytes recordAndRun() { return fuji() + chunk("data", 0, {1, 2, 3}) + chunk("fsk ", 0, units({4, 5, 6, 7, 8})) + chunk("data", 0, {9}); }

class FakeMotor final : public MotorIn {
public:
    bool motor = true;
    bool on() const override { return motor; }
};

// The live outputs the test reads (EspDataIn on the ESP32).
class LiveBytes final : public ByteOut {
public:
    bool setBaud(uint32_t) override { return true; }
    bool send(Span<const uint8_t> bytes) override
    {
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            sent.push_back(bytes[i]);
        }
        return true;
    }
    bool drained() const override { return true; }
    Bytes sent;
};

class LiveWave final : public WaveOut {
public:
    bool push(const FskPortion& portion) override
    {
        ticks.push_back(portion.ticks);
        return true;
    }
    bool idle() const override { return true; }  // plays at once
    void stop() override { ++stops; }
    std::vector<uint32_t> ticks;
    unsigned stops = 0;
};

// The hardware under the live outputs: free or not, and how giveBack() answers.
class FakeLine final : public LiveLine {
public:
    bool hardwareFree() const noexcept override { return free; }
    GiveBack giveBack() noexcept override
    {
        ++giveBacks;
        return answer;
    }
    void pump() noexcept override { ++pumps; }
    bool free = true;
    GiveBack answer = GiveBack::Uart;
    unsigned giveBacks = 0;
    unsigned pumps = 0;
};

class FakeDisk final : public rb::host::DiskLine {
public:
    bool park() noexcept override
    {
        serving = false;
        return true;
    }
    LineResult resume() noexcept override
    {
        ++resumes;
        serving = true;
        return LineResult::Done;
    }
    bool serving = true;
    int resumes = 0;
};

CasSegment g_table[64];
uint8_t g_bank[1u << 16];

// The tape, loaded in a real player.
struct Tape {
    Bytes file;
    MemoryTapeSource source;
    FskLoader loader;
    CassettePlayer player{loader};

    explicit Tape(const Bytes& bytes, WaveOut& wave) : file(bytes), source(Span<const uint8_t>(file.data(), file.size()))
    {
        const CasIndexResult index = CasIndex::build(source, Span<CasSegment>(g_table, 64));
        TEST_ASSERT_EQUAL(0, static_cast<int>(index.status));
        loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
        player.load(source, Span<const CasSegment>(g_table, index.count), wave);
    }
    void produce()
    {
        for (int i = 0; i < 100000 && loader.step() == rb::cassette::LoaderStep::Progress; ++i) {
        }
    }
};

DataInInputs inputs(bool motorOn)
{
    DataInInputs in;
    in.gates = true;
    in.motorOn = motorOn;
    in.tapeReady = true;
    return in;
}

constexpr uint64_t kTickUs = 2000;

// Requirement 1, with the outputs the test reads.
struct Deck {
    rb::cassette::DiscardByteOut discardBytes;
    rb::cassette::DiscardWaveOut discardWave;
    LiveBytes liveBytes;
    LiveWave liveWave;
    PlayerOutputs outputs{discardBytes, discardWave};
    FakeMotor motor;
    Tape tape;
    CassetteTick tick{tape.player, outputs, motor};
    FakeLine line;
    DataInHandover handover;
    rb::menusio::HandoverLender lender{handover};
    rb::host::TapeProgress progress;
    rb::menusio::ProgressSink sink{progress};
    FakeDisk disk;
    HandoverTapeLine tapeLine{handover};
    DataInArbiter arbiter{disk, tapeLine};
    uint64_t now = 0;

    explicit Deck(const Bytes& file, bool live = true) : tape(file, discardWave)
    {
        if (live) {
            outputs.setLive(liveBytes, liveWave);
            tick.lend(lender, line);
        }
        tick.report(sink);
    }

    DataInChange step()
    {
        tape.produce();
        now += kTickUs;
        tick.tick(now);  // the cassette task
        DataInInputs in = inputs(motor.motor);
        in.tapeEnded = rb::menusio::tapeEnded(progress);
        const DataInChange change = arbiter.step(in, now);  // the SIO task
        TEST_ASSERT_FALSE_MESSAGE(disk.serving && outputs.live(), "two transmitters on GPIO21");
        return change;
    }
};

// The same tape played straight into live outputs from the first tick: what the Atari must get.
struct Reference {
    LiveBytes bytes;
    LiveWave wave;
    FakeMotor motor;
    Tape tape;

    explicit Reference(const Bytes& file) : tape(file, wave)
    {
        for (int i = 0; i < 20000 && !tape.player.atEnd(); ++i) {
            tape.produce();
            tape.player.tick(static_cast<uint64_t>(i + 1) * kTickUs, motor, bytes, wave);
        }
        TEST_ASSERT_TRUE(tape.player.atEnd());
    }
};

}  // namespace

void setUp(void) {}
void tearDown(void) {}

// Requirement 1 (review of PR #102): MOTOR on and the take pending for many ticks (the cassette's hardware
// not free yet): zero bytes and zero FSK portions go to discard and nothing goes live. Once Tape is
// confirmed, the whole tape, the record with no gap and the short FSK run included, goes out live.
void test_a_pending_take_loses_nothing_and_the_whole_tape_goes_live()
{
    const Reference ref(recordAndRun());
    Deck d(recordAndRun());
    d.line.free = false;
    int takes = 0;  // each take expires after kTakeTimeoutUs and is asked again after kRetryUs
    for (int i = 0; i < 200; ++i) {
        takes += d.step() == DataInChange::TakeRequested ? 1 : 0;
        TEST_ASSERT_TRUE(d.arbiter.owner() != DataInOwner::Tape);
    }
    TEST_ASSERT_TRUE(takes >= 2);
    TEST_ASSERT_EQUAL_UINT32(0, d.discardBytes.bytes());
    TEST_ASSERT_EQUAL_UINT32(0, d.discardWave.portions());
    TEST_ASSERT_EQUAL_UINT32(0, d.liveBytes.sent.size());
    TEST_ASSERT_EQUAL_UINT32(0, d.liveWave.ticks.size());
    TEST_ASSERT_EQUAL_UINT32(0, d.tape.player.segment());
    d.line.free = true;
    bool toTape = false;
    for (int i = 0; i < 20000 && !d.tape.player.atEnd(); ++i) {
        toTape = d.step() == DataInChange::ToTape || toTape;
    }
    TEST_ASSERT_TRUE(toTape);
    TEST_ASSERT_TRUE(d.line.pumps > 0);  // the live line is pumped every tick
    TEST_ASSERT_TRUE(d.tape.player.atEnd());
    TEST_ASSERT_TRUE(d.liveBytes.sent == ref.bytes.sent);
    TEST_ASSERT_TRUE(d.liveWave.ticks == ref.wave.ticks);
    TEST_ASSERT_FALSE(ref.wave.ticks.empty());
    TEST_ASSERT_EQUAL_UINT32(0, d.discardBytes.bytes());
    TEST_ASSERT_EQUAL_UINT32(0, d.discardWave.portions());
}

// Without live outputs (kTapeOutput = false) the tape moves with MOTOR into discard, as before, and no
// request is ever answered (nobody lends DATA IN).
void test_without_live_outputs_the_tape_moves_into_discard()
{
    Deck d(recordAndRun(), false);
    for (int i = 0; i < 20000 && !d.tape.player.atEnd(); ++i) {
        (void)d.step();
    }
    TEST_ASSERT_TRUE(d.tape.player.atEnd());
    TEST_ASSERT_EQUAL_UINT32(4, d.discardBytes.bytes());
    TEST_ASSERT_TRUE(d.discardWave.portions() > 0);
    TEST_ASSERT_EQUAL_UINT32(0, d.line.pumps);
}

// Step 6: on a release the player goes to discard first (the tape stops: MOTOR gated) and Disk is confirmed
// only once the line is back on UART2. While giveBack() is Busy, no Disk; the disk resumes after.
void test_a_release_selects_discard_first_and_confirms_disk_once_the_line_is_back()
{
    Deck d(fuji() + chunk("data", 0, Bytes(200, 0x55)));
    for (int i = 0; i < 400 && d.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)d.step();
    }
    TEST_ASSERT_TRUE(d.arbiter.owner() == DataInOwner::Tape);
    for (int i = 0; i < 50; ++i) {
        (void)d.step();  // some of the record goes out
    }
    TEST_ASSERT_TRUE(d.outputs.live());
    d.line.answer = LiveLine::GiveBack::Busy;
    d.motor.motor = false;  // MOTOR off...
    DataInInputs stop = inputs(false);
    stop.commandLow = true;  // ...and the Atari talks to a disk: rule 3, back to the disk
    TEST_ASSERT_TRUE(d.arbiter.step(stop, d.now) == DataInChange::ReleaseRequested);
    for (int i = 0; i < 20; ++i) {
        d.tape.produce();
        d.now += kTickUs;
        d.tick.tick(d.now);
        TEST_ASSERT_TRUE(d.arbiter.step(stop, d.now) == DataInChange::None);
    }
    TEST_ASSERT_FALSE(d.outputs.live());  // discard from the first answered tick on
    TEST_ASSERT_TRUE(d.line.giveBacks >= 20);
    TEST_ASSERT_EQUAL(0, d.disk.resumes);
    const std::size_t sent = d.liveBytes.sent.size();
    d.line.answer = LiveLine::GiveBack::Uart;
    d.now += kTickUs;
    d.tick.tick(d.now);
    TEST_ASSERT_TRUE(d.arbiter.step(stop, d.now) == DataInChange::ToDisk);
    TEST_ASSERT_EQUAL(1, d.disk.resumes);
    TEST_ASSERT_EQUAL_UINT32(sent, d.liveBytes.sent.size());  // nothing more live after the release
}

// A line that cannot go back to UART2 (Lost): the cassette confirms Released, never Disk.
void test_a_lost_line_is_confirmed_released()
{
    Deck d(fuji() + chunk("data", 0, Bytes(200, 0x55)));
    for (int i = 0; i < 400 && d.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)d.step();
    }
    d.line.answer = LiveLine::GiveBack::Lost;
    const uint32_t seq = d.handover.request(rb::host::HandoverRequest::Release);
    d.now += kTickUs;
    d.tick.tick(d.now);
    rb::host::HandoverAck ack = rb::host::HandoverAck::Refused;
    TEST_ASSERT_TRUE(d.handover.ackFor(seq, ack));
    TEST_ASSERT_TRUE(ack == rb::host::HandoverAck::Released);
    TEST_ASSERT_FALSE(d.outputs.live());
}

// ---- Requirement 2: ended() -> TapeProgress -> arbiter, with the real EspDataIn ----

namespace {

rb::board::CassetteOutputAssignment granted()
{
    rb::board::BoardProfile p = rb::board::fujinet_atari_v1x_profile();
    p.sioGateApproved = true;
    p.motorGateApproved = true;
    return rb::board::validate_for_cassette_output(p).value();
}

alignas(rb::esp::EspDataIn) unsigned char g_dataInStorage[sizeof(rb::esp::EspDataIn)];
alignas(rb::esp::EspSioUart) unsigned char g_sioStorage[sizeof(rb::esp::EspSioUart)];

}  // namespace

// Reviews of PR #106, redone for issue #126. With a paced output (EspDataIn) a record ends only once UART2 is
// empty, so the tape can no longer be at its end with a byte still in UART2. The risk those reviews covered
// stays, mid-record: every byte of the tape's last record taken by UART2, some still going out on GPIO21, and
// then MOTOR off, COMMAND low or a lost line. DATA IN must not go to the disk while bytes are pending, the end
// must not be published, and no byte already taken may be lost.
namespace {

// The cassette task and the SIO task on the real EspDataIn in shared mode (600 baud, fake_idf's TX model).
struct SharedChain {
    fake_idf::State& s;
    rb::esp::EspDataIn* dataIn = nullptr;
    rb::cassette::DiscardByteOut discardBytes;
    rb::cassette::DiscardWaveOut discardWave;
    PlayerOutputs outputs{discardBytes, discardWave};
    FakeMotor motor;
    Tape tape;
    CassetteTick tick{tape.player, outputs, motor};
    DataInHandover handover;
    rb::menusio::HandoverLender lender{handover};
    rb::host::TapeProgress progress;
    rb::menusio::ProgressSink sink{progress};
    FakeDisk disk;
    HandoverTapeLine tapeLine{handover};
    DataInArbiter arbiter{disk, tapeLine};
    bool commandLow = false;

    static fake_idf::State& freshIdf()
    {
        fake_idf::reset();
        auto& st = fake_idf::state();
        st.txModel = true;
        st.uartBaud = 600;
        (void)uart_driver_install(UART_NUM_2, 1024, 2048, 0, nullptr, 0);
        (void)uart_set_pin(UART_NUM_2, 21, 33, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        return st;
    }

    explicit SharedChain(const Bytes& file = fuji() + chunk("data", 0, {0x11, 0x22, 0x33}))
        : s(freshIdf()), tape(file, discardWave)
    {
        dataIn = new (g_dataInStorage) rb::esp::EspDataIn();
        TEST_ASSERT_TRUE(dataIn->attachShared(granted(), 2048));
        outputs.setLive(*dataIn, *dataIn);
        tick.lend(lender, *dataIn);
        tick.report(sink);
    }

    DataInChange step()
    {
        tape.produce();
        tick.tick(static_cast<uint64_t>(s.nowUs));
        fake_idf::tx_advance(static_cast<int64_t>(kTickUs));
        DataInInputs in = inputs(motor.motor);
        in.commandLow = commandLow;
        in.tapeEnded = rb::menusio::tapeEnded(progress);
        return arbiter.step(in, static_cast<uint64_t>(s.nowUs));
    }

    bool ended() const { return rb::menusio::tapeEnded(progress); }

    // Live, to the tape's last record with every byte taken by UART2 and some still going out (50 ms at 600
    // baud): the record is not over, so neither is the tape.
    void playToPendingBytes()
    {
        for (int i = 0; i < 400 && arbiter.owner() != DataInOwner::Tape; ++i) {
            (void)step();
        }
        TEST_ASSERT_TRUE(arbiter.owner() == DataInOwner::Tape);
        const Bytes all{0x11, 0x22, 0x33};
        for (int i = 0; i < 20000 && s.written != all; ++i) {
            (void)step();
        }
        TEST_ASSERT_TRUE(s.written == all);     // UART2 took every byte of the record
        TEST_ASSERT_FALSE(dataIn->drained());   // ...and some are still going out
        TEST_ASSERT_FALSE(tape.player.atEnd());  // the record ends only once UART2 is empty
        TEST_ASSERT_FALSE(ended());
    }

    // Then the Atari talks to a disk: MOTOR off, COMMAND low (rule 3 releases at once).
    void playToPendingBytesAndRelease()
    {
        playToPendingBytes();
        motor.motor = false;
        commandLow = true;
        TEST_ASSERT_TRUE(step() == DataInChange::ReleaseRequested);
    }
};

}  // namespace

// Issue #126, CA-H6-5 (approved on the review of e39c90b; replaces the expectation "no end after a release with
// bytes left"): the last record's bytes all taken, then a release while some are still in UART2. No end and no disk
// while UART2 has bytes; giveBack() == Uart confirms the record left whole (H6.2): the tape did end, and the end is
// published in the next turn. A new take does not play the finished tape again; nothing is lost or sent twice.
void test_a_release_with_bytes_left_in_uart2_publishes_the_end_only_once_uart2_is_empty()
{
    SharedChain c;
    c.playToPendingBytesAndRelease();
    DataInChange change = DataInChange::None;
    int owed = 0;
    for (int i = 0; i < 200 && change != DataInChange::ToDisk; ++i) {
        if (!c.dataIn->drained()) {
            ++owed;
            TEST_ASSERT_TRUE_MESSAGE(c.arbiter.owner() != DataInOwner::Disk, "DATA IN to the disk with bytes pending");
        }
        TEST_ASSERT_FALSE_MESSAGE(c.ended(), "end published with a tape byte in UART2");
        change = c.step();
    }
    TEST_ASSERT_TRUE(owed >= 2);  // the release was answered while bytes were still going out
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_TRUE(c.dataIn->drained());
    TEST_ASSERT_FALSE(c.outputs.live());
    TEST_ASSERT_FALSE_MESSAGE(c.ended(), "end published in the turn that confirmed the release");
    (void)c.step();
    TEST_ASSERT_TRUE_MESSAGE(c.ended(), "the last record confirmed by the release: no end in the next turn");
    c.motor.motor = true;
    c.commandLow = false;
    for (int i = 0; i < 1000; ++i) {
        (void)c.step();
        TEST_ASSERT_TRUE(c.arbiter.owner() != DataInOwner::Tape);
        TEST_ASSERT_TRUE(c.ended());
    }
    const Bytes all{0x11, 0x22, 0x33};
    TEST_ASSERT_TRUE(c.s.written == all);  // nothing lost, nothing twice
}

// Second review of PR #106: giveBack() answers Lost (UART2 did not take GPIO21 back) before it looks at UART2,
// with bytes of the tape's last record still in it. Lost frees the line for safety; it says nothing about the byte. The
// end is never published after it, not even once UART2 is empty: nobody knows what reached the Atari.
void test_a_lost_line_with_bytes_left_in_uart2_never_publishes_the_end()
{
    SharedChain c;
    c.playToPendingBytesAndRelease();
    c.s.failUartSetPin = true;  // the route back to UART2 fails: Lost
    DataInChange change = DataInChange::None;
    bool released = false;
    int owedAfterLost = 0;
    for (int i = 0; i < 300; ++i) {
        change = c.step();
        released = released || change == DataInChange::Released;
        TEST_ASSERT_TRUE_MESSAGE(change != DataInChange::ToDisk, "a lost line went back to the disk");
        TEST_ASSERT_FALSE_MESSAGE(c.ended(), "end published after a lost line");
        owedAfterLost += released && !c.dataIn->drained() ? 1 : 0;
    }
    TEST_ASSERT_TRUE(released);
    TEST_ASSERT_TRUE(owedAfterLost >= 1);  // Lost was confirmed with the byte still in UART2
    TEST_ASSERT_TRUE(c.dataIn->drained());  // ...and UART2 emptied later: still no end
    TEST_ASSERT_FALSE(c.outputs.live());
}

// Issue #126 (replaces the PR #106 test of the end published with a byte in UART2; H6.1, CA-H6-1): every byte
// of the last record taken, some still going out, then MOTOR off alone (a pause, rule 2). While UART2 has bytes the
// line stays with the tape and the end is not published; the bytes already taken still leave. Once UART2 is empty
// (S2) the record is delivered and the end is published in that turn; MOTOR off with the end gives the line back
// (rule 3) without COMMAND. Each byte once.
void test_motor_off_with_bytes_in_uart2_ends_the_tape_only_once_uart2_is_empty()
{
    SharedChain c;
    c.playToPendingBytes();
    c.motor.motor = false;
    int held = 0;
    for (int i = 0; i < 200 && !c.ended(); ++i) {
        const bool owed = !c.dataIn->drained();
        const DataInChange change = c.step();
        if (c.ended()) {
            TEST_ASSERT_FALSE_MESSAGE(owed, "end published with MOTOR off before UART2 was empty");
            TEST_ASSERT_TRUE(change == DataInChange::ReleaseRequested);  // rule 3 sees the end in the same turn
        } else {
            TEST_ASSERT_TRUE(change == DataInChange::None);
            TEST_ASSERT_TRUE(c.arbiter.owner() == DataInOwner::Tape);
        }
        held += owed ? 1 : 0;
    }
    TEST_ASSERT_TRUE(held >= 2);
    TEST_ASSERT_TRUE(c.ended());
    TEST_ASSERT_TRUE(c.dataIn->drained());
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_EQUAL(1, c.disk.resumes);
    TEST_ASSERT_TRUE(c.ended());
    const Bytes all{0x11, 0x22, 0x33};
    TEST_ASSERT_TRUE(c.s.written == all);
}

// Issue #126: the tape's last record played whole with MOTOR on. The end is published only once UART2 is empty,
// never while a byte of the record is still going out; then MOTOR off gives the line back (rule 3), and every
// byte came out once.
void test_the_end_is_published_only_after_uart2_drains_then_the_line_goes_back()
{
    SharedChain c;
    for (int i = 0; i < 400 && c.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)c.step();
    }
    TEST_ASSERT_TRUE(c.arbiter.owner() == DataInOwner::Tape);
    int pending = 0;
    bool sawEnd = false;
    for (int i = 0; i < 20000 && !sawEnd; ++i) {
        const bool drainedAtTick = c.dataIn->drained();  // what the player sees in this step's tick
        (void)c.step();
        if (c.ended()) {
            TEST_ASSERT_TRUE_MESSAGE(drainedAtTick, "end published with a tape byte in UART2");
            TEST_ASSERT_TRUE(c.tape.player.atEnd());
            sawEnd = true;
        } else if (!c.s.written.empty() && !c.dataIn->drained()) {
            ++pending;
        }
    }
    TEST_ASSERT_TRUE(sawEnd);
    TEST_ASSERT_TRUE(pending >= 2);  // there was a window with the record's bytes still going out
    c.motor.motor = false;
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_EQUAL(1, c.disk.resumes);
    TEST_ASSERT_TRUE(c.ended());
    const Bytes all{0x11, 0x22, 0x33};
    TEST_ASSERT_TRUE(c.s.written == all);
}

// panel-control-web E1 (T3): every tick also tells where the tape is. Two data records: the position counts
// up through the second, never back, and reaches the total once the tape has ended.
void test_every_tick_publishes_the_tape_position()
{
    SharedChain c(fuji() + chunk("data", 0, {0x11, 0x22}) + chunk("data", 0, {0x33, 0x44}));
    (void)c.step();
    rb::host::TapeProgress::Position p = rb::menusio::tapePosition(c.progress);
    TEST_ASSERT_TRUE(p.total >= 1);
    TEST_ASSERT_EQUAL_UINT32(0, p.segment);
    const uint32_t total = p.total;
    TEST_ASSERT_EQUAL_UINT32(2, total);
    uint32_t last = 0;
    bool sawMiddle = false;  // a segment past the first, before the end: the position moves while it plays
    for (int i = 0; i < 40000 && !c.ended(); ++i) {
        (void)c.step();
        p = rb::menusio::tapePosition(c.progress);
        TEST_ASSERT_EQUAL_UINT32(total, p.total);
        TEST_ASSERT_TRUE(p.segment >= last && p.segment <= total);  // never back, never past the end
        last = p.segment;
        sawMiddle = sawMiddle || (p.segment > 0 && p.segment < total && !c.ended());
    }
    TEST_ASSERT_TRUE(sawMiddle);
    TEST_ASSERT_TRUE(c.ended());
    TEST_ASSERT_EQUAL_UINT32(total, rb::menusio::tapePosition(c.progress).segment);
}

// --- H6.1 (issue #126): the last record's bytes were all taken by UART2 and finish leaving it after MOTOR went off.
// Until H6.1 these tests pinned that the record stayed unfinished; with H6.1 the record is delivered from S2 (UART2
// empty, seen on the live paced line) and the end is published with MOTOR off. They now pin that, and what follows.

// Helper for H6.1: pending bytes, MOTOR off, until UART2 is empty. No end while UART2 has bytes; the end in the turn
// UART2 is seen empty, where the arbiter already asks for the line back (rule 3: MOTOR off and the end).
void drainWithMotorOff(SharedChain& c)
{
    c.playToPendingBytes();
    c.motor.motor = false;
    for (int i = 0; i < 200 && !c.ended(); ++i) {
        const bool owed = !c.dataIn->drained();
        const DataInChange change = c.step();
        if (c.ended()) {
            TEST_ASSERT_FALSE(owed);
            TEST_ASSERT_TRUE(change == DataInChange::ReleaseRequested);  // rule 3 sees the end in the same turn
        } else {
            TEST_ASSERT_TRUE(change == DataInChange::None);
        }
    }
    TEST_ASSERT_TRUE(c.dataIn->drained());
    TEST_ASSERT_TRUE(c.ended());
    TEST_ASSERT_TRUE(c.tape.player.atEnd());
}

// H6.1-a: UART2 empties with MOTOR off: the end is published with MOTOR still off. MOTOR back: nothing is sent
// again and the end stays published.
void test_h6_1_motor_off_line_emptied_publishes_the_end_and_motor_back_sends_nothing()
{
    SharedChain c;
    drainWithMotorOff(c);
    c.motor.motor = true;
    for (int i = 0; i < 200; ++i) {
        (void)c.step();
        TEST_ASSERT_TRUE(c.ended());
    }
    const Bytes all{0x11, 0x22, 0x33};
    TEST_ASSERT_TRUE(c.s.written == all);  // no byte sent twice
}

// H6.1-b: UART2 empties with MOTOR off: the end gives the line back to the disk (rule 3, no COMMAND needed). A new
// take request afterwards (MOTOR on, COMMAND high) does not play the finished tape again.
namespace {
void endByH61AndGiveTheLineBack(SharedChain& c);  // CA-H6-5 post-end checks, below
void expectAFinishedTapeIsNotPlayedAgain(SharedChain& c, const Bytes& sent);
}  // namespace

void test_h6_1_line_emptied_gives_the_line_back_and_a_new_take_does_not_replay()
{
    SharedChain c;
    endByH61AndGiveTheLineBack(c);
    expectAFinishedTapeIsNotPlayedAgain(c, Bytes{0x11, 0x22, 0x33});  // the record left once
}

// H6.1-c: UART2 empties with MOTOR off (the record is delivered, the end published), then the route back fails
// (Lost). The line never goes back to the disk and nothing is sent again.
void test_h6_1_line_emptied_then_lost_never_goes_back_to_the_disk()
{
    SharedChain c;
    drainWithMotorOff(c);
    c.s.failUartSetPin = true;
    bool released = false;
    for (int i = 0; i < 300; ++i) {
        const DataInChange change = c.step();
        released = released || change == DataInChange::Released;
        TEST_ASSERT_TRUE(change != DataInChange::ToDisk);
    }
    TEST_ASSERT_TRUE(released);
    TEST_ASSERT_FALSE(c.outputs.live());
    TEST_ASSERT_EQUAL(0, c.disk.resumes);
    const Bytes all{0x11, 0x22, 0x33};
    TEST_ASSERT_TRUE(c.s.written == all);
}

// After a Lost release, a new confirmed take starts afresh: the next end of tape is published again.
void test_a_new_take_after_a_lost_line_publishes_the_end_again()
{
    Deck d(fuji() + chunk("data", 0, Bytes(20, 0x55)));
    for (int i = 0; i < 400 && d.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)d.step();
    }
    TEST_ASSERT_TRUE(d.outputs.live());
    d.line.answer = LiveLine::GiveBack::Lost;
    uint32_t seq = d.handover.request(rb::host::HandoverRequest::Release);
    d.now += kTickUs;
    d.tick.tick(d.now);
    rb::host::HandoverAck ack = rb::host::HandoverAck::Refused;
    TEST_ASSERT_TRUE(d.handover.ackFor(seq, ack));
    TEST_ASSERT_TRUE(ack == rb::host::HandoverAck::Released);
    seq = d.handover.request(rb::host::HandoverRequest::Take);  // the line works again (recover())
    d.now += kTickUs;
    d.tick.tick(d.now);
    TEST_ASSERT_TRUE(d.handover.ackFor(seq, ack));
    TEST_ASSERT_TRUE(ack == rb::host::HandoverAck::Tape);
    for (int i = 0; i < 20000 && !d.tape.player.atEnd(); ++i) {
        d.tape.produce();
        d.now += kTickUs;
        d.tick.tick(d.now);
    }
    TEST_ASSERT_TRUE(d.tape.player.atEnd());
    d.now += kTickUs;
    d.tick.tick(d.now);
    TEST_ASSERT_TRUE(rb::menusio::tapeEnded(d.progress));
}

// Third review of PR #106: after Lost, the arbiter (Released) asks the release again every 100 ms. Once the
// line comes back to UART2 (Uart, TX empty), Disk is confirmed and the end is published again, with no new take.
void test_a_released_line_comes_back_on_a_new_release_and_the_end_is_published_again()
{
    Deck d(fuji() + chunk("data", 0, Bytes(20, 0x55)));
    for (int i = 0; i < 20000 && !d.tape.player.atEnd(); ++i) {
        (void)d.step();
    }
    TEST_ASSERT_TRUE(d.tape.player.atEnd());
    TEST_ASSERT_TRUE(d.arbiter.owner() == DataInOwner::Tape);
    d.line.answer = LiveLine::GiveBack::Lost;
    d.motor.motor = false;  // end of tape and MOTOR off: rule 3
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::Released; ++i) {
        change = d.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::Released);
    for (int i = 0; i < 10; ++i) {
        (void)d.step();
        TEST_ASSERT_FALSE(rb::menusio::tapeEnded(d.progress));  // Lost: no end
    }
    d.line.answer = LiveLine::GiveBack::Uart;  // UART2 has GPIO21 again, TX empty
    for (int i = 0; i < 200 && change != DataInChange::ToDisk; ++i) {
        change = d.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_EQUAL(1, d.disk.resumes);
    (void)d.step();
    TEST_ASSERT_TRUE(rb::menusio::tapeEnded(d.progress));
}

// ---- T9a.7b: the whole handover on one UART2, the real disk line and the real cassette line ----

namespace {

// The menu's UART2 (EspSioUart, installed once with the TX ring of decision 3) lent to the cassette's
// EspDataIn in shared mode through the arbiter, DataInHandover and CassetteTick, on fake_idf's TX model.
struct SioAndTape {
    fake_idf::State& s;
    rb::esp::EspSioUart* sio = nullptr;
    rb::esp::EspDataIn* dataIn = nullptr;
    rb::cassette::DiscardByteOut discardBytes;
    rb::cassette::DiscardWaveOut discardWave;
    PlayerOutputs outputs{discardBytes, discardWave};
    FakeMotor motor;
    Tape tape;
    CassetteTick tick{tape.player, outputs, motor};
    DataInHandover handover;
    rb::menusio::HandoverLender lender{handover};
    rb::host::TapeProgress progress;
    rb::menusio::ProgressSink sink{progress};
    rb::menusio::UartDiskLine disk;
    HandoverTapeLine tapeLine{handover};
    DataInArbiter arbiter{disk, tapeLine};

    static fake_idf::State& freshIdf()
    {
        fake_idf::reset();
        auto& st = fake_idf::state();
        st.txModel = true;
        st.commandPin = 39;
        return st;
    }

    SioAndTape() : s(freshIdf()), tape(fuji() + chunk("data", 0, {0x11, 0x22, 0x33}), discardWave)
    {
        sio = new (g_sioStorage) rb::esp::EspSioUart{rb::esp::EspSioUart::Pins{39, 33, 21},
                                                     rb::esp::EspSioUart::kSharedTxRing};
        TEST_ASSERT_TRUE(sio->begin());  // the disk installs UART2 once, at boot
        disk.attach(*sio);
        dataIn = new (g_dataInStorage) rb::esp::EspDataIn();
        TEST_ASSERT_TRUE(dataIn->attachShared(granted(), rb::esp::EspSioUart::kSharedTxRing));
        outputs.setLive(*dataIn, *dataIn);
        tick.lend(lender, *dataIn);
        tick.report(sink);
    }

    DataInChange step()
    {
        tape.produce();
        tick.tick(static_cast<uint64_t>(s.nowUs));
        fake_idf::tx_advance(static_cast<int64_t>(kTickUs));
        DataInInputs in = inputs(motor.motor);
        in.tapeEnded = rb::menusio::tapeEnded(progress);
        const DataInChange change = arbiter.step(in, static_cast<uint64_t>(s.nowUs));
        TEST_ASSERT_FALSE_MESSAGE(!sio->parked() && outputs.live(), "the disk and the tape both own DATA IN");
        return change;
    }

    bool diskAnswers()
    {
        const uint8_t answer[1] = {0x41};
        return sio->write(Span<const uint8_t>{answer, 1}).ok();
    }
};

}  // namespace

// T9a.7b: D1 answers at 19200; MOTOR on parks the disk (driver kept) and the tape plays at 600 baud on the
// same UART2; at the end, with MOTOR off, the disk gets the line back at 19200, verified, its input flushed,
// and answers again. UART2 is installed once and never deleted.
void test_the_disk_lends_uart2_to_the_tape_and_gets_it_back()
{
    SioAndTape c;
    TEST_ASSERT_TRUE(c.diskAnswers());
    c.s.written.clear();
    DataInChange change = DataInChange::None;
    bool toTape = false;
    for (int i = 0; i < 400 && !toTape; ++i) {
        change = c.step();
        toTape = change == DataInChange::ToTape;
    }
    TEST_ASSERT_TRUE(toTape);
    TEST_ASSERT_TRUE(c.sio->parked());
    TEST_ASSERT_FALSE(c.diskAnswers());  // parked: D1 silent while the tape owns DATA IN
    for (int i = 0; i < 20000 && !c.tape.player.atEnd(); ++i) {
        (void)c.step();
    }
    TEST_ASSERT_TRUE(c.tape.player.atEnd());
    TEST_ASSERT_EQUAL_INT(600, c.s.uartBaud);
    c.motor.motor = false;
    c.s.rx = {0xAA, 0x55};  // what the Atari sent at 19200, read at 600: garbage for the disk
    for (int i = 0; i < 400 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_FALSE(c.sio->parked());
    TEST_ASSERT_EQUAL_INT(19200, c.s.uartBaud);
    TEST_ASSERT_EQUAL_UINT(0, c.s.rx.size());
    const Bytes tape{0x11, 0x22, 0x33};
    TEST_ASSERT_TRUE(c.s.written == tape);
    TEST_ASSERT_TRUE(c.diskAnswers());
    TEST_ASSERT_EQUAL_UINT(1, c.s.uartInstalls);
    TEST_ASSERT_EQUAL_UINT(0, c.s.uartDeletes);
}

// --- CA-H6-5 post-end checks (issue #126), shared by the RED spec (end after a confirmed release, H6.2) and the
// normal suite (end after H6.1, which exists today), so they run and pass now and keep their meaning for H6.2.
namespace {

// Plays live until the tape's end is published; true if it was published only with UART2 empty.
bool playToThePublishedEnd(SharedChain& c)
{
    for (int i = 0; i < 20000; ++i) {
        const bool drainedAtTick = c.dataIn->drained();
        (void)c.step();
        if (c.ended()) {
            return drainedAtTick;
        }
    }
    TEST_FAIL_MESSAGE("the end was never published");
    return false;
}

// A new take after a release: MOTOR on, COMMAND high, until the tape owns the line again.
void newTake(SharedChain& c)
{
    c.motor.motor = true;
    c.commandLow = false;
    for (int i = 0; i < 400 && c.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)c.step();
    }
    TEST_ASSERT_TRUE(c.arbiter.owner() == DataInOwner::Tape);
}

// After the tape's end, with the line back at the disk: a new take request (MOTOR on, COMMAND high, 2 s) does not
// play the finished tape again. The tape never takes the line (rule 1 needs a tape that has not ended), no byte goes
// out again and the end stays published.
void expectAFinishedTapeIsNotPlayedAgain(SharedChain& c, const Bytes& sent)
{
    TEST_ASSERT_TRUE(c.ended());
    c.motor.motor = true;
    c.commandLow = false;
    for (int i = 0; i < 1000; ++i) {
        (void)c.step();
        TEST_ASSERT_TRUE(c.arbiter.owner() != DataInOwner::Tape);
        TEST_ASSERT_TRUE(c.ended());
    }
    TEST_ASSERT_TRUE(c.s.written == sent);
}

// After the tape's end, with the line back at the disk: a rewind (as `cas rewind` does, between two turns) clears the
// end; the next take plays the tape again from its first byte, whole, and the end is published again only once UART2
// is empty.
void expectRewindPlaysTheTapeAgain(SharedChain& c, const Bytes& sent)
{
    TEST_ASSERT_TRUE(c.ended());
    TEST_ASSERT_TRUE(c.arbiter.owner() != DataInOwner::Tape);
    c.tape.player.rewind(c.discardWave);
    (void)c.step();
    TEST_ASSERT_FALSE(c.ended());
    newTake(c);
    TEST_ASSERT_TRUE(playToThePublishedEnd(c));
    TEST_ASSERT_TRUE(c.s.written == sent + sent);
}

// Up to the end by H6.1 (UART2 emptied with MOTOR off), then the line back at the disk (rule 3).
void endByH61AndGiveTheLineBack(SharedChain& c)
{
    drainWithMotorOff(c);
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
        TEST_ASSERT_TRUE(c.ended());
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_EQUAL(1, c.disk.resumes);
}

}  // namespace

// CA-H6-5 post-end checks, positive today: after an H6.1 end a rewind allows a new playback. (The other post-end
// check, no replay by a new take, runs in test_h6_1_line_emptied_gives_the_line_back_and_a_new_take_does_not_replay.)
void test_ca_h6_5_post_end_rewind_plays_again_after_an_h6_1_end()
{
    SharedChain c;
    endByH61AndGiveTheLineBack(c);
    expectRewindPlaysTheTapeAgain(c, Bytes{0x11, 0x22, 0x33});
}

#ifdef RB_H6_RED
// --- H6 specification (issue #126), RED until H6.1 / H6.2 are approved and implemented. Built only with
// -DRB_CONFORMANCE=ON (test_cassette_tick_h6, label `conformance`). CA-H6-*: criteria that fail today;
// G-H6-*: guards that hold today and must keep holding. States of the record on the live line:
//   S0 partial: not every byte accepted by UART2;  S1 pending: every byte accepted, UART2 not empty;
//   S2 emptied: every byte accepted and UART2 empty (txEmpty(), PR #125/#130), seen on the live line.
// A record is delivered only from S2, seen either by the player on the live (paced) output or by a confirmed
// release (giveBack() == Uart). Never from S0, never from the discard output, never after Lost.

namespace {

const Bytes kRec1{0xA1, 0xA2, 0xA3};
const Bytes kRec2{0x11, 0x22, 0x33};
constexpr uint16_t kGap2Ms = 500;

Bytes twoRecords() { return fuji() + chunk("data", 0, kRec1) + chunk("data", kGap2Ms, kRec2); }

Bytes cat(const Bytes& a, const Bytes& b) { return a + b; }

// Live, to S1 on the tape's first record (`count` bytes accepted, some still going out).
void toPending(SharedChain& c, std::size_t count)
{
    c.s.txLineLog = true;
    for (int i = 0; i < 400 && c.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)c.step();
    }
    TEST_ASSERT_TRUE(c.arbiter.owner() == DataInOwner::Tape);
    for (int i = 0; i < 20000 && c.s.written.size() < count; ++i) {
        (void)c.step();
    }
    TEST_ASSERT_EQUAL_size_t(count, c.s.written.size());
    TEST_ASSERT_FALSE(c.dataIn->drained());
    TEST_ASSERT_EQUAL_UINT32(0, c.tape.player.segment());
}

// MOTOR off in S1, then steps until UART2 is empty (S2), MOTOR still off (up to 32 bytes: 0.53 s at 600 baud).
void toEmptiedWithMotorOff(SharedChain& c)
{
    c.motor.motor = false;
    for (int i = 0; i < 2000 && !c.dataIn->drained(); ++i) {
        (void)c.step();
    }
    TEST_ASSERT_TRUE(c.dataIn->drained());
}

}  // namespace

// CA-H6-1 (H6.1): the tape's last record reaches S2 with MOTOR off. Within one turn the record is delivered and the
// end is published (UART2 already empty), with no byte sent again; the end with MOTOR off gives the line back
// (rule 3) without waiting for COMMAND.
void test_ca_h6_1_last_record_emptied_with_motor_off_ends_the_tape()
{
    SharedChain c;
    toPending(c, 3);
    toEmptiedWithMotorOff(c);
    (void)c.step();  // one turn to see it
    TEST_ASSERT_TRUE_MESSAGE(c.tape.player.atEnd(), "S2 with MOTOR off: the record was not delivered");
    TEST_ASSERT_TRUE(c.ended());
    TEST_ASSERT_TRUE(c.dataIn->drained());
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_TRUE(c.s.written == kRec2);
}

// CA-H6-2 (H6.1): a record that is not the last reaches S2 with MOTOR off. It is delivered and the player moves to
// the next record, whose gap does not count while MOTOR is off: no byte of it while off, and its first byte starts
// no sooner than its whole gap after MOTOR comes back. Every byte once.
void test_ca_h6_2_emptied_with_motor_off_moves_on_and_the_gap_waits_for_motor()
{
    SharedChain c(twoRecords());
    toPending(c, 3);
    toEmptiedWithMotorOff(c);
    for (int i = 0; i < 500; ++i) {  // 1 s of MOTOR off
        TEST_ASSERT_TRUE(c.step() == DataInChange::None);
        TEST_ASSERT_EQUAL_size_t(3, c.s.written.size());  // nothing of the next record
    }
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, c.tape.player.segment(), "S2 with MOTOR off: the record was not delivered");
    c.motor.motor = true;
    const int64_t motorOnUs = c.s.nowUs;
    TEST_ASSERT_TRUE(playToThePublishedEnd(c));
    TEST_ASSERT_TRUE(c.s.written == cat(kRec1, kRec2));
    TEST_ASSERT_TRUE(c.s.txLine.size() == 6);
    TEST_ASSERT_TRUE(c.s.txLine[3].startUs - motorOnUs >= static_cast<int64_t>(kGap2Ms) * 999);
}

// CA-H6-3 (H6.1 + COMMAND release): S2 with MOTOR off, then COMMAND low and a new take. The delivered record is not
// sent again: the new take goes on with the next record.
void test_ca_h6_3_release_after_s2_then_a_new_take_does_not_repeat()
{
    SharedChain c(twoRecords());
    toPending(c, 3);
    toEmptiedWithMotorOff(c);
    c.commandLow = true;
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
        TEST_ASSERT_FALSE(c.ended());  // not the last record: never an end
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    newTake(c);
    TEST_ASSERT_TRUE(playToThePublishedEnd(c));
    TEST_ASSERT_TRUE_MESSAGE(c.s.written == cat(kRec1, kRec2), "the delivered record was sent again");
}

// CA-H6-4 (H6.2): release in S1 (MOTOR off, COMMAND low with bytes pending). DATA IN stays off the disk and the
// record is not delivered while UART2 has bytes; giveBack() == Uart confirms S2 on the line that carried it, so the
// record is delivered: the new take goes on with the next record, nothing twice.
void test_ca_h6_4_confirmed_release_in_s1_delivers_the_record()
{
    SharedChain c(twoRecords());
    toPending(c, 3);
    c.motor.motor = false;
    c.commandLow = true;
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 200 && change != DataInChange::ToDisk; ++i) {
        if (!c.dataIn->drained()) {
            TEST_ASSERT_TRUE(c.arbiter.owner() != DataInOwner::Disk);   // PR #130 / handover: never with bytes left
            TEST_ASSERT_EQUAL_UINT32(0, c.tape.player.segment());        // not delivered from S1, nor from discard
        }
        TEST_ASSERT_FALSE(c.ended());
        change = c.step();
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    newTake(c);
    TEST_ASSERT_TRUE(playToThePublishedEnd(c));
    TEST_ASSERT_TRUE_MESSAGE(c.s.written == cat(kRec1, kRec2), "the record confirmed by the release was sent again");
}

// CA-H6-5 (H6.2, last record; approved by the owner on the review of e39c90b): release in S1 on the tape's last
// record. Once giveBack() == Uart, the record is delivered and the tape did end. The end is never published before
// UART2 is empty, nor in the turn whose answer() confirmed the release (CassetteTick publishes before it answers):
// it is published in the next turn, with the order player.tick -> pump -> publish -> answer unchanged.
namespace {

// The CA-H6-5 release: S1 on the last record, MOTOR off, COMMAND low, until the arbiter hands the line to the disk.
void releaseTheLastRecordInS1(SharedChain& c)
{
    toPending(c, 3);
    c.motor.motor = false;
    c.commandLow = true;
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 200 && change != DataInChange::ToDisk; ++i) {
        const bool drainedAtTick = c.dataIn->drained();
        change = c.step();
        if (c.ended()) {
            TEST_ASSERT_TRUE(drainedAtTick);
        }
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    TEST_ASSERT_FALSE_MESSAGE(c.ended(), "the end was published in the turn that confirmed the release");
}

}  // namespace

void test_ca_h6_5_confirmed_release_of_the_last_record_publishes_the_end()
{
    SharedChain c;
    releaseTheLastRecordInS1(c);
    (void)c.step();
    TEST_ASSERT_TRUE_MESSAGE(c.ended(), "the last record confirmed by the release: the end is not published in the next turn");
    TEST_ASSERT_TRUE(c.s.written == kRec2);
}

// CA-H6-5: a finished tape is not played again by a new take request. After the end, MOTOR on and COMMAND high again
// for 2 s: the tape does not take the line (rule 1 needs a tape that has not ended), no byte goes out again and the
// end stays published.
void test_ca_h6_5_a_finished_tape_is_not_played_again_by_a_new_take_request()
{
    SharedChain c;
    releaseTheLastRecordInS1(c);
    (void)c.step();
    TEST_ASSERT_TRUE_MESSAGE(c.ended(), "the last record confirmed by the release: the end is not published in the next turn");
    expectAFinishedTapeIsNotPlayedAgain(c, kRec2);
}

// CA-H6-5: rewinding a finished tape allows a new playback. After the end, a rewind (as `cas rewind` does, between
// two turns): the end is no longer published, the next take plays the tape again from its first byte, whole, and the
// end is published again only once UART2 is empty.
void test_ca_h6_5_rewind_after_the_end_allows_a_new_playback()
{
    SharedChain c;
    releaseTheLastRecordInS1(c);
    (void)c.step();
    TEST_ASSERT_TRUE_MESSAGE(c.ended(), "the last record confirmed by the release: the end is not published in the next turn");
    expectRewindPlaysTheTapeAgain(c, kRec2);
}

// G-H6-1: a partial record (S0) is never delivered: MOTOR off with some bytes accepted, UART2 empties, COMMAND low.
// No end, the player stays on the record, and the new take plays it again whole.
void test_g_h6_1_a_partial_record_is_never_delivered()
{
    Bytes big(100);
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<uint8_t>(0x40 + i);
    }
    SharedChain c(fuji() + chunk("data", 0, big));
    c.s.txLineLog = true;
    for (int i = 0; i < 400 && c.arbiter.owner() != DataInOwner::Tape; ++i) {
        (void)c.step();
    }
    for (int i = 0; i < 20000 && c.s.written.empty(); ++i) {
        (void)c.step();
    }
    const std::size_t part = c.s.written.size();
    TEST_ASSERT_TRUE(part > 0 && part < big.size());  // S0
    toEmptiedWithMotorOff(c);
    for (int i = 0; i < 50; ++i) {
        (void)c.step();
        TEST_ASSERT_EQUAL_UINT32(0, c.tape.player.segment());
        TEST_ASSERT_FALSE(c.ended());
    }
    c.commandLow = true;
    DataInChange change = DataInChange::None;
    for (int i = 0; i < 50 && change != DataInChange::ToDisk; ++i) {
        change = c.step();
        TEST_ASSERT_FALSE(c.ended());
    }
    TEST_ASSERT_TRUE(change == DataInChange::ToDisk);
    newTake(c);
    TEST_ASSERT_TRUE(playToThePublishedEnd(c));
    const Bytes first(big.begin(), big.begin() + static_cast<std::ptrdiff_t>(part));
    TEST_ASSERT_TRUE(c.s.written == cat(first, big));  // the whole record again, from its first byte
}

// G-H6-2: Lost in S1: the record is never delivered (nobody knows what reached the Atari) and the end is never
// published; the line never goes back to the disk.
void test_g_h6_2_lost_in_s1_never_delivers()
{
    SharedChain c;
    toPending(c, 3);
    c.s.failUartSetPin = true;
    c.motor.motor = false;
    c.commandLow = true;
    for (int i = 0; i < 300; ++i) {
        TEST_ASSERT_TRUE(c.step() != DataInChange::ToDisk);
        TEST_ASSERT_FALSE(c.ended());
        TEST_ASSERT_FALSE(c.tape.player.atEnd());
    }
    TEST_ASSERT_TRUE(c.dataIn->drained());
    TEST_ASSERT_FALSE(c.outputs.live());
}
#endif

int main(void)
{
    UNITY_BEGIN();
#ifdef RB_H6_RED
    RUN_TEST(test_ca_h6_1_last_record_emptied_with_motor_off_ends_the_tape);
    RUN_TEST(test_ca_h6_2_emptied_with_motor_off_moves_on_and_the_gap_waits_for_motor);
    RUN_TEST(test_ca_h6_3_release_after_s2_then_a_new_take_does_not_repeat);
    RUN_TEST(test_ca_h6_4_confirmed_release_in_s1_delivers_the_record);
    RUN_TEST(test_ca_h6_5_confirmed_release_of_the_last_record_publishes_the_end);
    RUN_TEST(test_ca_h6_5_a_finished_tape_is_not_played_again_by_a_new_take_request);
    RUN_TEST(test_ca_h6_5_rewind_after_the_end_allows_a_new_playback);
    RUN_TEST(test_g_h6_1_a_partial_record_is_never_delivered);
    RUN_TEST(test_g_h6_2_lost_in_s1_never_delivers);
    return UNITY_END();
#endif
    RUN_TEST(test_a_pending_take_loses_nothing_and_the_whole_tape_goes_live);
    RUN_TEST(test_without_live_outputs_the_tape_moves_into_discard);
    RUN_TEST(test_a_release_selects_discard_first_and_confirms_disk_once_the_line_is_back);
    RUN_TEST(test_a_lost_line_is_confirmed_released);
    RUN_TEST(test_a_release_with_bytes_left_in_uart2_publishes_the_end_only_once_uart2_is_empty);
    RUN_TEST(test_a_lost_line_with_bytes_left_in_uart2_never_publishes_the_end);
    RUN_TEST(test_motor_off_with_bytes_in_uart2_ends_the_tape_only_once_uart2_is_empty);
    RUN_TEST(test_the_end_is_published_only_after_uart2_drains_then_the_line_goes_back);
    RUN_TEST(test_h6_1_motor_off_line_emptied_publishes_the_end_and_motor_back_sends_nothing);
    RUN_TEST(test_h6_1_line_emptied_gives_the_line_back_and_a_new_take_does_not_replay);
    RUN_TEST(test_h6_1_line_emptied_then_lost_never_goes_back_to_the_disk);
    RUN_TEST(test_ca_h6_5_post_end_rewind_plays_again_after_an_h6_1_end);
    RUN_TEST(test_a_new_take_after_a_lost_line_publishes_the_end_again);
    RUN_TEST(test_a_released_line_comes_back_on_a_new_release_and_the_end_is_published_again);
    RUN_TEST(test_the_disk_lends_uart2_to_the_tape_and_gets_it_back);
    RUN_TEST(test_every_tick_publishes_the_tape_position);
    return UNITY_END();
}
