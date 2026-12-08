// panel-control-web E2 T4 (plan rev. 3, 2.3-2.4): POST and GET /api/op, without a network or an ESP32.
#include <cstdio>
#include <cstring>
#include <string>

#include "rb/diag/diag_api.hpp"
#include "rb/diag/log_ring.hpp"
#include "rb/diag/op_api.hpp"
#include "rb/diag/op_registry.hpp"
#include "rb/diag/redactor.hpp"
#include "unity.h"

using rb::diag::DiagApi;
using rb::diag::OpApi;
using rb::diag::OpOrder;
using rb::diag::OpRegistry;

namespace {

constexpr const char* kRead = "lectura-token-0123456789";
constexpr const char* kWrite = "escritura-token-abcdefgh";
constexpr const char* kRid = "00112233445566778899aabbccddeeff";
constexpr const char* kRid2 = "ffeeddccbbaa99887766554433221100";
constexpr uint32_t kLan = 0xC0A80105u;  // 192.168.1.5, host byte order

struct NoLock final : rb::diag::RingLock {
    void lock() noexcept override {}
    void unlock() noexcept override {}
};

struct FakeSink final : rb::diag::OpSink {
    bool available(uint8_t op) const noexcept override { return op != 4 && op != 5 ? true : tape; }
    bool post(const OpOrder& order, uint32_t& boxTicket) noexcept override
    {
        if (full) {
            return false;
        }
        last = order;
        ++posts;
        boxTicket = 100 + static_cast<uint32_t>(posts);
        return true;
    }
    bool result(uint32_t boxTicket, uint8_t& out) noexcept override
    {
        if (!answered || boxTicket != 100 + static_cast<uint32_t>(posts)) {
            return false;
        }
        answered = false;
        out = answer;
        return true;
    }
    bool tape = true;
    bool full = false;
    bool answered = false;
    uint8_t answer = 2;  // done
    int posts = 0;
    OpOrder last;
};

struct Rig {
    rb::diag::LogEntry slots[4];
    NoLock lock;
    rb::diag::LogRing ring{slots, 4, lock};
    DiagApi read{ring};
    OpRegistry registry{77};
    FakeSink sink;
    OpApi api{read, registry, sink};
    char out[512] = {};
    OpApi::Work work;
    std::string host = "192.168.1.9";
    std::string origin = "http://192.168.1.9";

