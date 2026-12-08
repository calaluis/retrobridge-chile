// MenuStation (menu-sio-fisico T2): the menu served as D1 through any SioTransport.
// Spec criteria 1-4 at host level: D1 boots the menu after start(), keys are
// answered, A boots the image chosen for D1, and returnToMenu() (the FujiNet
// button or the console command `menu`) gives D1 back to the menu.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

#include "fakes/fake_clock.hpp"
#include "fakes/scripted_sio_transport.hpp"
#include "rb/menu/host_image_repository.hpp"
#include "rb/menu/menu_image.hpp"
#include "rb/menu/menu_station.hpp"
#include "rb/sio/sio_checksum.hpp"
#include "rb/menu/control_ops.hpp"
#include "rb/menu/drive_memory.hpp"
#include "rb/menu/menu_loader.hpp"
#include "unity.h"

#ifndef RB_TEST_MENU_DIR
#error "RB_TEST_MENU_DIR must hold the images of make_atr.py --demo"
#endif

using rb::core::Span;
using rb::sio::StepOutcome;

namespace {

constexpr uint8_t K1 = 0x1F, KA = 0x3F;

std::array<uint8_t, 5> frame(uint8_t device, uint8_t command, uint8_t aux1, uint8_t aux2)
{
    std::array<uint8_t, 5> bytes{device, command, aux1, aux2, 0};
    bytes[4] = rb::sio::sio_checksum(Span<const uint8_t>{bytes.data(), 4});
    return bytes;
}

struct StationRig {
    rb::host::MenuCatalog catalog;
    rb::host::MenuSources sources;
    rb::host::MenuImage menu;
    std::optional<rb::host::HostImageRepository> repository;
    rb::test::FakeClock clock;
    rb::test::ScriptedSioTransport inner{clock};
    std::optional<rb::host::MenuStation> station;
    uint8_t sequence = 0;

    StationRig()
    {
        TEST_ASSERT_TRUE(rb::host::readCatalog(RB_TEST_MENU_DIR, catalog));
        repository.emplace(RB_TEST_MENU_DIR, menu);
        station.emplace(inner, clock, rb::host::MenuStationParts{catalog, sources, *repository});
        station->start();
    }

    // Sector `n` of D1 as the Atari's OS reads it: ACK, then COMPLETE + 128 bytes + checksum.
    std::array<uint8_t, 128> readD1(uint16_t n)
    {
        inner.push_frame(frame(0x31, 0x52, static_cast<uint8_t>(n & 0xFF), static_cast<uint8_t>(n >> 8)));
        StepOutcome outcome = StepOutcome::Idle;
        for (int i = 0; i < 4 && outcome != StepOutcome::Completed; ++i) {
            outcome = station->step();
        }
        TEST_ASSERT_EQUAL(StepOutcome::Completed, outcome);
        const auto& data = inner.sent(inner.sends() - 1);
        TEST_ASSERT_EQUAL_UINT(1 + 128 + 1, data.length);
        TEST_ASSERT_EQUAL_UINT8(0x43, data.bytes[0]);
        std::array<uint8_t, 128> out{};
        std::memcpy(out.data(), data.bytes.data() + 1, out.size());
        return out;
    }

    void key(uint8_t code)
    {
        sequence = static_cast<uint8_t>((sequence + 1) & 0x07);
        inner.push_frame(frame(rb::host::kMenuDevice, rb::host::kMenuCommand, code,
                               static_cast<uint8_t>((sequence << 5) | rb::host::kMenuNoRow)));
        station->step();  // the decorator answers it: the session sees no frame
        station->step();  // a request the key made is applied
    }
};

std::array<uint8_t, 128> menuSector(uint16_t n)
{
    rb::host::MenuImage menu;
    std::array<uint8_t, 128> out{};
    TEST_ASSERT_TRUE(menu.readAt(rb::host::kMenuHeaderSize + (n - 1u) * 128u, Span<uint8_t>{out}).ok());
    return out;
}

std::array<uint8_t, 128> fileSector(const char* name, uint16_t n)
{
    const std::string path = std::string(RB_TEST_MENU_DIR) + "/" + name;
    std::FILE* file = std::fopen(path.c_str(), "rb");
    TEST_ASSERT_NOT_NULL(file);
    std::array<uint8_t, 128> out{};
    TEST_ASSERT_EQUAL_INT(0, std::fseek(file, static_cast<long>(16 + (n - 1u) * 128u), SEEK_SET));
    TEST_ASSERT_EQUAL_UINT(out.size(), std::fread(out.data(), 1, out.size(), file));
    std::fclose(file);
    return out;
}

void bootDemoDos(StationRig& rig)
{
    rig.key(K1);  // source 1: the local list
    rig.key(KA);  // image A: DEMO-DOS.ATR
    rig.key(K1);  // for D1
    rig.key(KA);  // A boots it
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_after_start_d1_serves_the_menu_program()
{
    StationRig rig;
    TEST_ASSERT_TRUE(rig.station->menuOnD1());
    for (uint16_t n : {1, 2, 17}) {
        const auto expected = menuSector(n);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), rig.readD1(n).data(), 128);
    }
    TEST_ASSERT_TRUE(rig.inner.releases() >= 3);  // DATA IN released after every transaction
}

