// panel-control-web E2, T2 (plan rev. 3, 2.1-2.2; CA6a, CA11): the web's drive operations go through the
// menu's own paths, run only with the 65XE off or in the menu, and a fetched image is checked again before
// it changes a drive. The menu, the bay and the drive memory see the same state (CA6a).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <optional>
#include <vector>

#include "rb/app/drive_bay.hpp"
#include "rb/app/inline_drive_mailbox.hpp"
#include "rb/app/usecases/apply_drive_request.hpp"
#include "rb/menu/control_ops.hpp"
#include "rb/menu/drive_memory.hpp"
#include "rb/menu/host_image_repository.hpp"
#include "rb/menu/menu_catalog.hpp"
#include "rb/menu/menu_controller.hpp"
#include "rb/menu/menu_image.hpp"
#include "rb/menu/menu_loader.hpp"
#include "rb/menu/menu_sources.hpp"
#include "rb/menu/memory_image_store.hpp"
#include "unity.h"

#ifndef RB_TEST_MENU_DIR
#error "RB_TEST_MENU_DIR must hold the images of make_atr.py --demo"
#endif

using rb::domain::DriveNumber;
using rb::host::AtariState;
using rb::host::ControlOp;
using rb::host::ControlRequest;
using rb::host::ControlResult;
using rb::host::LoaderStatus;

