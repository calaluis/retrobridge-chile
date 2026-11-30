// Issue #126 (design b47c199, alternative A): CassettePlayer with a ByteOut whose hardware sets the pace (paced()).
// A model line here takes bytes up to a room that can change (the effective capacity of a UART: never assumed),
// sends each one at its baud rate and logs when each start bit leaves. Checked, with no exception for any length
// or rate: the bytes of a record leave back to back, refusals lose nothing, the offers stay bounded, a record ends
// only once the line is drained, MOTOR off takes no new byte and lets the line drain, an output change, a rewind or
// an unload with bytes still on the line, and the disk asking for DATA IN back while bytes are pending. A ByteOut
// that is not paced keeps the clock (DiscardByteOut). What it cannot prove: the real UART2, IDF or 65XE.

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "rb/cassette/cas_index.hpp"
#include "rb/cassette/cassette_player.hpp"
#include "rb/cassette/cassette_tick.hpp"
#include "rb/cassette/discard_outputs.hpp"
#include "rb/cassette/fsk_loader.hpp"
#include "rb/cassette/player_outputs.hpp"
#include "rb/cassette/tape_source.hpp"
#include "unity.h"

using rb::cassette::ByteOut;
using rb::cassette::CasIndex;
using rb::cassette::CasIndexResult;
using rb::cassette::CasSegment;
using rb::cassette::CassettePlayer;
using rb::cassette::CassetteTick;
using rb::cassette::CasStatus;
using rb::cassette::DataInLender;
using rb::cassette::DiscardByteOut;
using rb::cassette::DiscardWaveOut;
using rb::cassette::FskLoader;
using rb::cassette::LiveLine;
using rb::cassette::MemoryTapeSource;
using rb::cassette::MotorIn;
using rb::cassette::PlayerOutputs;
using rb::core::Span;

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

Bytes pattern(std::size_t length, uint8_t seed)
{
    Bytes r;
    for (std::size_t i = 0; i < length; ++i) {
        r.push_back(static_cast<uint8_t>(i * 37u + seed * 11u));
    }
    return r;
}

class FakeMotor final : public MotorIn {
public:
    bool motor = true;
    bool on() const override { return motor; }
};

// A line whose hardware sets the pace: send() takes bytes only while they fit in `room` (queued + the byte being
// sent), each byte lasts 10 bits at the baud rate, and every start bit is logged with its value.
class PacedLine final : public ByteOut, public LiveLine {
public:
    struct Out {
        int64_t startUs;
        uint8_t value;
    };
    int64_t now = 0;
    uint32_t baud = 600;
    std::size_t room = 32;
    bool refuse = false;
    std::deque<uint8_t> queue;
    int64_t leftUs = 0;  // > 0: a byte is being sent
    std::vector<Out> line;
    std::vector<int64_t> endUs;  // when each logged byte ended
    uint32_t sendCalls = 0;
    std::size_t largestTaken = 0;

    int64_t byteUs() const { return (10LL * 1000000LL + baud - 1) / baud; }
    std::size_t inFlight() const { return queue.size() + (leftUs > 0 ? 1 : 0); }

    bool setBaud(uint32_t b) override
    {
        if (!drained()) {
            return false;  // as EspDataIn: never change the rate under bytes still going out
        }
        baud = b;
        return true;
    }
    bool send(Span<const uint8_t> bytes) override
    {
        ++sendCalls;
        if (refuse || inFlight() + bytes.size() > room) {
            return false;
        }
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            queue.push_back(bytes[i]);
        }
        largestTaken = std::max(largestTaken, bytes.size());
        start();
        return true;
    }
    bool drained() const override { return queue.empty() && leftUs == 0; }
    bool paced() const override { return true; }

    // LiveLine: DATA IN back to the disk only once nothing of the tape is left on the line.
    bool hardwareFree() const noexcept override { return drained(); }
    GiveBack giveBack() noexcept override { return drained() ? GiveBack::Uart : GiveBack::Busy; }
    void pump() noexcept override {}

    void advance(int64_t us)
    {
        while (us > 0) {
            start();
            if (leftUs == 0) {
                now += us;
                return;
            }
            const int64_t step = std::min(us, leftUs);
            now += step;
            us -= step;
            leftUs -= step;
            if (leftUs == 0) {
                endUs.push_back(now);
            }
        }
        start();
    }
    void drain()
    {
        while (!drained()) {
            advance(leftUs > 0 ? leftUs : 1);
        }
    }

private:
    void start()
    {
        if (leftUs == 0 && !queue.empty()) {
            line.push_back(Out{now, queue.front()});
            queue.pop_front();
            leftUs = byteUs();
        }
    }
};

// A ByteOut that is not paced: takes everything, logs when.
class ClockBytes final : public ByteOut {
public:
    const int64_t* now = nullptr;
    std::vector<std::pair<int64_t, uint8_t>> sent;
    bool setBaud(uint32_t) override { return true; }
    bool send(Span<const uint8_t> bytes) override
    {
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            sent.emplace_back(*now, bytes[i]);
        }
        return true;
    }
    bool drained() const override { return true; }
};

struct Tape {
    Bytes file;
    std::vector<Bytes> records;
    std::vector<uint16_t> gaps;
    CasSegment table[64];
    uint32_t count = 0;
};

