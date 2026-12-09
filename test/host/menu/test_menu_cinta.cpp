// Choosing a .cas tape from the menu (spec menu-cinta). T1: the tapes of the local
// folder (RB_TEST_MENU_DIR, written by main() before the tests) are listed with the
// .atr and .xex files, and a drive digit refuses a tape: a tape only goes on C:.
// T2: C mounts a tape on C: through the TapeDeck port (a fake here), C refuses a disk,
// U then C takes the tape out, and the message line says what happened.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "menu_tnfs_rig.hpp"
#include "rb/menu/cas_tape_deck.hpp"
#include "rb/menu/control_ops.hpp"
#include "rb/menu/tape_deck.hpp"
#include <cstring>

#include "panel_build.hpp"
#include "rb/sio/sio_checksum.hpp"
#include "rb/sio/sio_codes.hpp"
#include "rb/sio/sio_command_dispatcher.hpp"

namespace {

using rb::host::TapeState;

constexpr uint8_t KD = 0x3A;  // Atari keyboard code of D

// The cassette as the menu sees it: answers what the test sets, records what it is asked.
class FakeTapeDeck final : public rb::host::TapeDeck {
public:
    bool mount(const char* name) noexcept override
    {
        ++mounts;
        std::snprintf(last, sizeof last, "%s", name);  // no allocation: key() is checked for it
        if (busy) {
            return false;
        }
        ++accepted;
        pendingPolls = pendingFor;
        loading = true;
        return true;
    }
    TapeState poll() noexcept override
    {
        if (!loading) {
            return TapeState::Idle;
        }
        if (pendingPolls > 0) {
            --pendingPolls;
            return TapeState::Pending;
        }
        loading = false;
        return result;
    }
    void cancel() noexcept override
    {
        ++cancels;
        loading = false;
    }
    void eject() noexcept override { ++ejects; }
    bool gatesOpen() const noexcept override { return gates; }
    // control-rebobinado-cas T3: rewind() takes the request (unless busy); pollRewind() hands out
    // rewindSteps in order, then Idle. A fixed array: key() is checked for allocations.
    bool rewind() noexcept override
    {
        ++rewinds;
        if (rewindBusy) {
            return false;
        }
        rewindNext = 0;
        return true;
    }
    rb::host::RewindState pollRewind() noexcept override
    {
        return rewindNext < rewindCount ? rewindSteps[rewindNext++] : rb::host::RewindState::Idle;
    }
    void rewindsTo(std::initializer_list<rb::host::RewindState> steps)
    {
        rewindCount = 0;
        for (rb::host::RewindState step : steps) {
            rewindSteps[rewindCount++] = step;
        }
    }

    rb::host::RewindState rewindSteps[4] = {};
    unsigned rewindCount = 0;
    unsigned rewindNext = 0;
    bool rewindBusy = false;
    int rewinds = 0;

    TapeState result = TapeState::Ready;
    int pendingFor = 1;
    bool busy = false;
    bool gates = true;
    int mounts = 0;    // every mount() call
    int accepted = 0;  // the ones that started a load
    int cancels = 0;
    int ejects = 0;
    char last[160] = {};

private:
    int pendingPolls = 0;
    bool loading = false;
};

constexpr const char* kLongTape = "UNA_CINTA_CON_UN_NOMBRE_MUY_LARGO_PARA_LA_LINEA.CAS";

void writeFile(const std::string& path, const Bytes& bytes)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// A "FUJI" chunk with no data: enough to be listed; the menu never reads the tape itself.
Bytes tape() { return {'F', 'U', 'J', 'I', 0, 0, 0, 0}; }

// The local folder, in menu order: A DISCO.ATR, B JUEGO.XEX, C KARATE.CAS, D nave.Cas,
// E the long tape name.
void writeFolder()
{
    const std::string dir = RB_TEST_MENU_DIR;
    std::error_code ignored;
    std::filesystem::create_directories(dir, ignored);
    writeFile(dir + "/DISCO.ATR", atr(720, 1));
    writeFile(dir + "/JUEGO.XEX", {0xFF, 0xFF, 0x00, 0x30, 0x00, 0x30, 0x60});
    writeFile(dir + "/KARATE.CAS", tape());
    writeFile(dir + "/nave.Cas", tape());
    writeFile(dir + "/" + kLongTape, tape());
    writeFile(dir + "/notas.txt", {'x'});
}

std::string tapeLine(const char* name)
{
    std::string line = std::string("C: ") + name;
    line.resize(40, ' ');
    return line;
}

// The cassette service's side of the `cas` commands (as in test_cas_tape_deck): records what is sent and
// hands back the replies the test queues.
class FakeCasChannel final : public rb::host::CasChannel {
public:
    bool available() const noexcept override { return true; }
    bool send(const char* args) noexcept override
    {
        if (inFlight) {
            return false;
        }
        std::snprintf(last, sizeof last, "%s", args);
        inFlight = true;
        return true;
    }
    bool receive(char* reply, std::size_t size) noexcept override
    {
        if (!inFlight || next == nullptr) {
            return false;
        }
        std::snprintf(reply, size, "%s", next);
        next = nullptr;
        inFlight = false;
        return true;
    }

    bool inFlight = false;
    const char* next = nullptr;  // the reply to the command in flight, handed out once
    char last[96] = {};
};

// The OS disk boot: READ sector 1 of D1, as the SIO dispatcher answers it from the drive bay.
uint8_t bootRead(Rig& rig)
{
    rb::sio::SioCommandDispatcher dispatcher{rig.bay};
    uint8_t frame[5] = {0x31, 'R', 1, 0, 0};
    frame[4] = rb::sio::sio_checksum(rb::core::Span<const uint8_t>{frame, 4});
    TEST_ASSERT_TRUE(dispatcher.accept(rb::core::Span<const uint8_t>{frame, 5}) == rb::sio::Acceptance::Accepted);
    uint8_t out[rb::sio::SioCommandDispatcher::kMaxFrameSize];
    return dispatcher.execute(rb::core::Span<uint8_t>{out, sizeof out}).code;
}

// Mounts the tape of `letter` on C:.
MenuReply mountTape(Rig& rig, uint8_t letter)
{
    rig.press(K1);
    rig.press(letter);
    return rig.settle(KC);
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

// AC1: the tapes are listed with their letter, among the .atr and .xex files (shown in capitals).
void test_the_tapes_are_listed_with_the_disks()
{
    Rig rig;
    rig.start();
    const MenuReply list = rig.press(K1);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutList, list.layout());
    assert_marked(list, row(0), " A  DISCO.ATR");
    assert_line(list, row(1), " B  JUEGO.XEX");
    assert_line(list, row(2), " C  KARATE.CAS");
    assert_line(list, row(3), " D  NAVE.CAS");
    std::string longRow = std::string(" E  ") + kLongTape;
    longRow.resize(34);  // the list shows 30 columns of a name
    assert_line(list, row(4), longRow.c_str());
    assert_line(list, row(5), "");
}

// AC3 (first half): a drive digit with a tape chosen says a tape goes on C:; no drive changes.
void test_a_tape_on_a_drive_says_it_goes_on_c()
{
    Rig rig;
    rig.start();
    rig.press(K1);
    // The owner, 65XE test of PR #124: the screen must say that C mounts the tape.
    assert_line(rig.press(KC), kMainMessage, " CINTA, PULSA C: KARATE.CAS");
    const MenuReply refused = rig.settle(K2);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutMain, refused.layout());
    assert_line(refused, kMainMessage, " UNA CINTA VA EN C: (ELIGELA Y PULSA C)");
    rig.step();
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(2));
    TEST_ASSERT_NULL(rig.controller->driveName(2));
    TEST_ASSERT_TRUE(rig.events.has("D2 name=KARATE.CAS refused: a tape only goes on C:"));
}