namespace {

DriveNumber drive(unsigned n) { return DriveNumber::from(static_cast<uint8_t>(n)).value(); }

struct FakeGate final : rb::host::AtariGate {
    AtariState state = AtariState::InMenu;
    AtariState atariState() const noexcept override { return state; }
};

// A loader that answers what the test says: InProgress until `next` is set.
struct FakeLoader final : rb::host::MenuLoader {
    uint32_t startList(unsigned, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startFetch(unsigned source, const char* path, std::size_t length) noexcept override
    {
        fetchSource = source;
        std::snprintf(fetchPath, sizeof fetchPath, "%.*s", static_cast<int>(length), path);
        return 7;
    }
    uint32_t startXex(unsigned, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startTape(unsigned, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startFetchAt(const char*, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startXexAt(const char*, const char*, std::size_t) noexcept override { return 0; }
    LoaderStatus poll(uint32_t, rb::host::TnfsFolder&) noexcept override
    {
        ++polls;
        return next;
    }
    void cancel(uint32_t) noexcept override {}
    void await(uint32_t, uint32_t) noexcept override { ++awaits; }
    void recycle(std::size_t slot) noexcept override { recycled = static_cast<int>(slot); }
    void changeServer(unsigned, const char*) noexcept override {}

    LoaderStatus next{};  // Kind::Unknown... set InProgress in the rig
    unsigned fetchSource = 0;
    char fetchPath[300] = {};
    int polls = 0;
    int awaits = 0;
    int recycled = -1;
};

// N2 H3: every event of the menu, as /logs would get it.
struct Events final : rb::host::MenuEvents {
    void menuEvent(const char* name, const char* detail) noexcept override
    {
        all += name;
        all += ' ';
        all += detail != nullptr ? detail : "";
        all += '\n';
    }
    std::string all;
};

struct Rig {
    Events events;
    rb::host::MenuCatalog catalog;
    rb::host::MenuSources sources;
    rb::host::MenuImage menu;
    std::optional<rb::host::HostImageRepository> repository;
    rb::app::DriveBay bay{8};
    rb::app::InlineDriveMailbox mailbox;
    rb::app::ApplyDriveRequest apply{bay, mailbox};
    FakeLoader loader;
    FakeGate gate;
    std::optional<rb::host::MenuController> controller;

    Rig()
    {
        TEST_ASSERT_TRUE(rb::host::readCatalog(RB_TEST_MENU_DIR, catalog));
        repository.emplace(RB_TEST_MENU_DIR, menu);
        loader.next.kind = LoaderStatus::Kind::InProgress;
        controller.emplace(catalog, sources, *repository, mailbox, &events, &loader);
        controller->onColdReset();
        controller->service();
        step();
        controller->beginRestore();
        controller->restore(rb::host::DriveMemory{});
        for (int i = 0; i < 20 && controller->restoring(); ++i) {
            step();
        }
        controller->setGate(&gate);
    }
    void step()
    {
        apply.execute();
        controller->service();
    }
    // Starts `request` and, while Pending, steps until it ends (never a key: the 65XE may be off).
    ControlResult run(const ControlRequest& request)
    {
        ControlResult result = controller->startWeb(request);
        for (int i = 0; i < 20 && result == ControlResult::Pending; ++i) {
            step();
            result = controller->pollWeb();
        }
        return result;
    }
    const char* mounted(unsigned n) const
    {
        const auto* location = bay.mountedLocation(drive(n));
        return location != nullptr ? location->c_str() : "";
    }
};

ControlRequest mountReq(unsigned driveNumber, unsigned source, const char* path)
{
    ControlRequest r;
    r.op = ControlOp::MountDrive;
    r.drive = static_cast<uint8_t>(driveNumber);
    r.source = static_cast<uint16_t>(source);
    std::snprintf(r.path, sizeof r.path, "%s", path);
    r.pathLength = static_cast<uint16_t>(std::strlen(r.path));
    return r;
}

ControlRequest unmountReq(unsigned driveNumber)
{
    ControlRequest r;
    r.op = ControlOp::UnmountDrive;
    r.drive = static_cast<uint8_t>(driveNumber);
    return r;
}

}  // namespace

void setUp() {}
void tearDown() {}

// CA6a: mounted from the web on D2, the bay serves it and the drive memory remembers it.
void test_a_web_mount_on_d2_reaches_the_bay_and_the_drive_memory()
{
    Rig rig;
    (void)rig.controller->memoryChanged();
    rb::host::DriveMemory flush;
    (void)rig.controller->snapshot(flush);
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::Done);
    TEST_ASSERT_EQUAL_STRING("demo-uno.atr", rig.mounted(2));
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());
    rb::host::DriveMemory memory;
    (void)rig.controller->snapshot(memory);
    TEST_ASSERT_EQUAL_STRING("demo-uno.atr", memory.name(2));
}

void test_a_web_mount_works_with_the_65xe_off()
{
    Rig rig;
    rig.gate.state = AtariState::Off;
    TEST_ASSERT_TRUE(rig.run(mountReq(3, 1, "/demo-dos.atr")) == ControlResult::Done);
    TEST_ASSERT_EQUAL_STRING("demo-dos.atr", rig.mounted(3));
}

// CA11 / plan 2.2: a program runs (or may) or the state is not known: nothing changes.
void test_a_running_or_unknown_65xe_refuses_and_nothing_changes()
{
    Rig rig;
    rig.gate.state = AtariState::Running;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::AtariBusy);
    rig.step();
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
    rig.gate.state = AtariState::Unknown;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::AtariUnknown);
    rig.controller->setGate(nullptr);
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::AtariUnknown);
    rig.step();
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
}

void test_a_web_unmount_empties_the_drive_and_an_empty_one_is_refused()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::Done);
    TEST_ASSERT_TRUE(rig.run(unmountReq(2)) == ControlResult::Done);
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
    TEST_ASSERT_TRUE(rig.run(unmountReq(2)) == ControlResult::Refused);
    TEST_ASSERT_TRUE(rig.run(unmountReq(1)) == ControlResult::Refused);  // D1: ReturnToMenu
    TEST_ASSERT_TRUE(rig.run(unmountReq(9)) == ControlResult::Refused);
}

void test_wrong_drive_kind_or_path_is_refused_or_not_found()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.run(mountReq(0, 1, "/demo-uno.atr")) == ControlResult::Refused);
    TEST_ASSERT_TRUE(rig.run(mountReq(9, 1, "/demo-uno.atr")) == ControlResult::Refused);
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/juego.cas")) == ControlResult::Refused);  // a tape on a drive
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/juego.xex")) == ControlResult::Refused);  // a xex only on D1
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/no-existe.atr")) == ControlResult::NotFound);
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/carpeta/demo-uno.atr")) == ControlResult::NotFound);  // root only
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
}