// FUJI, then each record with its rate and gap.
Tape build(const std::vector<std::pair<uint32_t, uint32_t>>& baudAndLength, uint16_t gapMs = 250)
{
    Tape t;
    t.file = chunk("FUJI", 0, {});
    uint8_t seed = 1;
    for (const auto& r : baudAndLength) {
        t.records.push_back(pattern(r.second, seed++));
        t.gaps.push_back(gapMs);
        t.file = t.file + chunk("baud", static_cast<uint16_t>(r.first), {}) + chunk("data", gapMs, t.records.back());
    }
    MemoryTapeSource source{Span<const uint8_t>(t.file.data(), t.file.size())};
    const CasIndexResult index = CasIndex::build(source, Span<CasSegment>(t.table, 64));
    TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(index.status));
    t.count = index.count;
    return t;
}

uint8_t g_bank[4096];

struct Rig {
    Tape tape;
    MemoryTapeSource source;
    FskLoader loader;
    CassettePlayer player{loader};
    FakeMotor motor;
    PacedLine line;
    DiscardWaveOut wave;

    explicit Rig(Tape t) : tape(std::move(t)), source(Span<const uint8_t>(tape.file.data(), tape.file.size()))
    {
        loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
        player.load(source, Span<const CasSegment>(tape.table, tape.count), wave);
    }
    void turn(int64_t dt)
    {
        line.advance(dt);
        player.tick(static_cast<uint64_t>(line.now), motor, line, wave);
    }
    void playToEnd(int64_t dt = 2000)
    {
        for (int i = 0; i < 20000000 && !player.ended(line, wave); ++i) {
            turn(dt);
        }
        TEST_ASSERT_TRUE(player.ended(line, wave));
        line.drain();
    }
};

Bytes all(const Tape& t)
{
    Bytes out;
    for (const Bytes& r : t.records) {
        out = out + r;
    }
    return out;
}

Bytes values(const std::vector<PacedLine::Out>& line)
{
    Bytes out;
    for (const auto& o : line) {
        out.push_back(o.value);
    }
    return out;
}

// The largest idle between two bytes of the same record, over every record of the tape.
int64_t innerIdle(const Rig& rig)
{
    int64_t worst = 0;
    std::size_t first = 0;
    for (const Bytes& r : rig.tape.records) {
        for (std::size_t j = 1; j < r.size(); ++j) {
            const std::size_t i = first + j;
            worst = std::max(worst, rig.line.line[i].startUs - rig.line.endUs[i - 1]);
        }
        first += r.size();
    }
    return worst;
}

void assertWhole(const Rig& rig)
{
    const Bytes expected = all(rig.tape);
    const Bytes got = values(rig.line.line);
    TEST_ASSERT_EQUAL_UINT32(expected.size(), got.size());
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), got.data(), expected.size());
}

}  // namespace

void setUp() {}
void tearDown() {}

// Any length (1 byte to beyond the ring and kMaxSend) and any rate: the bytes of a record leave back to back.
void test_paced_records_leave_back_to_back_any_length_and_rate()
{
    Rig rig(build({{574, 1}, {600, 2}, {853, 133}, {600, 256}, {750, 257}, {581, 4099}, {798, 8192}}));
    rig.playToEnd();
    assertWhole(rig);
    TEST_ASSERT_EQUAL_INT64(0, innerIdle(rig));
}

// Turn jitter up to 3 ms and one 100 ms stall mid-record: still back to back.
void test_paced_jitter_and_a_stall_leave_no_idle()
{
    Rig rig(build({{600, 132}, {750, 844}, {853, 257}}));
    uint32_t seed = 7;
    bool stalled = false;
    while (!rig.player.ended(rig.line, rig.wave)) {
        seed = seed * 1103515245u + 12345u;
        int64_t dt = 500 + static_cast<int64_t>((seed >> 8) % 3001);  // 0.5 .. 3.5 ms
        if (!stalled && rig.line.line.size() == 200) {
            dt = 100000;
            stalled = true;
        }
        rig.turn(dt);
    }
    rig.line.drain();
    TEST_ASSERT_TRUE(stalled);
    assertWhole(rig);
    TEST_ASSERT_EQUAL_INT64(0, innerIdle(rig));
}

// The effective room is whatever send() takes: small, changing, even 1. Nothing is taken beyond it, nothing is lost,
// and each turn makes a bounded number of offers.
void test_paced_offers_follow_the_effective_room_and_stay_bounded()
{
    Rig rig(build({{600, 300}, {750, 600}}));
    const std::size_t rooms[] = {3, 17, 1, 9, 32, 5};
    uint32_t worstCalls = 0;
    int turns = 0;
    while (!rig.player.ended(rig.line, rig.wave)) {
        rig.line.room = rooms[(turns / 50) % 6];
        const uint32_t before = rig.line.sendCalls;
        rig.turn(2000);
        worstCalls = std::max(worstCalls, rig.line.sendCalls - before);
        ++turns;
    }
    rig.line.drain();
    assertWhole(rig);
    TEST_ASSERT_TRUE(rig.line.largestTaken <= 32);
    TEST_ASSERT_TRUE_MESSAGE(worstCalls <= 2 * 10 + 2, "offers per turn must stay bounded");
}

// Turns slower than a byte (25 ms at 853 baud, 11.7 ms a byte) still keep the line fed while the room lasts:
// each turn must offer all that fits, not one byte.
void test_paced_slow_turns_keep_the_line_fed()
{
    Rig rig(build({{853, 400}}, 0));
    while (!rig.player.ended(rig.line, rig.wave)) {
        rig.turn(25000);
    }
    rig.line.drain();
    assertWhole(rig);
    TEST_ASSERT_EQUAL_INT64(0, innerIdle(rig));
}

