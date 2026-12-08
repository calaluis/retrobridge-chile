// CassettePlayer (spec cassette-cas, C104, AC5): records paced by the clock with MOTOR
// (the C002 cases, kept), FSK runs through the loader and the start gate, a MOTOR drop in
// a run stops the signal and replays the run, no allocation. The whole-tape case plays the
// real PAL Alien Ambush (records and FSK runs alternate) from RB_CAS_SAMPLES. Output switch while
// the tape runs (menu-cinta T9a.3): no byte split, no half run on the new output.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

#include "rb/cassette/cas_index.hpp"
#include "rb/cassette/cassette_player.hpp"
#include "rb/cassette/fsk_cut_log.hpp"
#include "rb/cassette/fsk_loader.hpp"
#include "rb/cassette/player_outputs.hpp"
#include "unity.h"

using rb::cassette::ByteOut;
using rb::cassette::CasIndex;
using rb::cassette::CasIndexResult;
using rb::cassette::CasSegment;
using rb::cassette::CassettePlayer;
using rb::cassette::CasStatus;
using rb::cassette::FskCutCause;
using rb::cassette::FskCutEvent;
using rb::cassette::FskCutLog;
using rb::cassette::FskLoader;
using rb::cassette::FskPortion;
using rb::cassette::FskWave;
using rb::cassette::GatedMotor;
using rb::cassette::LoaderState;
using rb::cassette::MemoryTapeSource;
using rb::cassette::MotorIn;
using rb::cassette::PlayerOutputs;
using rb::cassette::PlayerPhase;
using rb::cassette::SegmentKind;
using rb::cassette::TapeSource;
using rb::cassette::WaveOut;
using rb::core::Span;

// ---- allocation counter (same mechanism as test_netsio_transport_allocations) ----
namespace {
unsigned long g_allocations = 0;
void* counted(std::size_t size) noexcept
{
    ++g_allocations;
    return std::malloc(size == 0 ? 1 : size);
}
}  // namespace

void* operator new(std::size_t size)
{
    void* p = counted(size);
    if (p == nullptr) {
        std::abort();
    }
    return p;
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return counted(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return counted(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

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

Bytes values(std::initializer_list<uint16_t> list)
{
    Bytes out;
    for (uint16_t v : list) {
        out.push_back(static_cast<uint8_t>(v & 0xFF));
        out.push_back(static_cast<uint8_t>(v >> 8));
    }
    return out;
}

Bytes repeat(std::size_t count, uint16_t units)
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
    bool motor = true;
    bool on() const override { return motor; }
};

class FakeBytes final : public ByteOut {
public:
    bool failSend = false;
    bool busy = false;  // bytes still on their way out
    bool drained() const override { return !busy; }
    std::vector<uint32_t> bauds;
    Bytes sent;
    std::size_t largestSend = 0;

    bool setBaud(uint32_t baud) override
    {
        bauds.push_back(baud);
        return true;
    }
    bool send(Span<const uint8_t> bytes) override
    {
        if (failSend) {
            return false;
        }
        largestSend = bytes.size() > largestSend ? bytes.size() : largestSend;
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            sent.push_back(bytes[i]);
        }
        return true;
    }
};

// A queue the test drains by hand (the RMT in firmware).
class FakeWave final : public WaveOut {
public:
    std::size_t capacity = 1u << 30;
    std::size_t pending = 0;
    std::vector<FskPortion> pushed;
    unsigned stops = 0;
    bool autoDrain = false;  // play everything at once
    bool live = false;       // plays at the signal's pace, like the RMT: idle() mid-run = ran dry
    uint32_t cutCount = 0;   // WaveOut::cuts(): runs the output ended itself
    uint32_t cuts() const override { return cutCount; }

    bool push(const FskPortion& portion) override
    {
        if (pending >= capacity) {
            return false;
        }
        pushed.push_back(portion);
        pending = autoDrain ? 0 : pending + 1;
        return true;
    }
    bool idle() const override { return pending == 0; }
    uint32_t queued() const override { return static_cast<uint32_t>(pending); }  // portions not played yet
    bool realTime() const override { return live; }
    void stop() override
    {
        ++stops;
        pending = 0;
    }
    uint64_t ticks() const
    {
        uint64_t total = 0;
        for (const FskPortion& p : pushed) {
            total += p.ticks;
        }
        return total;
    }
};

// A source whose reads can be made to fail.
class FlakySource final : public TapeSource {
public:
    explicit FlakySource(const Bytes& bytes) : inner(Span<const uint8_t>(bytes.data(), bytes.size())) {}
    uint32_t size() const override { return inner.size(); }
    bool read(uint32_t offset, Span<uint8_t> dst) override { return !fail && inner.read(offset, dst); }
    MemoryTapeSource inner;
    bool fail = false;
};

constexpr uint64_t kByte600 = 16667;  // 10 bits at 600 baud, rounded up
constexpr uint64_t kByte800 = 12500;  // 10 bits at 800 baud

CasSegment g_table[1024];
uint8_t g_bank[1u << 20];

struct Rig {
    Bytes file;
    FlakySource source;
    FskLoader loader;
    CassettePlayer player{loader};
    FakeMotor motor;
    FakeBytes bytes;
    FakeWave wave;
    FskCutLog cutLog;  // issue #126: what the player cut, read as another task would
    uint32_t count = 0;
    uint64_t now = 0;
    bool pump = true;  // run the loader's producer on every advance
    ByteOut* useBytes = nullptr;  // other outputs (T9a.3); null: bytes and wave
    WaveOut* useWave = nullptr;

    explicit Rig(const Bytes& tape, std::size_t bank = sizeof g_bank) : file(tape), source(file)
    {
        const CasIndexResult index = CasIndex::build(source, Span<CasSegment>(g_table, 1024));
        TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(index.status));
        count = index.count;
        loader.bind(Span<uint8_t>(g_bank, bank));
        player.setCutLog(&cutLog);
        player.load(source, Span<const CasSegment>(g_table, count), wave);
        player.tick(now, motor, bytes, wave);
    }
    void tickOnce()
    {
        if (pump) {
            for (int i = 0; i < 100000 && loader.step() == rb::cassette::LoaderStep::Progress; ++i) {
            }
        }
        player.tick(now, motor, useBytes != nullptr ? *useBytes : bytes, useWave != nullptr ? *useWave : wave);
    }
    // T9a.3: from the next tick the player plays into `b` and `w`. `drove`: the old outputs reached
    // DATA IN.
    void switchTo(ByteOut& b, WaveOut& w, bool drove = true)
    {
        WaveOut& previous = useWave != nullptr ? *useWave : wave;
        player.changeOutputs(previous, drove);
        useBytes = &b;
        useWave = &w;
    }
    void advance(uint64_t us)
    {
        now += us;
        tickOnce();
    }
    // Every event the log holds, oldest first; none lost.
    std::vector<FskCutEvent> cuts()
    {
        std::vector<FskCutEvent> out;
        FskCutEvent e;
        uint32_t lost = 0;
        while (cutLog.take(e, lost)) {
            out.push_back(e);
        }
        TEST_ASSERT_EQUAL_UINT32(0, lost);
        return out;
    }
    void expectCounts(uint32_t dry, uint32_t output, uint32_t loader, uint32_t motor, uint32_t change)
    {
        TEST_ASSERT_EQUAL_UINT32(dry, player.fskCuts(FskCutCause::Dry));
        TEST_ASSERT_EQUAL_UINT32(output, player.fskCuts(FskCutCause::Output));
        TEST_ASSERT_EQUAL_UINT32(loader, player.fskCuts(FskCutCause::Loader));
        TEST_ASSERT_EQUAL_UINT32(motor, player.fskCuts(FskCutCause::Motor));
        TEST_ASSERT_EQUAL_UINT32(change, player.fskCuts(FskCutCause::Switch));
        TEST_ASSERT_EQUAL_UINT32(dry + output + loader + motor + change, player.fskCuts());
    }
};

bool readFile(const std::string& path, Bytes& out)
{
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        return false;
    }
    uint8_t buffer[4096];
    std::size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0) {
        out.insert(out.end(), buffer, buffer + got);
    }
    std::fclose(file);
    return true;
}

}  // namespace