// D1 is assigned (A boots it), as with the menu's key: nothing is mounted on the bay yet.
void test_a_web_mount_on_d1_assigns_it_and_the_same_image_again_changes_nothing()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.run(mountReq(1, 1, "/demo-dos.atr")) == ControlResult::Done);
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::Done);
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::Done);
    TEST_ASSERT_EQUAL_STRING("demo-uno.atr", rig.mounted(2));
}

void test_one_web_operation_at_a_time()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::Pending);
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(3, 1, "/demo-dos.atr")) == ControlResult::Busy);
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::Done);
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::Idle);  // handed out once
}

// TNFS: the job advances in service() with nobody pressing a key, and the image is checked again before
// it changes a drive (plan rev. 3, 2.2). The 65XE switched a program on meanwhile: dropped, D2 unchanged.
void test_a_tnfs_image_fetched_after_the_65xe_left_the_menu_is_dropped()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Juegos/BRUCELEE.ATR")) == ControlResult::Pending);
    TEST_ASSERT_EQUAL_UINT(2, rig.loader.fetchSource);
    TEST_ASSERT_EQUAL_STRING("/Juegos/BRUCELEE.ATR", rig.loader.fetchPath);
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::Pending);
    TEST_ASSERT_TRUE(rig.loader.polls > 0);
    TEST_ASSERT_EQUAL_INT(0, rig.loader.awaits);  // never waits on the SIO task
    rig.gate.state = AtariState::Running;
    rig.loader.next.kind = LoaderStatus::Kind::Image;
    rig.loader.next.slot = 4;
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::AtariBusy);
    TEST_ASSERT_EQUAL_INT(4, rig.loader.recycled);
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
}

void test_a_tnfs_image_that_is_not_there_is_not_found()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Juegos/NADA.ATR")) == ControlResult::Pending);
    rig.loader.next.kind = LoaderStatus::Kind::Error;
    rig.loader.next.error = rb::host::LoaderError::NoExiste;
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::NotFound);
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Juegos/X.ATR")) == ControlResult::Pending);  // free again
}

// Through the common layer and its mailbox, as the web asks (T3 wires the queue on the ESP32).
void test_the_mailbox_runs_a_web_mount_through_controlops()
{
    struct NoMenu final : rb::host::MenuReturn {
        void returnToMenu() noexcept override {}
    } menuReturn;
    Rig rig;
    rb::host::ControlOps ops(nullptr, menuReturn);
    ops.setMenuOps(&*rig.controller);
    rb::host::InlineControlMailbox box;
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(mountReq(2, 1, "/demo-uno.atr"), ticket));
    ControlResult result = ControlResult::Idle;
    for (int i = 0; i < 20 && !box.result(ticket, result); ++i) {
        ops.serve(box, false);
        rig.step();
    }
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_EQUAL_STRING("demo-uno.atr", rig.mounted(2));
    // No cassette: the tape operations are not available.
    TEST_ASSERT_FALSE(ops.available(ControlOp::MountTape));
    TEST_ASSERT_TRUE(ops.available(ControlOp::MountDrive));
}

// The TNFS image arrives with the 65XE still in the menu: D1 takes it at once, D2 through the bay.
// The image is a real one in the memory store, as the loader leaves it.
std::size_t storeDemo(Rig& rig)
{
    std::vector<uint8_t> bytes;
    std::FILE* file = std::fopen(RB_TEST_MENU_DIR "/demo-uno.atr", "rb");
    TEST_ASSERT_NOT_NULL(file);
    for (int c = std::fgetc(file); c != EOF; c = std::fgetc(file)) {
        bytes.push_back(static_cast<uint8_t>(c));
    }
    std::fclose(file);
    auto slot = rig.repository->memory().adopt(
        rb::host::ImageBuffer::copyOf(rb::core::Span<const uint8_t>(bytes.data(), bytes.size())));
    TEST_ASSERT_TRUE(slot.ok());
    return slot.value();
}

