// ControlOps and ControlMailbox (spec control-rebobinado-cas, plan §2.3, T2): the common layer of
// control operations that the Atari menu, the web panel and the physical buttons share. The tape is
// a real CasTapeDeck over a real CassetteCommands; the channel runs a command only when the
// "cassette task" takes it (receive()), so MOTOR can change between the request and the rewind.

#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "rb/cassette/cassette_commands.hpp"
#include "rb/cassette/cassette_player.hpp"
#include "rb/cassette/fsk_loader.hpp"
#include "rb/menu/cas_tape_deck.hpp"
#include "rb/menu/control_ops.hpp"
#include "unity.h"

using rb::cassette::ByteOut;
using rb::cassette::CasSegment;
using rb::cassette::CassetteCommands;
using rb::cassette::CassettePlayer;
using rb::cassette::FskLoader;
using rb::cassette::FskPortion;
using rb::cassette::MemoryTapeSource;
using rb::cassette::MotorIn;
using rb::cassette::TapeFiles;
using rb::cassette::TapeSource;
using rb::cassette::WaveOut;
using rb::core::Span;
using rb::host::CasTapeDeck;
using rb::host::ControlOp;
using rb::host::ControlOps;
using rb::host::ControlResult;
using rb::host::InlineControlMailbox;

namespace {

using Bytes = std::vector<uint8_t>;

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

// Two data blocks at 600 baud: after a few ticks with MOTOR on the player is past the first one.
Bytes tape()
{
    return chunk("FUJI", 0, {}) + chunk("baud", 600, {}) + chunk("data", 0, {1}) + chunk("data", 0, {2});
}

struct FakeFiles final : TapeFiles {
    std::map<std::string, Bytes> files;
    std::vector<std::unique_ptr<MemoryTapeSource>> open_;

    FakeFiles() { open_.reserve(8); }
    TapeSource* open(const char* path) override
    {
        auto it = files.find(path);
        if (it == files.end()) {
            return nullptr;
        }
        open_.emplace_back(new MemoryTapeSource(Span<const uint8_t>(it->second.data(), it->second.size())));
        return open_.back().get();
    }
    void close(TapeSource*) override {}
};

struct FakeMotor final : MotorIn {
    bool motor = false;
    bool on() const override { return motor; }
};

struct FakeBytes final : ByteOut {
    bool setBaud(uint32_t) override { return true; }
    bool send(Span<const uint8_t>) override { return true; }
    bool drained() const override { return true; }
};

struct FakeWave final : WaveOut {
    bool push(const FskPortion&) override { return true; }
    bool idle() const override { return true; }
    void stop() override {}
};

// The cassette's task: a command posted by the deck runs only when it is taken (receive()).
class CassetteTask final : public rb::host::CasChannel {
public:
    CassetteTask()
    {
        loader.bind(Span<uint8_t>(bank.data(), bank.size()));
        files.files["A.CAS"] = tape();
        cas.reset(new CassetteCommands(player, loader, files, Span<CasSegment>(tableA.data(), tableA.size()),
                                       Span<CasSegment>(tableB.data(), tableB.size())));
    }

    bool available() const noexcept override { return true; }
    bool send(const char* args) noexcept override
    {
        if (!posted.empty()) {
            return false;
        }
        posted = args;
        return true;
    }
    bool receive(char* reply, std::size_t size) noexcept override
    {
        if (posted.empty() || held) {
            return false;
        }
        char out[128] = {};
        cas->run(posted.c_str(), motor, wave, Span<char>(out, sizeof(out)));
        posted.clear();
        std::snprintf(reply, size, "%s", out);
        return true;
    }

    void play(uint64_t ms)
    {
        now += ms * 1000u;
        player.tick(now, motor, bytes, wave);
    }

