// panel-control-web E1 revision 4, T3c: the read-only explorer of the panel (plan panel-control-web-e1 2.3, 5).
// /api/dir lists one page of a folder: the query is validated, the folder is read only after the token check,
// the filter and order are the menu's, and pages follow a cursor so a folder is walked with fixed memory.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "rb/diag/diag_api.hpp"
#include "rb/diag/dir_listing.hpp"
#include "rb/diag/log_ring.hpp"
#include "rb/diag/redactor.hpp"
#include "unity.h"

using rb::diag::compareEntries;
using rb::diag::DiagApi;
using rb::diag::DirPage;
using rb::diag::DirQuery;
using rb::diag::DirResult;
using rb::diag::DirWork;
using rb::diag::formatDir;
using rb::diag::listableName;
using rb::diag::parseDirQuery;
using rb::diag::Redactor;

void setUp(void) {}
void tearDown(void) {}

namespace {

using Listing = std::vector<std::pair<std::string, bool>>;  // name, folder

class FakeSource final : public rb::diag::DirSource {
public:
    DirResult list(unsigned src, const char* path, DirPage& page) noexcept override
    {
        ++calls;
        lastSrc = src;
        lastPath = path;
        if (result == DirResult::Ok) {
            for (const auto& e : entries) {
                page.offer(e.first.c_str(), e.first.size(), e.second);
            }
        }
        return result;
    }
    Listing entries;
    DirResult result = DirResult::Ok;
    unsigned calls = 0;
    unsigned lastSrc = 0;
    std::string lastPath;
};

class NoLock final : public rb::diag::RingLock {
public:
    void lock() noexcept override {}
    void unlock() noexcept override {}
};

constexpr const char* kToken = "abcdefgh12345678";
constexpr uint32_t kLocalPeer = (192u << 24) | (168u << 16) | (1u << 8) | 20u;

bool parse(const char* query, DirQuery& q) { return parseDirQuery(query, q); }
bool parses(const char* query)
{
    DirQuery q;
    return parseDirQuery(query, q);
}

// Every page of the folder, following the cursor the page would send back.
Listing walk(const Listing& folder, bool tapes, const Redactor* redactor, std::size_t& pages, uint32_t& total)
{
    FakeSource source;
    source.entries = folder;
    Listing seen;
    std::string cursor;
    pages = 0;
    for (;;) {
        DirQuery q;
        TEST_ASSERT_TRUE(parse("src=1&path=/", q));
        if (!cursor.empty()) {
            q.hasAfter = true;
            q.afterDir = cursor[0] == 'd';
            std::snprintf(q.after, sizeof q.after, "%s", cursor.c_str() + 2);
        }
        auto page = std::make_unique<DirPage>();
        page->reset(q, tapes, redactor);
        source.list(1, q.path, *page);
        ++pages;
        total = page->total();
        for (std::size_t i = 0; i < page->count(); ++i) {
            seen.emplace_back(page->entry(i).name, page->entry(i).dir);
        }
        if (!page->more()) {
            break;
        }
        TEST_ASSERT_TRUE(page->count() > 0);
        const DirPage::Entry& last = page->entry(page->count() - 1);
        cursor = std::string(last.dir ? "d:" : "f:") + last.name;
        TEST_ASSERT_TRUE(pages < 100);
    }
    return seen;
}

}  // namespace

// ---- query ----------------------------------------------------------------------------------------------

void test_the_query_takes_source_path_and_cursor_decoded(void)
{
    DirQuery q;
    TEST_ASSERT_TRUE(parse("src=1", q));
    TEST_ASSERT_EQUAL_UINT(1, q.src);
    TEST_ASSERT_EQUAL_STRING("/", q.path);
    TEST_ASSERT_FALSE(q.hasAfter);
    TEST_ASSERT_TRUE(parse("path=%2FJUEGOS%20VIEJOS%2F&src=3&after=f%3AKARATE+2.ATR&x=1", q));
    TEST_ASSERT_EQUAL_UINT(3, q.src);
    TEST_ASSERT_EQUAL_STRING("/JUEGOS VIEJOS", q.path);  // trailing '/' dropped
    TEST_ASSERT_TRUE(q.hasAfter);
    TEST_ASSERT_FALSE(q.afterDir);
    TEST_ASSERT_EQUAL_STRING("KARATE 2.ATR", q.after);
    TEST_ASSERT_TRUE(parse("src=9&path=/A/B&after=d:SUB", q));
    TEST_ASSERT_TRUE(q.afterDir);
    TEST_ASSERT_TRUE(parse("src=1&after=f:CINTA.CAS", q));  // a page may end on a tape (menu-sio-cinta)
    TEST_ASSERT_EQUAL_STRING("CINTA.CAS", q.after);
}