void setUp() {}
void tearDown() {}

// ---- records (C002 cases, same behaviour) ----

void test_gap_then_rate_then_paced_bytes()
{
    Rig rig(fuji() + chunk("data", 100, {0x55, 0x55, 0xFC}));
    rig.advance(99999);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());
    rig.advance(1);  // gap over
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.bauds.size());
    TEST_ASSERT_EQUAL_UINT32(600, rig.bytes.bauds[0]);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    rig.advance(2 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(3, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT8(0xFC, rig.bytes.sent[2]);
    TEST_ASSERT_TRUE(rig.player.atEnd());
}

void test_rate_change_between_records()
{
    Rig rig(fuji() + chunk("data", 0, {1}) + chunk("baud", 800, {}) + chunk("data", 0, {2, 3}) +
            chunk("data", 0, {4}));
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    rig.advance(kByte800);
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.sent.size());
    rig.advance(2 * kByte800);
    TEST_ASSERT_EQUAL_UINT32(4, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.bauds.size());
    TEST_ASSERT_EQUAL_UINT32(800, rig.bytes.bauds[1]);
}

// AC5: MOTOR off in the middle of a record freezes it; on again, it goes on from there.
void test_motor_off_freezes_a_record_and_resumes()
{
    Rig rig(fuji() + chunk("data", 0, {1, 2, 3, 4}));
    rig.advance(2 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.sent.size());
    rig.motor.motor = false;
    rig.advance(10000000);
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.sent.size());
    rig.motor.motor = true;
    rig.advance(1);  // the stopped time does not count
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.sent.size());
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(3, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT8(3, rig.bytes.sent[2]);
}

void test_motor_off_freezes_the_gap()
{
    Rig rig(fuji() + chunk("data", 50, {7}));
    rig.advance(30000);
    rig.motor.motor = false;
    rig.advance(60000);
    rig.motor.motor = true;
    rig.advance(500);  // the tick that sees MOTOR on again counts nothing
    rig.advance(19999);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.bauds.size());
    rig.advance(1 + kByte600);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
}

void test_end_of_tape_sends_nothing_more()
{
    Rig rig(fuji() + chunk("data", 0, {1}));
    rig.advance(kByte600);
    rig.advance(60000000);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::End), static_cast<int>(rig.player.phase()));
}

void test_failed_send_does_not_move_the_tape()
{
    Rig rig(fuji() + chunk("data", 0, {9, 8}));
    rig.bytes.failSend = true;
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());
    rig.bytes.failSend = false;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT8(9, rig.bytes.sent[0]);
}

// A failed read of the tape does not move it either.
void test_failed_read_does_not_move_the_tape()
{
    Rig rig(fuji() + chunk("data", 0, {9, 8}));
    rig.source.fail = true;
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());
    rig.source.fail = false;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT8(9, rig.bytes.sent[0]);
}

void test_sends_are_at_most_512_bytes()
{
    Rig rig(fuji() + chunk("data", 0, Bytes(1000, 0xAA)));
    rig.advance(1000 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(1000, rig.bytes.sent.size());
    TEST_ASSERT_TRUE(rig.bytes.largestSend <= 512);
}

void test_pacing_does_not_drift()
{
    Rig rig(fuji() + chunk("data", 0, Bytes(600, 0x11)));
    for (int i = 0; i < 100; ++i) {
        rig.advance(99999);
    }
    TEST_ASSERT_EQUAL_UINT32(599, rig.bytes.sent.size());
    rig.advance(100);
    TEST_ASSERT_EQUAL_UINT32(600, rig.bytes.sent.size());
}

void test_refused_time_is_not_sent_as_a_burst()
{
    Rig rig(fuji() + chunk("data", 0, Bytes(100, 0x22)));
    rig.bytes.failSend = true;
    rig.advance(1000000);
    rig.bytes.failSend = false;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.sent.size());
}

void test_clock_going_back_counts_nothing()
{
    Rig rig(fuji() + chunk("data", 100, Bytes(10, 0x33)));
    rig.advance(100000 + kByte600);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
    rig.now -= 5 * kByte600;
    rig.tickOnce();
    rig.now += 5 * kByte600;
    rig.tickOnce();
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
}

void test_rewind_restarts_the_tape()
{
    Rig rig(fuji() + chunk("data", 0, {1, 2}));
    rig.advance(2 * kByte600);
    TEST_ASSERT_TRUE(rig.player.atEnd());
    rig.player.rewind(rig.wave);
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(3, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT8(1, rig.bytes.sent[2]);
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.bauds.size());  // the rate is sent again
}

// ---- FSK runs ----

// The gap passes, then the run's portions go to WaveOut as the file says; when they have
// played, the next record starts.
void test_fsk_run_plays_after_its_gap()
{
    Rig rig(fuji() + chunk("fsk ", 10, values({3, 5, 400})) + chunk("data", 0, {7}));
    rig.advance(9999);
    TEST_ASSERT_EQUAL_size_t(0, rig.wave.pushed.size());
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(4, rig.wave.pushed.size());  // 300, 500, 32767 + 7233
    TEST_ASSERT_FALSE(rig.wave.pushed[0].level);
    TEST_ASSERT_TRUE(rig.wave.pushed[1].level);
    TEST_ASSERT_EQUAL_UINT32(32767, rig.wave.pushed[2].ticks);
    TEST_ASSERT_EQUAL_UINT64(40800, rig.wave.ticks());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());  // still playing
    rig.wave.pending = 0;
    rig.advance(1);
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(1, rig.bytes.sent.size());
}

// Nothing is pushed until the loader's start gate opens.
void test_fsk_waits_for_the_start_gate()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)));
    rig.pump = false;
    rig.advance(1000);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskWait), static_cast<int>(rig.player.phase()));
    TEST_ASSERT_EQUAL_size_t(0, rig.wave.pushed.size());
    for (int i = 0; i < 6; ++i) {
        (void)rig.loader.step();  // header + 5 blocks: 1280 values, gate still closed
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(0, rig.wave.pushed.size());
    (void)rig.loader.step();  // 1536 values: open
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());
}

// The player never pushes what the loader has not published; the rest follows.
void test_fsk_follows_the_loader()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)));
    rig.pump = false;
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());
    (void)rig.loader.step();
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1792, rig.wave.pushed.size());
    rig.pump = true;
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(9000, rig.wave.pushed.size());
}

// panel-cinta-fsk: the panel's progress inside a run is the share of the run's values handed to the output,
// from 0 in its gap to 100 once every value went out; a record or the end of the tape has none.
void test_run_percent_follows_the_values_handed_out()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)) + chunk("data", 0, {7}));
    rig.pump = false;
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.runPercent());  // in its gap: nothing handed out yet
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());
    rig.wave.pending = 0;  // played (the queue is empty)
    TEST_ASSERT_EQUAL_UINT32(17, rig.player.runPercent());  // 1536 of 9000
    (void)rig.loader.step();
    rig.advance(1);
    rig.wave.pending = 0;
    TEST_ASSERT_EQUAL_UINT32(19, rig.player.runPercent());  // 1792 of 9000
    rig.pump = true;
    rig.advance(1);
    rig.wave.pending = 0;
    TEST_ASSERT_EQUAL_UINT32(100, rig.player.runPercent());
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());  // the record: no run
    TEST_ASSERT_EQUAL_UINT32(CassettePlayer::kNoRun, rig.player.runPercent());
}

// A run cut and played again from its gap starts again from 0.
void test_run_percent_starts_again_on_a_replay()
{
    Rig rig(fuji() + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9}));
    rig.advance(20000);
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.runPercent());  // all 3 taken, none played yet
    rig.wave.pending = 1;                                     // 2 played, 1 still queued
    TEST_ASSERT_EQUAL_UINT32(66, rig.player.runPercent());
    rig.motor.motor = false;
    rig.advance(1000);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.runPercent());
}

