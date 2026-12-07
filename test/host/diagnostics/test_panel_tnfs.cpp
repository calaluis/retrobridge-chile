// panel-control-web E1 revision 4, T3d: TNFS folders for the read-only explorer (plan 2.3, 5). The lister
// runs on the HTTP task with its own client: within a time budget it lists one page of a folder, folders
// first, images as files, and answers NoResponse, NotFound or TooLarge instead of holding the task.
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "fakes/fake_clock.hpp"
#include "fakes/fake_tnfs_server.hpp"
#include "panel_tnfs.hpp"
#include "rb/diag/dir_listing.hpp"
#include "rb/net_tnfs/tnfs_client.hpp"
#include "rb/net_tnfs/tnfs_codec.hpp"
#include "unity.h"

using rb::diag::DirPage;
using rb::diag::DirQuery;
using rb::diag::DirResult;
using rb::menusio::DeadlinePort;
using rb::menusio::TnfsPageLister;
using rb::test::FakeClock;
using rb::test::FakeTnfsServer;
namespace cmd = rb::net_tnfs::cmd;

void setUp(void) {}
void tearDown(void) {}

namespace {

struct Clock final : rb::net_tnfs::TnfsClock {
    explicit Clock(FakeClock& c) : clock(c) {}
    uint64_t nowMicros() const override { return clock.nowMicros(); }
    void sleepUntil(uint64_t micros) override { clock.waitUntil(micros); }
    FakeClock& clock;
};

// Forgets every session of the server when the client sends its n-th READDIR: the session is lost in the
// middle of a listing, as after a server restart, and the client lists the folder again from the start.
struct Forgetful final : rb::netsio::DatagramPort {
    explicit Forgetful(FakeTnfsServer& s) : server(s) {}
    rb::core::Result<void> send(rb::core::Span<const uint8_t> datagram) override
    {
        if (datagram.size() > 3 && datagram.data()[3] == cmd::kReadDir && ++readDirs == forgetAt) {
            server.forgetSession();
        }
        return server.send(datagram);
    }
    rb::core::Result<std::size_t> receive(rb::core::Span<uint8_t> out, uint32_t timeoutUs) override
    {
        return server.receive(out, timeoutUs);
    }
    FakeTnfsServer& server;
    int readDirs = 0;
    int forgetAt = 0;  // 0: never
};

struct Rig {
    FakeClock fake;
    Clock clock{fake};
    FakeTnfsServer server{fake};
    Forgetful forgetful{server};
    uint64_t startUs = 0;
    uint64_t deadlineUs = 0;
    std::unique_ptr<DeadlinePort> port;
    std::unique_ptr<rb::net_tnfs::TnfsClient> client;
    std::unique_ptr<TnfsPageLister> lister = std::make_unique<TnfsPageLister>();
    std::unique_ptr<DirPage> page = std::make_unique<DirPage>();

    DirResult list(const char* path, bool tapes = false)
    {
        startUs = fake.nowMicros();
        deadlineUs = startUs + TnfsPageLister::kBudgetUs;
        port = std::make_unique<DeadlinePort>(forgetful, clock, deadlineUs);
        client = std::make_unique<rb::net_tnfs::TnfsClient>(*port, clock);
        DirQuery q;
        std::snprintf(q.path, sizeof q.path, "%s", path);
        page->reset(q, tapes, nullptr);
        return lister->list(*client, clock, deadlineUs, path, *page);
    }
    uint64_t elapsedUs() const { return fake.nowMicros() - startUs; }
    std::string names() const
    {
        std::string out;
        for (std::size_t i = 0; i < page->count(); ++i) {
            out += page->entry(i).dir ? "d:" : "f:";
            out += page->entry(i).name;
            out += ' ';
        }
        return out;
    }
};

}  // namespace