    FakeFiles files;
    FakeMotor motor;
    FakeBytes bytes;
    FakeWave wave;
    std::vector<uint8_t> bank = std::vector<uint8_t>(16384);
    FskLoader loader;
    CassettePlayer player{loader};
    std::vector<CasSegment> tableA = std::vector<CasSegment>(8);
    std::vector<CasSegment> tableB = std::vector<CasSegment>(8);
    std::unique_ptr<CassetteCommands> cas;
    std::string posted;
    bool held = false;  // the cassette task has not taken the command yet
    uint64_t now = 0;
};

// E2: the menu's web operations, only its gate matters here (the web rewinds as the menu's R).
struct GateOnly final : rb::host::MenuOps {
    ControlResult startWeb(const rb::host::ControlRequest&) noexcept override { return ControlResult::Refused; }
    ControlResult pollWeb() noexcept override { return ControlResult::Idle; }
    ControlResult gate() const noexcept override { return answer; }
    ControlResult answer = ControlResult::Idle;
};

struct FakeMenu final : rb::host::MenuReturn {
    void returnToMenu() noexcept override { ++returns; }
    int returns = 0;
};

// A tape on C:, played past its first block with MOTOR on, then MOTOR off (the 65XE stopped).
struct Rig {
    CassetteTask cassette;
    CasTapeDeck deck{cassette, true};
    FakeMenu menu;
    ControlOps ops{&deck, menu};
    InlineControlMailbox box;

    Rig()
    {
        TEST_ASSERT_TRUE(deck.mount("A.CAS"));
        TEST_ASSERT_TRUE(deck.poll() == rb::host::TapeState::Ready);
        cassette.motor.motor = true;
        cassette.play(1);
        cassette.play(100);
        cassette.motor.motor = false;
        TEST_ASSERT_TRUE(cassette.player.segment() > 0);
    }

    ControlResult settle()
    {
        ControlResult result = ops.poll();
        for (int i = 0; i < 4 && result == ControlResult::Pending; ++i) {
            result = ops.poll();
        }
        return result;
    }
};

}  // namespace

void setUp(void) {}
void tearDown(void) {}

// CA1: rewind from the menu: Pending, then Done once the cassette said it rewound; C: keeps the tape.
void test_a_rewind_is_done_only_when_the_cassette_confirms()
{
    Rig rig;
    rig.cassette.held = true;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Pending);
    TEST_ASSERT_TRUE(rig.ops.poll() == ControlResult::Pending);  // no answer yet: not confirmed
    TEST_ASSERT_TRUE(rig.cassette.player.segment() > 0);
    rig.cassette.held = false;
    TEST_ASSERT_TRUE(rig.settle() == ControlResult::Done);
    TEST_ASSERT_EQUAL_UINT32(0, rig.cassette.player.segment());
    TEST_ASSERT_TRUE(rig.ops.poll() == ControlResult::Idle);  // handed out once
    TEST_ASSERT_EQUAL_STRING("A.CAS", rig.deck.loaded());
}

// CA3, asked: MOTOR on when the rewind is asked: refused at once, nothing sent to the cassette.
void test_a_rewind_asked_with_motor_on_is_refused_at_once()
{
    Rig rig;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, true) == ControlResult::TapeInUse);
    TEST_ASSERT_TRUE(rig.cassette.posted.empty());
    TEST_ASSERT_TRUE(rig.cassette.player.segment() > 0);
    TEST_ASSERT_TRUE(rig.ops.poll() == ControlResult::Idle);
}

// CA3, run: MOTOR off when asked, on when the cassette runs the command (plan §1). The cassette
// reads MOTOR then: no rewind, TapeInUse, never Done; the tape stays where it was, on C:.
void test_motor_turning_on_between_the_request_and_the_rewind_is_refused()
{
    Rig rig;
    const uint32_t segment = rig.cassette.player.segment();
    rig.cassette.held = true;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Pending);
    rig.cassette.motor.motor = true;  // the 65XE starts the tape before the cassette task runs it
    rig.cassette.held = false;
    TEST_ASSERT_TRUE(rig.settle() == ControlResult::TapeInUse);
    TEST_ASSERT_EQUAL_UINT32(segment, rig.cassette.player.segment());
    TEST_ASSERT_EQUAL_STRING("A.CAS", rig.deck.loaded());
}

// CA2: no tape on C:.
void test_a_rewind_with_no_tape_says_no_tape()
{
    Rig rig;
    rig.deck.eject();
    rig.deck.pump();  // the eject is answered
    rig.cassette.held = true;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Pending);
    rig.cassette.held = false;
    TEST_ASSERT_TRUE(rig.settle() == ControlResult::NoTape);
}

