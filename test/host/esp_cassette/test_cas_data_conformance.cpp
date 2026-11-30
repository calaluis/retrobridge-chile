// Issue #126, UART conformance of the cassette `data` records (RED tests, out of the normal suite: RB_CONFORMANCE).
// The reference is the behaviour of FujiNet cf3382f lib/device/sio/cassette.cpp, described in our own words (ADR-012
// amendment 2; no code copied): a `baud` header changes the rate at once; a `data` record waits its gap
// (gap x 999 us), then the whole record goes to the UART in writes of up to 256 bytes, each followed by a wait
// until the line is empty. So the bytes of a record leave back to back, and the gap is silence after the line
// emptied.
// The real CassettePlayer drives the real EspDataIn (shared UART2, 2048-byte TX ring) against fake_idf, whose
// line log records when each byte's start bit leaves and how long the byte lasts: what the Atari sees, not what
// send() accepted. A reference sender built from the description above (the oracle) runs on the same model and
// must pass; a mutant of it (1 ms idle after byte 1) must fail.
// Criteria (each record of the tape segments checked):
//   AC1 no idle between bytes 0-1 and 1-2 (the 55 55 sync the Atari measures the rate on).
//   AC2 no idle between any two bytes of a record, the 256-byte write boundaries excluded (AC2b: reported only).
//   AC3 UART idle before a record (end of the previous record's last stop bit to this record's first start bit)
//       within [gap x 999 us - 1 ms, gap + FSK + extra gaps + longest turn + 2 ms]. On the hardware the RMT plays the
//       FSK runs on DATA IN inside that UART idle; here play_all() is instant, so the idle holds no FSK time. The
//       TC6 table splits it: the player's tail after the line emptied, FSK segments, its gap, the byte budget and
//       the queue; the tape's gap and FSK durations and the turn-granular time the RMT held the pin beside it.
//   AC4 the UART line is empty whenever the RMT has the pin.
//   AC5 every byte on the line, in order, with the duration of its record's rate.
//   AC6 the scheduling regime the others must hold under: turn jitter <= 3 ms, stalls <= 100 ms.
//   AC7 the oracle passes AC1-AC5 and the mutant fails AC1.
// Compatibility conclusions come only from the original tape (international_karate.cas, the
// REAL tests, requested with RB_CAS_KARATE=<path>: a missing file or another SHA-256 fails, unset is ignored; the
// commercial file stays outside Git and the artefacts); the synthetic copy of segments 1-14 (SIM tests) only checks the simulator and the oracle.
// What it cannot prove: the RMT's timing (play_all() is instant), the real IDF, electrical levels, or what the
// 65XE does with an idle: any difference measured here is the simulator's, not yet the hardware's.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <new>
#include <random>
#include <string>
#include <utility>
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
#include "rb/menu/sha256.hpp"
#include "unity.h"

using rb::cassette::ByteOut;
using rb::cassette::CasIndex;
using rb::cassette::CasIndexResult;
using rb::cassette::CasSegment;
using rb::cassette::CassettePlayer;
using rb::cassette::CasStatus;
using rb::cassette::FskLoader;
using rb::cassette::LoaderStep;
using rb::cassette::MemoryTapeSource;
using rb::cassette::MotorIn;
using rb::cassette::SegmentKind;
using rb::core::Span;
using rb::esp::EspDataIn;

namespace {

using Bytes = std::vector<uint8_t>;

constexpr int kRing = 2048;      // the disk's UART2 TX ring
constexpr int kDataInPin = 21;   // FN32ROV-1.3: DATA IN
constexpr int kDataOutPin = 33;  // FN32ROV-1.3: DATA OUT
constexpr int64_t kTurnUs = 2000;  // cas_loop period (kLoopPeriod)
constexpr std::size_t kMaxSegments = 1024;  // as CassetteService::kSegments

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

Bytes fsk(std::size_t values)
{
    Bytes out;
    for (std::size_t i = 0; i < values; ++i) {
        out.push_back(100);  // 10 ms each (units of 100 us)
        out.push_back(0);
    }
    return chunk("fsk ", 0, out);
}

// A boot-style record: the 55 55 sync, the type byte, then a pattern that never repeats within 256 bytes.
Bytes record(uint8_t type, std::size_t length, uint8_t seed)
{
    Bytes r{0x55, 0x55, type};
    while (r.size() < length) {
        r.push_back(static_cast<uint8_t>(r.size() * 37u + seed * 11u));
    }
    return r;
}

// Segments 1-14 of international_karate.cas, as the bench run met them: headers, gaps, lengths and rates are
// the tape's; the record bytes are generated (sync and type bytes as the tape's).
Bytes karateHead()
{
    return chunk("FUJI", 0, {}) + fsk(1) + chunk("baud", 600, {}) +
           chunk("data", 19475, record(0xFC, 132, 1)) + fsk(3) +   // segments 1-3
           chunk("data", 238, record(0xFC, 132, 2)) + fsk(3) +     // 4-5
           chunk("data", 253, record(0xFA, 132, 3)) + fsk(3) +     // 6-7
           chunk("data", 238, record(0xFE, 132, 4)) + fsk(9) +     // 8-9
           chunk("baud", 750, {}) + chunk("data", 503, record(0x00, 844, 5)) + fsk(3) +  // 10-11
           chunk("data", 329, record(0x00, 28, 6)) + fsk(10) +     // 12-13
           chunk("data", 343, record(0x00, 257, 7));               // 14
}

class FakeMotor final : public MotorIn {
public:
    bool on() const override { return true; }
};

// The player's ByteOut, wrapping the real EspDataIn: counts what each segment got accepted and, for TC4,
// refuses send() for a model-time window once a segment has had `refuseAt` bytes accepted.
class GateOut final : public ByteOut {
public:
    explicit GateOut(EspDataIn& in) : in_(in) {}
    uint32_t segment = UINT32_MAX;
    uint32_t sentInSegment = 0;
    int refuseSegment = -1;
    uint32_t refuseAt = 1;
    int64_t refuseUs = 0;
    int64_t refuseFrom = -1;
    uint32_t refusals = 0;
    std::vector<int64_t>* acceptUs = nullptr;  // per segment: when its first byte was accepted