// N2 (PR #141): only values WaveOut took whole count, less what still waits in its queue (bench: the RMT
// queue held ~23 s of tt_river_raid.cas, the panel said 100 % at block 6 of 66). A value split by size counts
// once its last portion has played.
void test_run_percent_counts_only_what_the_output_took()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({1, 2, 3, 4, 5})));
    rig.wave.capacity = 2;
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(2, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.runPercent());  // 2 taken, both still queued
    rig.wave.pending = 0;
    TEST_ASSERT_EQUAL_UINT32(40, rig.player.runPercent());  // 2 of 5 played, not the 5 already prepared
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(40, rig.player.runPercent());  // 4 taken, 2 queued
    rig.wave.pending = 0;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(80, rig.player.runPercent());  // 5 taken, 1 queued
    rig.wave.pending = 0;
    TEST_ASSERT_EQUAL_UINT32(100, rig.player.runPercent());

    Rig split(fuji() + chunk("fsk ", 0, values({400, 3})));
    split.wave.capacity = 1;
    split.advance(1);
    TEST_ASSERT_EQUAL_size_t(1, split.wave.pushed.size());  // 32767 of 40000 ticks
    TEST_ASSERT_EQUAL_UINT32(0, split.player.runPercent());
    split.wave.pending = 0;
    split.advance(1);
    TEST_ASSERT_EQUAL_UINT32(0, split.player.runPercent());  // 400 whole but its last portion still queued
    split.wave.pending = 0;
    TEST_ASSERT_EQUAL_UINT32(50, split.player.runPercent());  // 400 played, 3 still waiting
}

// Records only: never a run, so the panel keeps "bloque n/total" alone.
void test_run_percent_is_none_on_records()
{
    Rig rig(fuji() + chunk("data", 10, {1, 2}) + chunk("data", 0, {3}));
    TEST_ASSERT_EQUAL_UINT32(CassettePlayer::kNoRun, rig.player.runPercent());
    rig.advance(50000);
    TEST_ASSERT_EQUAL_UINT32(CassettePlayer::kNoRun, rig.player.runPercent());
}

// panel-cinta-tiempo: the time the tape has played and its whole length, in ms. A record counts its gap and
// the bytes sent; a run its gap and the real time since its signal started (never past its length).
void test_play_time_follows_the_tape()
{
    Rig rig(fuji() + chunk("data", 10, {1, 2}) + chunk("fsk ", 20, values({3, 5, 7})));
    TEST_ASSERT_EQUAL_UINT32(43 + 22, rig.player.totalMs());  // 10 + 33.3; 20 + 1.5
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.elapsedMs());
    rig.advance(5000);
    TEST_ASSERT_EQUAL_UINT32(5, rig.player.elapsedMs());  // half the gap
    for (int i = 0; i < 200 && rig.player.segment() == 0; ++i) {
        rig.advance(1000);
    }
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());
    TEST_ASSERT_TRUE(rig.player.elapsedMs() >= 43 && rig.player.elapsedMs() < 43 + 20);
    for (int i = 0; i < 200 && rig.player.phase() == PlayerPhase::Gap; ++i) {
        rig.advance(1000);
    }
    TEST_ASSERT_TRUE(rig.player.elapsedMs() >= 63 && rig.player.elapsedMs() <= 65);
    rig.wave.pending = 0;
    rig.advance(1000);
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_EQUAL_UINT32(65, rig.player.elapsedMs());
}

// A run's time is real time since its signal started, held at its length; a replay goes back to its start.
void test_play_time_of_a_run_and_its_replay()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({100, 100})));
    TEST_ASSERT_EQUAL_UINT32(20, rig.player.totalMs());
    rig.advance(1);  // the signal starts
    rig.advance(5000);
    TEST_ASSERT_EQUAL_UINT32(5, rig.player.elapsedMs());
    rig.advance(30000);
    TEST_ASSERT_EQUAL_UINT32(20, rig.player.elapsedMs());  // the output still plays: never past the run
    rig.motor.motor = false;
    rig.advance(1000);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.elapsedMs());
}

// A full queue loses nothing: refused portions are pushed again, in order.
void test_full_wave_queue_loses_nothing()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({1, 2, 3, 4, 5})));
    rig.wave.capacity = 2;
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(2, rig.wave.pushed.size());
    rig.wave.pending = 0;
    rig.advance(1);
    rig.wave.pending = 0;
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(5, rig.wave.pushed.size());
    for (uint32_t i = 0; i < 5; ++i) {
        TEST_ASSERT_EQUAL_UINT32((i + 1) * 100, rig.wave.pushed[i].ticks);
        TEST_ASSERT_EQUAL((i & 1u) != 0, rig.wave.pushed[i].level);
    }
}

// AC5: MOTOR drops during a run: the signal stops at once (DATA IN idle), the loader
// stops; MOTOR on again: the run's gap, then the whole run again from its start.
void test_motor_drop_in_a_run_stops_and_replays_it()
{
    Rig rig(fuji() + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9}));
    rig.advance(20000);
    TEST_ASSERT_EQUAL_size_t(3, rig.wave.pushed.size());
    rig.motor.motor = false;
    rig.advance(1000);
    TEST_ASSERT_EQUAL_UINT32(1, rig.wave.stops);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::Gap), static_cast<int>(rig.player.phase()));
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
    rig.motor.motor = true;
    rig.advance(1);       // counts nothing
    rig.advance(19999);   // the gap again, one us short
    TEST_ASSERT_EQUAL_size_t(3, rig.wave.pushed.size());
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(6, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(300, rig.wave.pushed[3].ticks);  // from its first value
    TEST_ASSERT_FALSE(rig.wave.pushed[3].level);
}

// MOTOR off while the run waits for its start gate: nothing has played, so nothing is cut;
// the loader keeps loading (as the owner's preload) and nothing is pushed until MOTOR is on.
void test_motor_off_while_waiting_keeps_loading()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(2000, 300)));
    rig.pump = false;
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskWait), static_cast<int>(rig.player.phase()));
    rig.motor.motor = false;
    rig.pump = true;
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(LoaderState::Final), static_cast<int>(rig.loader.state()));
    TEST_ASSERT_EQUAL_size_t(0, rig.wave.pushed.size());
    rig.motor.motor = true;
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(2000, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(0, rig.wave.stops);
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
}

// The loader fails after the signal started (4 failed reads in a row): fail safe, as the
// owner's: the signal stops and the same run plays again from its first value.
void test_loader_failure_mid_run_replays_the_run()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)));
    rig.pump = false;
    for (int i = 0; i < 8; ++i) {
        (void)rig.loader.step();  // header + 7 blocks: 1792 values, gate open
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1792, rig.wave.pushed.size());
    rig.source.fail = true;
    for (int i = 0; i < 4; ++i) {
        (void)rig.loader.step();
    }
    TEST_ASSERT_EQUAL(static_cast<int>(LoaderState::Failed), static_cast<int>(rig.loader.state()));
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.wave.stops);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    rig.source.fail = false;
    rig.pump = true;
    rig.advance(1);  // the loader starts again
    rig.advance(1);  // loaded: the whole run from its first value
    TEST_ASSERT_EQUAL_size_t(1792 + 9000, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(30000, rig.wave.pushed[1792].ticks);
    TEST_ASSERT_FALSE(rig.wave.pushed[1792].level);
}

// After a cut, the player does not restart the loader while its producer has not stopped
// (start() is not thread-safe with step()): the pending stop is still seen by the producer.
void test_restart_waits_for_the_producer_to_stop()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)));
    rig.pump = false;
    for (int i = 0; i < 8; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    rig.motor.motor = false;
    rig.advance(1);  // cut: stop requested, the producer has not run yet
    rig.motor.motor = true;
    rig.advance(1);
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(LoaderState::Loading), static_cast<int>(rig.loader.state()));
    TEST_ASSERT_EQUAL(static_cast<int>(rb::cassette::LoaderStep::Stopped), static_cast<int>(rig.loader.step()));
    rig.pump = true;
    rig.advance(1);  // now the player starts it
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1792 + 9000, rig.wave.pushed.size());
}