void test_a_boots_the_image_chosen_for_d1()
{
    StationRig rig;
    bootDemoDos(rig);
    TEST_ASSERT_FALSE(rig.station->menuOnD1());
    TEST_ASSERT_EQUAL_UINT(4, rig.station->stats().menuCommands);
    const auto expected = fileSector("demo-dos.atr", 1);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), rig.readD1(1).data(), 128);
}

void test_a_power_cycle_after_a_boots_the_same_image_again()
{
    StationRig rig;
    bootDemoDos(rig);
    const auto first = rig.readD1(1);
    const auto again = rig.readD1(1);  // the Atari is switched off and on: no reset reaches the FujiNet
    TEST_ASSERT_EQUAL_UINT8_ARRAY(first.data(), again.data(), 128);
    TEST_ASSERT_FALSE(rig.station->menuOnD1());
}

void test_return_to_menu_gives_d1_back_to_the_menu_before_the_next_boot()
{
    StationRig rig;
    bootDemoDos(rig);
    (void)rig.readD1(1);
    rig.station->returnToMenu();  // FujiNet button A or console `menu`
    TEST_ASSERT_TRUE(rig.station->menuOnD1());
    // A D1 frame in the middle is dropped, not served from DEMO-DOS.ATR.
    const std::size_t sends = rig.inner.sends();
    rig.inner.push_frame(frame(0x31, 0x52, 1, 0));
    TEST_ASSERT_EQUAL(StepOutcome::Idle, rig.station->step());
    TEST_ASSERT_EQUAL_UINT(sends, rig.inner.sends());
    rig.station->step();  // the Atari is off for a moment: the menu is mounted
    rig.station->step();
    const auto expected = menuSector(1);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), rig.readD1(1).data(), 128);
    TEST_ASSERT_TRUE(rig.station->controller().menuOnD1());
}

// control-rebobinado-cas T4: ButtonA and the console `menu` ask through the common layer; the result is
// the same as returnToMenu() above, with or without the cassette.
namespace {
struct DummyTape final : rb::host::TapeDeck {
    bool mount(const char*) noexcept override { return false; }
    rb::host::TapeState poll() noexcept override { return rb::host::TapeState::Idle; }
    void cancel() noexcept override {}
    void eject() noexcept override {}
    bool gatesOpen() const noexcept override { return true; }
    bool rewind() noexcept override
    {
        ++rewinds;
        return false;
    }
    rb::host::RewindState pollRewind() noexcept override { return rb::host::RewindState::Idle; }
    int rewinds = 0;
};
}  // namespace

void test_return_to_menu_through_the_common_layer_is_the_same()
{
    for (int withTape = 0; withTape < 2; ++withTape) {
        StationRig rig;
        bootDemoDos(rig);
        (void)rig.readD1(1);
        DummyTape tape;
        rb::host::ControlOps ops(withTape != 0 ? &tape : nullptr, *rig.station);
        TEST_ASSERT_TRUE(ops.request(rb::host::ControlOp::ReturnToMenu, true) == rb::host::ControlResult::Done);
        TEST_ASSERT_TRUE(rig.station->menuOnD1());
        const std::size_t sends = rig.inner.sends();
        rig.inner.push_frame(frame(0x31, 0x52, 1, 0));
        TEST_ASSERT_EQUAL(StepOutcome::Idle, rig.station->step());
        TEST_ASSERT_EQUAL_UINT(sends, rig.inner.sends());
        rig.station->step();
        rig.station->step();
        const auto expected = menuSector(1);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected.data(), rig.readD1(1).data(), 128);
        TEST_ASSERT_TRUE(rig.station->controller().menuOnD1());
        TEST_ASSERT_EQUAL_INT(0, tape.rewinds);  // the tape is not touched
    }
}