// A refusal window mid-record (3 ms) costs no byte and no idle while bytes are queued.
void test_paced_refusals_lose_nothing()
{
    Rig rig(build({{600, 132}}));
    int64_t refuseUntil = -1;
    while (!rig.player.ended(rig.line, rig.wave)) {
        if (refuseUntil < 0 && rig.line.line.size() == 40) {
            refuseUntil = rig.line.now + 3000;
        }
        rig.line.refuse = refuseUntil >= 0 && rig.line.now < refuseUntil;
        rig.turn(2000);
    }
    rig.line.drain();
    assertWhole(rig);
    TEST_ASSERT_EQUAL_INT64(0, innerIdle(rig));
}

// A record ends only once the line is drained; the next record's gap counts from then.
void test_paced_record_ends_only_when_drained()
{
    Rig rig(build({{600, 64}, {600, 64}}, 300));
    bool sawWaiting = false;
    while (!rig.player.ended(rig.line, rig.wave)) {
        rig.turn(2000);
        if (rig.player.segment() == 0 && rig.line.line.size() == 64 && !rig.line.drained()) {
            sawWaiting = true;  // every byte taken, the line still busy: the record is not over
        }
        if (rig.player.segment() == 1) {
            TEST_ASSERT_TRUE(rig.line.endUs.size() >= 64);  // never before the last byte left
        }
    }
    rig.line.drain();
    TEST_ASSERT_TRUE(sawWaiting);
    const int64_t silence = rig.line.line[64].startUs - rig.line.endUs[63];
    TEST_ASSERT_TRUE_MESSAGE(silence >= 300000, "the gap counts from the drained line");
    TEST_ASSERT_TRUE_MESSAGE(silence <= 300000 + 2 * 2000, "and the first byte follows the gap within a turn");
    assertWhole(rig);
}

// MOTOR off mid-record: no new byte is offered, what UART2 holds drains; MOTOR on: the rest, nothing lost or twice.
void test_paced_motor_off_takes_nothing_and_drains()
{
    Rig rig(build({{600, 132}}));
    while (rig.line.line.size() < 50) {
        rig.turn(2000);
    }
    rig.motor.motor = false;
    rig.turn(2000);
    const uint32_t calls = rig.line.sendCalls;
    const std::size_t queued = rig.line.line.size() + rig.line.inFlight();
    for (int i = 0; i < 1000; ++i) {
        rig.turn(2000);
    }
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);
    TEST_ASSERT_TRUE(rig.line.drained());
    TEST_ASSERT_TRUE(rig.line.line.size() <= queued);
    rig.motor.motor = true;
    rig.playToEnd();
    assertWhole(rig);
}

// Output change mid-record through PlayerOutputs: live (paced) -> discard keeps the clock for the rest of the
// record (no byte twice on DATA IN); discard -> live plays the interrupted record again, whole (T9a.3).
void test_paced_output_change_mid_record()
{
    Rig rig(build({{600, 132}, {600, 132}}));
    DiscardByteOut discardBytes;
    DiscardWaveOut discardWave;
    PlayerOutputs outputs(discardBytes, discardWave);
    outputs.setLive(rig.line, rig.wave);
    TEST_ASSERT_TRUE(outputs.select(true, rig.player));
    while (rig.line.line.size() < 60) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, outputs.bytes(), outputs.wave());
    }
    TEST_ASSERT_TRUE(outputs.select(false, rig.player));
    const uint32_t calls = rig.line.sendCalls;
    for (int i = 0; i < 50; ++i) {  // 100 ms on the discard output: the clock, about 6 bytes at 600 baud
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, outputs.bytes(), outputs.wave());
    }
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);
    TEST_ASSERT_TRUE(discardBytes.bytes() >= 5 && discardBytes.bytes() <= 7);
    TEST_ASSERT_TRUE(outputs.select(true, rig.player));
    rig.line.drain();
    const std::size_t before = rig.line.line.size();
    while (!rig.player.ended(outputs.bytes(), outputs.wave())) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, outputs.bytes(), outputs.wave());
    }
    rig.line.drain();
    // After the change back: the interrupted record from its first byte, whole, then the next one.
    const Bytes got = values(rig.line.line);
    const Bytes tail(got.begin() + static_cast<std::ptrdiff_t>(before), got.end());
    TEST_ASSERT_EQUAL_UINT32(264, tail.size());
    TEST_ASSERT_EQUAL_UINT8_ARRAY(all(rig.tape).data(), tail.data(), 264);
}

// Rewind and unload with bytes still on the line: nothing of the old position is offered again, the new position
// waits its gap, an unloaded player offers nothing.
void test_paced_rewind_and_unload_with_pending_bytes()
{
    Rig rig(build({{600, 132}}, 200));
    while (rig.line.line.size() < 30) {
        rig.turn(2000);
    }
    TEST_ASSERT_FALSE(rig.line.drained());
    rig.player.rewind(rig.wave);
    const std::size_t atRewind = rig.line.line.size() + rig.line.queue.size();  // logged + still queued
    const int64_t rewoundAt = rig.line.now;
    while (rig.line.line.size() <= atRewind) {
        rig.turn(2000);
    }
    // The first byte after the rewind is the record's first byte, after the line drained and the whole gap.
    TEST_ASSERT_EQUAL_UINT8(rig.tape.records[0][0], rig.line.line[atRewind].value);
    TEST_ASSERT_TRUE(rig.line.line[atRewind].startUs - rewoundAt >= 200000);
    while (rig.line.line.size() < atRewind + 10) {
        rig.turn(2000);
    }
    rig.player.unload(rig.wave);
    const uint32_t calls = rig.line.sendCalls;
    for (int i = 0; i < 500; ++i) {
        rig.turn(2000);
    }
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);
    TEST_ASSERT_TRUE(rig.line.drained());
}