void test_a_tnfs_image_fetched_in_the_menu_is_placed()
{
    Rig rig;
    (void)rig.controller->memoryChanged();
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(1, 2, "/Juegos/UNO.ATR")) == ControlResult::Pending);
    rig.loader.next.kind = LoaderStatus::Kind::Image;
    rig.loader.next.slot = storeDemo(rig);
    rig.step();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ControlResult::Done), static_cast<int>(rig.controller->pollWeb()));
    TEST_ASSERT_EQUAL_INT(-1, rig.loader.recycled);
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());

    rig.loader.next.kind = LoaderStatus::Kind::InProgress;
    (void)rig.controller->memoryChanged();
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Juegos/DOS.ATR")) == ControlResult::Pending);
    rig.loader.next.kind = LoaderStatus::Kind::Image;
    rig.loader.next.slot = storeDemo(rig);
    ControlResult result = ControlResult::Pending;
    for (int i = 0; i < 20 && result == ControlResult::Pending; ++i) {
        rig.step();
        result = rig.controller->pollWeb();
    }
    TEST_ASSERT_EQUAL_INT(static_cast<int>(ControlResult::Done), static_cast<int>(result));
    TEST_ASSERT_TRUE(rig.mounted(2)[0] != '\0');
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());  // the rig's source has no server: no path to compare
}

// Revalidation with a state that became unknown: refused as unknown, the slot freed, D2 unchanged.
void test_a_tnfs_image_fetched_when_the_state_is_unknown_is_dropped()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Juegos/BRUCELEE.ATR")) == ControlResult::Pending);
    rig.gate.state = AtariState::Unknown;
    rig.loader.next.kind = LoaderStatus::Kind::Image;
    rig.loader.next.slot = 5;
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::AtariUnknown);
    TEST_ASSERT_EQUAL_INT(5, rig.loader.recycled);
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
}

// N2 H3: a web order's TNFS path never reaches the log whole: fetched, failed, not started.
void test_web_job_logs_never_carry_the_whole_path()
{
    Rig rig;
    rig.events.all.clear();
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Privado/Juegos/UNO.ATR")) == ControlResult::Pending);
    rig.loader.next.kind = LoaderStatus::Kind::Image;
    rig.loader.next.slot = storeDemo(rig);
    ControlResult result = ControlResult::Pending;
    for (int i = 0; i < 20 && result == ControlResult::Pending; ++i) {
        rig.step();
        result = rig.controller->pollWeb();
    }
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    rig.loader.next.kind = LoaderStatus::Kind::InProgress;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Privado/Juegos/NADA.ATR")) == ControlResult::Pending);
    rig.loader.next.kind = LoaderStatus::Kind::Error;
    rig.loader.next.error = rb::host::LoaderError::NoExiste;
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::NotFound);
    TEST_ASSERT_NULL_MESSAGE(std::strstr(rig.events.all.c_str(), "/Privado"), rig.events.all.c_str());
    TEST_ASSERT_NOT_NULL(std::strstr(rig.events.all.c_str(), "UNO.ATR"));
    TEST_ASSERT_NOT_NULL(std::strstr(rig.events.all.c_str(), "NADA.ATR"));
}

void test_loader_errors_map_to_refused_or_failed()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(1, 2, "/Juegos/MALO.XEX")) == ControlResult::Pending);
    rig.loader.next.kind = LoaderStatus::Kind::Error;
    rig.loader.next.error = rb::host::LoaderError::XexNoValido;
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::Refused);
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/Juegos/X.ATR")) == ControlResult::Pending);
    rig.loader.next.error = rb::host::LoaderError::NoResponde;
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->pollWeb() == ControlResult::Failed);
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
}