// MOTOR drops in the same tick the run finished playing: nothing is replayed.
void test_motor_drop_after_the_run_played_does_not_replay()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({3, 5})) + chunk("data", 0, {7}));
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    rig.wave.pending = 0;
    rig.motor.motor = false;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
    TEST_ASSERT_EQUAL_UINT32(0, rig.wave.stops);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());
}

// Time between a MOTOR-off tick and the next MOTOR-on tick never counts, however long.
void test_time_after_a_motor_off_tick_does_not_count()
{
    Rig rig(fuji() + chunk("data", 500, {7}));
    rig.motor.motor = false;
    rig.advance(10);
    rig.motor.motor = true;
    rig.advance(10000000);  // 10 s with MOTOR off at the start
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::Gap), static_cast<int>(rig.player.phase()));
    rig.advance(499000);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::Gap), static_cast<int>(rig.player.phase()));
    rig.advance(1000);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::Bytes), static_cast<int>(rig.player.phase()));
}

// A run that does not fit the bank stops the tape there: nothing pushed, nothing skipped.
void test_run_too_big_for_the_bank_stops_the_tape()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(600, 9)) + chunk("data", 0, {1}), 512);
    rig.advance(1);
    rig.advance(10 * kByte600);
    TEST_ASSERT_TRUE(rig.player.blocked());
    TEST_ASSERT_EQUAL_size_t(0, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
}

// Rewind during a run stops the signal and starts the tape again.
void test_rewind_during_a_run_stops_the_signal()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({3, 5})));
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(2, rig.wave.pushed.size());
    rig.player.rewind(rig.wave);
    TEST_ASSERT_EQUAL_UINT32(1, rig.wave.stops);
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
    rig.advance(1);  // the loader starts again
    rig.advance(1);  // loaded: plays from the first value
    TEST_ASSERT_EQUAL_size_t(4, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(300, rig.wave.pushed[2].ticks);
}

// ADR-011: playing records and runs allocates nothing.
void test_no_allocation_while_playing()
{
    Rig rig(fuji() + chunk("data", 5, Bytes(50, 0x11)) + chunk("fsk ", 5, repeat(100, 7)) + chunk("data", 0, {1}));
    rig.wave.autoDrain = true;
    rig.wave.pushed.reserve(1000);
    rig.bytes.sent.reserve(1000);
    rig.bytes.bauds.reserve(10);
    const unsigned long before = g_allocations;
    for (int i = 0; i < 200 && !rig.player.atEnd(); ++i) {
        rig.advance(kByte600);
    }
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_EQUAL_UINT32(before, g_allocations);
    int* probe = new int(1);  // positive control
    TEST_ASSERT_EQUAL_UINT32(before + 1, g_allocations);
    delete probe;
}

// AC5 on a real tape: PAL Alien Ambush (records and FSK runs alternate) plays to the end:
// every record byte and every FSK tick of the file, in order, MOTOR on throughout.
void test_real_alien_ambush_plays_to_the_end()
{
    const char* samples = std::getenv("RB_CAS_SAMPLES");
    if (samples == nullptr) {
        TEST_IGNORE_MESSAGE("RB_CAS_SAMPLES not set");
    }
    Bytes file;
    if (!readFile(std::string(samples) + "/PAL_ALIEN_AMBUSH_TURBO_SOFTWARE.cas", file)) {
        TEST_IGNORE_MESSAGE("PAL_ALIEN_AMBUSH_TURBO_SOFTWARE.cas not found");
    }
    Rig rig(file);
    rig.wave.autoDrain = true;
    Bytes expectedBytes;
    uint64_t expectedTicks = 0;
    uint32_t runs = 0;
    for (uint32_t s = 0; s < rig.count; ++s) {
        const CasSegment& seg = g_table[s];
        if (seg.kind == SegmentKind::Data) {
            expectedBytes.insert(expectedBytes.end(), file.begin() + seg.offset, file.begin() + seg.offset + seg.length);
            continue;
        }
        ++runs;
        uint32_t at = seg.offset;
        for (uint8_t c = 0; c < seg.chunks; ++c) {
            const uint16_t length = static_cast<uint16_t>(file[at + 4] | (file[at + 5] << 8));
            expectedTicks += FskWave::sumTicks(Span<const uint8_t>(file.data() + at + 8, length));
            at += 8u + length;
        }
    }
    for (int i = 0; i < 100000 && !rig.player.atEnd(); ++i) {
        rig.advance(100000);
    }
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_EQUAL_size_t(expectedBytes.size(), rig.bytes.sent.size());
    TEST_ASSERT_TRUE(expectedBytes == rig.bytes.sent);
    TEST_ASSERT_EQUAL_UINT64(expectedTicks, rig.wave.ticks());
    std::printf("alien ambush: %u segments, %u fsk runs, %u record bytes, %llu us of fsk, tape %llu s\n",
                static_cast<unsigned>(rig.count), static_cast<unsigned>(runs),
                static_cast<unsigned>(rig.bytes.sent.size()), static_cast<unsigned long long>(expectedTicks),
                static_cast<unsigned long long>(rig.now / 1000000ULL));
}

// ---- parity with the owner's beta (cassette-cas-paridad) ----

// D1. The owner's beta (FujiNet PR #1773, FSKNext::underrun -> CassetteFSKStatus::underrun; PR #1756,
// cassette.cpp: "replay the same run from the same point next call"): a live signal that runs dry
// mid-run is never resumed from the middle. It stops, and the run is played again from its gap.
void test_live_signal_running_dry_mid_run_replays_the_run()
{
    Rig rig(fuji() + chunk("fsk ", 10, repeat(9000, 300)) + chunk("data", 0, {7}));
    rig.wave.live = true;
    rig.pump = false;
    rig.advance(10000);  // the gap
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();  // header + 6 blocks: 1536 values, the gate opens
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskPlay), static_cast<int>(rig.player.phase()));
    rig.wave.pending = 0;  // the RMT played all it had: the loader is behind
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskUnderruns());
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::Gap), static_cast<int>(rig.player.phase()));
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
    TEST_ASSERT_TRUE(rig.wave.stops >= 1);
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());  // nothing more of the broken run
    rig.pump = true;
    rig.advance(9999);  // the gap again, one us short
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());
    rig.advance(1);
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536 + 9000, rig.wave.pushed.size());  // the whole run, from its first value
    TEST_ASSERT_FALSE(rig.wave.pushed[1536].level);
    TEST_ASSERT_EQUAL_UINT32(30000, rig.wave.pushed[1536].ticks);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
}

// D1, the other side: a run whose values were all pushed is complete even if the loader has not said
// Final yet, so the RMT going idle after it is its end, not an underrun.
void test_live_run_pushed_whole_before_final_is_not_an_underrun()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)) + chunk("data", 0, {7}));
    rig.wave.live = true;
    rig.pump = false;
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536, rig.wave.pushed.size());
    while (rig.loader.published() < 9000) {
        (void)rig.loader.step();
    }
    TEST_ASSERT_EQUAL(static_cast<int>(LoaderState::Loading), static_cast<int>(rig.loader.state()));
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(9000, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    rig.wave.pending = 0;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskUnderruns());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
}

// D1 does not apply to outputs that are not real time: discard (kTapeOutput = false) and a queue
// that plays at once are idle all the time, and a loader that is behind is not an underrun there.
void test_idle_output_that_is_not_live_is_never_an_underrun()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)) + chunk("data", 0, {7}));
    rig.wave.autoDrain = true;
    rig.pump = false;
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    rig.advance(1);
    rig.pump = true;
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(9000, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskUnderruns());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
}

// Every portion of every FSK run of a real tape, in tape order, and every record byte.
void expectedFromFile(const Bytes& file, uint32_t count, std::vector<FskPortion>& portions, Bytes& bytes)
{
    for (uint32_t s = 0; s < count; ++s) {
        const CasSegment& seg = g_table[s];
        if (seg.kind == SegmentKind::Data) {
            bytes.insert(bytes.end(), file.begin() + seg.offset, file.begin() + seg.offset + seg.length);
            continue;
        }
        FskWave wave;  // one cursor per run: the level parity counts over the whole run
        uint32_t at = seg.offset;
        for (uint8_t c = 0; c < seg.chunks; ++c) {
            const uint16_t length = static_cast<uint16_t>(file[at + 4] | (file[at + 5] << 8));
            wave.setValues(Span<const uint8_t>(file.data() + at + 8, length));
            FskPortion p;
            while (wave.next(p)) {
                portions.push_back(p);
            }
            at += 8u + length;
        }
    }
}