// The disk asks for DATA IN back while tape bytes are pending: the tape stops offering bytes at once, the line is
// confirmed to the disk only once drained, and a new take plays the interrupted record again, whole.
class Lender final : public DataInLender {
public:
    Ask ask{Kind::Take, 0};
    std::vector<std::pair<uint32_t, Ack>> confirmed;
    std::vector<int64_t> confirmedAt;
    const int64_t* now = nullptr;
    Ask pending() const noexcept override { return ask; }
    void confirm(uint32_t seq, Ack ack) noexcept override
    {
        confirmed.emplace_back(seq, ack);
        confirmedAt.push_back(*now);
    }
};

void test_paced_disk_request_waits_for_pending_bytes()
{
    Rig rig(build({{600, 132}}));
    DiscardByteOut discardBytes;
    DiscardWaveOut discardWave;
    PlayerOutputs outputs(discardBytes, discardWave);
    outputs.setLive(rig.line, rig.wave);
    CassetteTick tick(rig.player, outputs, rig.motor);
    Lender lender;
    lender.now = &rig.line.now;
    tick.lend(lender, rig.line);
    lender.ask = {DataInLender::Kind::Take, 1};
    const auto step = [&]() {
        rig.line.advance(2000);
        tick.tick(static_cast<uint64_t>(rig.line.now));
    };
    step();
    TEST_ASSERT_EQUAL_UINT32(1, lender.confirmed.size());
    TEST_ASSERT_TRUE(lender.confirmed[0].second == DataInLender::Ack::Tape);
    while (rig.line.line.size() < 40) {
        step();
    }
    lender.ask = {DataInLender::Kind::Release, 2};
    step();
    TEST_ASSERT_FALSE(rig.line.drained());
    TEST_ASSERT_EQUAL_UINT32(1, lender.confirmed.size());  // not to the disk while bytes are pending
    const uint32_t calls = rig.line.sendCalls;
    while (lender.confirmed.size() < 2) {
        step();
    }
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);  // no tape byte offered after the release was asked
    TEST_ASSERT_TRUE(lender.confirmed[1].second == DataInLender::Ack::Disk);
    TEST_ASSERT_TRUE(lender.confirmedAt[1] >= rig.line.endUs.back());  // only once the last byte had left
    const std::size_t before = rig.line.line.size();
    lender.ask = {DataInLender::Kind::Take, 3};
    while (!rig.player.ended(outputs.bytes(), outputs.wave())) {
        step();
    }
    rig.line.drain();
    TEST_ASSERT_EQUAL_UINT32(before + 132, rig.line.line.size());
    const Bytes got = values(rig.line.line);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(rig.tape.records[0].data(), got.data() + before, 132);
}

// A ByteOut that is not paced keeps the clock: 1 s at 600 baud is 60 bytes, never the whole record at once.
void test_not_paced_keeps_the_clock()
{
    Tape t = build({{600, 132}}, 0);
    MemoryTapeSource source(Span<const uint8_t>(t.file.data(), t.file.size()));
    FskLoader loader;
    loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
    CassettePlayer player{loader};
    DiscardWaveOut wave;
    FakeMotor motor;
    int64_t now = 0;
    ClockBytes bytes;
    bytes.now = &now;
    player.load(source, Span<const CasSegment>(t.table, t.count), wave);
    for (int i = 0; i <= 500; ++i) {
        player.tick(static_cast<uint64_t>(now), motor, bytes, wave);
        now += 2000;
    }
    TEST_ASSERT_TRUE(bytes.sent.size() >= 59 && bytes.sent.size() <= 61);
}

// --- Issue #126, H6.1: a record whose bytes the live paced output all took (S1) is delivered once that output is
// drained (S2), even with MOTOR off; with MOTOR off nothing else happens: no clock, no tape read, no send, and the
// next gap counts only once MOTOR is back.

// Counts reads, to show the delivery reads nothing from the tape.
class CountingSource final : public rb::cassette::TapeSource {
public:
    explicit CountingSource(const Bytes& file) : inner_(Span<const uint8_t>(file.data(), file.size())) {}
    uint32_t size() const override { return inner_.size(); }
    bool read(uint32_t offset, Span<uint8_t> dst) override
    {
        ++reads;
        return inner_.read(offset, dst);
    }
    uint32_t reads = 0;

private:
    MemoryTapeSource inner_;
};

struct H61Rig {
    Tape tape;
    CountingSource source;
    FskLoader loader;
    CassettePlayer player{loader};
    FakeMotor motor;
    PacedLine line;
    DiscardWaveOut wave;