// CA5: a package without the cassette (menu-sio): Unavailable, nothing happens.
void test_a_rewind_without_a_cassette_is_unavailable()
{
    FakeMenu menu;
    ControlOps ops(nullptr, menu);
    TEST_ASSERT_TRUE(ops.request(ControlOp::RewindTape, false) == ControlResult::Unavailable);
    TEST_ASSERT_TRUE(ops.poll() == ControlResult::Idle);
}

// ButtonA and the console today: back to the menu, done at once, in any package.
void test_return_to_menu_is_done_at_once()
{
    FakeMenu menu;
    ControlOps ops(nullptr, menu);
    TEST_ASSERT_TRUE(ops.request(ControlOp::ReturnToMenu, true) == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(1, menu.returns);
}

// One rewind at a time: a second one while a rewind waits is Busy. Back to the menu never waits for a
// rewind (it does not touch the tape): ButtonA works as in v1.0.0 (T5).
void test_a_second_rewind_is_busy_but_return_to_menu_is_not()
{
    Rig rig;
    rig.cassette.held = true;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Pending);
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Busy);
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::ReturnToMenu, false) == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(1, rig.menu.returns);
    rig.cassette.held = false;
    TEST_ASSERT_TRUE(rig.settle() == ControlResult::Done);
}

// T5: the 65XE is switched off during the menu's rewind, so the menu stops polling. step(), every SIO
// step, still takes the cassette's answer; the menu gets it once when it polls again, and the layer is
// free in the meantime.
void test_step_finishes_the_menus_rewind_without_the_menu()
{
    Rig rig;
    rig.cassette.held = true;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Pending);
    rig.ops.step();
    rig.cassette.held = false;
    rig.ops.step();
    TEST_ASSERT_EQUAL_UINT32(0, rig.cassette.player.segment());
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(rig.box.post(ControlOp::ReturnToMenu, ticket));
    rig.ops.serve(rig.box, false);  // not blocked by the result the menu has not read
    ControlResult result = ControlResult::Idle;
    TEST_ASSERT_TRUE(rig.box.result(ticket, result));
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_TRUE(rig.ops.poll() == ControlResult::Done);  // the menu polls again
    TEST_ASSERT_TRUE(rig.ops.poll() == ControlResult::Idle);
}

// CA6: the web and the buttons ask through the mailbox; the SIO task serves it. Same results as the
// menu, each one under the ticket it was asked with.
void test_the_mailbox_gives_each_asker_its_own_result()
{
    Rig rig;
    GateOnly open;
    rig.ops.setMenuOps(&open);
    uint32_t first = 0;
    uint32_t second = 0;
    TEST_ASSERT_TRUE(rig.box.post(ControlOp::RewindTape, first));
    TEST_ASSERT_TRUE(rig.box.post(ControlOp::ReturnToMenu, second));
    TEST_ASSERT_TRUE(first != second);
    ControlResult result = ControlResult::Pending;
    TEST_ASSERT_FALSE(rig.box.result(first, result));  // not served yet
    for (int i = 0; i < 6; ++i) {
        rig.ops.serve(rig.box, false);
    }
    TEST_ASSERT_TRUE(rig.box.result(first, result));
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_EQUAL_UINT32(0, rig.cassette.player.segment());
    TEST_ASSERT_TRUE(rig.box.result(second, result));
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(1, rig.menu.returns);
    TEST_ASSERT_FALSE(rig.box.result(first, result));  // handed out once
}

// CA3 through the mailbox: MOTOR on between the post and the run of the command.
void test_the_mailbox_rewind_with_motor_turning_on_is_refused()
{
    Rig rig;
    GateOnly open;
    rig.ops.setMenuOps(&open);
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(rig.box.post(ControlOp::RewindTape, ticket));
    rig.cassette.held = true;
    rig.ops.serve(rig.box, false);  // asked with MOTOR off
    rig.cassette.motor.motor = true;
    rig.cassette.held = false;
    for (int i = 0; i < 4; ++i) {
        rig.ops.serve(rig.box, true);
    }
    ControlResult result = ControlResult::Pending;
    TEST_ASSERT_TRUE(rig.box.result(ticket, result));
    TEST_ASSERT_TRUE(result == ControlResult::TapeInUse);
    TEST_ASSERT_TRUE(rig.cassette.player.segment() > 0);
}