bool samePortions(const std::vector<FskPortion>& a, std::size_t from, const std::vector<FskPortion>& b)
{
    if (a.size() - from != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < b.size(); ++i) {
        if (a[from + i].level != b[i].level || a[from + i].ticks != b[i].ticks) {
            return false;
        }
    }
    return true;
}

// Real tape, live output that keeps up: International Karate (106 records at 600 and 750 baud, 107 FSK
// runs) plays to its end with every record byte and every FSK portion (level and duration) of the file,
// in order, and no underrun.
void test_real_international_karate_live_plays_every_portion()
{
    const char* samples = std::getenv("RB_CAS_SAMPLES");
    if (samples == nullptr) {
        TEST_IGNORE_MESSAGE("RB_CAS_SAMPLES not set");
    }
    Bytes file;
    if (!readFile(std::string(samples) + "/international_karate.cas", file)) {
        TEST_IGNORE_MESSAGE("international_karate.cas not found");
    }
    Rig rig(file);
    rig.wave.live = true;
    std::vector<FskPortion> expected;
    Bytes expectedBytes;
    expectedFromFile(file, rig.count, expected, expectedBytes);
    for (int i = 0; i < 1000000 && !rig.player.atEnd(); ++i) {
        rig.advance(1000);
        rig.wave.pending = 0;  // the RMT keeps up
    }
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_TRUE(expectedBytes == rig.bytes.sent);
    TEST_ASSERT_TRUE(samePortions(rig.wave.pushed, 0, expected));
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskUnderruns());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
}

// D1 on a real tape: turbo Missile Command (one FSK run of 2 chunks, 111 452 bytes). The RMT runs dry
// once the gate has opened: the run is played again from its first value, and what follows the
// replay is the whole run of the file, portion by portion.
void test_real_missile_command_underrun_replays_the_whole_run()
{
    const char* samples = std::getenv("RB_CAS_SAMPLES");
    if (samples == nullptr) {
        TEST_IGNORE_MESSAGE("RB_CAS_SAMPLES not set");
    }
    Bytes file;
    if (!readFile(std::string(samples) + "/turbo_software_missile_command.cas", file)) {
        TEST_IGNORE_MESSAGE("turbo_software_missile_command.cas not found");
    }
    Rig rig(file);
    rig.wave.live = true;
    std::vector<FskPortion> expected;
    Bytes expectedBytes;
    expectedFromFile(file, rig.count, expected, expectedBytes);
    rig.pump = false;
    rig.advance(static_cast<uint64_t>(g_table[0].gapMs) * 1000u);
    while (rig.player.phase() != PlayerPhase::FskPlay) {
        (void)rig.loader.step();
        rig.advance(1);
    }
    const std::size_t before = rig.wave.pushed.size();
    TEST_ASSERT_TRUE(before > 0 && before < expected.size());
    rig.wave.pending = 0;  // ran dry
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskUnderruns());
    rig.pump = true;
    for (int i = 0; i < 100000 && !rig.player.atEnd(); ++i) {
        rig.advance(1000);
        rig.wave.pending = 0;
    }
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_TRUE(samePortions(rig.wave.pushed, before, expected));
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskUnderruns());
}

// ---- output switch while the tape runs (menu-cinta T9a.3) ----

Bytes counting(uint8_t n)
{
    Bytes out;
    for (uint8_t i = 0; i < n; ++i) {
        out.push_back(i);
    }
    return out;
}

// A switch in the middle of a record: the record goes on from where it is, every byte goes whole to
// exactly one output, in order, and the new output gets the rate before its first byte.
void test_switch_mid_record_splits_no_byte()
{
    Rig rig(fuji() + chunk("data", 0, counting(10)));
    rig.advance(4 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(4, rig.bytes.sent.size());
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave);
    rig.advance(6 * kByte600);
    TEST_ASSERT_TRUE(rig.bytes.sent == counting(4));
    const Bytes tail{4, 5, 6, 7, 8, 9};
    TEST_ASSERT_TRUE(live.sent == tail);
    TEST_ASSERT_EQUAL_UINT32(1, live.bauds.size());
    TEST_ASSERT_EQUAL_UINT32(600, live.bauds[0]);
    TEST_ASSERT_TRUE(rig.player.atEnd());
}

// A send the old output refused is not lost: the same byte goes to the new output, once.
void test_switch_after_a_refused_send_loses_nothing()
{
    Rig rig(fuji() + chunk("data", 0, {9, 8}));
    rig.bytes.failSend = true;
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(0, rig.bytes.sent.size());
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave);
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, live.bauds.size());
    TEST_ASSERT_EQUAL_UINT32(1, live.sent.size());
    TEST_ASSERT_EQUAL_UINT8(9, live.sent[0]);
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(2, live.sent.size());
    TEST_ASSERT_EQUAL_UINT8(8, live.sent[1]);
}

// A run still playing on the old output (queued, not idle) is cut there and played again, whole, from
// its gap on the new one. No allocation.
void test_switch_while_a_run_drains_cuts_it_and_replays_it_whole()
{
    Rig rig(fuji() + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9}));
    rig.advance(20000);
    TEST_ASSERT_EQUAL_size_t(3, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    FakeBytes live;
    FakeWave liveWave;
    liveWave.pushed.reserve(16);  // the fake's own record must not count
    const unsigned long before = g_allocations;
    rig.switchTo(live, liveWave);
    TEST_ASSERT_EQUAL_UINT32(1, rig.wave.stops);  // DATA IN to idle mark on the old output
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::Gap), static_cast<int>(rig.player.phase()));
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
    rig.advance(19999);  // the gap again, one us short
    TEST_ASSERT_EQUAL_size_t(0, liveWave.pushed.size());
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT64(before, g_allocations);
    TEST_ASSERT_EQUAL_size_t(3, liveWave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(300, liveWave.pushed[0].ticks);  // from its first value
    TEST_ASSERT_FALSE(liveWave.pushed[0].level);
    TEST_ASSERT_EQUAL_size_t(3, rig.wave.pushed.size());  // nothing more on the old output
}

// A run cut while its portions are still being pushed (queue full): the held portion never reaches the
// new output; the new output gets the whole run from its first value.
void test_switch_while_a_run_plays_never_gives_half_a_run()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({1, 2, 3, 4, 5})));
    rig.wave.capacity = 2;
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskPlay), static_cast<int>(rig.player.phase()));
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave);
    TEST_ASSERT_EQUAL_UINT32(1, rig.wave.stops);
    rig.advance(1);
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(5, liveWave.pushed.size());
    for (uint32_t i = 0; i < 5; ++i) {
        TEST_ASSERT_EQUAL_UINT32((i + 1) * 100, liveWave.pushed[i].ticks);
    }
    TEST_ASSERT_EQUAL_size_t(2, rig.wave.pushed.size());
}

// A run that already played to its end on the old output is not played again.
void test_switch_after_a_run_played_does_not_replay_it()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({3, 5})) + chunk("data", 0, {7}));
    rig.advance(1);
    rig.wave.pending = 0;  // played
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave);
    rig.advance(1);  // the drain tick: its time does not carry
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(0, rig.wave.stops);
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
    TEST_ASSERT_EQUAL_size_t(0, liveWave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(1, live.sent.size());
    TEST_ASSERT_EQUAL_UINT8(7, live.sent[0]);
}

// A run waiting for its start gate has played nothing: nothing is cut, the loader keeps its work, and
// the whole run goes to the new output once the gate opens.
void test_switch_while_waiting_for_the_gate_cuts_nothing()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)));
    rig.pump = false;
    rig.advance(1000);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskWait), static_cast<int>(rig.player.phase()));
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave);
    TEST_ASSERT_EQUAL_UINT32(0, rig.wave.stops);
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(1536, liveWave.pushed.size());
    TEST_ASSERT_EQUAL_size_t(0, rig.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
}