void test_the_query_refuses_anything_that_could_leave_the_folder_or_is_malformed(void)
{
    for (const char* bad : {"", "path=/", "src=0", "src=10", "src=a", "src=1&src=2", "src=1&path=JUEGOS",
                            "src=1&path=/..", "src=1&path=/A/../B", "src=1&path=/.", "src=1&path=/.hidden",
                            "src=1&path=//A", "src=1&path=/A//B", "src=1&path=/A%5CB", "src=1&path=/A%00B",
                            "src=1&path=/A%zz", "src=1&path=/A%2", "src=1&path=/%C3%B1", "src=1&path=/A&path=/B",
                            "src=1&after=x:A.ATR", "src=1&after=f:", "src=1&after=f:A.TXT", "src=1&after=d:.git",
                            "src=1&after=f:A.ATR&after=f:B.ATR", "srcx=1", "sr=1", "src1=1"}) {
        TEST_ASSERT_FALSE_MESSAGE(parses(bad), bad);
    }
    std::string path = "src=1&path=/" + std::string(DirQuery::kMaxPath, 'A');  // 129 bytes with the '/'
    TEST_ASSERT_FALSE(parses(path.c_str()));
    path = "src=1&path=/" + std::string(DirQuery::kMaxPath - 1, 'A');  // exactly kMaxPath
    TEST_ASSERT_TRUE(parses(path.c_str()));
    TEST_ASSERT_FALSE(parseDirQuery(nullptr, *std::make_unique<DirQuery>()));
}

// ---- filter and order -------------------------------------------------------------------------------------

void test_only_folders_and_images_are_listed_never_configuration_files(void)
{
    for (const char* name : {"retrobridge-wifi.txt", "retrobridge-diag.txt", "retrobridge-fuentes.txt", ".ATR",
                             "juego.atr.bak", "A.TXT", "readme", ".", ".."}) {
        TEST_ASSERT_FALSE_MESSAGE(listableName(name, std::strlen(name), false, true), name);
    }
    for (const char* name : {"KARATE.ATR", "karate.atr", "Juego.Xex", "A.ATR"}) {
        TEST_ASSERT_TRUE_MESSAGE(listableName(name, std::strlen(name), false, false), name);
    }
    TEST_ASSERT_FALSE(listableName("CINTA.CAS", 9, false, false));  // menu-sio: no tape
    TEST_ASSERT_TRUE(listableName("CINTA.CAS", 9, false, true));
    TEST_ASSERT_TRUE(listableName("JUEGOS", 6, true, false));
    TEST_ASSERT_FALSE(listableName(".git", 4, true, false));
    TEST_ASSERT_FALSE(listableName("A\xc3\xb1.ATR", 7, false, false));
    TEST_ASSERT_FALSE(listableName("A\x7f.ATR", 6, false, false));
    TEST_ASSERT_FALSE(listableName("A\x1f.ATR", 6, false, false));
    TEST_ASSERT_TRUE(listableName("A~ .ATR", 7, false, false));
    TEST_ASSERT_FALSE(listableName("A\\B.ATR", 7, false, false));
    const std::string longest = std::string(DirQuery::kMaxName - 4, 'A') + ".ATR";
    TEST_ASSERT_TRUE(listableName(longest.c_str(), longest.size(), false, false));
    const std::string tooLong = "A" + longest;
    TEST_ASSERT_FALSE(listableName(tooLong.c_str(), tooLong.size(), false, false));
}

void test_the_order_is_the_menus_folders_first_then_case_insensitive(void)
{
    TEST_ASSERT_TRUE(compareEntries("ZZZ", true, "AAA.ATR", false) < 0);
    TEST_ASSERT_TRUE(compareEntries("b.atr", false, "C.ATR", false) < 0);
    TEST_ASSERT_TRUE(compareEntries("A.ATR", false, "a.atr", false) < 0);  // tie: raw bytes
    TEST_ASSERT_EQUAL_INT(0, compareEntries("A.ATR", false, "A.ATR", false));
    TEST_ASSERT_TRUE(compareEntries("A", true, "A", false) < 0);
}