    explicit H61Rig(Tape t) : tape(std::move(t)), source(tape.file)
    {
        loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
        player.load(source, Span<const CasSegment>(tape.table, tape.count), wave);
        line.room = 64;  // a whole 20-byte record fits: S1 as soon as it is offered
    }
    // Live, MOTOR on, until every byte of the first record is taken and some are still on the line (S1).
    void toPending()
    {
        for (int i = 0; i < 1000 && line.line.size() + line.queue.size() < 20; ++i) {
            line.advance(2000);
            player.tick(static_cast<uint64_t>(line.now), motor, line, wave);
        }
        TEST_ASSERT_EQUAL(20, static_cast<int>(line.line.size() + line.queue.size()));
        TEST_ASSERT_FALSE(line.drained());
        TEST_ASSERT_EQUAL_UINT32(0, player.segment());
    }
    void playToEndOf()
    {
        for (int i = 0; i < 100000 && !player.ended(line, wave); ++i) {
            line.advance(2000);
            player.tick(static_cast<uint64_t>(line.now), motor, line, wave);
        }
        TEST_ASSERT_TRUE(player.ended(line, wave));
        line.drain();
    }
};

// S1 -> S2 with MOTOR off: delivered in the tick that sees the line drained, never before; that tick and the 5 s of
// MOTOR off after it send nothing, read nothing and leave the next gap untouched; with MOTOR back, the next record's
// first start bit comes a whole gap later. Every byte once.
void test_h6_1_s2_with_motor_off_delivers_the_record_and_nothing_else()
{
    H61Rig rig(build({{600, 20}, {600, 20}}));
    rig.toPending();
    rig.motor.motor = false;
    const uint32_t calls = rig.line.sendCalls;
    const uint32_t reads = rig.source.reads;
    bool delivered = false;
    for (int i = 0; i < 1000 && !delivered; ++i) {
        rig.line.advance(2000);
        const bool drained = rig.line.drained();
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
        delivered = rig.player.segment() == 1;
        TEST_ASSERT_TRUE_MESSAGE(drained || !delivered, "delivered before the line was drained (S1)");
    }
    TEST_ASSERT_TRUE(delivered);
    for (int i = 0; i < 2500; ++i) {  // 5 s more with MOTOR off
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
        TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());
        TEST_ASSERT_TRUE(rig.player.phase() == rb::cassette::PlayerPhase::Gap);
    }
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);
    TEST_ASSERT_EQUAL_UINT32(reads, rig.source.reads);
    TEST_ASSERT_EQUAL(20, static_cast<int>(rig.line.line.size()));
    rig.motor.motor = true;
    const int64_t motorOn = rig.line.now;
    rig.playToEndOf();
    TEST_ASSERT_EQUAL(40, static_cast<int>(rig.line.line.size()));
    TEST_ASSERT_TRUE(rig.line.line[20].startUs >= motorOn + 250 * 999);
    const Bytes got = values(rig.line.line);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(all(rig.tape).data(), got.data(), 40);
}

// The last record in S2 with MOTOR off: the tape has ended (ended() true) without MOTOR coming back.
void test_h6_1_last_record_in_s2_with_motor_off_ends_the_tape()
{
    H61Rig rig(build({{600, 20}}));
    rig.toPending();
    rig.motor.motor = false;
    for (int i = 0; i < 1000 && !rig.player.ended(rig.line, rig.wave); ++i) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
    }
    TEST_ASSERT_TRUE(rig.player.ended(rig.line, rig.wave));
    TEST_ASSERT_TRUE(rig.line.drained());
    TEST_ASSERT_EQUAL(20, static_cast<int>(rig.line.line.size()));
}

// S1 on the live output, then the discard output (a release selects discard first, T9a.3): with MOTOR off the
// discard output (not paced, always "drained") never delivers the record, even with UART2 empty; back on the live
// output the record is played again whole (drove=false), as before H6.
void test_h6_1_never_delivers_from_the_discard_output()
{
    H61Rig rig(build({{600, 20}, {600, 20}}));
    DiscardByteOut discardBytes;
    DiscardWaveOut discardWave;
    PlayerOutputs outputs(discardBytes, discardWave);
    outputs.setLive(rig.line, rig.wave);
    TEST_ASSERT_TRUE(outputs.select(true, rig.player));
    for (int i = 0; i < 1000 && rig.line.line.size() + rig.line.queue.size() < 20; ++i) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, outputs.bytes(), outputs.wave());
    }
    TEST_ASSERT_EQUAL(20, static_cast<int>(rig.line.line.size() + rig.line.queue.size()));
    rig.motor.motor = false;
    TEST_ASSERT_TRUE(outputs.select(false, rig.player));
    rig.line.drain();
    for (int i = 0; i < 500; ++i) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, outputs.bytes(), outputs.wave());
        TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
    }
    TEST_ASSERT_EQUAL(0, static_cast<int>(discardBytes.bytes()));
}