// ---- nothing lost while DATA IN is not the cassette's (review of PR #102) ----

// The cassette loop as T9a.7 runs it: PlayerOutputs and GatedMotor, the loader pumped every tick.
struct Deck {
    Rig rig;
    FakeBytes live;
    FakeWave liveWave;
    PlayerOutputs outs{rig.bytes, rig.wave};  // the Rig's own outputs stand for discard
    GatedMotor motor{rig.motor, outs};

    explicit Deck(const Bytes& tape, bool withLive = true) : rig(tape)
    {
        if (withLive) {
            outs.setLive(live, liveWave);
        }
    }
    void step(uint64_t us)
    {
        for (int k = 0; k < 100000 && rig.loader.step() == rb::cassette::LoaderStep::Progress; ++k) {
        }
        rig.now += us;
        rig.player.tick(rig.now, motor, outs.bytes(), outs.wave());
    }
};

// A record with no gap, MOTOR on, the take still pending (TakePending): nothing goes to discard and
// the tape does not move. Once the cassette holds DATA IN the whole record goes out, from its first
// byte, at its rate.
void test_a_record_with_no_gap_waits_for_the_take()
{
    Deck d(fuji() + chunk("data", 0, {1, 2, 3}));
    for (int i = 0; i < 20; ++i) {
        d.step(kByte600);  // 20 ticks of TakePending, MOTOR on
    }
    TEST_ASSERT_EQUAL_UINT32(0, d.rig.bytes.sent.size());
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));  // Tape confirmed
    d.step(1);  // the first tick with the tape moving counts nothing
    d.step(3 * kByte600);
    const Bytes all{1, 2, 3};
    TEST_ASSERT_TRUE(d.live.sent == all);
    TEST_ASSERT_EQUAL_UINT32(1, d.live.bauds.size());
    TEST_ASSERT_EQUAL_UINT32(600, d.live.bauds[0]);
    TEST_ASSERT_EQUAL_UINT32(0, d.rig.bytes.sent.size());
}

// A short FSK run that discard would "play" to its end during TakePending (DiscardWaveOut is always
// idle): the run is not lost; the live output gets all of it once the take is confirmed.
void test_a_fsk_run_ending_during_take_pending_is_not_lost()
{
    Deck d(fuji() + chunk("fsk ", 0, values({3, 5, 7})) + chunk("data", 0, {9}));
    for (int i = 0; i < 20; ++i) {
        d.step(kByte600);
    }
    TEST_ASSERT_EQUAL_UINT32(0, d.rig.player.segment());
    TEST_ASSERT_EQUAL_size_t(0, d.rig.wave.pushed.size());
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));
    d.step(1);
    d.step(1);
    TEST_ASSERT_EQUAL_size_t(3, d.liveWave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(300, d.liveWave.pushed[0].ticks);
    TEST_ASSERT_FALSE(d.liveWave.pushed[0].level);
}

// Without live outputs (kTapeOutput = false) nothing changes: the tape moves with MOTOR into discard.
void test_without_live_outputs_the_tape_moves_into_discard()
{
    Deck d(fuji() + chunk("data", 0, {1, 2, 3}), false);
    d.step(3 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(3, d.rig.bytes.sent.size());
}

// Defence in depth, below the gate: a record begun on outputs that did not drive DATA IN is played
// again, whole, from its gap on the new ones.
void test_switch_from_discard_mid_record_replays_the_record()
{
    Rig rig(fuji() + chunk("data", 0, counting(6)));
    rig.advance(2 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(2, rig.bytes.sent.size());
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave, false);
    rig.advance(6 * kByte600);
    TEST_ASSERT_TRUE(live.sent == counting(6));
    TEST_ASSERT_EQUAL_UINT32(1, live.bauds.size());
}

// The same for a run discard "played" to its end: played again, whole, on the new outputs.
void test_switch_from_discard_after_a_run_replays_it()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({3, 5})) + chunk("data", 0, {7}));
    rig.advance(1);
    rig.wave.pending = 0;  // "played" into discard
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    FakeBytes live;
    FakeWave liveWave;
    rig.switchTo(live, liveWave, false);
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.segment());
    rig.advance(1);
    rig.advance(1);
    TEST_ASSERT_EQUAL_size_t(2, liveWave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(300, liveWave.pushed[0].ticks);
}

// PlayerOutputs with the gate: nothing to discard before the take; after a release the tape stops
// (MOTOR still on); taken again, the interrupted record is played again whole. Each byte is whole.
void test_player_outputs_take_release_and_take_again_mid_record()
{
    Deck d(fuji() + chunk("data", 0, counting(6)));
    TEST_ASSERT_FALSE(d.outs.live());
    d.step(2 * kByte600);
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));  // take
    TEST_ASSERT_TRUE(&d.outs.bytes() == &d.live);
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));  // the same choice again changes nothing
    d.step(1);
    d.step(2 * kByte600);
    TEST_ASSERT_TRUE(d.live.sent == counting(2));
    TEST_ASSERT_TRUE(d.outs.select(false, d.rig.player));  // release
    TEST_ASSERT_TRUE(&d.outs.bytes() == &d.rig.bytes);
    TEST_ASSERT_TRUE(&d.outs.wave() == &d.rig.wave);
    d.step(5 * kByte600);
    TEST_ASSERT_EQUAL_UINT32(2, d.live.sent.size());
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));  // taken again
    d.step(1);
    d.step(6 * kByte600);
    const Bytes expected{0, 1, 0, 1, 2, 3, 4, 5};
    TEST_ASSERT_TRUE(d.live.sent == expected);
    TEST_ASSERT_EQUAL_UINT32(2, d.live.bauds.size());
    TEST_ASSERT_EQUAL_UINT32(0, d.rig.bytes.sent.size());
}

// PlayerOutputs tells the player the take comes from discard even when the owner ticks without the
// gate: a record begun in discard is played again, whole, on the live outputs.
void test_player_outputs_take_from_discard_replays_without_the_gate()
{
    Deck d(fuji() + chunk("data", 0, counting(4)));
    d.rig.now += 2 * kByte600;
    d.rig.player.tick(d.rig.now, d.rig.motor, d.outs.bytes(), d.outs.wave());  // no gate: into discard
    TEST_ASSERT_EQUAL_UINT32(2, d.rig.bytes.sent.size());
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));
    d.step(1);
    d.step(4 * kByte600);
    TEST_ASSERT_TRUE(d.live.sent == counting(4));
}

// select(true) without live outputs fails and changes nothing.
void test_player_outputs_without_live_cannot_take()
{
    Deck d(fuji() + chunk("data", 0, {1}), false);
    TEST_ASSERT_FALSE(d.outs.select(true, d.rig.player));
    TEST_ASSERT_FALSE(d.outs.live());
    TEST_ASSERT_TRUE(&d.outs.bytes() == &d.rig.bytes);
}

// Released in the middle of a run on the live outputs: the live signal stops at once, the live output
// gets nothing more, and nothing goes to discard while released.
void test_player_outputs_release_mid_run_stops_the_live_signal()
{
    Deck d(fuji() + chunk("fsk ", 0, values({3, 5, 7})));
    TEST_ASSERT_TRUE(d.outs.select(true, d.rig.player));  // in the gap: nothing to cut
    TEST_ASSERT_EQUAL_UINT32(0, d.rig.wave.stops);
    d.step(1);
    d.step(1);
    TEST_ASSERT_EQUAL_size_t(3, d.liveWave.pushed.size());
    TEST_ASSERT_TRUE(d.outs.select(false, d.rig.player));
    TEST_ASSERT_EQUAL_UINT32(1, d.liveWave.stops);
    for (int i = 0; i < 4; ++i) {
        d.step(1000);
    }
    TEST_ASSERT_EQUAL_size_t(3, d.liveWave.pushed.size());
    TEST_ASSERT_EQUAL_size_t(0, d.rig.wave.pushed.size());
}

// ---- the end of the tape, as TapeProgress publishes it (menu-cinta T9a.4) ----