    bool setBaud(uint32_t baud) override { return in_.setBaud(baud); }
    bool send(Span<const uint8_t> bytes) override
    {
        const int64_t now = fake_idf::state().nowUs;
        if (static_cast<int>(segment) == refuseSegment && sentInSegment >= refuseAt) {
            if (refuseFrom < 0) {
                refuseFrom = now;
            }
            if (now < refuseFrom + refuseUs) {
                ++refusals;
                return false;
            }
        }
        if (!in_.send(bytes)) {
            return false;
        }
        if (sentInSegment == 0 && acceptUs != nullptr && segment < acceptUs->size()) {
            (*acceptUs)[segment] = now;
        }
        sentInSegment += static_cast<uint32_t>(bytes.size());
        return true;
    }
    bool drained() const override { return in_.drained(); }
    bool paced() const override { return in_.paced(); }  // the wrapped line decides, as the player sees it

private:
    EspDataIn& in_;
};

// How the turns come: cas_loop every 2 ms, jitter, one stall (AC6 bounds them).
struct Plan {
    uint32_t jitterUs = 0;   // each turn lasts 2 ms +- jitter/2
    uint32_t seed = 1;
    int stallSegment = -1;   // 0-based segment index
    uint32_t stallAtByte = 0;
    int64_t stallUs = 0;
    int refuseSegment = -1;
    uint32_t refuseAtByte = 1;
    int64_t refuseUs = 0;
    uint32_t lastSegment = UINT32_MAX;  // stop after this segment (0-based)
};

struct Run {
    Bytes file;
    CasSegment table[kMaxSegments];
    uint32_t count = 0;
    std::vector<int64_t> ac4;  // model times the RMT had the pin with bytes still on the UART
    int64_t maxTurnUs = 0;  // the longest regular turn (stall excluded): AC3's allowance
    int64_t stallUs = 0;    // the stall that happened, if any
    uint32_t refusals = 0;
    // Per segment, model time of the turn (after tick and pump) where it was first seen (-1: never): the player
    // in it, in its Bytes phase, its first byte accepted, the RMT holding the pin and letting it go.
    std::vector<int64_t> enterUs;
    std::vector<int64_t> bytesUs;
    std::vector<int64_t> acceptUs;
    std::vector<int64_t> rmtFromUs;
    std::vector<int64_t> rmtToUs;
};

alignas(EspDataIn) unsigned char g_storage[sizeof(EspDataIn)];
uint8_t g_bank[64 * 1024];

// Issue #126: RB_RMT_REALTIME=1 plays FSK runs in model time (fake_idf rmtRealTime): the player spends W, the
// run's length, as the oracle does. Unset: the RMT plays a run at once (play_all), as before.
bool rmtRealTime()
{
    const char* v = std::getenv("RB_RMT_REALTIME");
    return v != nullptr && v[0] == '1';
}

EspDataIn* setupLine()
{
    fake_idf::reset();
    auto& s = fake_idf::state();
    s.txModel = true;
    s.rmtRealTime = rmtRealTime();
    s.txWaitIdleOnly = true;  // ESP-IDF 6.1 uart_wait_tx_done()
    s.uartBaud = 19200;
    TEST_ASSERT_EQUAL(ESP_OK, uart_driver_install(UART_NUM_2, 1024, kRing, 0, nullptr, 0));
    TEST_ASSERT_EQUAL(ESP_OK, uart_set_pin(UART_NUM_2, kDataInPin, kDataOutPin, UART_PIN_NO_CHANGE,
                                           UART_PIN_NO_CHANGE));
    auto* dataIn = new (g_storage) EspDataIn();
    TEST_ASSERT_TRUE(dataIn->attachShared(granted(), static_cast<std::size_t>(kRing)));
    (void)dataIn->setBaud(600);
    s.txLineLog = true;
    return dataIn;
}

void index(Run& run)
{
    MemoryTapeSource source{Span<const uint8_t>(run.file.data(), run.file.size())};
    const CasIndexResult result = CasIndex::build(source, Span<CasSegment>(run.table, kMaxSegments));
    TEST_ASSERT_EQUAL(static_cast<int>(CasStatus::Ok), static_cast<int>(result.status));
    run.count = result.count;
}

// The real CassettePlayer and EspDataIn, in CassetteTick's order (player.tick(), then pump()).
void runPlayer(Run& run, const Plan& plan)
{
    EspDataIn* dataIn = setupLine();
    index(run);
    auto& s = fake_idf::state();
    MemoryTapeSource source{Span<const uint8_t>(run.file.data(), run.file.size())};
    FskLoader loader;
    loader.bind(Span<uint8_t>(g_bank, sizeof g_bank));
    CassettePlayer player{loader};
    FakeMotor motor;
    GateOut gate{*dataIn};
    gate.refuseSegment = plan.refuseSegment;
    gate.refuseAt = plan.refuseAtByte;
    gate.refuseUs = plan.refuseUs;
    for (auto* v : {&run.enterUs, &run.bytesUs, &run.acceptUs, &run.rmtFromUs, &run.rmtToUs}) {
        v->assign(run.count, -1);
    }
    gate.acceptUs = &run.acceptUs;
    int64_t pinSegment = -1;
    player.load(source, Span<const CasSegment>(run.table, run.count), *dataIn);
    std::mt19937 rng(plan.seed);
    bool stalled = false;
    const int64_t cap = s.nowUs + 3600LL * 1000000LL;  // the longest original tape plays ~20 min
    while (!player.atEnd() && player.segment() <= plan.lastSegment && s.nowUs < cap) {
        if (player.segment() != gate.segment) {
            gate.segment = player.segment();
            gate.sentInSegment = 0;
        }
        int64_t dt = kTurnUs;
        if (plan.jitterUs > 0) {
            dt = kTurnUs - plan.jitterUs / 2 + static_cast<int64_t>(rng() % (plan.jitterUs + 1));
        }
        if (!stalled && static_cast<int>(gate.segment) == plan.stallSegment && gate.sentInSegment >= plan.stallAtByte) {
            dt = plan.stallUs;
            stalled = true;
            run.stallUs = dt;
        } else {
            run.maxTurnUs = std::max(run.maxTurnUs, dt);
        }
        fake_idf::tx_advance(dt);
        while (loader.step() == LoaderStep::Progress) {
        }
        player.tick(static_cast<uint64_t>(s.nowUs), motor, gate, *dataIn);
        dataIn->pump();
        const uint32_t seg = player.segment();
        if (seg < run.count) {
            if (run.enterUs[seg] < 0) {
                run.enterUs[seg] = s.nowUs;
            }
            if (player.phase() == rb::cassette::PlayerPhase::Bytes && run.bytesUs[seg] < 0) {
                run.bytesUs[seg] = s.nowUs;
            }
        }
        if (dataIn->fskActive()) {
            if (pinSegment < 0 && seg < run.count) {
                pinSegment = seg;
                run.rmtFromUs[seg] = s.nowUs;
            }
            if (!fake_idf::tx_empty()) {
                run.ac4.push_back(s.nowUs);
            }
            if (!s.rmtRealTime) {
                (void)fake_idf::play_all();
            }
        } else if (pinSegment >= 0) {
            run.rmtToUs[static_cast<std::size_t>(pinSegment)] = s.nowUs;
            pinSegment = -1;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(s.nowUs < cap, "the player did not reach the end in 3600 s of model time");
    while (!fake_idf::tx_empty()) {
        fake_idf::tx_advance(1000);
    }
    run.refusals = gate.refusals;
}

int64_t fskUs(const Bytes& file, const CasSegment& seg)
{
    int64_t us = 0;
    std::size_t at = seg.offset;
    for (unsigned c = 0; c < seg.chunks && at + 8 <= file.size(); ++c) {
        const std::size_t len = file[at + 4] | (file[at + 5] << 8);
        for (std::size_t i = 0; i + 1 < len && at + 8 + i + 1 < file.size(); i += 2) {
            us += (file[at + 8 + i] | (file[at + 9 + i] << 8)) * 100;
        }
        at += 8 + len;
    }
    return us;
}

// flushOutput(): waits until the line is empty, and not a microsecond longer.
void flushLine()
{
    auto& s = fake_idf::state();
    fake_idf::tx_hardware_now();
    while (!fake_idf::tx_empty()) {
        fake_idf::tx_advance(s.txShiftLeftUs > 0 ? s.txShiftLeftUs : 1);
    }
}

// The reference sender (oracle) from the description of FujiNet cf3382f; `mutant`: 1 ms idle after byte 1.
void runOracle(Run& run, bool mutant, uint32_t lastSegment = UINT32_MAX)
{
    (void)setupLine();
    index(run);
    auto& s = fake_idf::state();
    for (uint32_t k = 0; k < run.count && k <= lastSegment; ++k) {
        const CasSegment& seg = run.table[k];
        if (seg.kind == SegmentKind::Fsk) {
            fake_idf::tx_advance(static_cast<int64_t>(seg.gapMs) * 999 + fskUs(run.file, seg));
            continue;
        }
        if (static_cast<uint32_t>(s.uartBaud) != seg.baud) {
            TEST_ASSERT_EQUAL(ESP_OK, uart_set_baudrate(UART_NUM_2, seg.baud));
        }
        fake_idf::tx_advance(static_cast<int64_t>(seg.gapMs) * 999);
        const uint8_t* bytes = run.file.data() + seg.offset;
        uint32_t done = 0;
        if (mutant && seg.length > 2) {
            (void)uart_write_bytes(UART_NUM_2, bytes, 2);
            flushLine();
            fake_idf::tx_advance(1000);
            done = 2;
        }
        while (done < seg.length) {
            const uint32_t n = std::min<uint32_t>(256, seg.length - done);
            (void)uart_write_bytes(UART_NUM_2, bytes + done, n);
            flushLine();
            done += n;
        }
    }
    run.maxTurnUs = 0;
}

struct Rec {
    uint32_t segment;   // 0-based
    uint32_t first;     // index in the line log
    uint32_t length;
    uint32_t baud;
    uint32_t gapMs;
    int64_t betweenUs;  // FSK and gap-only records since the previous record
    bool hasPrevious;
};

std::vector<Rec> records(const Run& run, uint32_t lastSegment)
{
    std::vector<Rec> out;
    uint32_t first = 0;
    int64_t between = 0;
    for (uint32_t k = 0; k < run.count && k <= lastSegment; ++k) {
        const CasSegment& seg = run.table[k];
        if (seg.kind == SegmentKind::Fsk) {
            between += static_cast<int64_t>(seg.gapMs) * 1000 + fskUs(run.file, seg);
            continue;
        }
        if (seg.length == 0) {
            between += static_cast<int64_t>(seg.gapMs) * 1000;
            continue;
        }
        out.push_back(Rec{k, first, seg.length, seg.baud, seg.gapMs, between, !out.empty()});
        first += seg.length;
        between = 0;
    }
    return out;
}

struct Meas {
    int64_t sync01 = -1;
    int64_t sync12 = -1;
    int64_t innerMax = 0;
    uint32_t innerAt = 0;
    uint32_t innerIdles = 0;   // inner byte pairs with any idle
    std::vector<std::pair<uint32_t, int64_t>> boundary;  // byte j (j % 256 == 0) and the idle before it
    int64_t silence = -1;
    int64_t lo = 0;
    int64_t hi = 0;
    bool silenceOk = true;
    bool contentOk = true;
};

int64_t idleBefore(const std::vector<fake_idf::State::LineByte>& line, uint32_t i)
{
    return line[i].startUs - (line[i - 1].startUs + line[i - 1].durUs);
}

Meas measure(const Run& run, const Rec& r, int64_t maxTurnUs)
{
    const auto& s = fake_idf::state();
    const auto& line = s.txLine;
    Meas m;
    if (r.first + r.length > line.size() || line.size() != s.written.size()) {
        m.contentOk = false;
        return m;
    }
    const int64_t byteUs = (10LL * 1000000LL + r.baud - 1) / r.baud;
    for (uint32_t j = 0; j < r.length; ++j) {
        const uint32_t i = r.first + j;
        if (s.written[i] != run.file[run.table[r.segment].offset + j] || line[i].durUs != byteUs) {
            m.contentOk = false;
        }
        if (j == 0) {
            continue;
        }
        const int64_t idle = idleBefore(line, i);
        if (j == 1) {
            m.sync01 = idle;
        } else if (j == 2) {
            m.sync12 = idle;
        }
        if (j % 256 == 0) {
            m.boundary.emplace_back(j, idle);
        } else if (idle > 0) {
            ++m.innerIdles;
            if (idle > m.innerMax) {
                m.innerMax = idle;
                m.innerAt = j;
            }
        }
    }
    if (r.hasPrevious) {
        m.silence = idleBefore(line, r.first);
        m.lo = static_cast<int64_t>(r.gapMs) * 999 - 1000;
        m.hi = static_cast<int64_t>(r.gapMs) * 1000 + r.betweenUs + maxTurnUs + 2000;
        m.silenceOk = m.silence >= m.lo && m.silence <= m.hi;
    }
    return m;
}

struct Counts {
    uint32_t records = 0;
    uint32_t ac1 = 0;
    uint32_t ac2 = 0;
    uint32_t ac3 = 0;
    uint32_t ac5 = 0;
    uint32_t long3 = 0;        // records of 3 bytes or more: they have both pairs 0-1 and 1-2
    uint32_t shortRecs = 0;    // records of 1 or 2 bytes
    uint32_t shortFailed = 0;  // short records failing a check they have (AC1 pair 0-1, AC2, AC3, AC5)
};

// Prints one row a record and returns the criteria that failed, e.g. "AC1[seg 2,4] AC2[seg 2]".
std::string judge(const char* label, const Run& run, uint32_t lastSegment, uint32_t minBaud = 0,
                  uint32_t maxBaud = UINT32_MAX, Counts* counts = nullptr)
{
    Counts c;
    const auto& s = fake_idf::state();
    std::printf("\n[%s] line bytes %zu, written %zu, longest turn %lld us, stall %lld us, refusals %u, "
                "AC4 violations %zu\n",
                label, s.txLine.size(), s.written.size(), static_cast<long long>(run.maxTurnUs),
                static_cast<long long>(run.stallUs), run.refusals, run.ac4.size());
    {
        // The tape's FSK segments; with rmtRealTime, the RMT runs, their length and the faults the model can see.
        unsigned underruns = 0;
        unsigned aborted = 0;
        int64_t played = 0;
        for (const auto& r : s.rmtRuns) {
            underruns += r.underrun ? 1 : 0;
            aborted += r.aborted ? 1 : 0;
            played += r.endUs >= 0 ? r.endUs - r.startUs : 0;
        }
        // The tape's FSK is summed over the runs the player went past (the next segment entered, or the tape's last
        // segment entered): the player may play beyond `lastSegment`, the judged range (SIM TC1 plays kHead and
        // judges kBoot), and stops as soon as it enters the segment after its plan. The list names every FSK segment.
        int64_t tapeFsk = 0;
        std::string fskSegs;
        for (uint32_t k = 0; k < run.count; ++k) {
            if (run.table[k].kind == rb::cassette::SegmentKind::Fsk) {
                const bool timeline = run.enterUs.size() == run.count;  // the oracle has none
                const bool past = timeline && (k + 1 < run.count ? run.enterUs[k + 1] >= 0 : run.enterUs[k] >= 0);
                if (past) {
                    tapeFsk += fskUs(run.file, run.table[k]);
                }
                fskSegs += std::to_string(k + 1) + ",";
            }
        }
        std::printf("  rmt realtime %s, runs %zu, played %lld us, tape fsk %lld us, underruns %u, aborted %u, "
                    "transmit with UART busy %u, UART bytes during a run %u; fsk segs %s\n",
                    s.rmtRealTime ? "on" : "off", s.rmtRuns.size(), static_cast<long long>(played),
                    static_cast<long long>(tapeFsk), underruns, aborted, s.rmtTransmitWithUartBusy, s.uartByteDuringRmt, fskSegs.empty() ? "-" : fskSegs.c_str());
    }
    std::printf("  seg baud  len   gap | idle0-1 idle1-2 | inner max@byte (pairs) | 256-boundary idles | "
                "silence [lo..hi] us | content\n");
    std::string ac1, ac2, ac3, ac5;
    for (const Rec& r : records(run, lastSegment)) {
        if (r.baud < minBaud || r.baud > maxBaud) {
            continue;
        }
        const Meas m = measure(run, r, run.maxTurnUs);
        std::string bounds;
        for (const auto& b : m.boundary) {
            bounds += std::to_string(b.first) + ":" + std::to_string(b.second) + " ";
        }
        if (bounds.empty()) {
            bounds = "-";
        }
        std::printf("  %3u %4u %4u %5u | %7lld %7lld | %6lld@%-4u (%u) | %s | %lld [%lld..%lld] | %s\n",
                    r.segment + 1, r.baud, r.length, r.gapMs, static_cast<long long>(m.sync01),
                    static_cast<long long>(m.sync12), static_cast<long long>(m.innerMax), m.innerAt, m.innerIdles,
                    bounds.c_str(), static_cast<long long>(m.silence), static_cast<long long>(m.lo),
                    static_cast<long long>(m.hi), m.contentOk ? "ok" : "BAD");
        const std::string seg = std::to_string(r.segment + 1) + " ";
        ++c.records;
        if (r.length >= 3) {
            ++c.long3;
        } else {
            ++c.shortRecs;
            const bool pair01 = r.length > 1 && m.sync01 != 0;
            c.shortFailed += (pair01 || m.innerMax != 0 || !m.silenceOk || !m.contentOk) ? 1 : 0;
        }
        if ((r.length > 1 && m.sync01 != 0) || (r.length > 2 && m.sync12 != 0)) {
            ac1 += seg;
            ++c.ac1;
        }
        if (m.innerMax != 0) {
            ac2 += seg;
            ++c.ac2;
        }
        if (!m.silenceOk) {
            ac3 += seg;
            ++c.ac3;
        }
        if (!m.contentOk) {
            ac5 += seg;
            ++c.ac5;
        }
    }
    if (counts != nullptr) {
        *counts = c;
    }
    std::string failed;
    const auto add = [&failed](const char* ac, const std::string& segs) {
        if (!segs.empty()) {
            failed += std::string(ac) + "[seg " + segs.substr(0, segs.size() - 1) + "] ";
        }
    };
    add("AC1", ac1);
    add("AC2", ac2);
    add("AC3", ac3);
    if (!run.ac4.empty()) {
        failed += "AC4 ";
    }
    add("AC5", ac5);
    std::printf("  -> %u records; failing AC1 %u, AC2 %u, AC3 %u, AC5 %u; %s\n", c.records, c.ac1, c.ac2, c.ac3, c.ac5,
                failed.empty() ? "AC1-AC5 hold" : failed.c_str());
    return failed;
}

int64_t since(int64_t to, int64_t from) { return to < 0 || from < 0 ? -1 : to - from; }

// H2: what the UART idle before each record is made of, from the player's timeline (turn-granular: 2 ms):
//   idle = tail (line empty -> player leaves the previous record) + fsk (FSK segments in the player)
//        + gap (in the record, before its Bytes phase) + budget (Bytes phase -> first byte accepted)
//        + queue (accepted -> its start bit on the line).
// Beside it, the tape's reference: gap x 999 us, the FSK duration of its values, and the time the RMT held the pin
// in the simulator (play_all() is instant: this is turn granularity, not FSK on the line).
void transitions(const char* label, const Run& run, uint32_t lastSegment)
{
    const auto& line = fake_idf::state().txLine;
    std::printf("\n[%s: UART idle before each record, us]\n", label);
    std::printf("  seg  idle   = tail    fsk     gap     budget  queue  | ref gap*999 fsk(tape) rmt-pin(sim) | excess\n");
    const std::vector<Rec> recs = records(run, lastSegment);
    for (std::size_t n = 1; n < recs.size(); ++n) {
        const Rec& prev = recs[n - 1];
        const Rec& r = recs[n];
        if (r.first + r.length > line.size()) {
            break;
        }
        const uint32_t last = prev.first + prev.length - 1;
        const int64_t lineEnd = line[last].startUs + line[last].durUs;
        const int64_t lineStart = line[r.first].startUs;
        const int64_t left = run.enterUs[prev.segment + 1];
        int64_t fskTape = 0;
        int64_t rmtPin = 0;
        for (uint32_t k = prev.segment + 1; k < r.segment; ++k) {
            if (run.table[k].kind == SegmentKind::Fsk) {
                fskTape += fskUs(run.file, run.table[k]);
                rmtPin += std::max<int64_t>(0, since(run.rmtToUs[k], run.rmtFromUs[k]));
            }
        }
        const int64_t idle = lineStart - lineEnd;
        const int64_t ref = static_cast<int64_t>(r.gapMs) * 999;
        std::printf("  %3u %7lld = %7lld %7lld %7lld %7lld %6lld | %7lld %7lld %7lld | %7lld\n",
                    static_cast<unsigned>(r.segment + 1), static_cast<long long>(idle),
                    static_cast<long long>(since(left, lineEnd)),
                    static_cast<long long>(since(run.enterUs[r.segment], left)),
                    static_cast<long long>(since(run.bytesUs[r.segment], run.enterUs[r.segment])),
                    static_cast<long long>(since(run.acceptUs[r.segment], run.bytesUs[r.segment])),
                    static_cast<long long>(since(lineStart, run.acceptUs[r.segment])), static_cast<long long>(ref),
                    static_cast<long long>(fskTape), static_cast<long long>(rmtPin),
                    static_cast<long long>(idle - ref - fskTape));
    }
}

void assertHolds(const std::string& failed)
{
    if (!failed.empty()) {
        TEST_FAIL_MESSAGE(failed.c_str());
    }
}

constexpr uint32_t kBoot = 7;    // segments 1-8 (0-based 0..7): the 600-baud boot records
constexpr uint32_t kHead = 13;   // segments 1-14
constexpr uint32_t kWhole = UINT32_MAX;
constexpr int kSeg2 = 1;         // the first boot record (0-based)

// H1: the original international_karate.cas (commercial: never in Git or in an artefact), pinned by its SHA-256.
// RB_CAS_KARATE=<path> requests the REAL tests: then a missing file or another SHA-256 fails them. Unset: ignored.
constexpr const char* kKarateSha256 = "58ee0da3c158a9ed70e3614e80b7a913c93d5554fb59c72eb95744339c86bf80";

enum class Tape { NotRequested, Ok, Missing, OtherSha };

Tape realTape(Bytes& file, std::string& sha)
{
    const char* path = std::getenv("RB_CAS_KARATE");
    if (path == nullptr || *path == '\0') {
        return Tape::NotRequested;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return Tape::Missing;
    }
    file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    sha = rb::host::toHex(rb::host::sha256(Span<const uint8_t>(file.data(), file.size()))).data();
    return sha == kKarateSha256 ? Tape::Ok : Tape::OtherSha;
}

#define REAL_TAPE(file)                                                                                  \
    Bytes file;                                                                                          \
    {                                                                                                    \
        std::string sha;                                                                                 \
        switch (realTape(file, sha)) {                                                                   \
            case Tape::NotRequested:                                                                     \
                TEST_IGNORE_MESSAGE("REAL not requested: set RB_CAS_KARATE to international_karate.cas"); \
                break;                                                                                   \
            case Tape::Missing:                                                                          \
                TEST_FAIL_MESSAGE("RB_CAS_KARATE: the file cannot be read");                             \
                break;                                                                                   \
            case Tape::OtherSha:                                                                         \
                TEST_FAIL_MESSAGE(("RB_CAS_KARATE: SHA-256 " + sha + ", expected " + kKarateSha256).c_str()); \
                break;                                                                                   \
            case Tape::Ok:                                                                               \
                break;                                                                                   \
        }                                                                                                \
    }

std::string withLabel(const std::string& label, const std::string& failed)
{
    return failed.empty() ? std::string() : "{" + label + ": " + failed + "} ";
}

// TC7 / AC7: the oracle holds AC1-AC5 on every record; its mutant fails AC1 on every record, and only by the
// 1 ms it adds (AC3 and AC5 still hold), so the criteria see that idle and nothing else.
void caseTc7(const Bytes& file, uint32_t last, uint32_t expectedRecords, const char* tag)
{
    Run oracle;
    oracle.file = file;
    runOracle(oracle, false, last);
    Counts good;
    const std::string goodFailed = judge((std::string(tag) + " TC7 oracle").c_str(), oracle, last, 0, UINT32_MAX, &good);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(expectedRecords, good.records, "records judged (oracle)");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("", goodFailed.c_str(), "the oracle must hold AC1-AC5");
    Run mutant;
    mutant.file = file;
    runOracle(mutant, true, last);
    Counts bad;
    (void)judge((std::string(tag) + " TC7 mutant (1 ms idle after byte 1)").c_str(), mutant, last, 0, UINT32_MAX, &bad);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(expectedRecords, bad.records, "records judged (mutant)");
    // The mutant's idle sits between bytes 1 and 2: every record that has that pair (3 bytes or more) must fail
    // AC1. A record of 1 or 2 bytes has no such pair, so the mutant cannot show there; those records must still
    // pass every check they have (pair 0-1, AC2, AC3, AC5: content and byte duration), with the oracle and the
    // mutant alike.
    std::printf("  TC7 records: %u of 3 bytes or more, %u of 1-2 bytes\n", bad.long3, bad.shortRecs);
    TEST_ASSERT_TRUE_MESSAGE(bad.long3 > 0, "no record of 3 bytes or more: the mutant cannot be judged");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(bad.long3, bad.ac1, "the mutant must fail AC1 on every record of 3+ bytes");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, good.shortFailed, "a record of 1-2 bytes failed a check (oracle)");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, bad.shortFailed, "a record of 1-2 bytes failed a check (mutant)");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, bad.ac3, "the mutant must not move the gaps (AC3)");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, bad.ac5, "the mutant must not change the bytes (AC5)");
}