// panel-cinta-motor (replaces E2 plan 2.2 for the tape): a mailbox rewind asks only the MOTOR. With no gate,
// with the 65XE running or unknown, MOTOR off rewinds; MOTOR on refuses and the tape stays where it is.
void test_the_mailbox_rewind_asks_only_the_motor()
{
    for (ControlResult answer : {ControlResult::AtariUnknown, ControlResult::AtariBusy}) {
        Rig rig;
        GateOnly running;
        running.answer = answer;
        rig.ops.setMenuOps(&running);
        uint32_t ticket = 0;
        ControlResult result = ControlResult::Pending;
        TEST_ASSERT_TRUE(rig.box.post(ControlOp::RewindTape, ticket));
        rig.ops.serve(rig.box, true);
        TEST_ASSERT_TRUE(rig.box.result(ticket, result));
        TEST_ASSERT_TRUE(result == ControlResult::TapeInUse);
        TEST_ASSERT_TRUE(rig.cassette.player.segment() > 0);  // not rewound
        TEST_ASSERT_TRUE(rig.box.post(ControlOp::RewindTape, ticket));
        for (int i = 0; i < 4 && !rig.box.result(ticket, result); ++i) {
            rig.ops.serve(rig.box, false);
        }
        TEST_ASSERT_TRUE(result == ControlResult::Done);
        TEST_ASSERT_EQUAL_UINT(0, rig.cassette.player.segment());
    }
    Rig bare;  // no menu ops at all: no gate is asked
    uint32_t ticket = 0;
    ControlResult result = ControlResult::Pending;
    TEST_ASSERT_TRUE(bare.box.post(ControlOp::RewindTape, ticket));
    for (int i = 0; i < 4 && !bare.box.result(ticket, result); ++i) {
        bare.ops.serve(bare.box, false);
    }
    TEST_ASSERT_TRUE(result == ControlResult::Done);
}

// E2 T3: the mailbox shared by the web task and the SIO task, behind a lock.
struct FakeLock final : rb::host::ControlLock {
    bool lock(uint32_t waitMs) noexcept override
    {
        waits[calls++ % 8] = waitMs;
        if (busy) {
            return false;
        }
        ++held;
        return true;
    }
    void unlock() noexcept override { --held; }
    bool busy = false;
    int held = 0;
    int calls = 0;
    uint32_t waits[8] = {};
};

void test_the_guarded_mailbox_takes_nothing_while_the_lock_is_busy()
{
    FakeLock lock;
    rb::host::GuardedControlMailbox box(lock);
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, ticket));
    TEST_ASSERT_EQUAL_UINT32(rb::host::GuardedControlMailbox::kAskerWaitMs, lock.waits[0]);
    lock.busy = true;
    rb::host::ControlRequest request;
    uint32_t taken = 0;
    TEST_ASSERT_FALSE(box.take(request, taken));  // the SIO task does not wait: next step
    TEST_ASSERT_EQUAL_UINT32(0, lock.waits[1]);
    uint32_t other = 0;
    TEST_ASSERT_FALSE(box.post(ControlOp::ReturnToMenu, other));  // the asker gives up: nothing posted
    lock.busy = false;
    TEST_ASSERT_TRUE(box.take(request, taken));
    TEST_ASSERT_EQUAL_UINT32(ticket, taken);
    TEST_ASSERT_FALSE(box.take(request, taken));  // only one was posted
    TEST_ASSERT_EQUAL_UINT32(0, lock.waits[3]);
    TEST_ASSERT_EQUAL_UINT32(0, lock.waits[4]);
    box.answer(taken, ControlResult::Done);
    TEST_ASSERT_EQUAL_UINT32(0, lock.waits[5]);  // N2 H2: the SIO task never waits for the lock
    ControlResult result = ControlResult::Idle;
    TEST_ASSERT_TRUE(box.result(ticket, result));
    TEST_ASSERT_EQUAL_UINT32(rb::host::GuardedControlMailbox::kAskerWaitMs, lock.waits[6]);  // never forever
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_FALSE(box.result(ticket, result));  // not ready (handed out): the lock is given back too
    TEST_ASSERT_EQUAL_INT(0, lock.held);  // every lock was given back
}