// An output that is not paced (the clock: exclusive EspDataIn, DiscardByteOut) never delivers with MOTOR off: with
// MOTOR off mid-record it takes nothing and the record stays where it is.
void test_h6_1_not_paced_output_never_delivers_with_motor_off()
{
    Tape t = build({{600, 132}, {600, 20}}, 0);
    MemoryTapeSource source(Span<const uint8_t>(t.file.data(), t.file.size()));
    FskLoader loader;
    loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
    CassettePlayer player{loader};
    DiscardWaveOut wave;
    FakeMotor motor;
    int64_t now = 0;
    ClockBytes bytes;
    bytes.now = &now;
    player.load(source, Span<const CasSegment>(t.table, t.count), wave);
    for (int i = 0; i <= 100; ++i) {
        player.tick(static_cast<uint64_t>(now), motor, bytes, wave);
        now += 2000;
    }
    const std::size_t sent = bytes.sent.size();
    TEST_ASSERT_TRUE(sent > 0 && sent < 132);
    motor.motor = false;
    for (int i = 0; i < 1000; ++i) {
        player.tick(static_cast<uint64_t>(now), motor, bytes, wave);
        now += 2000;
        TEST_ASSERT_EQUAL_UINT32(0, player.segment());
    }
    TEST_ASSERT_EQUAL(static_cast<int>(sent), static_cast<int>(bytes.sent.size()));
}

// H6.1 followed at once by an FSK run (characterization, review of 78cf510; behaviour kept as it is, pending the
// maintainer's decision). The delivery tick (N) returns before the preload: no send, no tape read, no loader start.
// The next tick with MOTOR still off (N + 1) starts the loader for the run (startLoader -> FskLoader::start, which
// reads nothing). The first tape read of the run happens in the producer (FskLoader::step(), CassetteService::produce()
// on the device), after N + 1, with MOTOR off. Nothing is pushed and the run's gap counts only once MOTOR is back.
void test_h6_1_then_fsk_characterizes_the_preload_with_motor_off()
{
    Tape t;
    const Bytes record = pattern(20, 1);
    t.records.push_back(record);
    Bytes values;
    for (int i = 0; i < 200; ++i) {
        values.push_back(5);
        values.push_back(0);
    }
    t.file = chunk("FUJI", 0, {}) + chunk("baud", 600, {}) + chunk("data", 250, record) + chunk("fsk ", 100, values);
    MemoryTapeSource index(Span<const uint8_t>(t.file.data(), t.file.size()));
    const CasIndexResult built = CasIndex::build(index, Span<CasSegment>(t.table, 64));
    TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(built.status));
    t.count = built.count;
    TEST_ASSERT_EQUAL_UINT32(2, t.count);
    H61Rig rig(std::move(t));
    rig.toPending();
    rig.motor.motor = false;
    const uint32_t calls = rig.line.sendCalls;
    const uint32_t reads = rig.source.reads;
    int tickN = -1;
    for (int i = 0; i < 1000 && tickN < 0; ++i) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
        if (rig.player.segment() == 1) {
            tickN = i;
        }
    }
    TEST_ASSERT_TRUE(tickN >= 0);
    // Tick N: delivered and returned. Since A2.1 the loader was already started in S1, with MOTOR on (start() reads
    // nothing); before A2.1 it started in tick N + 1, with MOTOR off.
    TEST_ASSERT_TRUE(rig.player.phase() == rb::cassette::PlayerPhase::Gap);
    TEST_ASSERT_TRUE(rig.loader.state() == rb::cassette::LoaderState::Loading);
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);
    TEST_ASSERT_EQUAL_UINT32(reads, rig.source.reads);
    // Tick N + 1, MOTOR still off: the loader is still loading, started once; no tape read in the player's tick.
    rig.line.advance(2000);
    rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
    TEST_ASSERT_TRUE(rig.loader.state() == rb::cassette::LoaderState::Loading);
    TEST_ASSERT_EQUAL_UINT32(reads, rig.source.reads);
    // The producer, MOTOR still off: its first step reads the tape.
    (void)rig.loader.step();
    TEST_ASSERT_TRUE(rig.source.reads > reads);
    while (rig.loader.step() == rb::cassette::LoaderStep::Progress) {
    }
    // 5 s more with MOTOR off: the run waits in its gap, nothing sent or pushed.
    for (int i = 0; i < 2500; ++i) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
        TEST_ASSERT_TRUE(rig.player.phase() == rb::cassette::PlayerPhase::Gap);
    }
    TEST_ASSERT_EQUAL_UINT32(calls, rig.line.sendCalls);
    // MOTOR back: the gap counts from now (100 ms), then the run plays.
    rig.motor.motor = true;
    const int64_t motorOn = rig.line.now;
    int64_t leftGap = -1;
    for (int i = 0; i < 1000 && leftGap < 0; ++i) {
        rig.line.advance(2000);
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
        if (rig.player.phase() != rb::cassette::PlayerPhase::Gap) {
            leftGap = rig.line.now;
        }
    }
    TEST_ASSERT_TRUE(leftGap >= motorOn + 100 * 999);
    TEST_ASSERT_EQUAL(20, static_cast<int>(rig.line.line.size()));
}

// --- Issue #126, A2.1 + A2.2: while a record waits for the line to drain with every byte taken by the live paced
// output (S1), the next FSK run's loader starts (FskLoader::start reads nothing; the producer reads). Nothing is
// pushed until drained(); in the tick that sees drained() the run starts at once (gap 0, gate already open).
Tape dataThenRun(uint16_t runGapMs)
{
    Tape t;
    const Bytes record = pattern(20, 1);
    t.records.push_back(record);
    Bytes values;
    for (int i = 0; i < 200; ++i) {
        values.push_back(5);
        values.push_back(0);
    }
    t.file = chunk("FUJI", 0, {}) + chunk("baud", 600, {}) + chunk("data", 250, record) + chunk("fsk ", runGapMs, values);
    MemoryTapeSource index(Span<const uint8_t>(t.file.data(), t.file.size()));
    const CasIndexResult built = CasIndex::build(index, Span<CasSegment>(t.table, 64));
    TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(built.status));
    t.count = built.count;
    TEST_ASSERT_EQUAL_UINT32(2, t.count);
    return t;
}