void test_a_folder_is_walked_page_by_page_in_order_without_repeats_or_gaps(void)
{
    Listing folder;
    for (int i = 0; i < 70; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, i % 2 ? "game%02d.atr" : "GAME%02d.XEX", i);
        folder.emplace_back(name, false);
    }
    for (int i = 0; i < 9; ++i) {
        folder.emplace_back("DIR" + std::to_string(9 - i), true);
    }
    folder.emplace_back("retrobridge-wifi.txt", false);
    folder.emplace_back(".", true);
    folder.emplace_back("..", true);
    folder.emplace_back("CINTA.CAS", false);
    std::reverse(folder.begin(), folder.end());

    std::size_t pages = 0;
    uint32_t total = 0;
    const Listing seen = walk(folder, false, nullptr, pages, total);

    Listing expected;
    for (const auto& e : folder) {
        if (listableName(e.first.c_str(), e.first.size(), e.second, false)) {
            expected.push_back(e);
        }
    }
    std::sort(expected.begin(), expected.end(), [](const auto& a, const auto& b) {
        return compareEntries(a.first.c_str(), a.second, b.first.c_str(), b.second) < 0;
    });
    TEST_ASSERT_EQUAL_UINT(79, expected.size());
    TEST_ASSERT_EQUAL_UINT(79, total);
    TEST_ASSERT_EQUAL_UINT(4, pages);  // 20 + 20 + 20 + 19
    TEST_ASSERT_TRUE(seen == expected);
    TEST_ASSERT_EQUAL_STRING("DIR1", seen.front().first.c_str());
}

void test_a_name_the_redactor_would_change_is_not_listed(void)
{
    Redactor r;
    TEST_ASSERT_TRUE(r.addSecret("clavesecreta1234", 16));
    const Listing folder = {{"192.168.1.20.atr", false}, {"clavesecreta1234.atr", false},
                            {"AA:BB:CC:DD:EE:FF", true}, {"BUENO.ATR", false}};
    std::size_t pages = 0;
    uint32_t total = 0;
    const Listing seen = walk(folder, false, &r, pages, total);
    TEST_ASSERT_EQUAL_UINT(1, seen.size());
    TEST_ASSERT_EQUAL_STRING("BUENO.ATR", seen[0].first.c_str());
    TEST_ASSERT_EQUAL_UINT(1, total);
}

// ---- JSON -------------------------------------------------------------------------------------------------

void test_the_json_escapes_names_and_keeps_only_what_fits(void)
{
    DirQuery q;
    TEST_ASSERT_TRUE(parse("src=1&path=/A%22B", q));
    auto page = std::make_unique<DirPage>();
    page->reset(q, false, nullptr);
    page->offer("<b>\"X\".ATR", 10, false);
    page->offer("SUB", 3, true);
    char out[512];
    const std::size_t n = formatDir(q, *page, out, sizeof out);
    TEST_ASSERT_EQUAL_STRING(
        "{\"src\":1,\"path\":\"/A\\\"B\",\"entries\":[{\"name\":\"SUB\",\"dir\":true},"
        "{\"name\":\"\\u003cb\\u003e\\\"X\\\".ATR\",\"dir\":false}],\"total\":2,\"more\":false}",
        out);
    TEST_ASSERT_EQUAL_UINT(std::strlen(out), n);

    // Room for the frame and one entry: one entry, "more" so the page asks for the rest.
    char small[110];
    TEST_ASSERT_TRUE(formatDir(q, *page, small, sizeof small) > 0);
    TEST_ASSERT_NOT_NULL(std::strstr(small, "\"name\":\"SUB\""));
    TEST_ASSERT_NULL(std::strstr(small, "X"));
    TEST_ASSERT_NOT_NULL(std::strstr(small, "\"more\":true}"));
    char tiny[40];
    TEST_ASSERT_EQUAL_UINT(0, formatDir(q, *page, tiny, sizeof tiny));
}

void test_a_full_page_of_longest_names_fits_the_servers_buffer_or_says_more(void)
{
    DirQuery q;
    TEST_ASSERT_TRUE(parse("src=1", q));
    auto page = std::make_unique<DirPage>();
    page->reset(q, false, nullptr);
    for (int i = 0; i < 40; ++i) {
        std::string name = std::string(DirQuery::kMaxName - 7, '<') + std::to_string(100 + i) + ".ATR";
        page->offer(name.c_str(), name.size(), false);
    }
    char out[4096];  // g_out of the firmware
    TEST_ASSERT_TRUE(formatDir(q, *page, out, sizeof out) > 0);
    TEST_ASSERT_NOT_NULL(std::strstr(out, "\"more\":true}"));
}