void test_the_guarded_mailbox_gives_the_lock_back_when_full()
{
    FakeLock lock;
    rb::host::GuardedControlMailbox box(lock);
    uint32_t ticket = 0;
    for (std::size_t i = 0; i < rb::host::InlineControlMailbox::kSlots; ++i) {
        TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, ticket));
    }
    TEST_ASSERT_FALSE(box.post(ControlOp::ReturnToMenu, ticket));  // full
    ControlResult result = ControlResult::Idle;
    TEST_ASSERT_FALSE(box.result(ticket, result));  // not answered
    TEST_ASSERT_EQUAL_INT(0, lock.held);
}

// N2 H2: the lock busy when the SIO task answers: the answer waits in the mailbox, never lost, and goes in
// the next time the SIO task holds the lock (its next take).
void test_a_busy_lock_keeps_the_answer_until_the_next_take()
{
    FakeLock lock;
    rb::host::GuardedControlMailbox box(lock);
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, ticket));
    rb::host::ControlRequest request;
    uint32_t taken = 0;
    TEST_ASSERT_TRUE(box.take(request, taken));
    lock.busy = true;
    box.answer(taken, ControlResult::Done);
    TEST_ASSERT_EQUAL_UINT32(0, lock.waits[(lock.calls - 1) % 8]);  // no wait
    lock.busy = false;
    ControlResult result = ControlResult::Idle;
    TEST_ASSERT_FALSE(box.result(ticket, result));  // not in yet
    TEST_ASSERT_FALSE(box.take(request, taken));    // nothing new; the kept answer goes in
    TEST_ASSERT_TRUE(box.result(ticket, result));
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(0, lock.held);

    // Two answers kept at once, then a new answer with the lock free: all three go in, each once.
    uint32_t t1 = 0, t2 = 0, t3 = 0, k1 = 0, k2 = 0, k3 = 0;
    TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, t1));
    TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, t2));
    TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, t3));
    TEST_ASSERT_TRUE(box.take(request, k1));
    TEST_ASSERT_TRUE(box.take(request, k2));
    TEST_ASSERT_TRUE(box.take(request, k3));
    lock.busy = true;
    box.answer(k1, ControlResult::Done);
    box.answer(k2, ControlResult::Failed);
    lock.busy = false;
    box.answer(k3, ControlResult::Busy);
    TEST_ASSERT_TRUE(box.result(t1, result));
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_TRUE(box.result(t2, result));
    TEST_ASSERT_TRUE(result == ControlResult::Failed);
    TEST_ASSERT_TRUE(box.result(t3, result));
    TEST_ASSERT_TRUE(result == ControlResult::Busy);
    TEST_ASSERT_FALSE(box.result(t1, result));  // handed out once
    TEST_ASSERT_EQUAL_INT(0, lock.held);
}

// N2 H1: a failed +5 V read makes the state unknown; a blind stretch long enough to hide a power cycle keeps
// it unknown until the next power event.
void test_the_atari_state_is_unknown_while_the_power_cannot_be_read()
{
    using rb::host::AtariState;
    rb::host::AtariStateTracker gate;
    gate.onRead(true, 0);
    gate.onPower(false, 0);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onRead(false, 1000);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
    gate.onRead(true, 50000);  // blind 50 ms since the last good read: no power-off fits
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onRead(false, 100000);
    gate.onRead(false, 150000);
    gate.onRead(true, 200000);  // blind 100 ms: a power cycle may have gone by unseen
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
    gate.onLoop(true, false, 3);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
    gate.onPower(true, 3);
    gate.onLoop(true, false, 4);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::InMenu);  // a power event: known again
    gate.onRead(true, 300000);
    gate.onRead(false, 350000);  // one failed read at the 50 ms pace...
    gate.onRead(true, 400000);   // ...is 100 ms blind since the last good one
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
}