    Rig()
    {
        TEST_ASSERT_TRUE(read.configure(kRead, std::strlen(kRead)) == DiagApi::Config::Enabled);
        TEST_ASSERT_TRUE(api.configure(kWrite, std::strlen(kWrite)) == OpApi::Config::Enabled);
    }
    OpApi::Head head(std::size_t length, uint64_t nowUs = 1000000) const
    {
        OpApi::Head h;
        h.readToken = kRead;
        h.writeToken = kWrite;
        h.origin = origin.c_str();
        h.host = host.c_str();
        h.peerKnown = true;
        h.peerIpv4 = kLan;
        h.nowUs = nowUs;
        h.contentLength = length;
        return h;
    }
    OpApi::Response post(const std::string& body, OpApi::Head h)
    {
        std::memcpy(work.body, body.data(), body.size() < sizeof work.body ? body.size() : 0);
        return api.post(h, work, body.size(), out, sizeof out);
    }
    OpApi::Response post(const std::string& body) { return post(body, head(body.size())); }
    OpApi::Response get(const char* query, uint64_t nowUs = 2000000)
    {
        return api.get(query, kRead, true, kLan, nowUs, out, sizeof out);
    }
};

std::string mountBody(const char* rid, const char* path = "%2Fdemo-uno.atr", const char* drive = "2")
{
    return std::string("rid=") + rid + "&op=mount&drive=" + drive + "&src=1&path=" + path;
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_a_mount_is_accepted_with_both_tokens_and_the_same_origin()
{
    Rig rig;
    const auto r = rig.post(mountBody(kRid));
    TEST_ASSERT_EQUAL_INT(202, r.status);
    TEST_ASSERT_EQUAL_STRING("{\"ticket\":\"77.1\"}", rig.out);
    TEST_ASSERT_EQUAL_INT(1, rig.sink.posts);
    TEST_ASSERT_EQUAL_UINT8(2, rig.sink.last.op);
    TEST_ASSERT_EQUAL_UINT8(2, rig.sink.last.drive);
    TEST_ASSERT_EQUAL_UINT16(1, rig.sink.last.source);
    TEST_ASSERT_EQUAL_STRING("/demo-uno.atr", rig.sink.last.path);
    TEST_ASSERT_EQUAL_UINT16(13, rig.sink.last.pathLength);
}

// CA2: each token alone, a swapped pair, an absent, null or foreign Origin: 403 and nothing posted.
void test_each_token_and_the_origin_are_required()
{
    Rig rig;
    const std::string body = mountBody(kRid);
    auto h = rig.head(body.size());
    h.writeToken = nullptr;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h = rig.head(body.size());
    h.readToken = nullptr;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h = rig.head(body.size());
    h.readToken = kWrite;  // a token never serves for the other
    h.writeToken = kRead;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h = rig.head(body.size());
    h.writeToken = kWrite;
    h.readToken = kRead;
    h.origin = nullptr;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h.origin = "null";
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h.origin = "http://evil.example";
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h.origin = "https://192.168.1.9";
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h.origin = "http://192.168.1.9:8080";
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h.origin = "http://192.168.1.9";
    h.headerTooLong = true;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h.headerTooLong = false;
    h.peerIpv4 = 0x08080808u;  // not the local network
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    TEST_ASSERT_EQUAL_INT(0, rig.sink.posts);
}

void test_bad_tokens_lock_out_for_a_minute()
{
    Rig rig;
    const std::string body = mountBody(kRid);
    auto h = rig.head(body.size());
    h.writeToken = "otro-token-de-escritura";
    for (uint32_t i = 0; i < DiagApi::kMaxFailures; ++i) {
        TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    }
    TEST_ASSERT_EQUAL_INT(429, rig.post(body, rig.head(body.size())).status);  // even the right ones
    TEST_ASSERT_EQUAL_INT(202, rig.post(body, rig.head(body.size(), 1000000 + DiagApi::kLockoutUs)).status);
}

void test_a_write_token_like_the_read_token_turns_actions_off()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.api.configure(kRead, std::strlen(kRead)) == OpApi::Config::SameAsRead);
    TEST_ASSERT_FALSE(rig.api.enabled());
    TEST_ASSERT_EQUAL_INT(403, rig.post(mountBody(kRid)).status);
    TEST_ASSERT_TRUE(rig.api.configure("", 0) == OpApi::Config::NoToken);
    TEST_ASSERT_TRUE(rig.api.configure("corto", 5) == OpApi::Config::BadToken);
    TEST_ASSERT_EQUAL_INT(403, rig.post(mountBody(kRid)).status);
    TEST_ASSERT_EQUAL_INT(200, rig.get(nullptr).status);
    TEST_ASSERT_EQUAL_STRING("{\"actions\":false,\"tape\":true}", rig.out);
}

// H4: 413 before the body is read; a decoded path over 255 bytes: 414; the worst case of 255 bytes fits.
void test_body_and_path_limits()
{
    Rig rig;
    auto h = rig.head(OpApi::kMaxBody + 1);
    TEST_ASSERT_EQUAL_INT(413, rig.api.precheck(h, rig.out, sizeof rig.out).status);
    TEST_ASSERT_EQUAL_INT(0, rig.api.precheck(rig.head(OpApi::kMaxBody), rig.out, sizeof rig.out).status);
    std::string worst = "%2F";
    for (int i = 0; i < 254; ++i) {
        worst += "%41";
    }
    const std::string fits = mountBody(kRid, worst.c_str());
    TEST_ASSERT_TRUE(fits.size() <= OpApi::kMaxBody);
    TEST_ASSERT_EQUAL_INT(202, rig.post(fits).status);
    TEST_ASSERT_EQUAL_UINT16(255, rig.sink.last.pathLength);
    const std::string over = mountBody(kRid2, (worst + "%41").c_str());
    TEST_ASSERT_EQUAL_INT(414, rig.post(over).status);
}

