// panel-control-web E1, T1: the read-only state the panel shows (plan panel-control-web-e1 §2, §5).
// PanelState is a plain snapshot; formatState writes it as JSON for GET /api/state.
#include <cstdio>
#include <cstring>
#include <string>

#include "rb/diag/panel_state.hpp"
#include "rb/diag/redactor.hpp"
#include "unity.h"

using rb::diag::formatState;
using rb::diag::PanelState;
using rb::diag::Redactor;

void setUp(void) {}
void tearDown(void) {}

namespace {

void put(char* dst, std::size_t cap, const char* text)
{
    std::snprintf(dst, cap, "%s", text);
}

PanelState sample(bool tape)
{
    PanelState s{};
    put(s.package, sizeof s.package, tape ? "menu-sio-cinta" : "menu-sio");
    put(s.version, sizeof s.version, "133e10c");
    put(s.wifi, sizeof s.wifi, "connected");
    s.sdPresent = true;
    put(s.drives[0].name, sizeof s.drives[0].name, "MENU");
    s.drives[0].present = true;
    s.drives[0].writeProtected = true;
    put(s.drives[1].name, sizeof s.drives[1].name, "Aztec Challenge (1983).atr");
    s.drives[1].present = true;
    s.sourceCount = 2;
    put(s.sources[0], sizeof s.sources[0], "microSD");
    put(s.sources[1], sizeof s.sources[1], "tnfs casa");
    s.tapeCapable = tape;
    s.hasTape = tape;
    if (tape) {
        put(s.tape.name, sizeof s.tape.name, "180 (1986).cas");
        s.tape.mounted = true;
        s.tape.plays = true;
        s.tape.motor = true;
        s.tape.segment = 12;
        s.tape.total = 347;
    }
    return s;
}

std::string format(const PanelState& s, const Redactor& r)
{
    static char out[4096];
    const std::size_t n = formatState(s, r, out, sizeof out);
    return std::string(out, n);
}

// Minimal JSON check: balanced {} [] outside strings, every string closed, no raw control bytes.
bool looksLikeJson(const std::string& j)
{
    int depth = 0;
    bool inString = false;
    for (std::size_t i = 0; i < j.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(j[i]);
        if (c < 0x20) return false;
        if (inString) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') inString = false;
            continue;
        }
        if (c == '"') inString = true;
        else if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') { if (--depth < 0) return false; }
    }
    return !j.empty() && depth == 0 && !inString && j.front() == '{' && j.back() == '}';
}

}  // namespace

void test_state_is_json_with_drives_sources_and_capabilities(void)
{
    Redactor r;
    const std::string j = format(sample(false), r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"package\":\"menu-sio\""));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"wifi\":\"connected\""));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"sd\":true"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "{\"n\":1,\"name\":\"MENU\",\"present\":true,\"ro\":true}"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "{\"n\":8,\"name\":\"\",\"present\":false,\"ro\":false}"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"sources\":[\"microSD\",\"tnfs casa\"]"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"tape_capable\":false"));
}

// Without a deck on the menu the key is absent, not null, so the page builds no Cinta section.
void test_menu_sio_has_no_tape_key(void)
{
    Redactor r;
    const std::string j = format(sample(false), r);
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "\"tape\""));
}

// CA5 as changed by the owner in T4: menu-sio shows C: too, saying it does not play, with the MOTOR as read.
// E2 T5: the 65XE state and D1, for the page's paused actions (UI-1f).
void test_the_atari_state_and_d1_are_named(void)
{
    Redactor r;
    PanelState s = sample(false);
    s.atari = 3;
    s.d1Menu = true;
    TEST_ASSERT_NOT_NULL(std::strstr(format(s, r).c_str(), "\"atari\":\"running\",\"d1_menu\":true,\"drives\":["));
    s.atari = 2;
    TEST_ASSERT_NOT_NULL(std::strstr(format(s, r).c_str(), "\"atari\":\"menu\""));
    s.atari = 9;  // never a value outside the four
    TEST_ASSERT_NOT_NULL(std::strstr(format(s, r).c_str(), "\"atari\":\"unknown\""));
}

void test_menu_sio_shows_its_tape_that_does_not_play(void)
{
    Redactor r;
    PanelState s = sample(false);
    s.hasTape = true;
    put(s.tape.name, sizeof s.tape.name, "KARATE.CAS");
    s.tape.mounted = true;
    s.tape.motor = true;
    s.tape.segment = 0;
    s.tape.total = 12;
    const std::string j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL(std::strstr(
        j.c_str(),
        "\"tape_capable\":false,\"tape\":{\"name\":\"KARATE.CAS\",\"mounted\":true,\"plays\":false,\"motor\":true,\"segment\":0,\"total\":12}"));
}

// panel-cinta-fsk: an FSK run that plays adds its percent; a record keeps the tape as before (no "run").
void test_an_fsk_run_shows_its_percent(void)
{
    Redactor r;
    PanelState s = sample(true);
    s.tape.segment = 0;
    s.tape.total = 1;
    s.tape.fsk = true;
    s.tape.percent = 43;
    const std::string j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(j.c_str(), "\"segment\":0,\"total\":1,\"run\":43}"), j.c_str());
}