// A tape of two parts: not ended after the first; at the end of the last, ended only once its bytes
// have left DATA IN.
void test_ended_only_after_the_last_part_and_its_bytes_out()
{
    Rig rig(fuji() + chunk("data", 0, {1}) + chunk("data", 0, {2}));
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));
    rig.bytes.busy = true;  // the last byte still in the UART
    rig.advance(kByte600);
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));
    rig.bytes.busy = false;
    TEST_ASSERT_TRUE(rig.player.ended(rig.bytes, rig.wave));
}

// The last part an FSK run: not ended while its signal still plays.
void test_ended_waits_for_the_last_run_to_play()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({3, 5})));
    rig.advance(1);
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));  // queued, playing
    rig.wave.pending = 0;
    rig.advance(1);
    TEST_ASSERT_TRUE(rig.player.atEnd());
    TEST_ASSERT_TRUE(rig.player.ended(rig.bytes, rig.wave));
    rig.wave.pending = 1;  // a signal still on the RMT
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));
}

// Rewound or ejected: not ended any more.
void test_ended_is_false_again_after_rewind_or_eject()
{
    Rig rig(fuji() + chunk("data", 0, {1}));
    rig.advance(kByte600);
    TEST_ASSERT_TRUE(rig.player.ended(rig.bytes, rig.wave));
    rig.player.rewind(rig.wave);
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));
    rig.advance(1);
    rig.advance(kByte600);
    TEST_ASSERT_TRUE(rig.player.ended(rig.bytes, rig.wave));
    rig.player.unload(rig.wave);
    TEST_ASSERT_FALSE(rig.player.ended(rig.bytes, rig.wave));
}

// ---- issue #126: the cut log observes, one event per replay, with its cause ----

// No false event: runs that play whole, a MOTOR drop after the run played, a live run pushed whole,
// a MOTOR drop while waiting for the gate.
void test_cut_log_stays_empty_when_no_run_is_cut()
{
    Rig rig(fuji() + chunk("fsk ", 10, values({3, 5, 400})) + chunk("data", 0, {7}) + chunk("fsk ", 0, values({3, 5})) +
            chunk("data", 0, {8}));
    rig.advance(10000);
    rig.wave.pending = 0;
    rig.advance(1);
    rig.advance(kByte600);
    TEST_ASSERT_EQUAL_UINT32(2, rig.player.segment());
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    rig.wave.pending = 0;
    rig.motor.motor = false;  // after the run played: nothing to cut
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(3, rig.player.segment());
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskRestarts());
    rig.expectCounts(0, 0, 0, 0, 0);
    TEST_ASSERT_EQUAL_size_t(0, rig.cuts().size());

    Rig live(fuji() + chunk("fsk ", 0, repeat(9000, 300)) + chunk("data", 0, {7}));
    live.wave.live = true;
    live.advance(1);
    live.wave.pending = 0;
    live.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, live.player.segment());
    live.expectCounts(0, 0, 0, 0, 0);
    TEST_ASSERT_EQUAL_size_t(0, live.cuts().size());

    Rig wait(fuji() + chunk("fsk ", 0, repeat(2000, 300)));
    wait.pump = false;
    wait.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskWait), static_cast<int>(wait.player.phase()));
    wait.motor.motor = false;
    wait.advance(1);
    wait.expectCounts(0, 0, 0, 0, 0);
    TEST_ASSERT_EQUAL_size_t(0, wait.cuts().size());
}

void test_motor_drop_mid_run_logs_one_motor_cut_without_allocating()
{
    Rig rig(fuji() + chunk("data", 0, {1}) + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9}));
    rig.advance(kByte600 + 20000);
    rig.advance(1);  // the run's loader started in the gap: its gate opens now
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.segment());
    TEST_ASSERT_EQUAL_size_t(3, rig.wave.pushed.size());
    rig.motor.motor = false;
    const unsigned long before = g_allocations;
    rig.advance(1000);
    TEST_ASSERT_EQUAL_UINT64(before, g_allocations);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());  // the replay itself is unchanged
    TEST_ASSERT_EQUAL_UINT32(0, rig.player.fskUnderruns());
    rig.expectCounts(0, 0, 0, 1, 0);
    const std::vector<FskCutEvent> cuts = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(1, cuts.size());
    TEST_ASSERT_EQUAL(static_cast<int>(FskCutCause::Motor), static_cast<int>(cuts[0].cause));
    TEST_ASSERT_EQUAL_UINT32(1, cuts[0].number);
    TEST_ASSERT_EQUAL_UINT32(static_cast<uint32_t>(rig.now / 1000u), cuts[0].timeMs);
    TEST_ASSERT_EQUAL_UINT32(1, cuts[0].segment);
    TEST_ASSERT_EQUAL_UINT32(g_table[1].offset, cuts[0].offset);
    TEST_ASSERT_EQUAL_UINT32(3, cuts[0].valuesPrepared);
    TEST_ASSERT_EQUAL_UINT32(3, cuts[0].runValues);
}

// D1: the player saw the live output idle mid-run. One cut, Dry, counted once along with fskUnderruns.
void test_live_run_running_dry_logs_one_dry_cut()
{
    Rig rig(fuji() + chunk("fsk ", 10, repeat(9000, 300)) + chunk("data", 0, {7}));
    rig.wave.live = true;
    rig.pump = false;
    rig.advance(10000);
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    rig.wave.pending = 0;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskUnderruns());
    rig.expectCounts(1, 0, 0, 0, 0);
    const std::vector<FskCutEvent> cuts = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(1, cuts.size());
    TEST_ASSERT_EQUAL(static_cast<int>(FskCutCause::Dry), static_cast<int>(cuts[0].cause));
    TEST_ASSERT_EQUAL_UINT32(0, cuts[0].segment);
    TEST_ASSERT_EQUAL_UINT32(1536, cuts[0].valuesPrepared);
    TEST_ASSERT_EQUAL_UINT32(9000, cuts[0].runValues);
}

// The output cut the run itself (WaveOut::cuts() moved): Output, not Dry, though it is idle too.
void test_output_cut_mid_run_logs_output_not_dry()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)) + chunk("data", 0, {7}));
    rig.wave.live = true;
    rig.pump = false;
    for (int i = 0; i < 7; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskPlay), static_cast<int>(rig.player.phase()));
    rig.wave.cutCount = 1;  // the RMT ran dry with more queued late: it cut the run and let go of the pin
    rig.wave.pending = 0;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskUnderruns());
    rig.expectCounts(0, 1, 0, 0, 0);
    const std::vector<FskCutEvent> cuts = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(1, cuts.size());
    TEST_ASSERT_EQUAL(static_cast<int>(FskCutCause::Output), static_cast<int>(cuts[0].cause));
}

// An output cut first seen along with a MOTOR drop is one cut, from the output, never also a MOTOR cut.
void test_motor_drop_after_an_output_cut_is_one_output_cut()
{
    Rig rig(fuji() + chunk("fsk ", 0, values({3, 5, 7})) + chunk("data", 0, {9}));
    rig.wave.live = true;
    rig.advance(1);
    TEST_ASSERT_EQUAL(static_cast<int>(PlayerPhase::FskDrain), static_cast<int>(rig.player.phase()));
    rig.wave.cutCount = 1;
    rig.motor.motor = false;
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    rig.expectCounts(0, 1, 0, 0, 0);
    TEST_ASSERT_EQUAL_size_t(1, rig.cuts().size());
}

void test_loader_failure_mid_run_logs_a_loader_cut()
{
    Rig rig(fuji() + chunk("fsk ", 0, repeat(9000, 300)));
    rig.pump = false;
    for (int i = 0; i < 8; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    rig.source.fail = true;
    for (int i = 0; i < 4; ++i) {
        (void)rig.loader.step();
    }
    rig.advance(1);
    TEST_ASSERT_EQUAL_UINT32(1, rig.player.fskRestarts());
    rig.expectCounts(0, 0, 1, 0, 0);
    const std::vector<FskCutEvent> cuts = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(1, cuts.size());
    TEST_ASSERT_EQUAL(static_cast<int>(FskCutCause::Loader), static_cast<int>(cuts[0].cause));
    TEST_ASSERT_EQUAL_UINT32(1792, cuts[0].valuesPrepared);
}

void test_switch_mid_run_logs_a_switch_cut()
{
    Rig rig(fuji() + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9}));
    rig.advance(20000);
    FakeBytes other;
    FakeWave otherWave;
    rig.switchTo(other, otherWave);
    rig.expectCounts(0, 0, 0, 0, 1);
    const std::vector<FskCutEvent> cuts = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(1, cuts.size());
    TEST_ASSERT_EQUAL(static_cast<int>(FskCutCause::Switch), static_cast<int>(cuts[0].cause));
    TEST_ASSERT_EQUAL_UINT32(20, cuts[0].timeMs);
}