// The same with D1: the tape never becomes the boot disk.
void test_a_tape_on_d1_says_it_goes_on_c()
{
    Rig rig;
    rig.start();
    rig.press(K1);
    rig.press(KC);
    const MenuReply refused = rig.settle(K1);
    assert_line(refused, kMainMessage, " UNA CINTA VA EN C: (ELIGELA Y PULSA C)");
    TEST_ASSERT_NULL(rig.controller->driveName(1));
}

void test_the_extension_helpers_know_a_tape()
{
    TEST_ASSERT_TRUE(rb::host::hasCasExtension("KARATE.CAS"));
    TEST_ASSERT_TRUE(rb::host::hasCasExtension("a.cAs"));
    TEST_ASSERT_FALSE(rb::host::hasCasExtension(".cas"));
    TEST_ASSERT_FALSE(rb::host::hasCasExtension("a.cass"));
    TEST_ASSERT_TRUE(rb::host::isCatalogName("KARATE.CAS"));
    TEST_ASSERT_FALSE(rb::host::hasImageExtension("KARATE.CAS"));  // TNFS lists no tapes (out of scope)
    TEST_ASSERT_TRUE(rb::host::entryKind("A.ATR") == rb::host::EntryKind::Disk);
    TEST_ASSERT_TRUE(rb::host::entryKind("A.XEX") == rb::host::EntryKind::Xex);
    TEST_ASSERT_TRUE(rb::host::entryKind("A.CAS") == rb::host::EntryKind::Tape);
}

// AC2: C with a tape chosen mounts it: the C: line shows its name, D1-D8 do not change.
void test_c_mounts_the_tape_and_the_c_line_shows_it()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    const MenuReply mounted = mountTape(rig, KC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutMain, mounted.layout());
    assert_line(mounted, rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    assert_line(mounted, kMainMessage, " CINTA EN C:, ENCIENDE CON START");
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", deck.last);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    {
        // panel-control-web E1 (CA4): the web panel names the same tape on C:, with the position as read; before
        // the deck reaches the menu, C: is shown empty whatever the position says.
        rb::menusio::PanelInputs in{};
        in.package = "menu-sio-cinta";
        in.version = "1";
        in.tapeOutput = true;
        in.tapeOnMenu = true;
        in.tapeAt = rb::host::TapeProgress::Position{1, 4};
        rb::diag::PanelState state;
        rb::menusio::buildPanel(state, *rig.controller, in);
        TEST_ASSERT_TRUE(state.hasTape);
        TEST_ASSERT_TRUE(state.tape.mounted);
        TEST_ASSERT_EQUAL_STRING("KARATE.CAS", state.tape.name);
        TEST_ASSERT_EQUAL_UINT32(1, state.tape.segment);
        TEST_ASSERT_EQUAL_UINT32(4, state.tape.total);
        TEST_ASSERT_FALSE(state.tape.fsk);  // a record: no run percent
        in.tapeAt = rb::host::TapeProgress::Position{0, 1, true, 43};  // panel-cinta-fsk: a run at 43 %
        rb::menusio::buildPanel(state, *rig.controller, in);
        TEST_ASSERT_TRUE(state.tape.fsk);
        TEST_ASSERT_EQUAL_UINT32(43, state.tape.percent);
        in.tapeAt.atMs = 12345;  // panel-cinta-tiempo: the time as read
        in.tapeAt.lenMs = 280500;
        rb::menusio::buildPanel(state, *rig.controller, in);
        TEST_ASSERT_EQUAL_UINT32(12345, state.tape.atMs);
        TEST_ASSERT_EQUAL_UINT32(280500, state.tape.lenMs);
        TEST_ASSERT_FALSE(state.drives[0].present);
        in.tapeOnMenu = false;
        rb::menusio::buildPanel(state, *rig.controller, in);
        TEST_ASSERT_TRUE(state.hasTape);
        TEST_ASSERT_FALSE(state.tape.mounted);
        TEST_ASSERT_EQUAL_STRING("", state.tape.name);
        TEST_ASSERT_EQUAL_UINT32(0, state.tape.segment);
        TEST_ASSERT_EQUAL_UINT32(0, state.tape.total);
        TEST_ASSERT_FALSE(state.tape.fsk);
    }
    for (unsigned n = 1; n <= 8; ++n) {
        TEST_ASSERT_NULL(rig.controller->driveName(n));
    }
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS mounted gates=1"));
}

// AC2: while the tape is read the 6502 waits, then the line shows it; a long name is cut to the line.
void test_a_long_tape_name_is_cut_to_the_line()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.pendingFor = 3;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.press(K1);
    rig.press(KE);
    const MenuReply reading = rig.press(KC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, reading.action());
    assert_line(reading, kMainMessage, " LEYENDO CINTA...");
    const MenuReply mounted = rig.settle(kPoll);
    std::string expected = std::string("C: ") + kLongTape;
    expected.resize(40);
    assert_line(mounted, rb::host::kMainTape, expected.c_str());
}

// AC3 (second half): C with a disk or a .xex chosen says a disk does not go on C:.
void test_c_with_a_disk_or_a_xex_says_a_disk_does_not_go_on_c()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    for (uint8_t letter : {KA, KB}) {
        rig.press(K1);
        rig.press(letter);
        const MenuReply refused = rig.settle(KC);
        TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutMain, refused.layout());
        assert_line(refused, kMainMessage, " UN DISCO NO VA EN C:");
        assert_line(refused, rb::host::kMainTape, "C: SIN CINTA");
    }
    TEST_ASSERT_EQUAL_INT(0, deck.mounts);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.events.has("C: name=DISCO.ATR refused: a disk does not go on C:"));
}

// AC3 (second half), TNFS: a disk of a TNFS folder does not go on C: either.
void test_c_with_a_tnfs_disk_says_a_disk_does_not_go_on_c()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile("/Juegos/Dos/Tres/c.atr", atr(720, 4));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.walk({K2, KB, KA, KA});  // /Juegos, /Juegos/Dos, /Juegos/Dos/Tres
    rig.press(KA);                // C.ATR, waiting for a drive
    const MenuReply refused = rig.settle(KC);
    assert_line(refused, kListMessage, " UN DISCO NO VA EN C:");
    TEST_ASSERT_EQUAL_INT(0, deck.mounts);
    TEST_ASSERT_NULL(rig.controller->tapeName());
}

// --- menu-cinta-red (Issue #132, CA3): a tape of a TNFS folder goes on C: ---------------

void restoreWith(Rig& rig, const rb::host::DriveMemory& memory);
rb::host::DriveMemory tapeMemory(const char* tape);
constexpr uint8_t KBREAK = rb::host::kMenuBreakKey;

constexpr const char* kNetTape = "/Cintas/Juego (1985)[a].cas";
constexpr const char* kNetShown = "JUEGO (1985)[A].CAS";