void test_a_folder_lists_folders_first_then_images_as_the_menu(void)
{
    Rig rig;
    for (const char* f : {"/JUEGOS/b.xex", "/JUEGOS/A.ATR", "/JUEGOS/CINTA.CAS", "/JUEGOS/README.TXT",
                          "/JUEGOS/retrobridge-wifi.txt", "/JUEGOS/SUB/x.atr", "/JUEGOS/.oculto/y.atr"}) {
        rig.server.addFile(f, FakeTnfsServer::Bytes(4));
    }
    rig.server.addDirectory("/JUEGOS/Otra carpeta");
    TEST_ASSERT_TRUE(rig.list("/JUEGOS") == DirResult::Ok);
    TEST_ASSERT_EQUAL_STRING("d:Otra carpeta d:SUB f:A.ATR f:b.xex ", rig.names().c_str());
    TEST_ASSERT_EQUAL_UINT32(4, rig.page->total());
    TEST_ASSERT_TRUE(rig.list("/JUEGOS", true) == DirResult::Ok);  // menu-sio-cinta: tapes too
    TEST_ASSERT_EQUAL_STRING("d:Otra carpeta d:SUB f:A.ATR f:b.xex f:CINTA.CAS ", rig.names().c_str());
}

void test_the_root_lists_too(void)
{
    Rig rig;
    rig.server.addFile("/DISCOS/a.atr", FakeTnfsServer::Bytes(4));
    rig.server.addFile("/z.atr", FakeTnfsServer::Bytes(4));
    TEST_ASSERT_TRUE(rig.list("/") == DirResult::Ok);
    TEST_ASSERT_EQUAL_STRING("d:DISCOS f:z.atr ", rig.names().c_str());
}

void test_a_missing_folder_is_not_found(void)
{
    Rig rig;
    rig.server.addFile("/a.atr", FakeTnfsServer::Bytes(4));
    TEST_ASSERT_TRUE(rig.list("/NO") == DirResult::NotFound);
}

void test_a_silent_server_holds_the_task_no_longer_than_the_budget(void)
{
    for (uint8_t command : {cmd::kMount, cmd::kOpenDir, cmd::kReadDir, cmd::kStat}) {
        Rig rig;
        rig.server.addFile("/SUB/a.atr", FakeTnfsServer::Bytes(4));
        rig.server.delay(command, 60000);  // every reply to it a minute late
        TEST_ASSERT_TRUE_MESSAGE(rig.list("/") == DirResult::NoResponse, std::to_string(command).c_str());
        TEST_ASSERT_TRUE_MESSAGE(rig.elapsedUs() <= TnfsPageLister::kBudgetUs + 100000,
                                 std::to_string(rig.elapsedUs()).c_str());
    }
}

void test_a_folder_with_too_many_possible_subfolders_is_too_large(void)
{
    Rig rig;
    for (int i = 0; i < 60; ++i) {
        char name[48];
        std::snprintf(name, sizeof name, "/MUCHAS/carpeta-numero-%02d", i);  // 20 bytes each: 1260 > 1024
        rig.server.addDirectory(name);
    }
    TEST_ASSERT_TRUE(rig.list("/MUCHAS") == DirResult::TooLarge);
    Rig fits;
    for (int i = 0; i < 40; ++i) {
        char name[48];
        std::snprintf(name, sizeof name, "/BASTANTES/carpeta-numero-%02d", i);  // 840 bytes
        fits.server.addDirectory(name);
    }
    TEST_ASSERT_TRUE(fits.list("/BASTANTES") == DirResult::Ok);
    TEST_ASSERT_EQUAL_UINT32(40, fits.page->total());
    TEST_ASSERT_EQUAL_UINT(DirPage::kPageEntries, fits.page->count());
    TEST_ASSERT_TRUE(fits.page->more());
}

void test_the_candidate_buffer_holds_exactly_1024_bytes(void)
{
    // 64 names of 15 bytes, each with its NUL: 1024 bytes, the buffer full but not past it.
    Rig full;
    for (int i = 0; i < 64; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "/L/carpeta-num%04d", i);  // the name: 15 bytes
        full.server.addDirectory(name);
    }
    TEST_ASSERT_TRUE(full.list("/L") == DirResult::Ok);
    TEST_ASSERT_EQUAL_UINT32(64, full.page->total());
    // One byte more (a 16-byte name among them): 1025 bytes.
    full.server.addDirectory("/L/carpeta-num0063x");
    full.server.remove("/L/carpeta-num0063");
    TEST_ASSERT_TRUE(full.list("/L") == DirResult::TooLarge);
}