// Numbers follow the cuts; a new load counts from zero again.
void test_cuts_are_numbered_and_load_counts_again()
{
    Rig rig(fuji() + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9}));
    for (uint32_t n = 1; n <= 3; ++n) {
        rig.motor.motor = true;
        rig.advance(1);
        rig.advance(20000);
        rig.motor.motor = false;
        rig.advance(1);
    }
    rig.expectCounts(0, 0, 0, 3, 0);
    const std::vector<FskCutEvent> cuts = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(3, cuts.size());
    for (uint32_t n = 0; n < 3; ++n) {
        TEST_ASSERT_EQUAL_UINT32(n + 1, cuts[n].number);
    }
    rig.player.load(rig.source, Span<const CasSegment>(g_table, rig.count), rig.wave);
    rig.expectCounts(0, 0, 0, 0, 0);
    rig.motor.motor = true;
    rig.advance(1);
    rig.advance(20000);
    rig.motor.motor = false;
    rig.advance(1);
    const std::vector<FskCutEvent> again = rig.cuts();
    TEST_ASSERT_EQUAL_size_t(1, again.size());
    TEST_ASSERT_EQUAL_UINT32(1, again[0].number);
}

// Without a log the player cuts and counts the same, and the log changes nothing that plays.
void test_the_log_changes_nothing_that_plays()
{
    const Bytes tape = fuji() + chunk("fsk ", 20, values({3, 5, 7})) + chunk("data", 0, {9});
    Rig with(tape);
    Rig without(tape);
    without.player.setCutLog(nullptr);
    Rig* rigs[] = {&with, &without};
    for (Rig* r : rigs) {
        r->advance(20000);
        r->motor.motor = false;
        r->advance(1000);
        r->motor.motor = true;
        r->advance(1);
        r->advance(20000);
        r->wave.pending = 0;
        r->advance(1);
        r->advance(kByte600);
    }
    TEST_ASSERT_EQUAL_size_t(with.wave.pushed.size(), without.wave.pushed.size());
    TEST_ASSERT_EQUAL_UINT32(with.wave.stops, without.wave.stops);
    TEST_ASSERT_TRUE(with.bytes.sent == without.bytes.sent);
    TEST_ASSERT_EQUAL_UINT32(with.player.fskRestarts(), without.player.fskRestarts());
    TEST_ASSERT_EQUAL_UINT32(1, without.player.fskCuts(FskCutCause::Motor));
    TEST_ASSERT_EQUAL_size_t(1, with.cuts().size());
    TEST_ASSERT_EQUAL_size_t(0, without.cuts().size());
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_gap_then_rate_then_paced_bytes);
    RUN_TEST(test_rate_change_between_records);
    RUN_TEST(test_motor_off_freezes_a_record_and_resumes);
    RUN_TEST(test_motor_off_freezes_the_gap);
    RUN_TEST(test_end_of_tape_sends_nothing_more);
    RUN_TEST(test_failed_send_does_not_move_the_tape);
    RUN_TEST(test_failed_read_does_not_move_the_tape);
    RUN_TEST(test_sends_are_at_most_512_bytes);
    RUN_TEST(test_pacing_does_not_drift);
    RUN_TEST(test_refused_time_is_not_sent_as_a_burst);
    RUN_TEST(test_clock_going_back_counts_nothing);
    RUN_TEST(test_rewind_restarts_the_tape);
    RUN_TEST(test_fsk_run_plays_after_its_gap);
    RUN_TEST(test_fsk_waits_for_the_start_gate);
    RUN_TEST(test_fsk_follows_the_loader);
    RUN_TEST(test_run_percent_follows_the_values_handed_out);
    RUN_TEST(test_run_percent_starts_again_on_a_replay);
    RUN_TEST(test_run_percent_is_none_on_records);
    RUN_TEST(test_play_time_follows_the_tape);
    RUN_TEST(test_play_time_of_a_run_and_its_replay);
    RUN_TEST(test_run_percent_counts_only_what_the_output_took);
    RUN_TEST(test_full_wave_queue_loses_nothing);
    RUN_TEST(test_motor_drop_in_a_run_stops_and_replays_it);
    RUN_TEST(test_motor_off_while_waiting_keeps_loading);
    RUN_TEST(test_loader_failure_mid_run_replays_the_run);
    RUN_TEST(test_restart_waits_for_the_producer_to_stop);
    RUN_TEST(test_motor_drop_after_the_run_played_does_not_replay);
    RUN_TEST(test_time_after_a_motor_off_tick_does_not_count);
    RUN_TEST(test_run_too_big_for_the_bank_stops_the_tape);
    RUN_TEST(test_rewind_during_a_run_stops_the_signal);
    RUN_TEST(test_no_allocation_while_playing);
    RUN_TEST(test_real_alien_ambush_plays_to_the_end);
    RUN_TEST(test_live_signal_running_dry_mid_run_replays_the_run);
    RUN_TEST(test_live_run_pushed_whole_before_final_is_not_an_underrun);
    RUN_TEST(test_idle_output_that_is_not_live_is_never_an_underrun);
    RUN_TEST(test_real_international_karate_live_plays_every_portion);
    RUN_TEST(test_real_missile_command_underrun_replays_the_whole_run);
    RUN_TEST(test_switch_mid_record_splits_no_byte);
    RUN_TEST(test_switch_after_a_refused_send_loses_nothing);
    RUN_TEST(test_switch_while_a_run_drains_cuts_it_and_replays_it_whole);
    RUN_TEST(test_switch_while_a_run_plays_never_gives_half_a_run);
    RUN_TEST(test_switch_after_a_run_played_does_not_replay_it);
    RUN_TEST(test_switch_while_waiting_for_the_gate_cuts_nothing);
    RUN_TEST(test_a_record_with_no_gap_waits_for_the_take);
    RUN_TEST(test_a_fsk_run_ending_during_take_pending_is_not_lost);
    RUN_TEST(test_without_live_outputs_the_tape_moves_into_discard);
    RUN_TEST(test_switch_from_discard_mid_record_replays_the_record);
    RUN_TEST(test_switch_from_discard_after_a_run_replays_it);
    RUN_TEST(test_player_outputs_take_release_and_take_again_mid_record);
    RUN_TEST(test_player_outputs_take_from_discard_replays_without_the_gate);
    RUN_TEST(test_player_outputs_without_live_cannot_take);
    RUN_TEST(test_player_outputs_release_mid_run_stops_the_live_signal);
    RUN_TEST(test_ended_only_after_the_last_part_and_its_bytes_out);
    RUN_TEST(test_ended_waits_for_the_last_run_to_play);
    RUN_TEST(test_ended_is_false_again_after_rewind_or_eject);
    RUN_TEST(test_cut_log_stays_empty_when_no_run_is_cut);
    RUN_TEST(test_motor_drop_mid_run_logs_one_motor_cut_without_allocating);
    RUN_TEST(test_live_run_running_dry_logs_one_dry_cut);
    RUN_TEST(test_output_cut_mid_run_logs_output_not_dry);
    RUN_TEST(test_motor_drop_after_an_output_cut_is_one_output_cut);
    RUN_TEST(test_loader_failure_mid_run_logs_a_loader_cut);
    RUN_TEST(test_switch_mid_run_logs_a_switch_cut);
    RUN_TEST(test_cuts_are_numbered_and_load_counts_again);
    RUN_TEST(test_the_log_changes_nothing_that_plays);
    return UNITY_END();
}