// TC1: exact 2 ms turns.
std::string caseTc1(const Bytes& file, uint32_t play, uint32_t judgeLast, const char* label)
{
    Run run;
    run.file = file;
    Plan plan;
    plan.lastSegment = play;
    runPlayer(run, plan);
    return judge(label, run, judgeLast);
}

// TC2: turn jitter 0.5, 1 and 3 ms, seeds 1-5; the boot records.
std::string caseTc2(const Bytes& file, const char* tag, uint32_t boot = kBoot)
{
    std::string all;
    for (const uint32_t jitter : {500u, 1000u, 3000u}) {
        for (uint32_t seed = 1; seed <= 5; ++seed) {
            Run run;
            run.file = file;
            Plan plan;
            plan.jitterUs = jitter;
            plan.seed = seed;
            plan.lastSegment = boot;
            runPlayer(run, plan);
            const std::string label =
                std::string(tag) + " TC2 jitter " + std::to_string(jitter) + " us seed " + std::to_string(seed);
            all += withLabel(label, judge(label.c_str(), run, boot));
        }
    }
    return all;
}

// TC3: one stall of 5, 20 or 100 ms once the target record (segment 2) has had 1 or 66 bytes accepted.
std::string caseTc3(const Bytes& file, const char* tag, int target = kSeg2, uint32_t boot = kBoot)
{
    std::string all;
    for (const int64_t stall : {5000LL, 20000LL, 100000LL}) {
        for (const uint32_t at : {1u, 66u}) {
            Run run;
            run.file = file;
            Plan plan;
            plan.stallSegment = target;
            plan.stallAtByte = at;
            plan.stallUs = stall;
            plan.lastSegment = boot;
            runPlayer(run, plan);
            TEST_ASSERT_EQUAL_INT64_MESSAGE(stall, run.stallUs, "the stall never happened");
            const std::string label = std::string(tag) + " TC3 stall " + std::to_string(stall / 1000) +
                                      " ms at byte " + std::to_string(at);
            all += withLabel(label, judge(label.c_str(), run, boot));
        }
    }
    return all;
}