void test_malformed_bodies_are_400()
{
    Rig rig;
    const char* bad[] = {
        "rid=00&op=mount&drive=2&src=1&path=%2Fa.atr",                          // short rid
        "op=mount&drive=2&src=1&path=%2Fa.atr",                                 // no rid
        "rid=00112233445566778899aabbccddeeff&op=format",                       // unknown op
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=9&src=1&path=%2Fa.atr",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=0&path=%2Fa.atr",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=9&path=%2Fa.atr",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=1&path=a.atr",  // not absolute
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=1&path=%2Fa%0A.atr",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=1&path=%2Fa%00.atr",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=1&path=%2Fa%2",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=1&path=%2Fa&path=%2Fb",
        "rid=00112233445566778899aabbccddeeff&op=mount&drive=2&src=1&path=%2Fa.atr&x=1",
        "rid=00112233445566778899aabbccddeeff&op=unmount&drive=1",
        "rid=00112233445566778899aabbccddeeff&op=menu&src=1",
        "rid=00112233445566778899aabbccddeeff&op=eject&drive=2",
        "rid=00112233445566778899aabbccddeeff&op",
    };
    for (const char* body : bad) {
        const auto r = rig.post(body);
        if (r.status != 400) {
            TEST_FAIL_MESSAGE(body);
        }
    }
    TEST_ASSERT_EQUAL_INT(0, rig.sink.posts);
}

// H3: same rid and data, the same ticket and nothing posted again; other data, 422; another rid, 409.
void test_tickets_are_idempotent_and_one_order_runs_at_a_time()
{
    Rig rig;
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid)).status);
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid)).status);
    TEST_ASSERT_EQUAL_STRING("{\"ticket\":\"77.1\"}", rig.out);
    TEST_ASSERT_EQUAL_INT(1, rig.sink.posts);
    TEST_ASSERT_EQUAL_INT(422, rig.post(mountBody(kRid, "%2Fdemo-dos.atr")).status);
    TEST_ASSERT_EQUAL_INT(409, rig.post(mountBody(kRid2)).status);
    rig.sink.answered = true;  // the SIO task answers: the next request collects it
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid2)).status);
    TEST_ASSERT_EQUAL_STRING("{\"ticket\":\"77.2\"}", rig.out);
    TEST_ASSERT_EQUAL_INT(2, rig.sink.posts);
}

void test_a_full_mailbox_or_a_missing_cassette_is_503_and_leaves_nothing_pending()
{
    Rig rig;
    rig.sink.full = true;
    TEST_ASSERT_EQUAL_INT(503, rig.post(mountBody(kRid)).status);
    rig.sink.full = false;
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid2)).status);  // withdrawn: not busy
    rig.sink.tape = false;
    rig.sink.answered = true;
    const std::string tape = std::string("rid=") + kRid + "&op=tape&src=1&path=%2Fjuego.cas";
    TEST_ASSERT_EQUAL_INT(503, rig.post(tape).status);
}

// The result is kept after the page stopped waiting: by ticket and by rid; another boot's ticket is 404.
void test_the_result_is_found_by_ticket_and_by_rid()
{
    Rig rig;
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid)).status);
    TEST_ASSERT_EQUAL_INT(200, rig.get("ticket=77.1").status);
    TEST_ASSERT_EQUAL_STRING("{\"ticket\":\"77.1\",\"state\":\"pending\",\"op\":\"mount\",\"drive\":2}", rig.out);
    rig.sink.answered = true;
    rig.sink.answer = 10;  // atari_busy
    TEST_ASSERT_EQUAL_INT(200, rig.get("rid=00112233445566778899aabbccddeeff").status);
    TEST_ASSERT_EQUAL_STRING(
        "{\"ticket\":\"77.1\",\"state\":\"done\",\"op\":\"mount\",\"drive\":2,\"result\":\"atari_busy\"}", rig.out);
    TEST_ASSERT_EQUAL_INT(404, rig.get("ticket=76.1").status);
    TEST_ASSERT_EQUAL_INT(404, rig.get("ticket=77.1", 2000000 + 121000000ull).status);  // kept 2 min
    TEST_ASSERT_EQUAL_INT(400, rig.get("ticket=77").status);
    TEST_ASSERT_EQUAL_INT(400, rig.get("rid=zz").status);
    TEST_ASSERT_EQUAL_INT(400, rig.get("otra=1").status);
    TEST_ASSERT_EQUAL_INT(401, rig.api.get("ticket=77.1", kWrite, true, kLan, 2000000, rig.out, sizeof rig.out).status);
}

