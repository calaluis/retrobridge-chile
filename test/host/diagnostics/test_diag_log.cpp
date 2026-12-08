// diag-web: the RAM log ring, the redaction, the capture hook and the read-only API of the web panel.

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "rb/diag/diag_api.hpp"
#include "rb/diag/line_capture.hpp"
#include "rb/diag/lock_stats.hpp"
#include "rb/diag/log_ring.hpp"
#include "rb/diag/panel_state.hpp"
#include "rb/diag/redactor.hpp"
#include "unity.h"

using rb::diag::DiagApi;
using rb::diag::LineCapture;
using rb::diag::LogEntry;
using rb::diag::LogRing;
using rb::diag::Redactor;
using rb::diag::StatusInfo;

namespace {

// std::mutex, plus how long each hold lasted (the firmware's critical section must stay one slot copy).
class TimedLock final : public rb::diag::RingLock {
public:
    void lock() noexcept override
    {
        mutex_.lock();
        since_ = std::chrono::steady_clock::now();
        ++holds;
    }
    void unlock() noexcept override
    {
        const auto held = std::chrono::steady_clock::now() - since_;
        const long long us = std::chrono::duration_cast<std::chrono::microseconds>(held).count();
        if (us > maxHoldUs) {
            maxHoldUs = us;
        }
        mutex_.unlock();
    }
    long long maxHoldUs = 0;
    unsigned holds = 0;

private:
    std::mutex mutex_;
    std::chrono::steady_clock::time_point since_;
};

constexpr uint32_t kLocalPeer = (192u << 24) | (168u << 16) | (1u << 8) | 20u;
constexpr const char* kToken = "abcdefgh12345678";

uint64_t g_fakeNow = 0;
uint64_t fakeClock() { return g_fakeNow; }
uint64_t g_step = 0;
uint64_t steppingClock()
{
    g_fakeNow += g_step;
    return g_fakeNow;
}

void push(LogRing& ring, const char* text) { ring.push(g_fakeNow, 'I', text, std::strlen(text)); }

std::string redact(const Redactor& r, const char* in, bool cut = false)
{
    char out[256];
    const std::size_t n = r.apply(in, std::strlen(in), out, sizeof out, cut);
    TEST_ASSERT_EQUAL_size_t(std::strlen(out), n);
    return out;
}

void captureLine(LineCapture& capture, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    capture.capture(format, args, false);
    va_end(args);
}

void captureFrom(LineCapture& capture, bool sioTask, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    capture.capture(format, args, sioTask);
    va_end(args);
}

DiagApi::Request apiRequest(const char* path, const char* query = nullptr, const char* token = kToken)
{
    return DiagApi::Request{path, query, token, true, kLocalPeer, g_fakeNow};
}

StatusInfo someStatus() { return StatusInfo{5000000, 120000, 90000, "connected", 7, 42, 3, 15, 4, 6, 2345}; }

}  // namespace

void setUp(void) { g_fakeNow = 1000; }
void tearDown(void) {}

// ---- LogRing ------------------------------------------------------------------------------------------