// TC4: send() refused for 3 ms once the target record (segment 2) has had byte 0 accepted.
std::string caseTc4(const Bytes& file, const char* tag, int target = kSeg2, uint32_t boot = kBoot)
{
    Run run;
    run.file = file;
    Plan plan;
    plan.refuseSegment = target;
    plan.refuseAtByte = 1;
    plan.refuseUs = 3000;
    plan.lastSegment = boot;
    runPlayer(run, plan);
    TEST_ASSERT_TRUE_MESSAGE(run.refusals > 0, "the refusal window was never hit");
    return judge((std::string(tag) + " TC4 refusal 3 ms at byte 1").c_str(), run, boot);
}

// TC5: the records above 600 baud: inner idles, the 256-byte boundaries reported apart.
std::string caseTc5(const Bytes& file, uint32_t last, const char* tag)
{
    Run run;
    run.file = file;
    Plan plan;
    plan.lastSegment = last;
    runPlayer(run, plan);
    return judge((std::string(tag) + " TC5 exact turns, records above 600 baud").c_str(), run, last, 601);
}

// TC6: only the transitions: silence before each record (AC3), the line empty while the RMT has the pin (AC4).
std::string caseTc6(const Bytes& file, uint32_t last, const char* tag)
{
    Run run;
    run.file = file;
    Plan plan;
    plan.lastSegment = last;
    runPlayer(run, plan);
    const std::string failed = judge((std::string(tag) + " TC6 transitions").c_str(), run, last);
    transitions((std::string(tag) + " TC6").c_str(), run, last);
    std::string transitions;
    const std::size_t at = failed.find("AC3");
    if (at != std::string::npos) {
        transitions += failed.substr(at, failed.find(']', at) - at + 1);
    }
    if (!run.ac4.empty()) {
        transitions += " AC4";
    }
    return transitions;
}

}  // namespace