// N2 H1 (integral): the real order of one step. The 65XE is believed off (fresh) and a web mount waits for
// its TNFS image. In the same step the Atari sends its first frame (session_.step()) and the image arrives
// (controller_.service()): the station tells the gate about the frame first, so the image is dropped as
// unknown, never placed as with the 65XE off.
struct WebLoader final : rb::host::MenuLoader {
    uint32_t startList(unsigned, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startFetch(unsigned, const char*, std::size_t) noexcept override { return 7; }
    uint32_t startXex(unsigned, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startTape(unsigned, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startFetchAt(const char*, const char*, std::size_t) noexcept override { return 0; }
    uint32_t startXexAt(const char*, const char*, std::size_t) noexcept override { return 0; }
    rb::host::LoaderStatus poll(uint32_t, rb::host::TnfsFolder&) noexcept override { return next; }
    void cancel(uint32_t) noexcept override {}
    void await(uint32_t, uint32_t) noexcept override {}
    void recycle(std::size_t slot) noexcept override { recycled = static_cast<int>(slot); }
    void changeServer(unsigned, const char*) noexcept override {}
    rb::host::LoaderStatus next{};
    int recycled = -1;
};

void test_an_atari_frame_reaches_the_gate_before_a_web_job_applies()
{
    rb::host::MenuCatalog catalog;
    rb::host::MenuSources sources;
    rb::host::MenuImage menu;
    TEST_ASSERT_TRUE(rb::host::readCatalog(RB_TEST_MENU_DIR, catalog));
    rb::host::HostImageRepository repository(RB_TEST_MENU_DIR, menu);
    rb::test::FakeClock clock;
    rb::test::ScriptedSioTransport inner{clock};
    WebLoader loader;
    loader.next.kind = rb::host::LoaderStatus::Kind::InProgress;
    rb::host::MenuStationParts parts{catalog, sources, repository};
    parts.loader = &loader;
    rb::host::MenuStation station(inner, clock, parts);
    station.start();
    station.controller().beginRestore();
    station.controller().restore(rb::host::DriveMemory{});
    for (int i = 0; i < 20 && station.controller().restoring(); ++i) {
        station.step();
    }
    rb::host::AtariStateTracker gate;
    gate.onRead(true, 0);
    gate.onPower(false, 0);
    station.controller().setGate(&gate);
    station.setActivity(&gate);
    rb::host::ControlRequest request;
    request.op = rb::host::ControlOp::MountDrive;
    request.drive = 2;
    request.source = 2;
    std::snprintf(request.path, sizeof request.path, "/Juegos/BRUCELEE.ATR");
    request.pathLength = static_cast<uint16_t>(std::strlen(request.path));
    TEST_ASSERT_TRUE(station.controller().startWeb(request) == rb::host::ControlResult::Pending);
    station.step();
    TEST_ASSERT_TRUE(station.controller().pollWeb() == rb::host::ControlResult::Pending);
    loader.next.kind = rb::host::LoaderStatus::Kind::Image;
    loader.next.slot = 4;
    inner.push_frame(frame(0x31, 0x52, 1, 0));  // the 65XE's first frame, before any +5 V sample
    TEST_ASSERT_EQUAL(StepOutcome::Completed, station.step());
    TEST_ASSERT_TRUE(station.controller().pollWeb() == rb::host::ControlResult::AtariUnknown);
    TEST_ASSERT_EQUAL_INT(4, loader.recycled);
}

void test_writes_are_refused_by_default()
{
    StationRig rig;
    bootDemoDos(rig);
    // 'W' sector 1 of D1: allowWrites is false by default, so the dispatcher NAKs it.
    rig.inner.push_frame(frame(0x31, 0x57, 1, 0));
    StepOutcome outcome = StepOutcome::Idle;
    for (int i = 0; i < 3 && outcome == StepOutcome::Idle; ++i) {
        outcome = rig.station->step();
    }
    TEST_ASSERT_EQUAL(StepOutcome::Nacked, outcome);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_after_start_d1_serves_the_menu_program);
    RUN_TEST(test_a_boots_the_image_chosen_for_d1);
    RUN_TEST(test_a_power_cycle_after_a_boots_the_same_image_again);
    RUN_TEST(test_return_to_menu_gives_d1_back_to_the_menu_before_the_next_boot);
    RUN_TEST(test_return_to_menu_through_the_common_layer_is_the_same);
    RUN_TEST(test_writes_are_refused_by_default);
    RUN_TEST(test_an_atari_frame_reaches_the_gate_before_a_web_job_applies);
    return UNITY_END();
}