// Opens /Cintas on source 2 and chooses its first entry, as the user does: 2, B, then A.
void chooseNetTape(Rig& rig)
{
    rig.walk({K2, KB});  // /Cintas
    rig.press(KA);       // the first entry, waiting for C or a drive
}

bool fetched(const Rig& rig)
{
    for (const auto& entry : rig.server.log()) {
        if (entry.isOpen) {
            return true;
        }
    }
    return false;
}

// CA3.1: C brings the tape whole and puts it on C: by the name of its slot; the line and the log
// say it as for a tape of the microSD.
void test_c_puts_a_tnfs_tape_on_c()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    const MenuReply mounted = rig.settle(KC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutMain, mounted.layout());  // back to the main screen
    assert_line(mounted, kMainMessage, " CINTA EN C:, ENCIENDE CON START");
    assert_line(mounted, rb::host::kMainTape, tapeLine(kNetShown).c_str());
    TEST_ASSERT_TRUE(fetched(rig));
    TEST_ASSERT_EQUAL_INT(1, deck.accepted);
    TEST_ASSERT_EQUAL_INT(0, std::strncmp(deck.last, "*tnfs*", 6));
    TEST_ASSERT_EQUAL_STRING(kNetShown, rig.controller->tapeName());
    TEST_ASSERT_EQUAL_size_t(1, slotsInUse(rig.repository->memory()));
    char event[96];
    std::snprintf(event, sizeof event, "C: name=%s mounted gates=1", kNetShown);
    TEST_ASSERT_TRUE(rig.events.has(event));
    assert_line(rig.settle(KBREAK), rb::host::kMainTape, tapeLine(kNetShown).c_str());
}

// CA3.1 (gates closed): the tape goes on C: and the line says it cannot load yet, as a local one.
void test_a_tnfs_tape_without_the_gates_mounts_with_a_warning()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.gates = false;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    assert_line(rig.settle(KC), kMainMessage, " CINTA EN C:, AUN NO PUEDE CARGARSE");
    TEST_ASSERT_EQUAL_STRING(kNetShown, rig.controller->tapeName());
}

// CA3.7: a tape of the network is not remembered: the card keeps C: empty (NVS format unchanged).
void test_a_tnfs_tape_is_saved_as_an_empty_c()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    chooseNetTape(rig);
    rig.press(KC);
    for (int i = 0; i < 200 && std::strcmp(rig.controller->tapeName(), kNetShown) != 0; ++i) {
        rig.press(kPoll);  // the main screen then waits for the save, which this test does not answer
    }
    TEST_ASSERT_EQUAL_STRING(kNetShown, rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());
    rb::host::DriveMemory saved;
    rig.controller->snapshot(saved);
    TEST_ASSERT_EQUAL_STRING("", saved.tape());
}

// 65XE test of 72e3df1 (CA3.9): with the drive memory on, a tape of the network on C: goes back to the main
// screen, as a disk of the network does, and the 6502 keeps polling until the save ends; it never stays on
// " GUARDANDO" with nothing more asked.
void test_a_tnfs_tape_on_c_waits_for_the_save_on_the_main_screen()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, rb::host::DriveMemory{});
    chooseNetTape(rig);
    MenuReply reply = rig.press(KC);
    for (int i = 0; i < 200 && rig.controller->tapeName() == nullptr; ++i) {
        reply = rig.press(kPoll);  // brought, then read by the deck
    }
    TEST_ASSERT_EQUAL_STRING(kNetShown, rig.controller->tapeName());
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutMain, reply.layout());
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, reply.action());  // the save is still running
    rb::host::DriveMemory saved;
    rig.controller->saveResult(rig.controller->snapshot(saved), true, 0);
    reply = rig.press(kPoll);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, reply.action());
    assert_line(reply, rb::host::kMainTape, tapeLine(kNetShown).c_str());
}

// CA3.6: a drive number refuses a tape of the network; nothing is brought or mounted.
void test_a_drive_number_refuses_a_tnfs_tape()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    assert_line(rig.settle(K1), kListMessage, " UNA CINTA VA EN C: (ELIGELA Y PULSA C)");
    TEST_ASSERT_FALSE(fetched(rig));
    TEST_ASSERT_EQUAL_INT(0, deck.mounts);
    TEST_ASSERT_NULL(rig.controller->driveName(1));
    TEST_ASSERT_NULL(rig.controller->tapeName());
}

// CA3.5: a tape over 512 KB is refused before it is brought; C: stays.
void test_a_tnfs_tape_over_512_kb_is_refused()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(524289, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    assert_line(rig.settle(KC), kListMessage, " CINTA DEMASIADO GRANDE");
    TEST_ASSERT_EQUAL_INT(0, deck.mounts);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_EQUAL_size_t(0, slotsInUse(rig.repository->memory()));
}

// CA3.3: a tape that cannot be brought says why with the TNFS texts; C: stays.
void test_a_tnfs_tape_that_cannot_be_brought_leaves_c_as_it_was()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    rig.server.remove(kNetTape);  // gone between the listing and the C
    assert_line(rig.settle(KC), kListMessage, " ERROR: NO SE PUDO ABRIR");
    TEST_ASSERT_EQUAL_INT(0, deck.mounts);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_EQUAL_size_t(0, slotsInUse(rig.repository->memory()));
    for (unsigned n = 1; n <= 8; ++n) {
        TEST_ASSERT_NULL(rig.controller->driveName(n));
    }
}

// CA3.4: a tape the cassette refuses (not a valid .cas) leaves C: as it was and frees its slot.
void test_a_tnfs_tape_the_cassette_refuses_frees_its_slot()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.result = TapeState::Invalid;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    assert_line(rig.settle(KC), kListMessage, " CINTA NO VALIDA");
    TEST_ASSERT_NULL(rig.controller->tapeName());
    awaitSlots(rig.repository->memory(), 0);
    deck.result = TapeState::NoMemory;
    chooseNetTape(rig);
    assert_line(rig.settle(KC), kListMessage, " SIN MEMORIA PARA LA CINTA");
    awaitSlots(rig.repository->memory(), 0);
}

// A busy cassette: the tape is not mounted and its slot is freed.
void test_a_busy_cassette_frees_the_tnfs_tape()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.busy = true;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    assert_line(rig.settle(KC), kListMessage, " CASETERA OCUPADA, REPITE EN UN RATO");
    TEST_ASSERT_NULL(rig.controller->tapeName());
    awaitSlots(rig.repository->memory(), 0);
}

// Without a cassette in the package, nothing is brought.
void test_no_cassette_refuses_a_tnfs_tape()
{
    Rig rig;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    chooseNetTape(rig);
    assert_line(rig.settle(KC), kListMessage, " CASETERA NO DISPONIBLE");
    TEST_ASSERT_FALSE(fetched(rig));
}

// CA3.2: Esc while the cassette reads the tape cancels it; C: stays and the new slot is freed.
void test_esc_while_the_cassette_reads_a_tnfs_tape_frees_its_slot()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.pendingFor = 100000;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    MenuReply reply = rig.press(KC);
    for (int i = 0; i < 200 && deck.accepted == 0; ++i) {
        reply = rig.press(kPoll);  // until the tape is brought and given to the cassette
    }
    TEST_ASSERT_EQUAL_INT(1, deck.accepted);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, reply.action());
    rig.press(KESC);
    TEST_ASSERT_EQUAL_INT(1, deck.cancels);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    awaitSlots(rig.repository->memory(), 0);
}