void test_a2_1_preloads_the_next_run_and_a2_2_starts_it_in_the_drained_tick()
{
    H61Rig rig(dataThenRun(0));
    rig.toPending();
    TEST_ASSERT_TRUE_MESSAGE(rig.loader.state() == rb::cassette::LoaderState::Loading, "no preload in S1");
    TEST_ASSERT_EQUAL_UINT32(0, rig.wave.portions());
    bool started = false;
    for (int i = 0; i < 1000 && !started; ++i) {
        (void)rig.loader.step();  // the producer
        rig.line.advance(2000);
        const bool drained = rig.line.drained();
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
        started = rig.wave.portions() > 0;
        if (!drained) {
            TEST_ASSERT_FALSE_MESSAGE(started, "a portion was pushed before the line was drained");
            TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
        } else {
            TEST_ASSERT_TRUE_MESSAGE(started, "the run did not start in the tick that saw drained()");
        }
    }
    TEST_ASSERT_TRUE(started);
    TEST_ASSERT_EQUAL(20, static_cast<int>(rig.line.line.size()));
}

// A run with a gap: preloaded in S1, but the gap still counts in full from drained().
void test_a2_1_a_preloaded_run_still_waits_its_whole_gap()
{
    H61Rig rig(dataThenRun(100));
    rig.toPending();
    TEST_ASSERT_TRUE(rig.loader.state() == rb::cassette::LoaderState::Loading);
    int64_t drainedAt = -1;
    for (int i = 0; i < 1000 && rig.wave.portions() == 0; ++i) {
        (void)rig.loader.step();
        rig.line.advance(2000);
        if (drainedAt < 0 && rig.line.drained()) {
            drainedAt = rig.line.now;
        }
        rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
    }
    TEST_ASSERT_TRUE(rig.wave.portions() > 0);
    TEST_ASSERT_TRUE(rig.line.now >= drainedAt + 100 * 1000);
}

// The preload is dropped (FskLoader::requestStop) on a change of output, a rewind and an unload.
void test_a2_1_the_preload_stops_on_output_change_rewind_and_unload()
{
    for (int how = 0; how < 3; ++how) {
        H61Rig rig(dataThenRun(0));
        DiscardByteOut discardBytes;
        DiscardWaveOut discardWave;
        PlayerOutputs outputs(discardBytes, discardWave);
        outputs.setLive(rig.line, rig.wave);
        TEST_ASSERT_TRUE(outputs.select(true, rig.player));
        for (int i = 0; i < 1000 && rig.line.line.size() + rig.line.queue.size() < 20; ++i) {
            rig.line.advance(2000);
            rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, outputs.bytes(), outputs.wave());
        }
        TEST_ASSERT_TRUE(rig.loader.state() == rb::cassette::LoaderState::Loading);
        if (how == 0) {
            TEST_ASSERT_TRUE(outputs.select(false, rig.player));
        } else if (how == 1) {
            rig.player.rewind(rig.wave);
        } else {
            rig.player.unload(rig.wave);
        }
        while (rig.loader.step() == rb::cassette::LoaderStep::Progress) {
        }
        TEST_ASSERT_TRUE_MESSAGE(rig.loader.state() == rb::cassette::LoaderState::Stopped, "the preload was kept");
    }
}

// No preload outside S1: not while the live line still has bytes of the record to take (S0), not on a clocked
// output, and not when the next segment is a record.
void test_a2_1_no_preload_in_s0_on_a_clock_or_before_a_record()
{
    {
        H61Rig rig(dataThenRun(0));
        rig.line.room = 4;  // the record cannot all fit: S0 for a while
        for (int i = 0; i < 1000 && rig.line.line.size() + rig.line.queue.size() < 20; ++i) {
            rig.line.advance(2000);
            rig.player.tick(static_cast<uint64_t>(rig.line.now), rig.motor, rig.line, rig.wave);
            if (rig.line.line.size() + rig.line.queue.size() < 20) {
                TEST_ASSERT_TRUE_MESSAGE(rig.loader.state() == rb::cassette::LoaderState::Idle, "preloaded in S0");
            }
        }
    }
    {
        Tape t = dataThenRun(0);
        MemoryTapeSource source(Span<const uint8_t>(t.file.data(), t.file.size()));
        FskLoader loader;
        loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
        CassettePlayer player{loader};
        DiscardWaveOut wave;
        FakeMotor motor;
        int64_t now = 0;
        ClockBytes bytes;
        bytes.now = &now;
        player.load(source, Span<const CasSegment>(t.table, t.count), wave);
        for (int i = 0; i < 1000 && player.segment() == 0; ++i) {
            player.tick(static_cast<uint64_t>(now), motor, bytes, wave);
            now += 2000;
            if (player.segment() == 0) {
                TEST_ASSERT_TRUE_MESSAGE(loader.state() == rb::cassette::LoaderState::Idle, "preloaded on a clock");
            }
        }
    }
    {
        H61Rig rig(build({{600, 20}, {600, 20}}));
        rig.toPending();
        TEST_ASSERT_TRUE_MESSAGE(rig.loader.state() == rb::cassette::LoaderState::Idle, "preloaded before a record");
    }
}