void test_a_session_lost_in_the_middle_lists_the_folder_once(void)
{
    // 50 possible folders (800 bytes of candidates): counted twice, they would not fit, and the page would hold
    // the names of the first pass.
    Rig rig;
    for (int i = 0; i < 50; ++i) {
        char name[32];
        std::snprintf(name, sizeof name, "/R/carpeta-num%04d", i);  // 15 bytes
        rig.server.addDirectory(name);
    }
    rig.server.addFile("/R/a.atr", FakeTnfsServer::Bytes(4));
    rig.forgetful.forgetAt = 10;
    TEST_ASSERT_TRUE(rig.list("/R") == DirResult::Ok);
    TEST_ASSERT_TRUE(rig.forgetful.readDirs > 10);  // the loss happened, and the folder was read again
    TEST_ASSERT_EQUAL_UINT32(51, rig.page->total());
    TEST_ASSERT_EQUAL_STRING("carpeta-num0000", rig.page->entry(0).name);
}

void test_a_refused_stat_leaves_the_name_out_and_a_refused_listing_is_unavailable(void)
{
    Rig rig;
    rig.server.addDirectory("/S/SUB");
    rig.server.addFile("/S/a.atr", FakeTnfsServer::Bytes(4));
    rig.server.reject(cmd::kStat, rb::net_tnfs::status::kNoEntry);  // the folder went away meanwhile
    TEST_ASSERT_TRUE(rig.list("/S") == DirResult::Ok);
    TEST_ASSERT_EQUAL_STRING("f:a.atr ", rig.names().c_str());
    Rig malformed;
    malformed.server.addFile("/a.atr", FakeTnfsServer::Bytes(4));
    malformed.server.replyWith(cmd::kOpenDir, {});  // OK without a handle: a reply that makes no sense
    TEST_ASSERT_TRUE(malformed.list("/") == DirResult::Unavailable);
}

void test_the_deadline_port_never_waits_past_the_deadline(void)
{
    FakeClock fake;
    Clock clock{fake};
    FakeTnfsServer server{fake};
    DeadlinePort port(server, clock, 500000);
    uint8_t buffer[16];
    TEST_ASSERT_FALSE(port.receive(rb::core::Span<uint8_t>(buffer, sizeof buffer), 2000000).ok());
    TEST_ASSERT_EQUAL_UINT64(500000, fake.nowMicros());
    TEST_ASSERT_FALSE(port.receive(rb::core::Span<uint8_t>(buffer, sizeof buffer), 2000000).ok());
    TEST_ASSERT_EQUAL_UINT64(500000, fake.nowMicros());  // past it: no wait at all
    const uint8_t datagram[4] = {0, 0, 0, 0};
    TEST_ASSERT_FALSE(port.send(rb::core::Span<const uint8_t>(datagram, sizeof datagram)).ok());
    port.lift();  // the UMOUNT after the page leaves even when the budget ran out
    TEST_ASSERT_TRUE(port.send(rb::core::Span<const uint8_t>(datagram, sizeof datagram)).ok());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_folder_lists_folders_first_then_images_as_the_menu);
    RUN_TEST(test_the_root_lists_too);
    RUN_TEST(test_a_missing_folder_is_not_found);
    RUN_TEST(test_a_silent_server_holds_the_task_no_longer_than_the_budget);
    RUN_TEST(test_a_folder_with_too_many_possible_subfolders_is_too_large);
    RUN_TEST(test_the_candidate_buffer_holds_exactly_1024_bytes);
    RUN_TEST(test_a_session_lost_in_the_middle_lists_the_folder_once);
    RUN_TEST(test_a_refused_stat_leaves_the_name_out_and_a_refused_listing_is_unavailable);
    RUN_TEST(test_the_deadline_port_never_waits_past_the_deadline);
    return UNITY_END();
}