// A new tape frees the slot of the tape it replaces only once it is on C:; taking the tape out
// or putting a tape of the microSD in its place frees it too.
void test_the_slot_of_a_tnfs_tape_is_freed_when_it_leaves_c()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.server.addFile(kNetTape, Bytes(256, 0x55));
    rig.server.addFile("/Cintas/Otra.cas", Bytes(300, 0x66));
    rig.start();
    rig.controller->setTapeDeck(&deck);
    chooseNetTape(rig);
    rig.settle(KC);
    char first[sizeof deck.last];
    std::snprintf(first, sizeof first, "%s", deck.last);
    TEST_ASSERT_EQUAL_size_t(1, slotsInUse(rig.repository->memory()));
    deck.result = TapeState::Invalid;  // a refused new tape keeps the old one and its slot
    rig.walk({K2, KB});  // back to /Cintas from the main screen
    rig.press(KB);       // OTRA.CAS
    rig.settle(KC);
    awaitSlots(rig.repository->memory(), 1);
    TEST_ASSERT_EQUAL_STRING(kNetShown, rig.controller->tapeName());
    deck.result = TapeState::Ready;  // a new one on C: frees the old slot
    rig.press(KB);
    rig.settle(KC);
    TEST_ASSERT_EQUAL_STRING("OTRA.CAS", rig.controller->tapeName());
    TEST_ASSERT_TRUE(std::strcmp(first, deck.last) != 0);
    awaitSlots(rig.repository->memory(), 1);
    rig.settle(KBREAK);  // back to the main screen
    rig.press(KU);
    rig.settle(KC);  // out of C:
    TEST_ASSERT_NULL(rig.controller->tapeName());
    awaitSlots(rig.repository->memory(), 0);
    chooseNetTape(rig);  // and a tape of the microSD in place of a network one
    rig.settle(KC);
    TEST_ASSERT_EQUAL_size_t(1, slotsInUse(rig.repository->memory()));
    rig.settle(KBREAK);
    mountTape(rig, KC);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    awaitSlots(rig.repository->memory(), 0);
}

// AC4: U then C takes the tape out; the line says C: SIN CINTA.
void test_u_then_c_takes_the_tape_out()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    assert_line(rig.press(KU), kMainMessage, " DESMONTAR: PULSA 1-8 O C, ESC CANCELA");
    const MenuReply out = rig.settle(KC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuLayoutMain, out.layout());
    assert_line(out, rb::host::kMainTape, "C: SIN CINTA");
    TEST_ASSERT_EQUAL_INT(1, deck.ejects);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS unmounted"));
}

// AC6: a tape the deck cannot read is refused; the tape already on C: stays.
void test_an_invalid_tape_or_no_memory_leaves_c_as_it_was()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KD);  // nave.Cas
    deck.result = TapeState::Invalid;
    MenuReply refused = mountTape(rig, KC);
    assert_line(refused, kMainMessage, " CINTA NO VALIDA");
    assert_line(refused, rb::host::kMainTape, tapeLine("NAVE.CAS").c_str());
    deck.result = TapeState::NoMemory;
    refused = mountTape(rig, KC);
    assert_line(refused, kMainMessage, " SIN MEMORIA PARA LA CINTA");
    TEST_ASSERT_EQUAL_STRING("nave.Cas", rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS refused: invalid"));
}

// A busy deck or no deck at all: the line says so and C: does not change.
void test_a_busy_or_missing_deck_says_so()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.busy = true;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    assert_line(mountTape(rig, KC), kMainMessage, " CASETERA OCUPADA, REPITE EN UN RATO");
    rig.controller->setTapeDeck(nullptr);
    const MenuReply none = mountTape(rig, KC);
    assert_line(none, kMainMessage, " CASETERA NO DISPONIBLE");
    assert_line(none, rb::host::kMainTape, "C: SIN CINTA");
}

// Esc while the tape is read: the load is dropped and C: does not change.
void test_esc_while_reading_cancels_the_tape()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.pendingFor = 1000;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.press(K1);
    rig.press(KC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, rig.press(KC).action());
    const MenuReply cancelled = rig.press(KESC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, cancelled.action());
    assert_line(cancelled, rb::host::kMainTape, "C: SIN CINTA");
    TEST_ASSERT_EQUAL_INT(1, deck.cancels);
    TEST_ASSERT_NULL(rig.controller->tapeName());
}

// AC8: without M3a/H4 the tape mounts, and the line says it cannot load yet.
void test_without_the_gates_the_tape_mounts_with_a_warning()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.gates = false;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    const MenuReply mounted = mountTape(rig, KC);
    assert_line(mounted, rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    assert_line(mounted, kMainMessage, " CINTA EN C:, AUN NO PUEDE CARGARSE");
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS mounted gates=0"));
}

// --- T3 (AC5): C: is remembered with D1-D8 -----------------------------------------

// Restores `memory` as menu-sio does at power-up and waits until the drives are back.
void restoreWith(Rig& rig, const rb::host::DriveMemory& memory)
{
    rig.controller->beginRestore();
    rig.controller->restore(memory);
    for (int i = 0; i < 50 && rig.controller->restoring(); ++i) {
        rig.step();
    }
    TEST_ASSERT_FALSE(rig.controller->restoring());
}

rb::host::DriveMemory tapeMemory(const char* tape)
{
    rb::host::DriveMemory memory;
    TEST_ASSERT_TRUE(memory.setTape(tape));
    return memory;
}

// Mounting and taking out a tape are changes to save, like a drive; the snapshot carries C:.
void test_the_tape_on_c_is_in_the_snapshot()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, rb::host::DriveMemory{});
    rig.press(K1);
    rig.press(KC);
    rig.press(KC);    // reading (the deck answers Pending once)
    rig.press(kPoll);  // Ready: C: changes; the screen waits for the save, as for a drive
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());
    rb::host::DriveMemory saved;
    rig.controller->saveResult(rig.controller->snapshot(saved), true, 0);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", saved.tape());
    rig.press(KU);
    rig.press(KC);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());
    rig.controller->snapshot(saved);
    TEST_ASSERT_EQUAL_STRING("", saved.tape());
}

// AC5: after a power cycle the remembered tape is on C: again and the deck is asked to read it.
void test_a_remembered_tape_is_back_on_c_after_power_up()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_EQUAL_INT(1, deck.mounts);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", deck.last);
    // Review of PR #85: "restored" only once the deck says Ready; until then it is remembered.
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS remembered"));
    TEST_ASSERT_FALSE(rig.events.has("C: name=KARATE.CAS restored"));
    rig.step();
    rig.step();  // the deck answers Ready in the background
    const MenuReply shown = rig.press(kPoll);
    assert_line(shown, rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    assert_line(shown, kMainMessage, " UNIDADES RESTAURADAS");
    TEST_ASSERT_FALSE(rig.controller->memoryChanged());  // what was restored is what is saved
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restored"));
}