// panel-cinta-tiempo: a tape with a length adds the time played and its length (ms); none keeps the JSON as before.
void test_the_tape_shows_its_time(void)
{
    Redactor r;
    PanelState s = sample(true);
    s.tape.atMs = 12345;
    s.tape.lenMs = 280500;
    const std::string j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(j.c_str(), "\"total\":347,\"at\":12345,\"len\":280500}"), j.c_str());
}

void test_menu_sio_cinta_shows_the_tape(void)
{
    Redactor r;
    const std::string j = format(sample(true), r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"tape_capable\":true"));
    TEST_ASSERT_NOT_NULL(
        std::strstr(j.c_str(), "\"tape\":{\"name\":\"180 (1986).cas\",\"mounted\":true,\"plays\":true,\"motor\":true,\"segment\":12,\"total\":347}"));
}

// The redactor turns control bytes into a space (as in the log); bytes above 0x7e become '?'.
void test_quotes_backslashes_and_odd_bytes_stay_inside_their_string(void)
{
    Redactor r;
    PanelState s = sample(false);
    put(s.drives[2].name, sizeof s.drives[2].name, "a\"b\\c\nd\x01\x9b" "e");
    s.drives[2].present = true;
    const std::string j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"name\":\"a\\\"b\\\\c d ?e\""));
}

// CA3: a name that looks like network data comes out as the log shows it: redacted.
void test_network_looking_names_are_redacted(void)
{
    Redactor r;
    TEST_ASSERT_TRUE(r.addSecret("MiRedCasa", 9));
    PanelState s = sample(false);
    put(s.drives[3].name, sizeof s.drives[3].name, "192.168.1.20.atr");
    put(s.drives[4].name, sizeof s.drives[4].name, "aa:bb:cc:dd:ee:ff");
    put(s.sources[1], sizeof s.sources[1], "MiRedCasa");
    const std::string j = format(s, r);
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "192.168.1.20"));
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "aa:bb:cc"));
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "MiRedCasa"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "x.x.x.x"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\\u003coculto\\u003e"));  // "<oculto>", escaped as HTML-safe
}

// The worst case (every name full of quotes, the most sources, the tape) still fits the server's buffer.
void test_the_worst_case_fits_4096_bytes(void)
{
    Redactor r;
    PanelState s = sample(true);
    for (auto& d : s.drives) {
        std::memset(d.name, '"', sizeof d.name - 1);
        d.name[sizeof d.name - 1] = '\0';
        d.present = true;
    }
    s.sourceCount = PanelState::kSources;
    for (auto& src : s.sources) {
        std::memset(src, '\\', sizeof src - 1);
        src[sizeof src - 1] = '\0';
    }
    std::memset(s.tape.name, '"', sizeof s.tape.name - 1);
    s.tape.name[sizeof s.tape.name - 1] = '\0';
    s.sdMb = 4294967295u;
    s.hasRssi = true;
    s.rssi = -128;
    char out[4096];
    const std::size_t n = formatState(s, r, out, sizeof out);
    TEST_ASSERT_GREATER_THAN(0u, n);
    TEST_ASSERT_LESS_THAN(sizeof out, n);
    TEST_ASSERT_TRUE(looksLikeJson(std::string(out, n)));
}

// E1 revision 4: the card's capacity and the signal; neither when unknown.
void test_capacity_and_signal_appear_only_when_known(void)
{
    Redactor r;
    PanelState s = sample(false);
    std::string j = format(s, r);
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "sd_mb"));
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "rssi"));
    s.sdMb = 30436;
    s.hasRssi = true;
    s.rssi = -67;
    j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"rssi\":-67,\"sd\":true,\"sd_mb\":30436,"));
    s.rssi = 0;
    TEST_ASSERT_NOT_NULL(std::strstr(format(s, r).c_str(), "\"rssi\":0,"));
}

// A buffer too small gives 0, never a cut JSON.
void test_a_small_buffer_gives_nothing(void)
{
    Redactor r;
    char out[64];
    TEST_ASSERT_EQUAL_UINT(0u, formatState(sample(true), r, out, sizeof out));
}

// More sources than the array holds are not read: exactly kSources come out, from 9 up.
void test_a_bad_source_count_is_clamped(void)
{
    Redactor r;
    PanelState s = sample(false);
    for (std::size_t i = 0; i < PanelState::kSources; ++i) {
        std::snprintf(s.sources[i], sizeof s.sources[i], "s%u", static_cast<unsigned>(i));
    }
    for (unsigned count : {9u, 200u}) {
        s.sourceCount = static_cast<uint8_t>(count);
        const std::string j = format(s, r);
        TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
        TEST_ASSERT_NOT_NULL_MESSAGE(
            std::strstr(j.c_str(), "\"sources\":[\"s0\",\"s1\",\"s2\",\"s3\",\"s4\",\"s5\",\"s6\",\"s7\"],\"tape_capable\""),
            j.c_str());
    }
}