// N2 H1 (incremental review): no +5 V read for kMaxBlindUs, tried or not, is not a current state. A good read
// makes it current again (no read was tried, so no power cycle went by unseen: the 65XE kept answering frames).
void test_the_atari_state_is_unknown_without_recent_samples()
{
    using rb::host::AtariState;
    rb::host::AtariStateTracker gate;
    gate.onRead(true, 0);
    gate.onPower(false, 0);
    gate.onTick(99999);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onTick(100000);  // 100 ms without a read: stale
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
    gate.onRead(true, 400000);
    gate.onTick(400000);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
}

// The tracker as the menu's gate (as MenuController::gate()).
struct TrackerOps final : rb::host::MenuOps {
    explicit TrackerOps(const rb::host::AtariGate& g) : gate_(g) {}
    ControlResult startWeb(const rb::host::ControlRequest&) noexcept override { return ControlResult::Refused; }
    ControlResult pollWeb() noexcept override { return ControlResult::Idle; }
    ControlResult gate() const noexcept override { return rb::host::gateOf(&gate_); }
    const rb::host::AtariGate& gate_;
};

// N2 H1: the 65XE is switched on and the order comes before any +5 V read: the gate the menu asks for a drive
// or for mounting a tape says unknown, never off. (The tape's rewind and eject ask only the MOTOR.)
void test_an_order_after_an_unsampled_power_on_is_refused()
{
    rb::host::AtariStateTracker tracker;
    TrackerOps ops(tracker);
    tracker.onRead(true, 0);
    tracker.onPower(false, 0);
    TEST_ASSERT_TRUE(ops.gate() == ControlResult::Idle);  // off and current
    tracker.onTick(200000);  // switched on meanwhile; frames answered, no sample taken
    TEST_ASSERT_TRUE(ops.gate() == ControlResult::AtariUnknown);
}

// N2 H1 (incremental, residual): the 65XE is switched on inside the 100 ms an Off state stays current. Until
// it uses the SIO or the MOTOR nothing it read can change, so an order still acts as with the 65XE off; its
// first menu command before the next +5 V sample makes the state unknown until the power-on event. (The MOTOR
// read is not trusted while off: test_the_atari_state_tracker.)
void test_the_atari_speaking_while_off_makes_the_state_unknown()
{
    using rb::host::AtariState;
    rb::host::AtariStateTracker gate;
    gate.onRead(true, 0);
    gate.onPower(false, 7);
    gate.onTick(20000);
    gate.onLoop(true, false, 7);  // switched on, silent: as off
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onFrame();  // its first frame, before any sample sees the +5 V
    gate.onLoop(true, false, 8);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
    gate.onRead(true, 50000);
    gate.onPower(true, 8);
    gate.onLoop(true, false, 9);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::InMenu);  // the power-on event: known again
}

// E2 T3: the 65XE state, as the SIO task tells it.
void test_the_atari_state_tracker()
{
    using rb::host::AtariState;
    rb::host::AtariStateTracker gate;
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);  // on before the ESP32: not known
    gate.onLoop(true, false, 5);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Unknown);
    gate.onPower(false, 5);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onLoop(false, true, 5);  // off: nothing runs, whatever D1 or the motor say
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onPower(true, 5);
    gate.onLoop(true, false, 5);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Running);  // the menu has not spoken: a cartridge may run
    gate.onLoop(true, false, 6);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::InMenu);
    gate.onLoop(false, false, 7);  // an image (or a tape) on D1
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Running);
    gate.onLoop(true, false, 8);  // "Volver al menú": still running until a power event
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Running);
    gate.onPower(false, 8);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Off);
    gate.onPower(true, 8);
    gate.onLoop(true, false, 9);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::InMenu);
    gate.onLoop(true, true, 10);  // the cassette motor on: a tape boots
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::Running);
    gate.onPower(true, 10);  // a new power-on clears it
    gate.onLoop(true, false, 11);
    TEST_ASSERT_TRUE(gate.atariState() == AtariState::InMenu);
}