void test_the_finished_order_is_logged_without_its_path()
{
    static std::string line;
    line.clear();
    Rig rig;
    rig.api.setLog([](uint32_t boot, uint32_t ticket, uint8_t op, uint8_t drive, uint8_t result) {
        char text[96];
        std::snprintf(text, sizeof text, "web_op ticket=%lu.%lu op=%s drive=%u result=%s",
                      static_cast<unsigned long>(boot), static_cast<unsigned long>(ticket), OpApi::opName(op),
                      static_cast<unsigned>(drive), OpApi::resultName(result));
        line = text;
    });
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid)).status);
    rig.sink.answered = true;
    rig.api.collect(3000);
    TEST_ASSERT_EQUAL_STRING("web_op ticket=77.1 op=mount drive=2 result=done", line.c_str());
}

// A path the redactor would change (a secret in it) is not opened, as in /api/dir.
void test_a_path_the_redactor_would_hide_is_refused()
{
    Rig rig;
    rb::diag::Redactor redactor;
    TEST_ASSERT_TRUE(redactor.addSecret("secreto", 7));
    rig.api.setRedactor(&redactor);
    TEST_ASSERT_EQUAL_INT(400, rig.post(mountBody(kRid, "%2Fsecreto.atr")).status);
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid, "%2Fdemo.atr")).status);
}

// Review T4 (tests): every operation reaches the sink with its own code and drive; empty drive or source refused.
void test_each_operation_is_accepted_with_its_fields()
{
    struct Case {
        const char* body;
        uint8_t op;
        uint8_t drive;
        uint16_t source;
        const char* path;
    };
    const Case cases[] = {
        {"op=menu", 0, 0, 0, ""},
        {"op=menu&drive=0", 0, 0, 0, ""},
        {"op=rewind", 1, 0, 0, ""},
        {"op=mount&drive=1&src=8&path=%2Fa+b.atr", 2, 1, 8, "/a b.atr"},
        {"op=mount&drive=8&src=2&path=%2Fx.xex", 2, 8, 2, "/x.xex"},
        {"op=unmount&drive=2", 3, 2, 0, ""},
        {"op=unmount&drive=8", 3, 8, 0, ""},
        {"op=tape&src=1&path=%2Fjuego.cas", 4, 0, 1, "/juego.cas"},
        {"op=eject", 5, 0, 0, ""},
    };
    int n = 0;
    for (const Case& c : cases) {
        Rig rig;
        char rid[33];
        std::snprintf(rid, sizeof rid, "%032x", ++n);
        const std::string body = std::string("rid=") + rid + "&" + c.body;
        const auto r = rig.post(body);
        if (r.status != 202) {
            TEST_FAIL_MESSAGE(c.body);
        }
        TEST_ASSERT_EQUAL_UINT8(c.op, rig.sink.last.op);
        TEST_ASSERT_EQUAL_UINT8(c.drive, rig.sink.last.drive);
        TEST_ASSERT_EQUAL_UINT16(c.source, rig.sink.last.source);
        TEST_ASSERT_EQUAL_STRING(c.path, rig.sink.last.path);
    }
    const char* refused[] = {
        "op=mount&src=1&path=%2Fa.atr",           // no drive
        "op=mount&drive=0&src=1&path=%2Fa.atr",
        "op=mount&drive=&src=1&path=%2Fa.atr",    // empty number
        "op=mount&drive=2&src=&path=%2Fa.atr",
        "op=mount&drive=2&src=1&path=",           // empty path
        "op=tape&src=1",                          // no path
        "op=unmount",
        "op=menu%00x",                            // an inner NUL
        "op=menu&op=menu",
        "op=menu&drive=0&drive=0",
        "op=mount&drive=2&src=1&src=1&path=%2Fa.atr",
    };
    Rig rig;
    for (const char* body : refused) {
        const auto r = rig.post(std::string("rid=") + kRid + "&" + body);
        if (r.status != 400) {
            TEST_FAIL_MESSAGE(body);
        }
    }
    TEST_ASSERT_EQUAL_INT(400, rig.post(std::string("rid=") + kRid + "&rid=" + kRid + "&op=menu").status);
    TEST_ASSERT_EQUAL_INT(400, rig.post("rid=zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz&op=menu").status);
    TEST_ASSERT_EQUAL_INT(0, rig.sink.posts);
}