// A remembered tape that is no longer on the card: C: empty, and the line says so.
void test_a_missing_remembered_tape_is_reported()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("BORRADA.CAS"));
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_EQUAL_INT(0, deck.mounts);
    const MenuReply shown = rig.press(kPoll);
    assert_line(shown, rb::host::kMainTape, "C: SIN CINTA");
    assert_line(shown, kMainMessage, " C: FALTA BORRADA.CAS");
}

// A remembered tape the deck cannot read any more: C: is emptied and that is saved.
void test_a_remembered_tape_the_deck_refuses_is_taken_out()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.result = TapeState::Invalid;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    rig.step();
    rig.step();
    TEST_ASSERT_NULL(rig.controller->tapeName());
    const MenuReply shown = rig.press(kPoll);
    assert_line(shown, rb::host::kMainTape, "C: SIN CINTA");
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restore refused: invalid"));
    TEST_ASSERT_TRUE(rig.controller->memoryChanged());
    rb::host::DriveMemory saved;
    rig.controller->snapshot(saved);
    TEST_ASSERT_EQUAL_STRING("", saved.tape());
}

// Review of PR #85 (T3): a cassette busy at power-up refuses the first mount(); the remembered
// tape stays on C:, the restore stays pending, and the tape is asked again until the deck takes it.
void test_a_busy_cassette_at_power_up_gets_the_tape_when_it_is_free()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.busy = true;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    rig.step();
    rig.step();
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_EQUAL_INT(0, deck.accepted);
    TEST_ASSERT_TRUE(deck.mounts >= 1);
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restore waits: cassette busy"));
    TEST_ASSERT_FALSE(rig.events.has("C: name=KARATE.CAS restored"));
    deck.busy = false;  // the cassette is free: the next service() asks again
    rig.step();
    TEST_ASSERT_EQUAL_INT(1, deck.accepted);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", deck.last);
    TEST_ASSERT_FALSE(rig.events.has("C: name=KARATE.CAS restored"));  // accepted is not Ready
    rig.step();
    rig.step();  // Pending once, then Ready
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restored"));
    const int asked = deck.mounts;
    rig.step();
    TEST_ASSERT_EQUAL_INT(asked, deck.mounts);  // Ready ends the restore: no more requests
    assert_line(rig.press(kPoll), rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    TEST_ASSERT_FALSE(rig.controller->memoryChanged());  // C: never changed
}

// Review 2 of PR #85, 3: the cassette did not answer, so nobody knows whether the tape went in.
// The line says so, C: does not change, and nothing is saved.
void test_an_unconfirmed_tape_says_the_cassette_did_not_answer()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KD);  // nave.Cas
    deck.result = TapeState::Unconfirmed;
    const MenuReply shown = mountTape(rig, KC);
    assert_line(shown, kMainMessage, " CASETERA NO RESPONDE, REPITE EN UN RATO");
    assert_line(shown, rb::host::kMainTape, tapeLine("NAVE.CAS").c_str());
    TEST_ASSERT_EQUAL_STRING("nave.Cas", rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS unconfirmed: no reply"));
}

// Review 2, 3, at power-up: a remembered tape the cassette did not confirm stays remembered on C:
// (it is not taken out, as an invalid one would be), and the line says the cassette did not answer.
void test_an_unconfirmed_remembered_tape_stays_on_c()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.result = TapeState::Unconfirmed;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    rig.step();
    rig.step();
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    const MenuReply shown = rig.press(kPoll);
    assert_line(shown, rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    assert_line(shown, kMainMessage, " C: CASETERA NO RESPONDE");
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restore unconfirmed: no reply"));
    TEST_ASSERT_FALSE(rig.controller->memoryChanged());
}

// --- T9a.5 (requirements 3 and 4): A with D1 empty and a tape on C: ----------------

// D1 empty, a tape on C:, the gates open: A boots (COLDSV). The menu leaves D1, which answers like a drive
// with no disk (ERROR at once): the OS disk boot neither waits nor loads the menu over the tape's program.
void test_a_with_d1_empty_and_a_tape_boots_with_no_disk_on_d1()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
    const MenuReply boot = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, boot.action());
    rig.step();
    TEST_ASSERT_FALSE(rig.controller->menuOnD1());
    TEST_ASSERT_EQUAL_STRING("", rig.mounted(1));  // no image: the drive answers ERROR (no disk)
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());  // the tape stays on C:
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS boot: D1 empty"));
    TEST_ASSERT_TRUE(rig.events.has("D1=empty (tape boot)"));
}

// With a disk on D1, A boots it as always, tape or no tape.
void test_a_with_a_disk_on_d1_boots_the_disk_even_with_a_tape()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    rig.press(K1);
    rig.press(KA);  // A: DISCO.ATR
    rig.settle(K1);
    TEST_ASSERT_NOT_NULL(rig.controller->driveName(1));
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
    rig.step();
    TEST_ASSERT_FALSE(rig.controller->menuOnD1());
    TEST_ASSERT_EQUAL_STRING("DISCO.ATR", rig.mounted(1));
}

// The gates closed (H4/M3a unsigned): the tape cannot play, so A does not boot and says why (AC8). D1
// keeps the menu.
void test_a_with_a_tape_but_no_gates_refuses_and_says_why()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.gates = false;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    const MenuReply refused = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, refused.action());
    assert_line(refused, kMainMessage, " CINTA EN C:, AUN NO PUEDE CARGARSE");
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
    TEST_ASSERT_EQUAL_STRING(rb::host::kMenuLocation, rig.mounted(1));
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS boot refused: gates closed"));
}

// No tape on C: (never mounted, or taken out): A with D1 empty says so, as before.
void test_a_with_d1_empty_and_no_tape_says_d1_has_no_disk()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    assert_line(rig.press(KA), kMainMessage, " D1 SIN DISCO: ABRE LA FUENTE 1");
    mountTape(rig, KC);
    rig.press(KU);
    rig.settle(KC);  // U then C: the tape is taken out
    TEST_ASSERT_NULL(rig.controller->tapeName());
    const MenuReply refused = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, refused.action());
    assert_line(refused, kMainMessage, " D1 SIN DISCO: ABRE LA FUENTE 1");
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
}

// After the tape's program, a cold reset (65XE off and on) brings the menu back on D1; the tape stays.
void test_a_cold_reset_after_a_tape_boot_brings_the_menu_back()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
    rig.step();
    TEST_ASSERT_FALSE(rig.controller->menuOnD1());
    rig.controller->onColdReset();
    rig.controller->service();
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
    TEST_ASSERT_EQUAL_STRING(rb::host::kMenuLocation, rig.mounted(1));
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
}

// A tape remembered at power-up that the deck has not confirmed yet (cassette busy): not on C: for A, which
// says D1 has no disk; once the deck holds it, A boots the tape.
void test_a_with_a_remembered_tape_not_confirmed_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.busy = true;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    rig.step();
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    const MenuReply refused = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, refused.action());
    assert_line(refused, kMainMessage, " D1 SIN DISCO: ABRE LA FUENTE 1");
    deck.busy = false;
    for (int i = 0; i < 5; ++i) {
        rig.step();
    }
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restored"));
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
}

// A while another tape is being read to replace the one on C: (the deck not answered yet): no boot.
void test_a_while_the_tape_is_read_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);  // KARATE.CAS on C:
    deck.pendingFor = 1000;
    rig.press(K1);
    rig.press(KD);
    rig.press(KC);  // nave.Cas: the deck starts reading
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_TRUE(rig.press(KA).action() != rb::host::kMenuActionBoot);
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
}

