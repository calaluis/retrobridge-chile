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

struct Rig {
    FakeClock fake;
    Clock clock{fake};
    FakeTnfsServer server{fake};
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
        port = std::make_unique<DeadlinePort>(server, clock, deadlineUs);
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
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_folder_lists_folders_first_then_images_as_the_menu);
    RUN_TEST(test_the_root_lists_too);
    RUN_TEST(test_a_missing_folder_is_not_found);
    RUN_TEST(test_a_silent_server_holds_the_task_no_longer_than_the_budget);
    RUN_TEST(test_a_folder_with_too_many_possible_subfolders_is_too_large);
    RUN_TEST(test_the_deadline_port_never_waits_past_the_deadline);
    return UNITY_END();
}