// ---- /api/dir ---------------------------------------------------------------------------------------------

namespace {

struct Rig {
    rb::diag::LogEntry slots[2];
    NoLock lock;
    rb::diag::LogRing ring{slots, 2, lock};
    DiagApi api{ring};
    FakeSource source;
    std::unique_ptr<DirWork> work = std::make_unique<DirWork>();
    Redactor redactor;
    char out[4096];

    Rig() { api.configure(kToken, std::strlen(kToken)); }

    DiagApi::Response get(const char* query, const char* token = kToken, uint64_t now = 1000)
    {
        DiagApi::Request r{"/api/dir", query, token, true, kLocalPeer, now};
        r.dirSource = &source;
        r.dirWork = work.get();
        r.redactor = &redactor;
        return api.handle(r, rb::diag::StatusInfo{}, out, sizeof out);
    }
};

}  // namespace

void test_api_dir_reads_the_folder_only_after_the_token(void)
{
    Rig rig;
    rig.source.entries = {{"A.ATR", false}};
    TEST_ASSERT_EQUAL_INT(401, rig.get("src=1", nullptr).status);
    TEST_ASSERT_EQUAL_INT(401, rig.get("src=1", "malo-malo-malo-malo").status);
    TEST_ASSERT_EQUAL_UINT(0, rig.source.calls);
    for (int i = 0; i < 3; ++i) {
        rig.get("src=1", "malo-malo-malo-malo");
    }
    TEST_ASSERT_EQUAL_INT(429, rig.get("src=1").status);  // locked: not even a valid token reads
    TEST_ASSERT_EQUAL_UINT(0, rig.source.calls);
    DiagApi::Request remote{"/api/dir", "src=1", kToken, true, (8u << 24) | 8u, 1000};
    remote.dirSource = &rig.source;
    remote.dirWork = rig.work.get();
    TEST_ASSERT_EQUAL_INT(403, rig.api.handle(remote, rb::diag::StatusInfo{}, rig.out, sizeof rig.out).status);
    TEST_ASSERT_EQUAL_UINT(0, rig.source.calls);
}

void test_api_dir_answers_each_case_with_its_code_and_no_body_but_on_200(void)
{
    Rig rig;
    rig.source.entries = {{"B.ATR", false}, {"SUB", true}, {"retrobridge-wifi.txt", false}};
    DiagApi::Response r = rig.get("src=1&path=/JUEGOS");
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_EQUAL_UINT(1, rig.source.lastSrc);
    TEST_ASSERT_EQUAL_STRING("/JUEGOS", rig.source.lastPath.c_str());
    TEST_ASSERT_EQUAL_STRING("application/json", r.type);
    TEST_ASSERT_NOT_NULL(std::strstr(r.body, "\"total\":2"));
    TEST_ASSERT_NULL(std::strstr(r.body, "retrobridge"));
    const uint32_t served = rig.api.requests();

    const unsigned calls = rig.source.calls;
    r = rig.get("src=1&path=/..");
    TEST_ASSERT_EQUAL_INT(400, r.status);
    TEST_ASSERT_EQUAL_UINT(0, r.length);
    TEST_ASSERT_EQUAL_UINT(calls, rig.source.calls);  // a bad query reads nothing

    rig.source.result = DirResult::NotFound;
    TEST_ASSERT_EQUAL_INT(404, rig.get("src=1&path=/NO").status);
    rig.source.result = DirResult::NoSource;
    TEST_ASSERT_EQUAL_INT(404, rig.get("src=5").status);
    rig.source.result = DirResult::NoResponse;
    r = rig.get("src=2");
    TEST_ASSERT_EQUAL_INT(504, r.status);
    TEST_ASSERT_EQUAL_UINT(0, r.length);
    rig.source.result = DirResult::TooLarge;  // T3d: too many possible subfolders for the panel
    r = rig.get("src=2");
    TEST_ASSERT_EQUAL_INT(507, r.status);
    TEST_ASSERT_EQUAL_UINT(0, r.length);
    TEST_ASSERT_EQUAL_UINT(served, rig.api.requests());

    DiagApi::Request noWork{"/api/dir", "src=1", kToken, true, kLocalPeer, 1000};
    noWork.dirSource = &rig.source;  // no heap block (out of memory)
    r = rig.api.handle(noWork, rb::diag::StatusInfo{}, rig.out, sizeof rig.out);
    TEST_ASSERT_EQUAL_INT(503, r.status);
    TEST_ASSERT_EQUAL_UINT(0, r.length);
}