// Review of PR #104: a remembered tape the deck did not confirm (no reply) keeps its name on C: but does
// not boot.
void test_a_remembered_tape_left_unconfirmed_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    deck.result = TapeState::Unconfirmed;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    restoreWith(rig, tapeMemory("KARATE.CAS"));
    for (int i = 0; i < 5; ++i) {
        rig.step();
    }
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS restore unconfirmed: no reply"));
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());  // kept, not ejected
    const MenuReply refused = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, refused.action());
    assert_line(refused, kMainMessage, " D1 SIN DISCO: ABRE LA FUENTE 1");
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
}

// Review of PR #104: replacing the tape on C: and the deck not answering leaves nobody knowing which tape
// it holds: C: keeps its name, A does not boot until a tape is mounted again and confirmed.
void test_a_after_an_unconfirmed_replacement_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);  // KARATE.CAS, Ready
    deck.result = TapeState::Unconfirmed;
    mountTape(rig, KD);  // nave.Cas: no reply
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    const MenuReply refused = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, refused.action());
    assert_line(refused, kMainMessage, " D1 SIN DISCO: ABRE LA FUENTE 1");
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
    deck.result = TapeState::Ready;
    mountTape(rig, KC);  // mounted again, the deck says Ready: A boots it
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
}

// A restore puts a remembered tape on C: that the deck has not confirmed, whatever was confirmed before: A
// waits for the deck (here it does not answer).
void test_a_after_a_restore_over_a_confirmed_tape_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);  // KARATE.CAS, Ready
    deck.result = TapeState::Unconfirmed;
    restoreWith(rig, tapeMemory("nave.Cas"));
    for (int i = 0; i < 5; ++i) {
        rig.step();
    }
    TEST_ASSERT_EQUAL_STRING("nave.Cas", rig.controller->tapeName());
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, rig.press(KA).action());
}

// A replacement the deck refuses (invalid, no memory) leaves the deck holding the tape it had (AC6, tape_deck.hpp):
// that tape is still confirmed, so A boots it.
void test_a_after_a_refused_replacement_boots_the_tape_it_had()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    deck.result = TapeState::Invalid;
    mountTape(rig, KD);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
}

// Review of PR #104: the OS disk boot after a tape boot, through the real SIO dispatcher. With the menu on D1
// the READ of sector 1 completes; after A with a tape, D1 has no disk and answers ERROR.
void test_after_a_tape_boot_the_os_disk_boot_gets_error_from_d1()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    TEST_ASSERT_EQUAL_HEX8(rb::sio::code::kComplete, bootRead(rig));  // the menu is served
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
    rig.step();
    TEST_ASSERT_EQUAL_HEX8(rb::sio::code::kError, bootRead(rig));
}

// Review 2 of PR #104: KARATE.CAS on C:, nave.Cas being read, Esc. The deck puts the old tape back on its own
// and the menu does not see how that ends: KARATE.CAS stays on the C: line but A does not boot until a tape is
// mounted again and confirmed.
void test_a_after_a_cancelled_replacement_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    deck.pendingFor = 1000;
    rig.press(K1);
    rig.press(KD);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, rig.press(KC).action());
    rig.press(KESC);
    TEST_ASSERT_EQUAL_INT(1, deck.cancels);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    const MenuReply refused = rig.press(KA);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, refused.action());
    assert_line(refused, kMainMessage, " D1 SIN DISCO: ABRE LA FUENTE 1");
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
    deck.pendingFor = 1;
    mountTape(rig, KC);  // mounted again, the deck says Ready: A boots it
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionBoot, rig.press(KA).action());
}

// The same with Break.
void test_a_after_a_replacement_cancelled_with_break_does_not_boot()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    mountTape(rig, KC);
    deck.pendingFor = 1000;
    rig.press(K1);
    rig.press(KD);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, rig.press(KC).action());
    rig.press(rb::host::kMenuBreakKey);
    TEST_ASSERT_EQUAL_INT(1, deck.cancels);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, rig.press(KA).action());
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
}

// Review 2 of PR #104, with the real CasTapeDeck: OLD (KARATE.CAS) on C:, NEW (nave.Cas) pending, Esc; the
// cassette takes NEW anyway, the deck asks for OLD back and the cassette cannot open it, so the deck ejects
// NEW. The deck holds no tape: A must not boot.
void test_a_after_a_cancel_whose_old_tape_does_not_come_back_does_not_boot()
{
    Rig rig;
    FakeCasChannel channel;
    rb::host::CasTapeDeck deck(channel, true);
    rig.start();
    rig.controller->setTapeDeck(&deck);
    channel.next = "mounted KARATE.CAS: 1 data, 0 fsk";
    mountTape(rig, KC);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", deck.loaded());
    rig.press(K1);
    rig.press(KD);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, rig.press(KC).action());
    TEST_ASSERT_EQUAL_STRING("mount nave.Cas", channel.last);
    rig.press(KESC);
    channel.next = "mounted nave.Cas: 1 data, 0 fsk";
    deck.pump();
    TEST_ASSERT_EQUAL_STRING("mount KARATE.CAS", channel.last);
    channel.next = "cannot open KARATE.CAS";
    deck.pump();
    TEST_ASSERT_EQUAL_STRING("eject", channel.last);
    TEST_ASSERT_EQUAL_STRING("", deck.loaded());
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, rig.press(KA).action());
    rig.step();
    TEST_ASSERT_TRUE(rig.controller->menuOnD1());
}