// Through ControlOps::serve, as the SIO task runs it with the web's request.
void test_the_guarded_mailbox_serves_through_controlops()
{
    Rig rig;
    FakeLock lock;
    rb::host::GuardedControlMailbox box(lock);
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, ticket));
    lock.busy = true;
    rig.ops.serve(box, false);
    TEST_ASSERT_EQUAL_INT(0, rig.menu.returns);  // lock busy: not taken this step
    lock.busy = false;
    rig.ops.serve(box, false);
    TEST_ASSERT_EQUAL_INT(1, rig.menu.returns);
    ControlResult result = ControlResult::Idle;
    TEST_ASSERT_TRUE(box.result(ticket, result));
    TEST_ASSERT_TRUE(result == ControlResult::Done);
    TEST_ASSERT_EQUAL_INT(0, lock.held);
}

// The menu and the mailbox share one slot: a mailbox request waits while the menu's rewind runs.
void test_the_mailbox_waits_for_the_menus_operation()
{
    Rig rig;
    rig.cassette.held = true;
    TEST_ASSERT_TRUE(rig.ops.request(ControlOp::RewindTape, false) == ControlResult::Pending);
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(rig.box.post(ControlOp::ReturnToMenu, ticket));
    rig.ops.serve(rig.box, false);
    ControlResult result = ControlResult::Pending;
    TEST_ASSERT_FALSE(rig.box.result(ticket, result));
    TEST_ASSERT_EQUAL_INT(0, rig.menu.returns);
    rig.cassette.held = false;
    TEST_ASSERT_TRUE(rig.settle() == ControlResult::Done);
    rig.ops.serve(rig.box, false);
    TEST_ASSERT_TRUE(rig.box.result(ticket, result));
    TEST_ASSERT_EQUAL_INT(1, rig.menu.returns);
}

// T5: on the ESP32 the cassette is published after the station: setTape() gives it to the layer later.
void test_the_tape_can_be_given_later()
{
    Rig rig;
    ControlOps later(nullptr, rig.menu);
    TEST_ASSERT_TRUE(later.request(ControlOp::RewindTape, false) == ControlResult::Unavailable);
    later.setTape(&rig.deck);
    TEST_ASSERT_TRUE(later.request(ControlOp::RewindTape, false) == ControlResult::Done);
    TEST_ASSERT_EQUAL_UINT32(0, rig.cassette.player.segment());
}

// A full mailbox refuses: the asker knows at once (fixed size, no allocation, ADR-011).
void test_a_full_mailbox_refuses()
{
    InlineControlMailbox box;
    uint32_t ticket = 0;
    for (std::size_t i = 0; i < InlineControlMailbox::kSlots; ++i) {
        TEST_ASSERT_TRUE(box.post(ControlOp::ReturnToMenu, ticket));
    }
    TEST_ASSERT_FALSE(box.post(ControlOp::ReturnToMenu, ticket));
}

// panel-control-web E2, T1: an operation travels with its data (drive, source, path).
void test_the_mailbox_carries_the_request_data()
{
    rb::host::InlineControlMailbox box;
    rb::host::ControlRequest sent;
    sent.op = ControlOp::MountDrive;
    sent.drive = 2;
    sent.source = 3;
    std::snprintf(sent.path, sizeof sent.path, "/Juegos/BRUCELEE.ATR");
    sent.pathLength = 20;
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(box.post(sent, ticket));
    rb::host::ControlRequest got;
    uint32_t taken = 0;
    TEST_ASSERT_TRUE(box.take(got, taken));
    TEST_ASSERT_EQUAL_UINT32(ticket, taken);
    TEST_ASSERT_TRUE(got.op == ControlOp::MountDrive);
    TEST_ASSERT_EQUAL_UINT8(2, got.drive);
    TEST_ASSERT_EQUAL_UINT16(3, got.source);
    TEST_ASSERT_EQUAL_UINT16(20, got.pathLength);
    TEST_ASSERT_EQUAL_STRING("/Juegos/BRUCELEE.ATR", got.path);
}