// Each field comes from its own member, with both values.
void test_every_field_shows_its_own_value(void)
{
    Redactor r;
    PanelState s = sample(true);
    s.sdPresent = false;
    s.tape.mounted = false;
    const std::string j = format(s, r);
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"sd\":false"));
    TEST_ASSERT_NOT_NULL(
        std::strstr(j.c_str(), "{\"n\":2,\"name\":\"Aztec Challenge (1983).atr\",\"present\":true,\"ro\":false}"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"mounted\":false"));
    TEST_ASSERT_NOT_NULL(std::strstr(j.c_str(), "\"version\":\"133e10c\""));
}

// HTML-significant characters go out as \u00XX: no name is markup on the page.
void test_html_characters_are_escaped(void)
{
    Redactor r;
    PanelState s = sample(false);
    put(s.drives[2].name, sizeof s.drives[2].name, "<b>&'x");
    const std::string j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NOT_NULL_MESSAGE(std::strstr(j.c_str(), "\"name\":\"\\u003cb\\u003e\\u0026\\u0027x\""), j.c_str());
    TEST_ASSERT_NULL(std::strstr(j.c_str(), "<b>"));
}

// A name that filled its field was cut upstream: the start of a secret in its last bytes is hidden too.
void test_a_full_field_hides_a_secret_cut_at_its_end(void)
{
    Redactor r;
    TEST_ASSERT_TRUE(r.addSecret("MyHomeNet", 9));
    PanelState s = sample(false);
    std::memset(s.drives[5].name, 'a', sizeof s.drives[5].name - 1);
    std::memcpy(s.drives[5].name + sizeof s.drives[5].name - 3, "My", 2);
    s.drives[5].name[sizeof s.drives[5].name - 1] = '\0';
    const std::string j = format(s, r);
    TEST_ASSERT_TRUE_MESSAGE(looksLikeJson(j), j.c_str());
    TEST_ASSERT_NULL_MESSAGE(std::strstr(j.c_str(), "aMy\""), j.c_str());
}

// The capacity boundary: the document needs its length + 1; one byte less gives 0.
void test_the_document_fits_exactly_its_length_plus_one(void)
{
    Redactor r;
    char big[4096];
    const std::size_t n = formatState(sample(true), r, big, sizeof big);
    TEST_ASSERT_GREATER_THAN(0u, n);
    char exact[4096];
    TEST_ASSERT_EQUAL_UINT(n, formatState(sample(true), r, exact, n + 1));
    TEST_ASSERT_EQUAL_MEMORY(big, exact, n + 1);
    TEST_ASSERT_EQUAL_UINT(0u, formatState(sample(true), r, exact, n));
    TEST_ASSERT_EQUAL_CHAR('\0', exact[0]);
}

// Names made only of HTML characters (6 bytes each) may not fit: then 0, never a cut document.
void test_names_of_html_characters_give_nothing_rather_than_a_cut_document(void)
{
    Redactor r;
    PanelState s = sample(true);
    for (auto& d : s.drives) {
        std::memset(d.name, '<', sizeof d.name - 1);
        d.name[sizeof d.name - 1] = '\0';
    }
    s.sourceCount = PanelState::kSources;
    for (auto& src : s.sources) {
        std::memset(src, '&', sizeof src - 1);
        src[sizeof src - 1] = '\0';
    }
    char out[4096];
    const std::size_t n = formatState(s, r, out, sizeof out);
    TEST_ASSERT_TRUE(n == 0 || looksLikeJson(std::string(out, n)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_state_is_json_with_drives_sources_and_capabilities);
    RUN_TEST(test_menu_sio_has_no_tape_key);
    RUN_TEST(test_menu_sio_shows_its_tape_that_does_not_play);
    RUN_TEST(test_the_atari_state_and_d1_are_named);
    RUN_TEST(test_menu_sio_cinta_shows_the_tape);
    RUN_TEST(test_quotes_backslashes_and_odd_bytes_stay_inside_their_string);
    RUN_TEST(test_network_looking_names_are_redacted);
    RUN_TEST(test_the_worst_case_fits_4096_bytes);
    RUN_TEST(test_capacity_and_signal_appear_only_when_known);
    RUN_TEST(test_a_small_buffer_gives_nothing);
    RUN_TEST(test_a_bad_source_count_is_clamped);
    RUN_TEST(test_every_field_shows_its_own_value);
    RUN_TEST(test_html_characters_are_escaped);
    RUN_TEST(test_a_full_field_hides_a_secret_cut_at_its_end);
    RUN_TEST(test_the_document_fits_exactly_its_length_plus_one);
    RUN_TEST(test_an_fsk_run_shows_its_percent);
    RUN_TEST(test_the_tape_shows_its_time);
    RUN_TEST(test_names_of_html_characters_give_nothing_rather_than_a_cut_document);
    return UNITY_END();
}