// T9a.6 (plan requirement 5): the main screen names A, OPTION, START+OPTION and C: in the line under C:, with or
// without a tape, and the C: line above it still shows the tape.
void test_the_main_screen_has_the_tape_help_line()
{
    Rig rig;
    FakeTapeDeck deck;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    const char* help = "A+OPTION: SIN BASIC  A+START+OPTION: C:";
    TEST_ASSERT_TRUE(std::strlen(help) <= 40);
    const MenuReply empty = rig.press(kPoll);
    assert_line(empty, rb::host::kMainHelp, help);
    assert_line(empty, rb::host::kMainTape, "C: SIN CINTA");
    const MenuReply mounted = mountTape(rig, KC);
    assert_line(mounted, rb::host::kMainHelp, help);
    assert_line(mounted, rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    TEST_ASSERT_EQUAL_UINT(rb::host::kMainTape + 40, rb::host::kMainHelp);
    TEST_ASSERT_EQUAL_UINT(rb::host::kMainHelp + 40, rb::host::kMainFooter);
}

// ---- control-rebobinado-cas T3: R rewinds the tape on C: ----

constexpr uint8_t KR = 0x28;  // R on the Atari keyboard

struct FakeReturn final : rb::host::MenuReturn {
    void returnToMenu() noexcept override { ++returns; }
    int returns = 0;
};

using rb::host::RewindState;

// CA1: R with a tape on C:: REBOBINANDO while the cassette works, C: REBOBINADA only once it confirms;
// the C: line and D1-D8 do not change.
void test_r_rewinds_the_tape_on_c()
{
    Rig rig;
    FakeTapeDeck deck;
    FakeReturn back;
    rb::host::ControlOps ops(&deck, back);
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.controller->setControl(&ops);
    mountTape(rig, KC);
    deck.rewindsTo({RewindState::Pending, RewindState::Pending, RewindState::Rewound});
    const MenuReply waiting = rig.press(KR);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, waiting.action());
    assert_line(waiting, kMainMessage, " REBOBINANDO...");
    const MenuReply done = rig.settle(kPoll);
    assert_line(done, kMainMessage, " C: REBOBINADA");
    assert_line(done, rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    TEST_ASSERT_EQUAL_INT(1, deck.rewinds);
    TEST_ASSERT_EQUAL_INT(1, deck.accepted);  // no new mount: the same tape
    for (unsigned n = 1; n <= 8; ++n) {
        TEST_ASSERT_NULL(rig.controller->driveName(n));
    }
    TEST_ASSERT_TRUE(rig.events.has("C: name=KARATE.CAS rewound"));
}

// CA2, CA3: what the cassette answers is what the screen says; never REBOBINADA without its confirmation.
void test_r_says_what_the_cassette_answered()
{
    struct Case {
        RewindState answer;
        const char* text;
    };
    const Case cases[] = {
        {RewindState::NoTape, " SIN CINTA EN C:"},
        {RewindState::MotorOn, " CINTA EN USO"},
        {RewindState::Failed, " NO SE PUDO REBOBINAR"},
    };
    for (const Case& c : cases) {
        Rig rig;
        FakeTapeDeck deck;
        FakeReturn back;
        rb::host::ControlOps ops(&deck, back);
        rig.start();
        rig.controller->setTapeDeck(&deck);
        rig.controller->setControl(&ops);
        mountTape(rig, KC);
        deck.rewindsTo({RewindState::Pending, c.answer});
        assert_line(rig.settle(KR), kMainMessage, c.text);
        assert_line(rig.press(kPoll), rb::host::kMainTape, tapeLine("KARATE.CAS").c_str());
    }
}

// A load or another operation in flight: the cassette is busy, nothing is asked.
void test_r_with_the_cassette_busy_says_so()
{
    Rig rig;
    FakeTapeDeck deck;
    FakeReturn back;
    rb::host::ControlOps ops(&deck, back);
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.controller->setControl(&ops);
    mountTape(rig, KC);
    deck.rewindBusy = true;
    assert_line(rig.settle(KR), kMainMessage, " CASETERA OCUPADA, REPITE EN UN RATO");
}

// Esc and Break do not drop a rewind the cassette already has: the menu waits for its answer.
void test_esc_and_break_wait_for_the_rewind()
{
    Rig rig;
    FakeTapeDeck deck;
    FakeReturn back;
    rb::host::ControlOps ops(&deck, back);
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.controller->setControl(&ops);
    mountTape(rig, KC);
    // request() and key()'s own poll take the first two; Esc and Break one each.
    deck.rewindsTo({RewindState::Pending, RewindState::Pending, RewindState::Pending, RewindState::Rewound});
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, rig.press(KR).action());
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionWait, rig.press(KESC).action());
    const MenuReply afterBreak = rig.press(rb::host::kMenuBreakKey);  // takes the answer, Rewound
    assert_line(afterBreak, kMainMessage, " C: REBOBINADA");
    TEST_ASSERT_FALSE(rig.events.has("load cancelled"));
}

// Footer by package: with the cassette the second footer row shows R (kMenuMainFooterTapeRow); the
// first row is the template's. Without it (menu-sio) the footer is the template's, untouched.
void test_the_footer_shows_r_only_with_the_cassette()
{
    const unsigned row2 = rb::host::kMainFooter + rb::host::kMenuLineWidth;
    {
        Rig rig;
        FakeTapeDeck deck;
        FakeReturn back;
        rb::host::ControlOps ops(&deck, back);
        rig.start();
        rig.controller->setTapeDeck(&deck);
        rig.controller->setControl(&ops);
        const MenuReply reply = rig.press(kPoll);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(rb::host::kMenuMainTemplate + rb::host::kMainFooter,
                                      reply.screen() + rb::host::kMainFooter, rb::host::kMenuLineWidth);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(rb::host::kMenuMainFooterTapeRow, reply.screen() + row2,
                                      rb::host::kMenuLineWidth);
    }
    {
        Rig rig;
        FakeReturn back;
        rb::host::ControlOps ops(nullptr, back);
        rig.start();
        rig.controller->setControl(&ops);
        const MenuReply reply = rig.press(kPoll);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(rb::host::kMenuMainTemplate + rb::host::kMainFooter,
                                      reply.screen() + rb::host::kMainFooter, 2 * rb::host::kMenuLineWidth);
    }
}

// CA5 in the real menu-sio (review of PR #136, H1): the package publishes a tape deck too (C: can hold a
// tape), but it has no tape output, so the layer gets no cassette: no R in the footer, and R does nothing.
void test_a_deck_without_the_rewind_capability_shows_no_r()
{
    Rig rig;
    FakeTapeDeck deck;
    FakeReturn back;
    rb::host::ControlOps ops(nullptr, back);  // menu-sio: setTape() is never called
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.controller->setControl(&ops);
    mountTape(rig, KC);
    const MenuReply before = rig.press(kPoll);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(rb::host::kMenuMainTemplate + rb::host::kMainFooter,
                                  before.screen() + rb::host::kMainFooter, 2 * rb::host::kMenuLineWidth);
    const MenuReply after = rig.press(KR);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, after.action());
    TEST_ASSERT_EQUAL_MEMORY(before.screen(), after.screen(), rb::host::kMenuScreenSize);
    TEST_ASSERT_EQUAL_INT(0, deck.rewinds);
}

// CA5: menu-sio has no cassette: R does nothing and says nothing.
void test_r_without_a_cassette_does_nothing()
{
    Rig rig;
    FakeReturn back;
    rb::host::ControlOps ops(nullptr, back);
    rig.start();
    rig.controller->setControl(&ops);
    const MenuReply before = rig.press(kPoll);
    const MenuReply after = rig.press(KR);
    TEST_ASSERT_EQUAL_UINT8(rb::host::kMenuActionShow, after.action());
    TEST_ASSERT_EQUAL_MEMORY(before.screen(), after.screen(), rb::host::kMenuScreenSize);
    TEST_ASSERT_FALSE(rig.events.has("rewound"));
}

using rb::host::ControlResult;

struct RunningGate final : rb::host::AtariGate {
    rb::host::AtariState state = rb::host::AtariState::Running;
    rb::host::AtariState atariState() const noexcept override { return state; }
};

ControlResult askWeb(rb::host::ControlOps& ops, rb::host::InlineControlMailbox& box, const rb::host::ControlRequest& request,
                     bool motorOn)
{
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(request, ticket));
    ControlResult result = ControlResult::Pending;
    for (int i = 0; i < 8 && !box.result(ticket, result); ++i) {
        ops.serve(box, motorOn);
    }
    return result;
}

rb::host::ControlRequest webOp(rb::host::ControlOp op)
{
    rb::host::ControlRequest request;
    request.op = op;
    return request;
}