void test_the_fingerprint_tells_requests_apart()
{
    rb::host::ControlRequest a;
    a.op = ControlOp::MountDrive;
    a.drive = 2;
    a.source = 1;
    std::snprintf(a.path, sizeof a.path, "/A.ATR");
    a.pathLength = 6;
    rb::host::ControlRequest b = a;
    TEST_ASSERT_TRUE(rb::host::fingerprint(a) == rb::host::fingerprint(b));
    b.drive = 3;
    TEST_ASSERT_TRUE(rb::host::fingerprint(a) != rb::host::fingerprint(b));
    b = a;
    b.source = 2;
    TEST_ASSERT_TRUE(rb::host::fingerprint(a) != rb::host::fingerprint(b));
    b = a;
    b.path[1] = 'B';
    TEST_ASSERT_TRUE(rb::host::fingerprint(a) != rb::host::fingerprint(b));
    b = a;
    b.op = ControlOp::MountTape;
    TEST_ASSERT_TRUE(rb::host::fingerprint(a) != rb::host::fingerprint(b));
    b = a;
    b.path[6] = 'X';  // past the length: not part of the request
    TEST_ASSERT_TRUE(rb::host::fingerprint(a) == rb::host::fingerprint(b));
    // Two oversize lengths (refused later by the producer) never look like each other or like empty.
    rb::host::ControlRequest c = a;
    rb::host::ControlRequest d = a;
    rb::host::ControlRequest e = a;
    c.pathLength = 300;
    d.pathLength = 400;
    e.pathLength = 0;
    TEST_ASSERT_TRUE(rb::host::fingerprint(c) != rb::host::fingerprint(d));
    TEST_ASSERT_TRUE(rb::host::fingerprint(c) != rb::host::fingerprint(e));
}

// Until T2 gives the menu's operations to the layer, they answer "not available" and nothing runs.
void test_a_new_operation_without_its_menu_is_unavailable()
{
    FakeMenu menu;
    rb::host::ControlOps ops(nullptr, menu);
    for (ControlOp op : {ControlOp::MountDrive, ControlOp::UnmountDrive, ControlOp::MountTape, ControlOp::EjectTape}) {
        TEST_ASSERT_TRUE(ops.request(op, false) == ControlResult::Unavailable);
    }
    TEST_ASSERT_EQUAL_INT(0, menu.returns);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_rewind_is_done_only_when_the_cassette_confirms);
    RUN_TEST(test_a_rewind_asked_with_motor_on_is_refused_at_once);
    RUN_TEST(test_motor_turning_on_between_the_request_and_the_rewind_is_refused);
    RUN_TEST(test_a_rewind_with_no_tape_says_no_tape);
    RUN_TEST(test_a_rewind_without_a_cassette_is_unavailable);
    RUN_TEST(test_return_to_menu_is_done_at_once);
    RUN_TEST(test_a_second_rewind_is_busy_but_return_to_menu_is_not);
    RUN_TEST(test_step_finishes_the_menus_rewind_without_the_menu);
    RUN_TEST(test_the_mailbox_gives_each_asker_its_own_result);
    RUN_TEST(test_the_mailbox_rewind_asks_only_the_motor);
    RUN_TEST(test_the_guarded_mailbox_takes_nothing_while_the_lock_is_busy);
    RUN_TEST(test_the_guarded_mailbox_serves_through_controlops);
    RUN_TEST(test_the_guarded_mailbox_gives_the_lock_back_when_full);
    RUN_TEST(test_the_atari_state_tracker);
    RUN_TEST(test_a_busy_lock_keeps_the_answer_until_the_next_take);
    RUN_TEST(test_the_atari_state_is_unknown_while_the_power_cannot_be_read);
    RUN_TEST(test_the_atari_state_is_unknown_without_recent_samples);
    RUN_TEST(test_an_order_after_an_unsampled_power_on_is_refused);
    RUN_TEST(test_the_atari_speaking_while_off_makes_the_state_unknown);
    RUN_TEST(test_the_mailbox_rewind_with_motor_turning_on_is_refused);
    RUN_TEST(test_the_mailbox_waits_for_the_menus_operation);
    RUN_TEST(test_a_full_mailbox_refuses);
    RUN_TEST(test_the_tape_can_be_given_later);
    RUN_TEST(test_the_mailbox_carries_the_request_data);
    RUN_TEST(test_the_fingerprint_tells_requests_apart);
    RUN_TEST(test_a_new_operation_without_its_menu_is_unavailable);
    return UNITY_END();
}