void setUp() {}
void tearDown() {}

// --- The original tape (RB_CAS_KARATE, SHA-256 pinned): the only source for compatibility conclusions. ---

// Its structure through CasIndex: 213 segments (the bench's `cas status` said segment 14/213).
void test_real_structure()
{
    REAL_TAPE(file);
    Run run;
    run.file = file;
    index(run);
    std::printf("\n[REAL structure] %zu bytes, %u segments\n  seg kind   gap chunks length baud offset\n",
                file.size(), static_cast<unsigned>(run.count));
    uint32_t data = 0;
    uint32_t bytes = 0;
    for (uint32_t k = 0; k < run.count; ++k) {
        const CasSegment& s = run.table[k];
        if (s.kind == SegmentKind::Data) {
            ++data;
            bytes += s.length;
        }
        if (k <= kHead) {
            std::printf("  %3u %-4s %5u %3u %6u %5u %6u\n", static_cast<unsigned>(k + 1),
                        s.kind == SegmentKind::Data ? "data" : "fsk", static_cast<unsigned>(s.gapMs),
                        static_cast<unsigned>(s.chunks), static_cast<unsigned>(s.length),
                        static_cast<unsigned>(s.baud), static_cast<unsigned>(s.offset));
        }
    }
    std::printf("  data segments %u, record bytes %u\n", static_cast<unsigned>(data), static_cast<unsigned>(bytes));
    TEST_ASSERT_EQUAL_UINT32(213, run.count);
    TEST_ASSERT_EQUAL_UINT32(106, data);
}