// panel-cinta-motor (FTD panel-cinta-motor): the web rewinds and ejects C: with the MOTOR off, whatever runs on
// the Atari (running or unknown) and wherever the menu stands; with the MOTOR on both are refused and the tape is
// not touched. Mounting a tape and the drives keep the E2 gate.
void test_the_web_rewinds_and_ejects_c_with_the_motor_off_while_a_program_runs()
{
    using rb::host::ControlOp;
    Rig rig;
    FakeTapeDeck deck;
    FakeReturn back;
    rb::host::ControlOps ops(&deck, back);
    rb::host::InlineControlMailbox box;
    RunningGate gate;
    rig.start();
    rig.controller->setTapeDeck(&deck);
    rig.controller->setControl(&ops);
    ops.setMenuOps(&*rig.controller);
    mountTape(rig, KC);
    rig.controller->setGate(&gate);
    TEST_ASSERT_TRUE(askWeb(ops, box, webOp(ControlOp::RewindTape), true) == ControlResult::TapeInUse);
    TEST_ASSERT_TRUE(askWeb(ops, box, webOp(ControlOp::EjectTape), true) == ControlResult::TapeInUse);
    TEST_ASSERT_EQUAL_INT(0, deck.rewinds);
    TEST_ASSERT_EQUAL_INT(0, deck.ejects);
    deck.rewindsTo({RewindState::Pending, RewindState::Rewound});
    TEST_ASSERT_TRUE(askWeb(ops, box, webOp(ControlOp::RewindTape), false) == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(1, deck.rewinds);
    rb::host::ControlRequest mount = webOp(ControlOp::MountTape);
    mount.source = 1;
    std::snprintf(mount.path, sizeof mount.path, "/nave.Cas");
    mount.pathLength = static_cast<uint16_t>(std::strlen(mount.path));
    TEST_ASSERT_TRUE(askWeb(ops, box, mount, false) == ControlResult::AtariBusy);
    TEST_ASSERT_EQUAL_STRING("KARATE.CAS", rig.controller->tapeName());
    gate.state = rb::host::AtariState::Unknown;
    rig.press(K1);  // the menu left in a list: the tape is not the person's list
    TEST_ASSERT_TRUE(askWeb(ops, box, webOp(ControlOp::EjectTape), false) == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(1, deck.ejects);
    TEST_ASSERT_NULL(rig.controller->tapeName());
    TEST_ASSERT_TRUE(askWeb(ops, box, webOp(ControlOp::EjectTape), false) == ControlResult::Refused);  // C: empty
}

int main(void)
{
    writeFolder();
    UNITY_BEGIN();
    RUN_TEST(test_the_tapes_are_listed_with_the_disks);
    RUN_TEST(test_a_tape_on_a_drive_says_it_goes_on_c);
    RUN_TEST(test_a_tape_on_d1_says_it_goes_on_c);
    RUN_TEST(test_the_extension_helpers_know_a_tape);
    RUN_TEST(test_c_mounts_the_tape_and_the_c_line_shows_it);
    RUN_TEST(test_a_long_tape_name_is_cut_to_the_line);
    RUN_TEST(test_c_with_a_disk_or_a_xex_says_a_disk_does_not_go_on_c);
    RUN_TEST(test_c_with_a_tnfs_disk_says_a_disk_does_not_go_on_c);
    RUN_TEST(test_u_then_c_takes_the_tape_out);
    RUN_TEST(test_an_invalid_tape_or_no_memory_leaves_c_as_it_was);
    RUN_TEST(test_a_busy_or_missing_deck_says_so);
    RUN_TEST(test_esc_while_reading_cancels_the_tape);
    RUN_TEST(test_without_the_gates_the_tape_mounts_with_a_warning);
    RUN_TEST(test_the_tape_on_c_is_in_the_snapshot);
    RUN_TEST(test_a_remembered_tape_is_back_on_c_after_power_up);
    RUN_TEST(test_a_missing_remembered_tape_is_reported);
    RUN_TEST(test_a_remembered_tape_the_deck_refuses_is_taken_out);
    RUN_TEST(test_a_busy_cassette_at_power_up_gets_the_tape_when_it_is_free);
    RUN_TEST(test_an_unconfirmed_tape_says_the_cassette_did_not_answer);
    RUN_TEST(test_an_unconfirmed_remembered_tape_stays_on_c);
    RUN_TEST(test_a_with_d1_empty_and_a_tape_boots_with_no_disk_on_d1);
    RUN_TEST(test_a_with_a_disk_on_d1_boots_the_disk_even_with_a_tape);
    RUN_TEST(test_a_with_a_tape_but_no_gates_refuses_and_says_why);
    RUN_TEST(test_a_with_d1_empty_and_no_tape_says_d1_has_no_disk);
    RUN_TEST(test_a_cold_reset_after_a_tape_boot_brings_the_menu_back);
    RUN_TEST(test_a_with_a_remembered_tape_not_confirmed_does_not_boot);
    RUN_TEST(test_a_while_the_tape_is_read_does_not_boot);
    RUN_TEST(test_a_remembered_tape_left_unconfirmed_does_not_boot);
    RUN_TEST(test_a_after_an_unconfirmed_replacement_does_not_boot);
    RUN_TEST(test_a_after_a_restore_over_a_confirmed_tape_does_not_boot);
    RUN_TEST(test_a_after_a_refused_replacement_boots_the_tape_it_had);
    RUN_TEST(test_after_a_tape_boot_the_os_disk_boot_gets_error_from_d1);
    RUN_TEST(test_a_after_a_cancelled_replacement_does_not_boot);
    RUN_TEST(test_a_after_a_replacement_cancelled_with_break_does_not_boot);
    RUN_TEST(test_a_after_a_cancel_whose_old_tape_does_not_come_back_does_not_boot);
    RUN_TEST(test_the_main_screen_has_the_tape_help_line);
    RUN_TEST(test_c_puts_a_tnfs_tape_on_c);
    RUN_TEST(test_a_tnfs_tape_without_the_gates_mounts_with_a_warning);
    RUN_TEST(test_a_tnfs_tape_is_saved_as_an_empty_c);
    RUN_TEST(test_a_tnfs_tape_on_c_waits_for_the_save_on_the_main_screen);
    RUN_TEST(test_a_drive_number_refuses_a_tnfs_tape);
    RUN_TEST(test_a_tnfs_tape_over_512_kb_is_refused);
    RUN_TEST(test_a_tnfs_tape_that_cannot_be_brought_leaves_c_as_it_was);
    RUN_TEST(test_a_tnfs_tape_the_cassette_refuses_frees_its_slot);
    RUN_TEST(test_a_busy_cassette_frees_the_tnfs_tape);
    RUN_TEST(test_no_cassette_refuses_a_tnfs_tape);
    RUN_TEST(test_esc_while_the_cassette_reads_a_tnfs_tape_frees_its_slot);
    RUN_TEST(test_the_slot_of_a_tnfs_tape_is_freed_when_it_leaves_c);
    RUN_TEST(test_r_rewinds_the_tape_on_c);
    RUN_TEST(test_r_says_what_the_cassette_answered);
    RUN_TEST(test_r_with_the_cassette_busy_says_so);
    RUN_TEST(test_esc_and_break_wait_for_the_rewind);
    RUN_TEST(test_r_without_a_cassette_does_nothing);
    RUN_TEST(test_the_footer_shows_r_only_with_the_cassette);
    RUN_TEST(test_the_web_rewinds_and_ejects_c_with_the_motor_off_while_a_program_runs);
    RUN_TEST(test_a_deck_without_the_rewind_capability_shows_no_r);
    return UNITY_END();
}