// Each field is in the fingerprint: the same rid with another drive, source, operation or last byte is 422.
void test_the_same_rid_with_any_other_field_is_422()
{
    Rig rig;
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid, "%2Fdemo-uno.atr", "2")).status);
    TEST_ASSERT_EQUAL_INT(422, rig.post(mountBody(kRid, "%2Fdemo-uno.atr", "3")).status);
    TEST_ASSERT_EQUAL_INT(422, rig.post(mountBody(kRid, "%2Fdemo-uno.atx", "2")).status);
    TEST_ASSERT_EQUAL_INT(422, rig.post(std::string("rid=") + kRid + "&op=mount&drive=2&src=2&path=%2Fdemo-uno.atr").status);
    TEST_ASSERT_EQUAL_INT(422, rig.post(std::string("rid=") + kRid + "&op=tape&src=1&path=%2Fdemo-uno.atr").status);
    TEST_ASSERT_EQUAL_INT(1, rig.sink.posts);
}

void test_names_of_operations_and_results()
{
    const char* ops[] = {"menu", "rewind", "mount", "unmount", "tape", "eject"};
    for (uint8_t i = 0; i < 6; ++i) {
        TEST_ASSERT_EQUAL_STRING(ops[i], OpApi::opName(i));
    }
    TEST_ASSERT_EQUAL_STRING("?", OpApi::opName(6));
    const char* results[] = {"idle",     "pending", "done",      "no_tape",    "tape_in_use", "busy",
                             "unavailable", "failed", "not_found", "refused", "atari_busy", "atari_unknown"};
    for (uint8_t i = 0; i < 12; ++i) {
        TEST_ASSERT_EQUAL_STRING(results[i], OpApi::resultName(i));
    }
    TEST_ASSERT_EQUAL_STRING("?", OpApi::resultName(12));
}

// One lockout for both tokens. N2 H4: a good read token never clears the write token's failures.
void test_the_lockout_is_shared_and_a_good_read_keeps_write_failures()
{
    Rig rig;
    const std::string body = mountBody(kRid);
    auto bad = rig.head(body.size());
    bad.writeToken = "otro-token-de-escritura";
    for (int i = 0; i < 4; ++i) {
        TEST_ASSERT_EQUAL_INT(403, rig.post(body, bad).status);
    }
    TEST_ASSERT_EQUAL_INT(200, rig.get(nullptr).status);  // good read token: the write count stays
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, bad).status);
    TEST_ASSERT_TRUE(rig.read.lockedOut(1000001));  // the fifth write failure locks
    TEST_ASSERT_EQUAL_INT(429, rig.post(body, rig.head(body.size(), 1000001)).status);

    Rig other;  // a bad GET counts too, and locks POST
    for (int i = 0; i < 5; ++i) {
        TEST_ASSERT_EQUAL_INT(401, other.api.get(nullptr, "malo-malo-malo-malo", true, kLan, 2000000, other.out, sizeof other.out).status);
    }
    TEST_ASSERT_TRUE(other.read.lockedOut(2000001));
    TEST_ASSERT_EQUAL_INT(429, other.post(body, other.head(body.size(), 2000001)).status);
}

// N2 H3: the path follows /api/dir's rules: absolute, no empty, "." or ".." component, no '\'.
void test_op_paths_follow_the_dir_rules()
{
    Rig rig;
    for (const char* p : {"%2Fa%2F..%2Fb.atr", "%2Fa%2F%2Fb.atr", "%2Fa%5Cb.atr", "%2F", "%2F.%2Fb.atr", "%2Fa%2F"}) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(400, rig.post(mountBody(kRid, p)).status, p);
    }
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid, "%2FJuegos%2Fdemo.atr")).status);
}