// Security review T2: an inner NUL or a control byte would log one name and use another path.
void test_a_path_with_an_inner_nul_or_a_control_byte_is_refused()
{
    Rig rig;
    ControlRequest inner = mountReq(2, 2, "/a.atr/b.atr");
    inner.path[6] = '\0';
    TEST_ASSERT_TRUE(rig.controller->startWeb(inner) == ControlResult::Refused);
    TEST_ASSERT_TRUE(rig.controller->startWeb(mountReq(2, 2, "/a\nb.atr")) == ControlResult::Refused);
    ControlRequest unended = mountReq(2, 2, "/a.atr");
    unended.pathLength = 3;  // the byte after the length is not NUL
    TEST_ASSERT_TRUE(rig.controller->startWeb(unended) == ControlResult::Refused);
    ControlRequest longer = mountReq(2, 2, "/a.atr");
    longer.pathLength = ControlRequest::kMaxPath + 1;
    TEST_ASSERT_TRUE(rig.controller->startWeb(longer) == ControlResult::Refused);
    TEST_ASSERT_EQUAL_STRING("", rig.loader.fetchPath);  // nothing was fetched
}

// CA6a: the drive memory forgets an unmounted drive; with the 65XE off an unmount works too.
void test_a_web_unmount_with_the_65xe_off_updates_the_drive_memory()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.run(mountReq(2, 1, "/demo-uno.atr")) == ControlResult::Done);
    (void)rig.controller->memoryChanged();
    rig.gate.state = AtariState::Off;
    TEST_ASSERT_TRUE(rig.run(unmountReq(2)) == ControlResult::Done);
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());
    rb::host::DriveMemory memory;
    (void)rig.controller->snapshot(memory);
    TEST_ASSERT_EQUAL_STRING("", memory.name(2));
    rig.gate.state = AtariState::Running;
    TEST_ASSERT_TRUE(rig.controller->startWeb(unmountReq(3)) == ControlResult::AtariBusy);
}

// Without the menu's operations the common layer answers Unavailable and changes nothing.
void test_controlops_without_menu_ops_answers_unavailable()
{
    struct NoMenu final : rb::host::MenuReturn {
        void returnToMenu() noexcept override {}
    } menuReturn;
    Rig rig;
    rb::host::ControlOps ops(nullptr, menuReturn);
    rb::host::InlineControlMailbox box;
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(mountReq(2, 1, "/demo-uno.atr"), ticket));
    ControlResult result = ControlResult::Idle;
    for (int i = 0; i < 4 && !box.result(ticket, result); ++i) {
        ops.serve(box, false);
    }
    TEST_ASSERT_TRUE(result == ControlResult::Unavailable);
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_web_mount_on_d2_reaches_the_bay_and_the_drive_memory);
    RUN_TEST(test_a_web_mount_works_with_the_65xe_off);
    RUN_TEST(test_a_running_or_unknown_65xe_refuses_and_nothing_changes);
    RUN_TEST(test_a_web_unmount_empties_the_drive_and_an_empty_one_is_refused);
    RUN_TEST(test_wrong_drive_kind_or_path_is_refused_or_not_found);
    RUN_TEST(test_a_web_mount_on_d1_assigns_it_and_the_same_image_again_changes_nothing);
    RUN_TEST(test_one_web_operation_at_a_time);
    RUN_TEST(test_a_tnfs_image_fetched_after_the_65xe_left_the_menu_is_dropped);
    RUN_TEST(test_a_tnfs_image_that_is_not_there_is_not_found);
    RUN_TEST(test_the_mailbox_runs_a_web_mount_through_controlops);
    RUN_TEST(test_a_tnfs_image_fetched_in_the_menu_is_placed);
    RUN_TEST(test_a_tnfs_image_fetched_when_the_state_is_unknown_is_dropped);
    RUN_TEST(test_loader_errors_map_to_refused_or_failed);
    RUN_TEST(test_web_job_logs_never_carry_the_whole_path);
    RUN_TEST(test_a_path_with_an_inner_nul_or_a_control_byte_is_refused);
    RUN_TEST(test_a_web_unmount_with_the_65xe_off_updates_the_drive_memory);
    RUN_TEST(test_controlops_without_menu_ops_answers_unavailable);
    return UNITY_END();
}