void test_ring_keeps_lines_in_order_with_seq_and_time(void)
{
    LogEntry slots[4];
    TimedLock lock;
    LogRing ring(slots, 4, lock);
    g_fakeNow = 111;
    TEST_ASSERT_EQUAL_UINT32(1, ring.push(g_fakeNow, 'W', "uno", 3));
    g_fakeNow = 222;
    TEST_ASSERT_EQUAL_UINT32(2, ring.push(g_fakeNow, 'E', "dos", 3));
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(1, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_UINT32(1, e.seq);
    TEST_ASSERT_EQUAL_UINT64(111, e.timeUs);
    TEST_ASSERT_EQUAL_CHAR('W', e.level);
    TEST_ASSERT_EQUAL_STRING("uno", e.text);
    TEST_ASSERT_TRUE(ring.read(2, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_STRING("dos", e.text);
    TEST_ASSERT_TRUE(ring.read(3, e) == LogRing::Read::End);
    const auto s = ring.stats();
    TEST_ASSERT_EQUAL_UINT32(4, s.capacity);
    TEST_ASSERT_EQUAL_UINT32(3, s.nextSeq);
    TEST_ASSERT_EQUAL_UINT32(1, s.oldestSeq);
    TEST_ASSERT_EQUAL_UINT32(0, s.dropped);
}

void test_ring_overwrites_oldest_and_counts_dropped(void)
{
    LogEntry slots[3];
    TimedLock lock;
    LogRing ring(slots, 3, lock);
    char text[8];
    for (int i = 1; i <= 7; ++i) {
        std::snprintf(text, sizeof text, "l%d", i);
        push(ring, text);
    }
    const auto s = ring.stats();
    TEST_ASSERT_EQUAL_UINT32(8, s.nextSeq);
    TEST_ASSERT_EQUAL_UINT32(5, s.oldestSeq);
    TEST_ASSERT_EQUAL_UINT32(4, s.dropped);
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(4, e) == LogRing::Read::Gone);
    TEST_ASSERT_TRUE(ring.read(5, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_STRING("l5", e.text);
    TEST_ASSERT_TRUE(ring.read(7, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_STRING("l7", e.text);
    TEST_ASSERT_TRUE(ring.read(0, e) == LogRing::Read::Gone);
}

// A line longer than one slot takes kMaxParts consecutive slots in one hold; the rest of the slots carry
// level '+' (continuation). Only what does not fit in kMaxParts slots is cut, and counted.
void test_ring_long_line_takes_consecutive_slots_in_one_hold(void)
{
    LogEntry slots[4];
    TimedLock lock;
    LogRing ring(slots, 4, lock);
    std::string text(LogEntry::kTextMax, 'a');
    text += std::string(50, 'b');
    lock.holds = 0;
    TEST_ASSERT_EQUAL_UINT32(1, ring.push(9, 'W', text.c_str(), text.size()));
    TEST_ASSERT_EQUAL_UINT(1, lock.holds);
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(1, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_CHAR('W', e.level);
    TEST_ASSERT_EQUAL_UINT8(LogEntry::kTextMax, e.length);
    TEST_ASSERT_TRUE(ring.read(2, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_CHAR(LogEntry::kContinuation, e.level);
    TEST_ASSERT_EQUAL_UINT64(9, e.timeUs);
    TEST_ASSERT_EQUAL_STRING(std::string(50, 'b').c_str(), e.text);
    const auto s = ring.stats();
    TEST_ASSERT_EQUAL_UINT32(3, s.nextSeq);
    TEST_ASSERT_EQUAL_UINT32(0, s.truncated);
}

void test_ring_cuts_only_beyond_the_parts_and_counts_it(void)
{
    LogEntry slots[4];
    TimedLock lock;
    LogRing ring(slots, 4, lock);
    const std::string longText(LogEntry::kTextMax * LogRing::kMaxParts + 40, 'a');
    ring.push(1, 'I', longText.c_str(), longText.size());
    const auto s = ring.stats();
    TEST_ASSERT_EQUAL_UINT32(1 + LogRing::kMaxParts, s.nextSeq);
    TEST_ASSERT_EQUAL_UINT32(1, s.truncated);
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(LogRing::kMaxParts, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_UINT8(LogEntry::kTextMax, e.length);
}

// Four writers and one reader at once: no torn line, no seq out of place, and an exact drop count.
void test_ring_concurrent_writers_and_reader(void)
{
    constexpr int kWriters = 4;
    constexpr int kLines = 3000;
    LogEntry slots[64];
    TimedLock lock;
    LogRing ring(slots, 64, lock);
    std::atomic<bool> done{false};
    std::atomic<int> torn{0};
    std::atomic<int> readOk{0};
    std::atomic<int> brokenParts{0};
    std::thread reader([&] {
        uint32_t seq = 1;
        LogEntry e{};
        while (!done.load()) {
            const auto r = ring.read(seq, e);
            if (r == LogRing::Read::Ok && e.level == LogEntry::kContinuation) {
                ++seq;  // started reading in the middle of a two-slot line
            } else if (r == LogRing::Read::Ok && e.text[0] == 'L') {
                LogEntry next{};
                if (ring.read(seq + 1, next) == LogRing::Read::Ok &&
                    (next.level != LogEntry::kContinuation || next.text[0] != 'z' || next.length != 60)) {
                    brokenParts.fetch_add(1);
                }
                readOk.fetch_add(1);
                seq += 2;
            } else if (r == LogRing::Read::Ok) {
                int w = -1, n = -1, check = -1;
                if (e.seq != seq || std::sscanf(e.text, "w%d n%d c%d", &w, &n, &check) != 3 || check != w * 7919 + n) {
                    torn.fetch_add(1);
                }
                readOk.fetch_add(1);
                ++seq;
            } else if (r == LogRing::Read::Gone) {
                seq = ring.stats().oldestSeq;
            }
        }
    });
    // One more writer with two-slot lines: the continuation must follow its first part at once.
    std::thread longWriter([&ring] {
        std::string text(LogEntry::kTextMax, 'L');
        text += std::string(60, 'z');
        for (int n = 0; n < kLines; ++n) {
            ring.push(1, 'I', text.c_str(), text.size());
        }
    });
    std::vector<std::thread> writers;
    for (int w = 0; w < kWriters; ++w) {
        writers.emplace_back([&ring, w] {
            char text[48];
            for (int n = 0; n < kLines; ++n) {
                const int len = std::snprintf(text, sizeof text, "w%d n%d c%d", w, n, w * 7919 + n);
                ring.push(static_cast<uint64_t>(n), 'I', text, static_cast<std::size_t>(len));
            }
        });
    }
    for (auto& t : writers) {
        t.join();
    }
    longWriter.join();
    done.store(true);
    reader.join();
    const auto s = ring.stats();
    TEST_ASSERT_EQUAL_INT(0, torn.load());
    TEST_ASSERT_EQUAL_INT(0, brokenParts.load());
    TEST_ASSERT_TRUE(readOk.load() > 0);
    TEST_ASSERT_EQUAL_UINT32((kWriters + 2) * kLines + 1, s.nextSeq);
    TEST_ASSERT_EQUAL_UINT32((kWriters + 2) * kLines - 64, s.dropped);
}

// The lock is held for one slot copy at a time, also while the API serves a full page of lines.
void test_api_holds_the_lock_one_slot_at_a_time(void)
{
    LogEntry slots[64];
    TimedLock lock;
    LogRing ring(slots, 64, lock);
    const std::string text(LogEntry::kTextMax, 'x');
    for (int i = 0; i < 64; ++i) {
        ring.push(1, 'I', text.c_str(), text.size());
    }
    DiagApi api(ring);
    TEST_ASSERT_TRUE(api.configure(kToken, std::strlen(kToken)) == DiagApi::Config::Enabled);
    static char out[8192];
    lock.holds = 0;
    const auto r = api.handle(apiRequest("/api/logs", "since=1"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    // One hold per line served plus a few for the stats: never one hold over the whole response.
    TEST_ASSERT_TRUE(lock.holds >= DiagApi::kMaxLinesPerCall);
    TEST_ASSERT_TRUE(lock.holds <= DiagApi::kMaxLinesPerCall + 4);
    TEST_ASSERT_TRUE(lock.maxHoldUs < 2000);
}

// Review PR #129, H1: the lock's maxima keep the largest value and are read from another task while writers
// record under the lock.
void test_lock_stats_keep_the_maxima(void)
{
    rb::diag::LockStats stats;
    TEST_ASSERT_EQUAL_UINT32(0, stats.holdMaxCycles());
    TEST_ASSERT_EQUAL_UINT32(0, stats.waitMaxUs());
    stats.recordHold(300);
    stats.recordHold(120);
    stats.recordWait(9);
    stats.recordWait(4);
    TEST_ASSERT_EQUAL_UINT32(300, stats.holdMaxCycles());
    TEST_ASSERT_EQUAL_UINT32(9, stats.waitMaxUs());
}

void test_lock_stats_read_while_written_under_a_lock(void)
{
    rb::diag::LockStats stats;
    std::mutex lock;
    std::atomic<bool> done{false};
    std::atomic<int> backwards{0};
    std::thread reader([&] {
        uint32_t last = 0;
        while (!done.load()) {
            const uint32_t now = stats.holdMaxCycles();
            if (now < last) {
                backwards.fetch_add(1);  // a maximum never goes down
            }
            last = now;
        }
    });
    std::vector<std::thread> writers;
    for (int w = 0; w < 4; ++w) {
        writers.emplace_back([&stats, &lock, w] {
            for (uint32_t i = 0; i < 20000; ++i) {
                std::lock_guard<std::mutex> hold(lock);
                stats.recordHold(i * 4 + static_cast<uint32_t>(w));
                stats.recordWait(i);
            }
        });
    }
    for (auto& t : writers) {
        t.join();
    }
    done.store(true);
    reader.join();
    TEST_ASSERT_EQUAL_INT(0, backwards.load());
    TEST_ASSERT_EQUAL_UINT32(19999u * 4 + 3, stats.holdMaxCycles());
    TEST_ASSERT_EQUAL_UINT32(19999u, stats.waitMaxUs());
}

// ---- Redactor ----------------------------------------------------------------------------------------

void test_parse_level_strips_the_esp_log_prefix(void)
{
    char level = 0;
    const char* line = "W (12345) rb_wifi: Wi-Fi link lost";
    const std::size_t at = rb::diag::parseLevel(line, std::strlen(line), level);
    TEST_ASSERT_EQUAL_CHAR('W', level);
    TEST_ASSERT_EQUAL_STRING("rb_wifi: Wi-Fi link lost", line + at);
    const char* colour = "\x1b[0;31mE (5) data_in: fail\x1b[0m";
    const std::size_t at2 = rb::diag::parseLevel(colour, std::strlen(colour), level);
    TEST_ASSERT_EQUAL_CHAR('E', level);
    TEST_ASSERT_EQUAL_STRING("data_in: fail\x1b[0m", colour + at2);
    const char* plain = "hola";
    TEST_ASSERT_EQUAL_size_t(0, rb::diag::parseLevel(plain, 4, level));
    TEST_ASSERT_EQUAL_CHAR('-', level);
}

void test_redactor_hides_registered_secrets(void)
{
    Redactor r;
    TEST_ASSERT_TRUE(r.addSecret("MiRedCasa", 9));
    TEST_ASSERT_TRUE(r.addSecret("claveSuperSecreta", 17));
    TEST_ASSERT_TRUE(r.addSecret("MiRedCasa", 9));  // already held: no new slot used
    TEST_ASSERT_FALSE(r.addSecret("", 0));
    TEST_ASSERT_EQUAL_STRING("rb_wifi: Wi-Fi: network '<oculto>', key of 17 bytes",
                             redact(r, "rb_wifi: Wi-Fi: network 'MiRedCasa', key of 17 bytes").c_str());
    TEST_ASSERT_EQUAL_STRING("k=<oculto>;<oculto>", redact(r, "k=claveSuperSecreta;MiRedCasa").c_str());
}

void test_redactor_hides_secret_prefix_at_a_cut_end(void)
{
    Redactor r;
    TEST_ASSERT_TRUE(r.addSecret("MiRedCasa", 9));
    TEST_ASSERT_EQUAL_STRING("network '<oculto>", redact(r, "network 'MiRe", true).c_str());
    TEST_ASSERT_EQUAL_STRING("network 'MiRe", redact(r, "network 'MiRe", false).c_str());
}

void test_redactor_masks_mac_and_ipv4(void)
{
    Redactor r;
    TEST_ASSERT_EQUAL_STRING("mac xx:xx:xx:xx:xx:xx up", redact(r, "mac a4:CF:12:0b:9e:01 up").c_str());
    TEST_ASSERT_EQUAL_STRING("mac xx:xx:xx:xx:xx:xx", redact(r, "mac a4-cf-12-0b-9e-01").c_str());
    TEST_ASSERT_EQUAL_STRING("rb_wifi: Wi-Fi: IP x.x.x.x", redact(r, "rb_wifi: Wi-Fi: IP 192.168.1.37").c_str());
    TEST_ASSERT_EQUAL_STRING("gw x.x.x.x, mask x.x.x.x", redact(r, "gw 10.0.0.1, mask 255.255.255.0").c_str());
    // Not addresses: versions and times stay.
    TEST_ASSERT_EQUAL_STRING("ESP-IDF v6.1.0 at 12:30", redact(r, "ESP-IDF v6.1.0 at 12:30").c_str());
}

void test_redactor_cleans_control_bytes_and_colours(void)
{
    Redactor r;
    TEST_ASSERT_EQUAL_STRING("a bc", redact(r, "a\tb\x1b[0;32mc\x1b[0m\r\n").c_str());
}

void test_redactor_never_overflows_out(void)
{
    Redactor r;
    TEST_ASSERT_TRUE(r.addSecret("ab", 2));
    char out[6];
    const char* in = "abababababab 1.2.3.4";
    const std::size_t n = r.apply(in, std::strlen(in), out, sizeof out);
    TEST_ASSERT_EQUAL_size_t(5, n);
    TEST_ASSERT_EQUAL_CHAR('\0', out[5]);
    TEST_ASSERT_NULL(std::strstr(out, "ab"));
}

// ---- LineCapture -------------------------------------------------------------------------------------

void test_capture_formats_redacts_and_pushes(void)
{
    LogEntry slots[8];
    TimedLock lock;
    LogRing ring(slots, 8, lock);
    Redactor r;
    r.addSecret("MiRedCasa", 9);
    LineCapture capture(ring, r, fakeClock);
    g_fakeNow = 777;
    captureLine(capture, "I (%d) %s: Wi-Fi: network '%s', IP %s\n", 1234, "rb_wifi", "MiRedCasa", "192.168.1.9");
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(1, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_CHAR('I', e.level);
    TEST_ASSERT_EQUAL_UINT64(777, e.timeUs);
    TEST_ASSERT_EQUAL_STRING("rb_wifi: Wi-Fi: network '<oculto>', IP x.x.x.x", e.text);
    TEST_ASSERT_EQUAL_UINT32(1, capture.captures());
}

void test_capture_cut_line_does_not_leak_secret(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    Redactor r;
    r.addSecret("MiRedCasaMuyLarga", 17);
    LineCapture capture(ring, r, fakeClock);
    // 8 + 15 * 16 + 3 = 251 bytes before the secret: the format buffer keeps only its first 4 bytes. The
    // addresses shrink when masked, so the cut end still fits in the ring's slots.
    std::string pad;
    for (int i = 0; i < 15; ++i) {
        pad += "192.168.100.200 ";
    }
    pad += "...";
    static_assert(LineCapture::kFormatBuffer == 256, "the layout above assumes 255 formatted bytes");
    captureLine(capture, "I (1) t:%s%s", pad.c_str(), "MiRedCasaMuyLarga");
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(1, e) == LogRing::Read::Ok);
    std::string whole = e.text;
    if (ring.read(2, e) == LogRing::Read::Ok) {
        whole += e.text;
    }
    TEST_ASSERT_NULL(std::strstr(whole.c_str(), "MiRe"));
    TEST_ASSERT_NOT_NULL(std::strstr(whole.c_str(), "...<oculto>"));
}

// The 65XE's "SIO diag resumen" lines run past one slot: they arrive whole, in two entries.
void test_capture_keeps_a_long_line_whole(void)
{
    LogEntry slots[8];
    TimedLock lock;
    LogRing ring(slots, 8, lock);
    Redactor r;
    LineCapture capture(ring, r, fakeClock);
    const std::string tail(80, 'q');
    captureLine(capture, "I (5) rb_menu_sio: SIO diag resumen: %s%s", std::string(100, 'p').c_str(), tail.c_str());
    LogEntry e{};
    TEST_ASSERT_TRUE(ring.read(1, e) == LogRing::Read::Ok);
    std::string whole = e.text;
    TEST_ASSERT_TRUE(ring.read(2, e) == LogRing::Read::Ok);
    TEST_ASSERT_EQUAL_CHAR(LogEntry::kContinuation, e.level);
    whole += e.text;
    TEST_ASSERT_EQUAL_STRING(("rb_menu_sio: SIO diag resumen: " + std::string(100, 'p') + tail).c_str(), whole.c_str());
    TEST_ASSERT_EQUAL_UINT32(0, ring.stats().truncated);
}

// The SIO task's captures are measured apart, so a slow low-priority task cannot hide or fake them.
void test_capture_measures_the_sio_task_apart(void)
{
    LogEntry slots[8];
    TimedLock lock;
    LogRing ring(slots, 8, lock);
    Redactor r;
    LineCapture capture(ring, r, steppingClock);
    g_step = 500;  // every clock read advances 500 us: one capture measures 500 us
    captureFrom(capture, false, "I (1) a: general");
    g_step = 30;
    captureFrom(capture, true, "I (1) b: sio");
    captureFrom(capture, true, "I (1) b: sio otra vez");
    TEST_ASSERT_EQUAL_UINT32(3, capture.captures());
    TEST_ASSERT_EQUAL_UINT32(500, capture.maxCaptureUs());
    TEST_ASSERT_EQUAL_UINT32(2, capture.sioCaptures());
    TEST_ASSERT_EQUAL_UINT32(30, capture.sioMaxCaptureUs());
    TEST_ASSERT_EQUAL_STRING("b: sio", capture.sioSlowestText());  // N2: the first of two equal ones
    g_step = 40;
    captureFrom(capture, true, "I (1) c: una linea de la tarea SIO mas larga que cuarenta caracteres");
    TEST_ASSERT_EQUAL_STRING("c: una linea de la tarea SIO mas larga q", capture.sioSlowestText());  // 40 chars
    capture.resetSioMax();  // N2 diagnostic: the summary zeroes it once after boot; the count stays
    TEST_ASSERT_EQUAL_UINT32(0, capture.sioMaxCaptureUs());
    TEST_ASSERT_EQUAL_UINT32(3, capture.sioCaptures());
    g_step = 5;
    captureFrom(capture, true, "I (1) d: despues");
    TEST_ASSERT_EQUAL_UINT32(5, capture.sioMaxCaptureUs());
    TEST_ASSERT_EQUAL_STRING("d: despues", capture.sioSlowestText());
}

void test_summary_line_names_every_measure(void)
{
    LogEntry slots[4];
    TimedLock lock;
    LogRing ring(slots, 4, lock);
    push(ring, "a");
    char out[256];
    const std::size_t n = rb::diag::formatSummary(ring.stats(), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_size_t(std::strlen(out), n);
    TEST_ASSERT_EQUAL_STRING("diag web: captura max 42 us en 7 lineas; tarea SIO max 15 us en 3 lineas; "
                             "cerrojo retenido max 4 us, espera max 6 us; lineas 1, descartadas 0, cortadas 0",
                             out);
}

// ---- DiagApi -----------------------------------------------------------------------------------------

void test_api_is_off_without_a_valid_token(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    TEST_ASSERT_FALSE(api.enabled());
    TEST_ASSERT_TRUE(api.configure("", 0) == DiagApi::Config::NoToken);
    TEST_ASSERT_TRUE(api.configure("corto", 5) == DiagApi::Config::BadToken);
    TEST_ASSERT_TRUE(api.configure("abcdefgh 12345678", 17) == DiagApi::Config::BadToken);
    TEST_ASSERT_TRUE(api.configure("abcdefgh12345678\nmas", 20) == DiagApi::Config::BadToken);
    TEST_ASSERT_FALSE(api.enabled());
    char out[256];
    const auto r = api.handle(apiRequest("/logs"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(503, r.status);
    TEST_ASSERT_TRUE(api.configure("abcdefgh12345678\r\n", 18) == DiagApi::Config::Enabled);
    TEST_ASSERT_TRUE(api.enabled());
}

void test_api_serves_only_local_peers(void)
{
    TEST_ASSERT_TRUE(rb::diag::isLocalIpv4(kLocalPeer));
    TEST_ASSERT_TRUE(rb::diag::isLocalIpv4((10u << 24) | 5u));
    TEST_ASSERT_TRUE(rb::diag::isLocalIpv4((172u << 24) | (31u << 16) | 1u));
    TEST_ASSERT_FALSE(rb::diag::isLocalIpv4((172u << 24) | (32u << 16) | 1u));
    TEST_ASSERT_FALSE(rb::diag::isLocalIpv4((8u << 24) | (8u << 16) | (8u << 8) | 8u));
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    char out[256];
    auto req = apiRequest("/api/status");
    req.peerIpv4 = (8u << 24) | 8u;
    TEST_ASSERT_EQUAL_INT(403, api.handle(req, someStatus(), out, sizeof out).status);
    req.peerKnown = false;
    req.peerIpv4 = kLocalPeer;
    TEST_ASSERT_EQUAL_INT(403, api.handle(req, someStatus(), out, sizeof out).status);
    auto page = apiRequest("/logs", nullptr, nullptr);
    page.peerIpv4 = (8u << 24) | 8u;
    TEST_ASSERT_EQUAL_INT(403, api.handle(page, someStatus(), out, sizeof out).status);
    TEST_ASSERT_EQUAL_UINT32(3, api.refused());
}

void test_api_requires_the_token_and_locks_out(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    char out[512];
    TEST_ASSERT_EQUAL_INT(401, api.handle(apiRequest("/api/logs", nullptr, nullptr), someStatus(), out, sizeof out).status);
    TEST_ASSERT_EQUAL_INT(401, api.handle(apiRequest("/api/logs", nullptr, "abcdefgh1234567"), someStatus(), out, sizeof out).status);
    TEST_ASSERT_EQUAL_INT(401, api.handle(apiRequest("/api/logs", nullptr, "abcdefgh123456789"), someStatus(), out, sizeof out).status);
    TEST_ASSERT_EQUAL_INT(200, api.handle(apiRequest("/api/logs"), someStatus(), out, sizeof out).status);
    for (uint32_t i = 0; i < DiagApi::kMaxFailures; ++i) {
        api.handle(apiRequest("/api/status", nullptr, "xxxxxxxxxxxxxxxx"), someStatus(), out, sizeof out);
    }
    TEST_ASSERT_EQUAL_INT(429, api.handle(apiRequest("/api/status"), someStatus(), out, sizeof out).status);
    g_fakeNow += DiagApi::kLockoutUs + 1;
    TEST_ASSERT_EQUAL_INT(200, api.handle(apiRequest("/api/status"), someStatus(), out, sizeof out).status);
}

void test_api_logs_since_with_gap_and_limit(void)
{
    LogEntry slots[40];
    TimedLock lock;
    LogRing ring(slots, 40, lock);
    char text[16];
    for (int i = 1; i <= 50; ++i) {  // seq 1..10 are overwritten
        std::snprintf(text, sizeof text, "linea %d", i);
        g_fakeNow = static_cast<uint64_t>(i) * 1000;
        push(ring, text);
    }
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    static char out[8192];
    auto r = api.handle(apiRequest("/api/logs", "since=3"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_STRING("text/plain; charset=utf-8", r.type);
    TEST_ASSERT_EQUAL_size_t(std::strlen(out), r.length);
    // Header: the next seq to ask for, the oldest kept, the ring's drops and the lines this reader missed.
    TEST_ASSERT_EQUAL_STRING_LEN("#next=43 oldest=11 dropped=10 lost=8\n", out, 37);
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\n11\t11000\tI\tlinea 11\n"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\n42\t42000\tI\tlinea 42\n"));
    TEST_ASSERT_NULL(std::strstr(out, "linea 43"));
    r = api.handle(apiRequest("/api/logs", "since=43"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_STRING_LEN("#next=51 oldest=11 dropped=10 lost=0\n", out, 37);
    TEST_ASSERT_NOT_NULL(std::strstr(out, "linea 50"));
    r = api.handle(apiRequest("/api/logs", "since=51"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_STRING("#next=51 oldest=11 dropped=10 lost=0\n", out);
    TEST_ASSERT_EQUAL_INT(400, api.handle(apiRequest("/api/logs", "since=12x"), someStatus(), out, sizeof out).status);
}

void test_api_logs_stop_before_overflowing_out(void)
{
    LogEntry slots[8];
    TimedLock lock;
    LogRing ring(slots, 8, lock);
    for (int i = 0; i < 8; ++i) {
        push(ring, "una linea de prueba bastante larga para llenar");
    }
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    char out[160];
    const auto r = api.handle(apiRequest("/api/logs"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_TRUE(r.length < sizeof out);
    // The header says where to continue: the first line that did not fit.
    unsigned next = 0;
    TEST_ASSERT_EQUAL_INT(1, std::sscanf(out, "#next=%u", &next));
    TEST_ASSERT_TRUE(next > 1 && next < 9);
    char want[16];
    std::snprintf(want, sizeof want, "\n%u\t", next - 1);
    TEST_ASSERT_NOT_NULL(std::strstr(out, want));
}

void test_api_status_is_json_and_reads_nothing_else(void)
{
    LogEntry slots[4];
    TimedLock lock;
    LogRing ring(slots, 4, lock);
    push(ring, "a");
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    char out[512];
    const auto r = api.handle(apiRequest("/api/status"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_STRING("application/json", r.type);
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"ram_only\":true"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"capacity\":4"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"next\":2"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"wifi\":\"connected\""));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"max_capture_us\":42"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"sio_captures\":3"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"sio_max_capture_us\":15"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"lock_hold_max_us\":4"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"lock_wait_max_us\":6,"));
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"http_stack_free_min\":2345,"));  // plan E1 section 3
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"heap_free\":120000"));
    TEST_ASSERT_EQUAL_CHAR('{', out[0]);
    TEST_ASSERT_EQUAL_CHAR('}', out[r.length - 1]);
}

void test_api_page_and_unknown_paths(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    static char out[16384];
    auto r = api.handle(apiRequest("/logs", nullptr, nullptr), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_STRING("text/html; charset=utf-8", r.type);
    TEST_ASSERT_EQUAL_size_t(std::strlen(r.body), r.length);
    TEST_ASSERT_NOT_NULL(std::strstr(r.body, "/api/logs"));
    TEST_ASSERT_NOT_NULL(std::strstr(r.body, "solo en la RAM"));
    TEST_ASSERT_NULL(std::strstr(r.body, kToken));
    TEST_ASSERT_EQUAL_INT(404, api.handle(apiRequest("/api/write"), someStatus(), out, sizeof out).status);
    TEST_ASSERT_EQUAL_INT(404, api.handle(apiRequest("/x"), someStatus(), out, sizeof out).status);
    TEST_ASSERT_EQUAL_INT(404, api.handle(apiRequest("/logs/"), someStatus(), out, sizeof out).status);
}

// ---- /api/state (panel-control-web E1, T3) ----------------------------------------------------------

rb::diag::PanelState someState(bool tape)
{
    rb::diag::PanelState s{};
    std::strcpy(s.package, "menu-sio");
    std::strcpy(s.version, "1.2.3");
    std::strcpy(s.wifi, "connected");
    s.sdPresent = true;
    std::strcpy(s.drives[0].name, "JUEGO.ATR");
    s.drives[0].present = true;
    s.sourceCount = 1;
    std::strcpy(s.sources[0], "microSD");
    s.hasTape = tape;
    if (tape) {
        std::strcpy(s.tape.name, "CINTA.CAS");
        s.tape.mounted = true;
        s.tape.segment = 3;
        s.tape.total = 9;
    }
    return s;
}

DiagApi::Request stateRequest(const rb::diag::PanelState* panel, const Redactor* redactor, const char* token = kToken)
{
    DiagApi::Request r = apiRequest("/api/state", nullptr, token);
    r.panel = panel;
    r.redactor = redactor;
    return r;
}

void test_api_state_needs_token_local_peer_and_honours_lockout(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    Redactor redactor;
    const auto state = someState(false);
    char out[4096];
    auto r = api.handle(stateRequest(&state, &redactor, nullptr), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(401, r.status);
    TEST_ASSERT_NULL(std::strstr(out, "JUEGO"));
    r = api.handle(stateRequest(&state, &redactor, "abcdefgh1234567x"), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(401, r.status);
    TEST_ASSERT_NULL(std::strstr(out, "JUEGO"));
    auto far = stateRequest(&state, &redactor);
    far.peerIpv4 = (8u << 24) | 8u;
    TEST_ASSERT_EQUAL_INT(403, api.handle(far, someStatus(), out, sizeof out).status);
    TEST_ASSERT_NULL(std::strstr(out, "JUEGO"));
    far.peerKnown = false;
    far.peerIpv4 = kLocalPeer;
    TEST_ASSERT_EQUAL_INT(403, api.handle(far, someStatus(), out, sizeof out).status);
    for (uint32_t i = 0; i < DiagApi::kMaxFailures; ++i) {
        api.handle(stateRequest(&state, &redactor, "xxxxxxxxxxxxxxxx"), someStatus(), out, sizeof out);
    }
    r = api.handle(stateRequest(&state, &redactor), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(429, r.status);
    TEST_ASSERT_NULL(std::strstr(out, "JUEGO"));
    g_fakeNow += DiagApi::kLockoutUs + 1;
    TEST_ASSERT_EQUAL_INT(200, api.handle(stateRequest(&state, &redactor), someStatus(), out, sizeof out).status);
}

void test_api_state_is_the_formatted_state_without_tape_in_menu_sio(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    Redactor redactor;
    const auto state = someState(false);
    char out[4096];
    const uint32_t before = api.requests();
    const auto r = api.handle(stateRequest(&state, &redactor), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_STRING("application/json", r.type);
    TEST_ASSERT_EQUAL_PTR(out, r.body);
    char want[4096];
    const std::size_t n = rb::diag::formatState(state, redactor, want, sizeof want);
    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_EQUAL_size_t(n, r.length);
    TEST_ASSERT_EQUAL_STRING(want, out);
    TEST_ASSERT_NULL(std::strstr(out, "\"tape\""));  // CA5: the key is absent, not null
    TEST_ASSERT_NULL(std::strstr(out, kToken));
    TEST_ASSERT_EQUAL_UINT32(before + 1, api.requests());
}

void test_api_state_with_tape_and_redacted_names(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    Redactor redactor;
    redactor.addSecret("MiRedCasa", 9);
    auto state = someState(true);
    std::strcpy(state.drives[1].name, "MiRedCasa 10.0.0.7.ATR");
    state.drives[1].present = true;
    char out[4096];
    const auto r = api.handle(stateRequest(&state, &redactor), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"tape\":{\"name\":\"CINTA.CAS\""));
    TEST_ASSERT_NULL(std::strstr(out, "MiRedCasa"));
    TEST_ASSERT_NULL(std::strstr(out, "10.0.0.7"));
}

void test_api_state_without_a_state_is_503_and_empty(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    Redactor redactor;
    const auto state = someState(false);
    char out[4096];
    const uint32_t before = api.requests();
    auto r = api.handle(stateRequest(nullptr, &redactor), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(503, r.status);
    TEST_ASSERT_EQUAL_size_t(0, r.length);
    r = api.handle(stateRequest(&state, nullptr), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(503, r.status);
    TEST_ASSERT_EQUAL_size_t(0, r.length);
    char small[64];  // the document does not fit: never a cut JSON
    std::memset(small, 'x', sizeof small);
    r = api.handle(stateRequest(&state, &redactor), someStatus(), small, sizeof small);
    TEST_ASSERT_EQUAL_INT(503, r.status);
    TEST_ASSERT_EQUAL_size_t(0, r.length);
    TEST_ASSERT_EQUAL_CHAR('\0', small[0]);
    TEST_ASSERT_EQUAL_UINT32(before, api.requests());  // a 503 is not a served request
    // The other paths never read the panel: /api/status with no state is still 200.
    TEST_ASSERT_EQUAL_INT(200, api.handle(apiRequest("/api/status"), someStatus(), out, sizeof out).status);
}

// ---- Pages (panel-control-web E1, T3b: the owner's mockup, plan section 2.1) ------------------------------

// `needles` appear in `text` in this order.
void assertInOrder(const char* text, std::initializer_list<const char*> needles)
{
    const char* at = text;
    for (const char* needle : needles) {
        const char* found = std::strstr(at, needle);
        TEST_ASSERT_NOT_NULL_MESSAGE(found, needle);
        at = found + std::strlen(needle);
    }
}

void test_the_panel_is_served_at_root_without_token_to_local_peers_only(void)
{
    LogEntry slots[2];
    TimedLock lock;
    LogRing ring(slots, 2, lock);
    DiagApi api(ring);
    api.configure(kToken, std::strlen(kToken));
    static char out[64];
    auto r = api.handle(apiRequest("/", nullptr, nullptr), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_STRING("text/html; charset=utf-8", r.type);
    TEST_ASSERT_EQUAL_PTR(rb::diag::panelPage(), r.body);
    TEST_ASSERT_EQUAL_size_t(std::strlen(rb::diag::panelPage()), r.length);
    r = api.handle(apiRequest("/logs", nullptr, nullptr), someStatus(), out, sizeof out);
    TEST_ASSERT_EQUAL_PTR(rb::diag::logsPage(), r.body);
    auto far = apiRequest("/", nullptr, nullptr);
    far.peerIpv4 = (8u << 24) | 8u;
    TEST_ASSERT_EQUAL_INT(403, api.handle(far, someStatus(), out, sizeof out).status);
}

void test_both_pages_share_the_shell_of_the_mockup(void)
{
    for (const char* page : {rb::diag::panelPage(), rb::diag::logsPage()}) {
        // Header: brand, then the connection state; side menu: six entries in the mockup's order, with icons.
        assertInOrder(page, {"<header", "#i-pad", "RetroBridge Chile", "id=\"conn\"", "</header>"});
        assertInOrder(page, {"<nav", "href=\"/#panel\"", "#i-grid", "Panel", "href=\"/#unidades\"", "#i-disc",
                             "Unidades", "href=\"/#fuentes\"", "#i-server", "Fuentes", "href=\"/#microsd\"",
                             "#i-folder", "microSD", "href=\"/#wifi\"", "#i-wifi", "Wi-Fi", "href=\"/logs\"",
                             "#i-term", "Registros", "id=\"salir\"", "</nav>"});
        TEST_ASSERT_NOT_NULL(std::strstr(page, "id=\"ham\""));          // the mobile drawer's button
        TEST_ASSERT_NOT_NULL(std::strstr(page, "aria-expanded"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "@media (max-width:767px)"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "id=\"login\""));        // the access screen
        TEST_ASSERT_NOT_NULL(std::strstr(page, "type=\"password\""));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "sessionStorage.getItem(\"rbtok\")"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "Bloqueado 60 s"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "Token incorrecto"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "visibilitychange"));
        // UI-A5: "Sin conexion" within 6 s = 5 s without an answer + the 1 s tick of conn(); while a folder of a
        // TNFS server is being read (up to 10 s, T4 calibration) the server is busy, not gone: 12 s then.
        TEST_ASSERT_NOT_NULL(std::strstr(page, "(Date.now()-lastOk<5000||waitSince>0&&Date.now()-waitSince<12000);"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "setInterval(conn,1000);"));
        // Every API call carries the token in the header (never in the URL), and only through get().
        TEST_ASSERT_NOT_NULL(std::strstr(page, "fetch(p,{headers:{\"X-RB-Token\":tok},cache:\"no-store\"})"));
        TEST_ASSERT_NULL(std::strstr(page, "token="));
        // Logout bumps gen; a poll in flight then drops its answer (no second loop after a quick re-login).
        TEST_ASSERT_NOT_NULL(std::strstr(page, "function showLogin(m){tok=\"\";gen++;"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "async function poll(){clearTimeout(timer);"));
        TEST_ASSERT_NOT_NULL(std::strstr(page, "finally{busy=false}"));
        for (const char* icon : {"i-pad", "i-grid", "i-disc", "i-server", "i-folder", "i-wifi", "i-term", "i-tape",
                                 "i-lock", "i-menu"}) {
            char symbol[32];
            std::snprintf(symbol, sizeof symbol, "<symbol id=\"%s\"", icon);
            TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(page, symbol), icon);
        }
    }
}

void test_no_page_has_html_sinks_external_resources_or_the_token(void)
{
    for (const char* page : {rb::diag::panelPage(), rb::diag::logsPage()}) {
        for (const char* banned : {"innerHTML", "outerHTML", "insertAdjacentHTML", "document.write", "http://",
                                   "https://", "eval(", kToken}) {
            TEST_ASSERT_NULL_MESSAGE(std::strstr(page, banned), banned);
        }
        for (const char* c = page; *c != '\0'; ++c) {  // ASCII only: no charset surprise on any browser
            TEST_ASSERT_TRUE(static_cast<unsigned char>(*c) < 0x80);
        }
    }
}

void test_the_panel_follows_the_mockup_and_builds_tape_only_from_the_key(void)
{
    const char* page = rb::diag::panelPage();
    // No request without a token; a stale answer after logout is dropped; poll every 2 s; old data cleared on login.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "async function poll(){clearTimeout(timer);if(!tok||busy)return;const g=gen;busy=true;"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(g!==gen){if(tok)poll();return}if(!tok)return;"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "timer=setTimeout(poll,2000)}"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "st=null;err=\"\";ex=null;render();poll();actions();if(op)track()}"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "a.classList.toggle(\"on\",k===v)"));  // UI-A2: the active entry
    const char* logs = rb::diag::logsPage();
    TEST_ASSERT_NOT_NULL(std::strstr(logs, "async function poll(){clearTimeout(timer);if(paused||!tok||busy)return;const g=gen;busy=true;"));
    TEST_ASSERT_NOT_NULL(std::strstr(logs, "a.classList.toggle(\"on\",a.dataset.v===\"logs\")"));
    // 429 on /logs: retry after the 60 s lock instead of stopping for good.
    TEST_ASSERT_NOT_NULL(std::strstr(logs, "if(/Bloqueado/.test(x.message)){if(!document.hidden)timer=setTimeout(poll,60000);return}"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "/api/state"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"tape\"in s"));  // no C: without the key (no deck on the menu)
    // CA5 (owner, T4): C: with its block, the MOTOR as read and, in menu-sio, that it does not play. No action.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"MOTOR \"+(t.motor?\"encendido\":\"apagado\")"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(!t.plays)v.append(el(\"span\",\"ro\",\"No se reproduce en este paquete\"));"));
    // The mockup's order: title, Wi-Fi and microSD cards, the drives, the tape, the sources, the footer.
    assertInOrder(page, {"Panel de control", "\"Wi-Fi\"", "\"microSD\"", "Unidades virtuales", "Cinta C:",
                         "Fuentes disponibles", "\"RetroBridge \\u00b7 \""});
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"Vac\\u00eda\""));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "Solo lectura"));      // future sections: read-only, with their stage
    TEST_ASSERT_NOT_NULL(std::strstr(page, "aria-disabled"));
    // The logs viewer stands apart: it never reads the panel state.
    TEST_ASSERT_NULL(std::strstr(rb::diag::logsPage(), "/api/state"));
    // The oldest lines leave the screen too when the browser drops them (no paging here: owner, T4).
    TEST_ASSERT_NOT_NULL(std::strstr(rb::diag::logsPage(), "for(const o of all.splice(0,1000))if(o.el)o.el.remove();"));
    TEST_ASSERT_NOT_NULL(std::strstr(rb::diag::logsPage(), "pila HTTP libre m\\u00edn \"+s.http_stack_free_min+\" B\""));
    TEST_ASSERT_NOT_NULL(std::strstr(rb::diag::logsPage(), "/api/logs"));
    TEST_ASSERT_NOT_NULL(std::strstr(rb::diag::logsPage(), "solo en la RAM"));
    // T4: the title, the buttons, the filters and the status stay in view while the lines scroll (sticky under
    // the 48 px header), and only the lines scroll.
    assertInOrder(rb::diag::logsPage(), {".top{position:sticky;top:48px;", "<div class=\"top\"><h1>Registros</h1>",
                                         "id=\"pause\"", "id=\"cats\"", "<div id=\"st\">sin conectar</div></div><pre id=\"out\">"});
}

// ---- T3e: the read-only views (plan revision 4, section 2.3) --------------------------------------------------
void test_the_views_explore_folders_read_only(void)
{
    const char* page = rb::diag::panelPage();
    // Routes: #microsd/a/b and #fuentes/<n>/a/b, each part percent-encoded; the folder is asked of /api/dir.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"/api/dir?src=\"+src+\"&path=\"+encodeURIComponent("));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "parts.map(x=>\"/\"+encodeURIComponent(x))"));
    // "Mas" asks for the page after the last entry (the cursor), never an offset.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "e.cur[to]=(l.dir?\"d:\":\"f:\")+l.name;e.off[to]=e.off[e.page]+e.entries.length}"));
    TEST_ASSERT_NULL(std::strstr(page, "from="));
    // An answer for a folder left behind, or after logout, is dropped.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(g!==gen||ex!==e)return;"));
    // A folder read marks the wait (the server is busy) and clears it on every outcome.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "waitSince=Date.now();try{const j=await (await get(q)).json();"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "waitSince=0;e.loading=false;e.at=Date.now();render()}"));
    // Each error code has its own words.
    for (const char* words : {"400:\"Ruta no v\\u00e1lida\"", "404:\"Carpeta no encontrada\"", "414:\"Ruta demasiado larga\"",
                              "503:\"No disponible, reintentando\"", "504:\"El servidor no responde\"",
                              "507:\"Carpeta con demasiadas subcarpetas para el panel\""}) {
        TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(page, words), words);
    }
    assertInOrder(page, {"\"\\u2191 Subir\"", "\"\\u00ab Anteriores\"", "\"Siguientes \\u00bb\""});
    // Closed strings (review of T3e): each pins one behaviour, so a change to it fails here.
    for (const char* pin : {
             "if(v===\"microsd\"){src=1;path=p.slice(1)}else if(v===\"fuentes\"&&p.length>1){src=parseInt(p[1],10)||0;path=p.slice(2)}",
             "else if(r.src<2||r.src>s.sources.length)root.append(el(\"p\",\"note\",\"Esa fuente no existe\"));",
             "up.href=link(base[0],base[1].concat(r.path.slice(0,-1)))",
             "if(step){if(!ex||ex.key!==key||ex.loading||(step>0?!ex.more:ex.page<1))return;ex.loading=true;ex.err=\"\";render()}",
             // T4 owner request: pages, not an ever longer list; only the shown page stays in memory.
             "e.entries=j.entries;e.page=to;",
             "if(e.cur[to])q+=\"&after=\"+encodeURIComponent(e.cur[to]);",
             "if(e.page>0||e.more){",
             "a.disabled=e.loading||!ok;",
             // The sidebar stays in view under the header; /logs drops the oldest lines from the screen too.
             "position:sticky;top:48px;height:calc(100vh - 48px);overflow-y:auto}",
             "e.err=ERR[c]||x.message;",
             "e.wait=step||/^(400|404|414|507)$/.test(c)?0:c===\"504\"?10000:2000}",
             "(ex.wait&&!ex.loading&&Date.now()-ex.at>=ex.wait))explore(r.src,r.path,0);",
             "root.textContent=\"\";seen=false;",
             "s.version;if(!seen)ex=null}",
             "if(!st){ex=null;",
             "if(s.sd&&s.sd_mb)g.append(card(",
             "function gb(mb){return (mb/1024).toFixed(1).replace(\".\",\",\")+\" GB\"}",
             "b.append(el(\"i\",i<=n?\"on\":null))",
         }) {
        TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(page, pin), pin);
    }
    // Both answers of /api/dir drop a stale one (a folder left, or a logout meanwhile).
    std::size_t guards = 0;
    for (const char* at = page; (at = std::strstr(at, "if(g!==gen||ex!==e)return;")) != nullptr; ++at) {
        ++guards;
    }
    TEST_ASSERT_EQUAL_size_t(2, guards);
    // Wi-Fi: words and bars from the RSSI; never the network name, IP or MAC.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "r>=-55?[\"Excelente\",4]:r>=-67?[\"Buena\",3]:r>=-75?[\"Regular\",2]:[\"D\\u00e9bil\",1]"));
    for (const char* banned : {"ssid", "s.ip", "s.mac"}) {
        TEST_ASSERT_NULL_MESSAGE(std::strstr(page, banned), banned);
    }
    // Each view names only what is still missing, with its stage.
    for (const char* later : {"Montar, expulsar y rebobinar llegan en E2.", "llegan en E3.", "Subir y borrar archivos llegan en E4.",
                              "Cambiar la red llega en E5."}) {
        TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(page, later), later);
    }
    // No buttons in the HTML but the shell's (menu, Entrar): E2's are built by the script, only with the write
    // token. The one write is the POST to /api/op with both tokens; nothing else writes.
    std::size_t buttons = 0;
    for (const char* at = page; (at = std::strstr(at, "<button")) != nullptr; ++at) {
        ++buttons;
    }
    TEST_ASSERT_EQUAL_size_t(2, buttons);
    const char* post = std::strstr(page, "method:");
    TEST_ASSERT_NOT_NULL(post);
    TEST_ASSERT_NULL(std::strstr(post + 1, "method:"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "fetch(\"/api/op\",{method:\"POST\",cache:\"no-store\",headers:{\"X-RB-Token\":tok,\"X-RB-Write\":wtok,"));
    for (const char* banned : {"PUT", "DELETE"}) {
        TEST_ASSERT_NULL_MESSAGE(std::strstr(page, banned), banned);
    }
}

// panel-control-web E2 T5: the page follows the mockups (UI-1a to UI-1g), checked by its closed strings.
void test_the_panel_actions_follow_ui_1(void)
{
    const char* page = rb::diag::panelPage();
    // UI-1a: actions only with the write token and the FujiNet's yes; a wrong token locks them again.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "function can(){return !!wtok&&acts===true}"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "Acciones bloqueadas. Para montar, desmontar o rebobinar, escribe el token de escritura"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "Token de escritura incorrecto. Las acciones vuelven a quedar bloqueadas."));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(!can())return;"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "sessionStorage.removeItem(\"rbtok\");sessionStorage.removeItem(\"rbwtok\")"));  // Salir
    // UI-1b: what replaces or cuts asks first; Cancelar sends nothing.
    for (const char* q : {"\\u00bfVolver al men\\u00fa?", "\\u00bfExpulsar C:?", "\\u00bfMontar \"+name+\" en D\"+d.n+\"?",
                          "\\u00bfMontar \"+name+\" en C:?"}) {
        TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(page, q), q);
    }
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(await ask("));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "no=btn(\"Cancelar\",false,()=>end(false))"));
    // UI-1c: one order at a time, its rid random and kept: a retry sends the same rid, never a new order.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "async function act(f,label,drv){if(op)return;"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "crypto.getRandomValues(a)"));
    // N2 H5: the POST leaves once, from the click; never again by itself (a reboot or an expired record would
    // run it twice). The definition and the one call: two.
    {
        int posts = 0;
        for (const char* at = std::strstr(page, "postOp(o)"); at != nullptr; at = std::strstr(at + 1, "postOp(o)")) {
            ++posts;
        }
        TEST_ASSERT_EQUAL_INT(2, posts);
    }
    TEST_ASSERT_NULL(std::strstr(page, "o.re"));
    {
        int methods = 0;
        for (const char* at = std::strstr(page, "POST"); at != nullptr; at = std::strstr(at + 1, "POST")) {
            ++methods;
        }
        TEST_ASSERT_EQUAL_INT(1, methods);  // one way to send an order, in any spelling
    }
    TEST_ASSERT_NOT_NULL(std::strstr(page, "No se sabe si la orden lleg\\u00f3 a la FujiNet."));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "sessionStorage.removeItem(\"rbop\")"));  // Salir drops the pending order
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(m&&!await ask("));  // D1 serving the menu asks too
    // T6 on the board: a mount on D1 while it serves the menu only assigns the image (A boots it); D1 keeps the menu.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"Men\\u00fa RetroBridge \\u00b7 arranca \"+d.name+\" con A\""));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"men\\u00fa \\u00b7 arranca con A\""));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "queda asignada y arranca al pulsar A en el men\\u00fa del 65XE."));
    TEST_ASSERT_NULL(std::strstr(page, "deja de servir el men"));
    TEST_ASSERT_NULL(std::strstr(page, "arranca al encender"));
    // UI-1d: one text per result; none shows a path, an address or a token.
    for (const char* r : {"atari_busy:", "atari_unknown:", "tape_in_use:", "not_found:", "refused:", "busy:", "no_tape:",
                          "unavailable:", "failed:", "409:", "413:", "414:", "422:", "429:", "503:"}) {
        TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(page, r), r);
    }
    // UI-1e: a pending order is kept in the tab and asked for by its rid after a reload.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "op=JSON.parse(sessionStorage.getItem(\"rbop\")||\"null\")"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "fetch(\"/api/op?rid=\"+o.rid,"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "Resultado ya no disponible (termin\\u00f3 hace m\\u00e1s de 2 minutos o la FujiNet se reinici\\u00f3)."));
    // UI-1f: running or unknown pauses drives and tape; "Volver al men\u00fa" stays and does not unlock.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "function paused(){return !st||st.atari===\"running\"||st.atari===\"unknown\"}"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "btn(\"Volver al men\\u00fa\",!!op,"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "btn(\"Desmontar\",!!op||paused(),"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\\u00abVolver al men\\u00fa\\u00bb no las desbloquea."));
    // UI-1g: E1's look: the same cards, icons and pager; no new external resource (the test above).
    TEST_ASSERT_NOT_NULL(std::strstr(page, "\"card drv\"+(full?\" full\":\"\")+(hi===d.n?\" hi\":\"\")"));
    // microSD: root only (the menu's catalog); .xex only on D1; .cas only on C: where it plays.
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(can()&&k&&(r.src>1||!r.path.length))"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "if(k===\"XEX\"&&d.n!==1)continue;"));
    TEST_ASSERT_NOT_NULL(std::strstr(page, "C: no se reproduce en este paquete"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ring_keeps_lines_in_order_with_seq_and_time);
    RUN_TEST(test_ring_overwrites_oldest_and_counts_dropped);
    RUN_TEST(test_ring_long_line_takes_consecutive_slots_in_one_hold);
    RUN_TEST(test_ring_cuts_only_beyond_the_parts_and_counts_it);
    RUN_TEST(test_ring_concurrent_writers_and_reader);
    RUN_TEST(test_api_holds_the_lock_one_slot_at_a_time);
    RUN_TEST(test_lock_stats_keep_the_maxima);
    RUN_TEST(test_lock_stats_read_while_written_under_a_lock);
    RUN_TEST(test_parse_level_strips_the_esp_log_prefix);
    RUN_TEST(test_redactor_hides_registered_secrets);
    RUN_TEST(test_redactor_hides_secret_prefix_at_a_cut_end);
    RUN_TEST(test_redactor_masks_mac_and_ipv4);
    RUN_TEST(test_redactor_cleans_control_bytes_and_colours);
    RUN_TEST(test_redactor_never_overflows_out);
    RUN_TEST(test_capture_formats_redacts_and_pushes);
    RUN_TEST(test_capture_cut_line_does_not_leak_secret);
    RUN_TEST(test_capture_keeps_a_long_line_whole);
    RUN_TEST(test_capture_measures_the_sio_task_apart);
    RUN_TEST(test_summary_line_names_every_measure);
    RUN_TEST(test_api_is_off_without_a_valid_token);
    RUN_TEST(test_api_serves_only_local_peers);
    RUN_TEST(test_api_requires_the_token_and_locks_out);
    RUN_TEST(test_api_logs_since_with_gap_and_limit);
    RUN_TEST(test_api_logs_stop_before_overflowing_out);
    RUN_TEST(test_api_status_is_json_and_reads_nothing_else);
    RUN_TEST(test_api_page_and_unknown_paths);
    RUN_TEST(test_api_state_needs_token_local_peer_and_honours_lockout);
    RUN_TEST(test_api_state_is_the_formatted_state_without_tape_in_menu_sio);
    RUN_TEST(test_api_state_with_tape_and_redacted_names);
    RUN_TEST(test_api_state_without_a_state_is_503_and_empty);
    RUN_TEST(test_the_panel_is_served_at_root_without_token_to_local_peers_only);
    RUN_TEST(test_both_pages_share_the_shell_of_the_mockup);
    RUN_TEST(test_no_page_has_html_sinks_external_resources_or_the_token);
    RUN_TEST(test_the_panel_follows_the_mockup_and_builds_tape_only_from_the_key);
    RUN_TEST(test_the_views_explore_folders_read_only);
    RUN_TEST(test_the_panel_actions_follow_ui_1);
    return UNITY_END();
}