// Review T4 (security): the Host is an IPv4 address (a rebound name is refused), peer and read API checked.
void test_host_peer_and_read_api()
{
    Rig rig;
    const std::string body = mountBody(kRid);
    auto h = rig.head(body.size());
    rig.host = "atacante.example";
    rig.origin = "http://atacante.example";
    h = rig.head(body.size());
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    for (const char* host : {"", "1.2.3", "1.2.3.4.5", "1.2.3.4:", "1.2.3.4:abc", "1..2.3", "1234.1.1.1"}) {
        rig.host = host;
        rig.origin = std::string("http://") + host;
        h = rig.head(body.size());
        if (rig.post(body, h).status != 403) {
            TEST_FAIL_MESSAGE(host);
        }
    }
    rig.host = "192.168.1.9:80";
    rig.origin = "http://192.168.1.9:80";
    TEST_ASSERT_EQUAL_INT(202, rig.post(body).status);
    h = rig.head(body.size());
    h.host = nullptr;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    h = rig.head(body.size());
    h.peerKnown = false;
    TEST_ASSERT_EQUAL_INT(403, rig.post(body, h).status);
    TEST_ASSERT_EQUAL_INT(1, rig.sink.posts);
    TEST_ASSERT_TRUE(rig.read.configure("", 0) == DiagApi::Config::NoToken);
    TEST_ASSERT_EQUAL_INT(503, rig.post(body).status);
    TEST_ASSERT_EQUAL_INT(503, rig.get(nullptr).status);
}

// The firmware's length is checked again: a body longer than kMaxBody is never written past the buffer.
void test_post_checks_the_length_it_is_given()
{
    Rig rig;
    auto h = rig.head(10);
    TEST_ASSERT_EQUAL_INT(413, rig.api.post(h, rig.work, OpApi::kMaxBody + 1, rig.out, sizeof rig.out).status);
    TEST_ASSERT_EQUAL_INT(0, rig.sink.posts);
}

void test_the_write_token_file()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.api.configure("escritura-token-abcdefgh\r\n", 26) == OpApi::Config::Enabled);
    TEST_ASSERT_EQUAL_INT(202, rig.post(mountBody(kRid)).status);
    TEST_ASSERT_TRUE(rig.api.configure("escritura token abcdefgh", 24) == OpApi::Config::BadToken);
    const std::string longToken(65, 'a');
    TEST_ASSERT_TRUE(rig.api.configure(longToken.c_str(), longToken.size()) == OpApi::Config::BadToken);
    TEST_ASSERT_FALSE(rig.api.enabled());
}

void test_get_queries_must_be_whole()
{
    Rig rig;
    TEST_ASSERT_EQUAL_INT(400, rig.get("ticket=77.").status);
    TEST_ASSERT_EQUAL_INT(400, rig.get("ticket=.1").status);
    TEST_ASSERT_EQUAL_INT(400, rig.get("rid=zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz").status);
    TEST_ASSERT_EQUAL_INT(404, rig.get("rid=00112233445566778899aabbccddeeff").status);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_mount_is_accepted_with_both_tokens_and_the_same_origin);
    RUN_TEST(test_each_token_and_the_origin_are_required);
    RUN_TEST(test_bad_tokens_lock_out_for_a_minute);
    RUN_TEST(test_a_write_token_like_the_read_token_turns_actions_off);
    RUN_TEST(test_body_and_path_limits);
    RUN_TEST(test_malformed_bodies_are_400);
    RUN_TEST(test_tickets_are_idempotent_and_one_order_runs_at_a_time);
    RUN_TEST(test_a_full_mailbox_or_a_missing_cassette_is_503_and_leaves_nothing_pending);
    RUN_TEST(test_the_result_is_found_by_ticket_and_by_rid);
    RUN_TEST(test_the_finished_order_is_logged_without_its_path);
    RUN_TEST(test_a_path_the_redactor_would_hide_is_refused);
    RUN_TEST(test_each_operation_is_accepted_with_its_fields);
    RUN_TEST(test_the_same_rid_with_any_other_field_is_422);
    RUN_TEST(test_names_of_operations_and_results);
    RUN_TEST(test_the_lockout_is_shared_and_a_good_read_keeps_write_failures);
    RUN_TEST(test_op_paths_follow_the_dir_rules);
    RUN_TEST(test_host_peer_and_read_api);
    RUN_TEST(test_post_checks_the_length_it_is_given);
    RUN_TEST(test_the_write_token_file);
    RUN_TEST(test_get_queries_must_be_whole);
    return UNITY_END();
}