void test_real_tc7_oracle_passes_and_mutant_fails()
{
    REAL_TAPE(file);
    caseTc7(file, kWhole, 106, "REAL");
}

void test_real_tc1_exact_turns_all_records()
{
    REAL_TAPE(file);
    assertHolds(caseTc1(file, kWhole, kWhole, "REAL TC1 exact turns, all records"));
}

void test_real_tc2_boot_records_jitter()
{
    REAL_TAPE(file);
    assertHolds(caseTc2(file, "REAL"));
}

void test_real_tc3_boot_records_stalls()
{
    REAL_TAPE(file);
    assertHolds(caseTc3(file, "REAL"));
}

void test_real_tc4_boot_record_refusal()
{
    REAL_TAPE(file);
    assertHolds(caseTc4(file, "REAL"));
}

void test_real_tc5_records_above_600_baud()
{
    REAL_TAPE(file);
    assertHolds(caseTc5(file, kWhole, "REAL"));
}

void test_real_tc6_transitions()
{
    REAL_TAPE(file);
    assertHolds(caseTc6(file, kWhole, "REAL"));
}

// --- Synthetic copy of segments 1-14: checks the simulator and the oracle only, never compatibility. ---

void test_sim_tc7_oracle_passes_and_mutant_fails() { caseTc7(karateHead(), kHead, 7, "SIM"); }
void test_sim_tc1_exact_turns()
{
    assertHolds(caseTc1(karateHead(), kHead, kBoot, "SIM TC1 exact turns, boot records"));
}
void test_sim_tc2_jitter() { assertHolds(caseTc2(karateHead(), "SIM")); }
void test_sim_tc3_stalls() { assertHolds(caseTc3(karateHead(), "SIM")); }
void test_sim_tc4_refusal() { assertHolds(caseTc4(karateHead(), "SIM")); }
void test_sim_tc5_750_baud() { assertHolds(caseTc5(karateHead(), kHead, "SIM")); }
void test_sim_tc6_transitions() { assertHolds(caseTc6(karateHead(), kHead, "SIM")); }