// H6.2 and Lost (G-H6-2): the line that carried a record in S1 was answered Lost. A later release answered Uart,
// with no new take in between (a take that timed out becomes a release), must not deliver the record: after Lost
// nobody knows what reached the Atari. The next confirmed take plays the record again, whole.
class ScriptedLine final : public LiveLine {
public:
    explicit ScriptedLine(PacedLine& line) : line_(line) {}
    GiveBack answer = GiveBack::Uart;
    bool hardwareFree() const noexcept override { return line_.drained(); }
    GiveBack giveBack() noexcept override { return answer; }
    void pump() noexcept override {}

private:
    PacedLine& line_;
};

void test_h6_2_never_delivers_after_a_lost_line()
{
    H61Rig rig(build({{600, 20}, {600, 20}}));
    DiscardByteOut discardBytes;
    DiscardWaveOut discardWave;
    PlayerOutputs outputs(discardBytes, discardWave);
    outputs.setLive(rig.line, rig.wave);
    CassetteTick tick(rig.player, outputs, rig.motor);
    Lender lender;
    lender.now = &rig.line.now;
    ScriptedLine scripted(rig.line);
    tick.lend(lender, scripted);
    const auto step = [&]() {
        rig.line.advance(2000);
        tick.tick(static_cast<uint64_t>(rig.line.now));
    };
    lender.ask = {DataInLender::Kind::Take, 1};
    for (int i = 0; i < 1000 && rig.line.line.size() + rig.line.queue.size() < 20; ++i) {
        step();
    }
    TEST_ASSERT_EQUAL(20, static_cast<int>(rig.line.line.size() + rig.line.queue.size()));
    TEST_ASSERT_FALSE(rig.line.drained());  // S1
    rig.motor.motor = false;
    scripted.answer = LiveLine::GiveBack::Lost;
    lender.ask = {DataInLender::Kind::Release, 2};
    step();
    TEST_ASSERT_TRUE(lender.confirmed.back().second == DataInLender::Ack::Released);
    rig.line.drain();
    scripted.answer = LiveLine::GiveBack::Uart;
    lender.ask = {DataInLender::Kind::Release, 3};
    step();
    TEST_ASSERT_TRUE(lender.confirmed.back().second == DataInLender::Ack::Disk);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, rig.player.segment(), "a record was delivered after a Lost line");
    // A new take ends the Lost: the record played again whole is delivered by the next release with UART2 empty.
    rig.motor.motor = true;
    lender.ask = {DataInLender::Kind::Take, 4};
    for (int i = 0; i < 1000 && rig.line.line.size() + rig.line.queue.size() < 40; ++i) {
        step();
    }
    TEST_ASSERT_EQUAL(40, static_cast<int>(rig.line.line.size() + rig.line.queue.size()));
    rig.motor.motor = false;
    scripted.answer = LiveLine::GiveBack::Busy;  // UART2 not empty yet: the player moves to the discard output first
    lender.ask = {DataInLender::Kind::Release, 5};
    step();
    rig.line.drain();
    scripted.answer = LiveLine::GiveBack::Uart;
    step();
    TEST_ASSERT_TRUE(lender.confirmed.back().second == DataInLender::Ack::Disk);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, rig.player.segment(), "a new take did not end the Lost");
    rig.motor.motor = true;
    lender.ask = {DataInLender::Kind::Take, 6};
    while (!rig.player.ended(outputs.bytes(), outputs.wave())) {
        step();
    }
    rig.line.drain();
    TEST_ASSERT_EQUAL(60, static_cast<int>(rig.line.line.size()));  // record 0 twice, then record 1
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_paced_records_leave_back_to_back_any_length_and_rate);
    RUN_TEST(test_paced_jitter_and_a_stall_leave_no_idle);
    RUN_TEST(test_paced_offers_follow_the_effective_room_and_stay_bounded);
    RUN_TEST(test_paced_slow_turns_keep_the_line_fed);
    RUN_TEST(test_paced_refusals_lose_nothing);
    RUN_TEST(test_paced_record_ends_only_when_drained);
    RUN_TEST(test_paced_motor_off_takes_nothing_and_drains);
    RUN_TEST(test_paced_output_change_mid_record);
    RUN_TEST(test_paced_rewind_and_unload_with_pending_bytes);
    RUN_TEST(test_paced_disk_request_waits_for_pending_bytes);
    RUN_TEST(test_not_paced_keeps_the_clock);
    RUN_TEST(test_h6_1_s2_with_motor_off_delivers_the_record_and_nothing_else);
    RUN_TEST(test_h6_1_last_record_in_s2_with_motor_off_ends_the_tape);
    RUN_TEST(test_h6_1_never_delivers_from_the_discard_output);
    RUN_TEST(test_h6_1_not_paced_output_never_delivers_with_motor_off);
    RUN_TEST(test_h6_1_then_fsk_characterizes_the_preload_with_motor_off);
    RUN_TEST(test_h6_2_never_delivers_after_a_lost_line);
    RUN_TEST(test_a2_1_preloads_the_next_run_and_a2_2_starts_it_in_the_drained_tick);
    RUN_TEST(test_a2_1_a_preloaded_run_still_waits_its_whole_gap);
    RUN_TEST(test_a2_1_the_preload_stops_on_output_change_rewind_and_unload);
    RUN_TEST(test_a2_1_no_preload_in_s0_on_a_clock_or_before_a_record);
    return UNITY_END();
}