void test_api_dir_lists_tapes_only_when_the_package_has_one(void)
{
    Rig rig;
    rig.source.entries = {{"CINTA.CAS", false}, {"A.ATR", false}};
    TEST_ASSERT_NULL(std::strstr(rig.get("src=1").body, "CINTA"));
    DiagApi::Request r{"/api/dir", "src=1", kToken, true, kLocalPeer, 1000};
    r.dirSource = &rig.source;
    r.dirWork = rig.work.get();
    r.tapes = true;
    TEST_ASSERT_NOT_NULL(std::strstr(rig.api.handle(r, rb::diag::StatusInfo{}, rig.out, sizeof rig.out).body, "CINTA"));
}

void test_api_dir_applies_the_redactor_to_names_and_to_the_path(void)
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.redactor.addSecret("clavesecreta1234", 16));
    rig.source.entries = {{"192.168.1.20.atr", false}, {"clavesecreta1234.atr", false}, {"OK.ATR", false}};
    const DiagApi::Response r = rig.get("src=1");
    TEST_ASSERT_EQUAL_INT(200, r.status);
    TEST_ASSERT_NULL(std::strstr(r.body, "192"));
    TEST_ASSERT_NULL(std::strstr(r.body, "clave"));
    TEST_ASSERT_NOT_NULL(std::strstr(r.body, "\"total\":1"));
    const unsigned calls = rig.source.calls;
    TEST_ASSERT_EQUAL_INT(400, rig.get("src=1&path=/clavesecreta1234").status);
    TEST_ASSERT_EQUAL_INT(400, rig.get("src=1&path=/10.0.0.1").status);
    TEST_ASSERT_EQUAL_UINT(calls, rig.source.calls);
}

void test_api_dir_tells_a_long_query_and_a_retry_from_a_bad_request(void)
{
    Rig rig;
    DiagApi::Request r{"/api/dir", nullptr, kToken, true, kLocalPeer, 1000};
    r.dirSource = &rig.source;
    r.dirWork = rig.work.get();
    r.queryTooLong = true;
    TEST_ASSERT_EQUAL_INT(414, rig.api.handle(r, rb::diag::StatusInfo{}, rig.out, sizeof rig.out).status);
    r.token = "malo-malo-malo-malo";
    TEST_ASSERT_EQUAL_INT(401, rig.api.handle(r, rb::diag::StatusInfo{}, rig.out, sizeof rig.out).status);
    TEST_ASSERT_EQUAL_UINT(0, rig.source.calls);
    rig.source.result = DirResult::Unavailable;
    const DiagApi::Response u = rig.get("src=1");
    TEST_ASSERT_EQUAL_INT(503, u.status);
    TEST_ASSERT_EQUAL_UINT(0, u.length);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_query_takes_source_path_and_cursor_decoded);
    RUN_TEST(test_the_query_refuses_anything_that_could_leave_the_folder_or_is_malformed);
    RUN_TEST(test_only_folders_and_images_are_listed_never_configuration_files);
    RUN_TEST(test_the_order_is_the_menus_folders_first_then_case_insensitive);
    RUN_TEST(test_a_folder_is_walked_page_by_page_in_order_without_repeats_or_gaps);
    RUN_TEST(test_a_name_the_redactor_would_change_is_not_listed);
    RUN_TEST(test_the_json_escapes_names_and_keeps_only_what_fits);
    RUN_TEST(test_a_full_page_of_longest_names_fits_the_servers_buffer_or_says_more);
    RUN_TEST(test_api_dir_reads_the_folder_only_after_the_token);
    RUN_TEST(test_api_dir_answers_each_case_with_its_code_and_no_body_but_on_200);
    RUN_TEST(test_api_dir_lists_tapes_only_when_the_package_has_one);
    RUN_TEST(test_api_dir_applies_the_redactor_to_names_and_to_the_path);
    RUN_TEST(test_api_dir_tells_a_long_query_and_a_retry_from_a_bad_request);
    return UNITY_END();
}