// --- Regression with eleven original tapes (design b47c199): RB_CAS_ORIGINALS = folders separated by ';'. ---
// Each file is pinned by its SHA-256; requested and missing, or another SHA-256: the test fails. Unset: ignored.
// The files are commercial: never in Git or in an artefact. The same rules for every file: no exception by name,
// length or rate; the target of TC3/TC4 is the first record of 67 bytes or more, the boot window 8 segments on.
struct Original {
    const char* name;
    const char* sha256;
};

const Original kOriginals[] = {
    {"international_karate.cas", "58ee0da3c158a9ed70e3614e80b7a913c93d5554fb59c72eb95744339c86bf80"},
    {"Boulder Dash (1984)(First Star Software)(US)[a].cas",
     "6c0d9dcc09fef34789cf2fe946700b7f26efdd95f28a5bc4159c8d279c642287"},
    {"Bounce Ball (1989)(Kasenberg, Jerzy)(PL).cas", "47040f8e0677dc9062d08949ef77396b1b305f032d98d8cfb72705c144df4030"},
    {"Centurion - Defender of Rome (1995)(Sikor Soft)(PL).cas",
     "f0c85658236c46b1842ce51d27a272202beff7e624bc2535195e5ef55f22720a"},
    {"Alfa-Boot (1994)(StanBit)(PL)(Side A).cas", "53465a77ab7dad3063a5bd3b0ca79a60c13005a7ba3a1a5ceda4c40f3e6ab492"},
    {"Drop It! (1993-09)(Sonix)(PL)(en).cas", "e582a90217abae0d3f3649fc6a226c8ae6589a82c7bc853b785415fa2fa02b6f"},
    {"Feud - The Graphic Adventure (1987)(Bulldog Software)(GB)[h Radiokomputer].cas",
     "2e8548c89fa323db158a3ccd6004d52a01247c90d595e3e6c05041a6e654a81f"},
    {"Cywilizacja (1993)(Mirage)(PL).cas", "b6aba4176eaf4ee444b479ffebecc90811f2a3218a37763ab34a401f65d13432"},
    {"Bank Bang! (1992-09)(Mirage)(PL).cas", "ff439f7473110cd5d5581319ae77859a2c0df420b6293a8e31bc53024f61c3b2"},
    {"Barahir (1993-08)(L.K. Avalon)(PL).cas", "ef9c6caa3023076ab0c3eb87e7fea7897f53e3ec7cbd88fe0c0b6e42e07c174b"},
    {"Fort Apocalypse (1982)(Synapse Software)(US).cas",
     "8fa424f16b325f75e6810e136f42441c9c15db0c2671ff501b416d4d84db7eb2"},
};

void regression(std::size_t n)
{
    const Original& o = kOriginals[n];
    const char* folders = std::getenv("RB_CAS_ORIGINALS");
    if (folders == nullptr || *folders == '\0') {
        TEST_IGNORE_MESSAGE("regression not requested: set RB_CAS_ORIGINALS to the folders of the originals");
    }
    Bytes file;
    bool found = false;
    std::string list = folders;
    for (std::size_t at = 0; at <= list.size() && !found;) {
        const std::size_t end = std::min(list.find(';', at), list.size());
        std::ifstream in(list.substr(at, end - at) + "/" + o.name, std::ios::binary);
        if (in) {
            file.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            found = true;
        }
        at = end + 1;
    }
    if (!found) {
        TEST_FAIL_MESSAGE((std::string("RB_CAS_ORIGINALS: not found: ") + o.name).c_str());
    }
    const std::string sha = rb::host::toHex(rb::host::sha256(Span<const uint8_t>(file.data(), file.size()))).data();
    if (sha != o.sha256) {
        TEST_FAIL_MESSAGE((std::string(o.name) + ": SHA-256 " + sha + ", expected " + o.sha256).c_str());
    }
    Run idx;
    idx.file = file;
    index(idx);
    uint32_t records = 0;
    int target = -1;
    for (uint32_t k = 0; k < idx.count; ++k) {
        const CasSegment& seg = idx.table[k];
        if (seg.kind == SegmentKind::Data && seg.length > 0) {
            ++records;
            if (target < 0 && seg.length >= 67) {
                target = static_cast<int>(k);
            }
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(target >= 0, "no record of 67 bytes or more");
    const uint32_t boot = static_cast<uint32_t>(target) + 7;
    const std::string tag = std::string("REG ") + o.name;
    std::printf("\n[%s] sha256 %s, %u segments, %u records, TC3/TC4 target segment %d\n", tag.c_str(), sha.c_str(),
                static_cast<unsigned>(idx.count), static_cast<unsigned>(records), target + 1);
    caseTc7(file, kWhole, records, tag.c_str());
    std::string all;
    all += withLabel(tag + " TC1/TC6", caseTc1(file, kWhole, kWhole, (tag + " TC1/TC6 exact turns, whole tape").c_str()));
    all += caseTc2(file, tag.c_str(), boot);
    all += caseTc3(file, tag.c_str(), target, boot);
    all += withLabel(tag + " TC4", caseTc4(file, tag.c_str(), target, boot));
    assertHolds(all);
}

void test_reg_00() { regression(0); }
void test_reg_01() { regression(1); }
void test_reg_02() { regression(2); }
void test_reg_03() { regression(3); }
void test_reg_04() { regression(4); }
void test_reg_05() { regression(5); }
void test_reg_06() { regression(6); }
void test_reg_07() { regression(7); }
void test_reg_08() { regression(8); }
void test_reg_09() { regression(9); }
void test_reg_10() { regression(10); }

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_real_structure);
    RUN_TEST(test_real_tc7_oracle_passes_and_mutant_fails);
    RUN_TEST(test_real_tc1_exact_turns_all_records);
    RUN_TEST(test_real_tc2_boot_records_jitter);
    RUN_TEST(test_real_tc3_boot_records_stalls);
    RUN_TEST(test_real_tc4_boot_record_refusal);
    RUN_TEST(test_real_tc5_records_above_600_baud);
    RUN_TEST(test_real_tc6_transitions);
    RUN_TEST(test_sim_tc7_oracle_passes_and_mutant_fails);
    RUN_TEST(test_sim_tc1_exact_turns);
    RUN_TEST(test_sim_tc2_jitter);
    RUN_TEST(test_sim_tc3_stalls);
    RUN_TEST(test_sim_tc4_refusal);
    RUN_TEST(test_sim_tc5_750_baud);
    RUN_TEST(test_sim_tc6_transitions);
    RUN_TEST(test_reg_00);
    RUN_TEST(test_reg_01);
    RUN_TEST(test_reg_02);
    RUN_TEST(test_reg_03);
    RUN_TEST(test_reg_04);
    RUN_TEST(test_reg_05);
    RUN_TEST(test_reg_06);
    RUN_TEST(test_reg_07);
    RUN_TEST(test_reg_08);
    RUN_TEST(test_reg_09);
    RUN_TEST(test_reg_10);
    return UNITY_END();
}
