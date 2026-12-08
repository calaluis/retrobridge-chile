#pragma once

// ControlOps (spec control-rebobinado-cas, plan §2.3, T2): the common layer of control operations.
// The Atari menu, the web panel and the physical buttons ask for operations here; none of them
// touches the cassette or the drives on its own. Every operation runs on the SIO task, between two
// steps, so it never cuts an SIO answer or the DATA IN handover.
//
//   request(op, motorOn)  the menu (already on the SIO task) asks directly. The result comes at once
//                         (Done, Busy, TapeInUse, Unavailable) or later through poll() (Pending).
//   poll()                the result of the menu's operation: Pending while it runs, then the final
//                         result once, then Idle.
//   step()                call every SIO step: the menu's operation ends even when the menu does not
//                         poll (the 65XE switched off); poll() hands out its result later, once.
//   serve(box, motorOn)   step(), then answers the mailbox operation that runs, and starts
//                         the next one when nothing runs. The web and the buttons ask through it.
//
// RewindTape is Done only when the cassette said "rewound <the tape on C:>" (TapeDeck::pollRewind).
// MOTOR is checked twice: here when it is asked (a quick refusal, nothing sent), and by the cassette
// when it runs the rewind (the check that counts, plan §1). The tape on C: never changes.
//
// No allocation (ADR-011). Pure: no ESP-IDF, no FreeRTOS.

#include <cstddef>
#include <cstdint>

#include "rb/menu/tape_deck.hpp"

namespace rb::host {

enum class ControlOp : uint8_t {
    ReturnToMenu,  // D1 serves the menu again (ButtonA, the console `menu`)
    RewindTape,    // the tape on C: back to its beginning, still mounted
    // panel-control-web E2 (plan rev. 3, 2.1): what the menu does with its keys, asked by the web.
    MountDrive,    // an image (source, path) on D1-D8
    UnmountDrive,  // D2-D8 empty
    MountTape,     // a .cas (source, path) on C:
    EjectTape,     // C: empty
};

enum class ControlResult : uint8_t {
    Idle,         // nothing asked, or the result was already handed out
    Pending,      // running: the cassette has not answered yet
    Done,         // done, and confirmed
    NoTape,       // no tape on C:
    TapeInUse,    // MOTOR on (when asked, or when the cassette ran it): the tape plays, untouched
    Busy,         // another operation runs: nothing done
    Unavailable,  // this package cannot do it (no cassette in menu-sio)
    Failed,       // not confirmed: no reply in time, or a reply that confirms nothing
    // panel-control-web E2 (plan rev. 3, 2.1-2.2)
    NotFound,      // the image or the folder is not there any more
    Refused,       // not a valid drive or kind of file for this operation
    AtariBusy,     // a program runs (or may run) on the 65XE: nothing changed
    AtariUnknown,  // the 65XE state is not known yet: nothing changed
};

// One operation with its data (E2). Fixed size, no allocation (ADR-011). `drive` 1-8 for D1-D8, 0 for C:;
// `source` 1 = microSD, 2.. = TNFS server; `path` the decoded path of the image, NUL-terminated.
struct ControlRequest {
    static constexpr std::size_t kMaxPath = 255;  // as /api/dir and rb::net_tnfs::kMaxPath
    ControlOp op = ControlOp::ReturnToMenu;
    uint8_t drive = 0;
    uint16_t source = 0;
    uint16_t pathLength = 0;
    char path[kMaxPath + 1] = {};
};

// FNV-1a, 64 bits, over (op, drive, source, path): "the same data" for a repeated request id (plan 2.3).
uint64_t fingerprint(const ControlRequest& request) noexcept;

// What the Atari menu asks through (MenuController::setControl): only a header, so the menu does not
// link ControlOps itself. ControlOps implements it.
class ControlRequester {
public:
    ControlRequester(const ControlRequester&) = delete;
    ControlRequester& operator=(const ControlRequester&) = delete;
    virtual ControlResult request(ControlOp op, bool motorOn) noexcept = 0;
    virtual ControlResult poll() noexcept = 0;
    // The package can do `op` (review of PR #136, H1): RewindTape only with the cassette given to the
    // layer, which only a package with the tape output does (menu-sio-cinta). The menu shows R only then.
    virtual bool available(ControlOp op) const noexcept = 0;

protected:
    ControlRequester() = default;
    ~ControlRequester() = default;
};

// panel-control-web E2 (plan rev. 3, 2.2): what the 65XE is doing, as the firmware knows it. Mounting,
// unmounting and the tape are allowed only Off or InMenu; Unknown and Running refuse, never by a timer.
enum class AtariState : uint8_t {
    Unknown,  // no settled reading of SIO +5V yet
    Off,      // SIO +5V absent: nobody reads the SIO
    InMenu,   // on, and D1 has served only the menu since this power-on
    Running,  // on, and D1 served something else since this power-on (a program runs or may run)
};

class AtariGate {
public:
    AtariGate(const AtariGate&) = delete;
    AtariGate& operator=(const AtariGate&) = delete;
    virtual AtariState atariState() const noexcept = 0;

protected:
    AtariGate() = default;
    ~AtariGate() = default;
};

// Idle when an operation may change a drive or the tape now; otherwise AtariUnknown or AtariBusy.
// The 65XE state from what the SIO task sees (E2 T3, plan rev. 3, 2.2). SIO task only.
// - Unknown until the first power event: on since before the ESP32 started, what runs is not known.
// - InMenu only while the 65XE is on, D1 has served the menu since power-on, the cassette motor stayed off,
//   and the menu has spoken (one menu command since power-on: a cartridge that skips the disk boot never does).
// - Running from the first loop with D1 not the menu (an image or a tape was chosen, booted or not) or the
//   motor on, until the next power event. "Volver al menú" puts the menu back on D1 and changes nothing here.
class AtariStateTracker final : public AtariGate {
public:
    // A SioPowerWatch event, with the menu's command count at that moment.
    void onPower(bool on, uint32_t menuCommands) noexcept
    {
        powerSeen_ = true;
        lost_ = false;  // a power event: the state is current again
        off_ = !on;
        other_ = false;
        menuAtPower_ = menuCommands;
        menuNow_ = menuCommands;
    }
    // N2 H1: each +5 V read the SIO task tries, `ok` false when it failed. While reads fail the state is
    // unknown; a blind stretch of kMaxBlindUs or more could hide a power cycle, so it stays unknown until the
    // next power event.
    static constexpr uint64_t kMaxBlindUs = 100000;  // SioPowerWatch::kOffForUs: the shortest power-off seen
    void onRead(bool ok, uint64_t nowUs) noexcept
    {
        if (!ok) {
            failing_ = true;
            return;
        }
        if (failing_ && readOnce_ && nowUs - lastOkUs_ >= kMaxBlindUs) {
            lost_ = true;  // blind from the last good read
        }
        failing_ = false;
        stale_ = false;
        readOnce_ = true;
        lastOkUs_ = nowUs;
    }
    // N2 H1 (incremental): each SIO loop, before any order or web job is applied. No good read for kMaxBlindUs
    // (none tried, or all failed) is not a current state: unknown until the next good read. Reads are skipped
    // only while the 65XE answers frames, so that gap hides no power cycle (failed reads do: onRead).
    void onTick(uint64_t nowUs) noexcept { stale_ = !readOnce_ || nowUs - lastOkUs_ >= kMaxBlindUs; }
    // N2 H1 (integral): any Atari frame of the step (answered, refused or for another device, menu keys
    // included), before that step applies an order or a web job. While believed off, the 65XE spoke before a
    // sample saw it on: unknown until the next power event (MOTOR: unreliable off).
    void onFrame() noexcept { lost_ = lost_ || off_; }
    // Each SIO loop, after the step.
    void onLoop(bool menuOnD1, bool motorOn, uint32_t menuCommands) noexcept
    {
        menuNow_ = menuCommands;
        if (powerSeen_ && !off_ && (!menuOnD1 || motorOn)) {
            other_ = true;
        }
    }
    AtariState atariState() const noexcept override
    {
        if (!powerSeen_ || failing_ || lost_ || stale_) {
            return AtariState::Unknown;
        }
        if (off_) {
            return AtariState::Off;
        }
        if (other_ || menuNow_ == menuAtPower_) {
            return AtariState::Running;  // a program runs, or may (the menu has not spoken yet)
        }
        return AtariState::InMenu;
    }

private:
    bool powerSeen_ = false;
    bool failing_ = false;  // the last +5 V read failed
    bool lost_ = false;     // blind long enough to miss a power cycle
    bool stale_ = false;    // no good read for kMaxBlindUs (onTick)
    bool readOnce_ = false;
    uint64_t lastOkUs_ = 0;  // the last good read
    bool off_ = false;
    bool other_ = false;
    uint32_t menuAtPower_ = 0;
    uint32_t menuNow_ = 0;
};

inline ControlResult gateOf(const AtariGate* gate) noexcept
{
    if (gate == nullptr) {
        return ControlResult::AtariUnknown;
    }
    switch (gate->atariState()) {
    case AtariState::Off:
    case AtariState::InMenu:
        return ControlResult::Idle;
    case AtariState::Running:
        return ControlResult::AtariBusy;
    case AtariState::Unknown:
    default:
        return ControlResult::AtariUnknown;
    }
}

// What the web's drive and tape operations act on (MenuController): the same paths as the menu's keys,
// so the menu, the web and the drive memory see one state (CA6). Called on the SIO task only.
class MenuOps {
public:
    MenuOps(const MenuOps&) = delete;
    MenuOps& operator=(const MenuOps&) = delete;
    // Starts `request`: a final result at once, or Pending (then pollWeb()).
    virtual ControlResult startWeb(const ControlRequest& request) noexcept = 0;
    // Pending, then the final result once, then Idle.
    virtual ControlResult pollWeb() noexcept = 0;
    // gateOf() of the 65XE state the menu knows.
    virtual ControlResult gate() const noexcept = 0;

protected:
    MenuOps() = default;
    ~MenuOps() = default;
};

// What ReturnToMenu acts on (MenuStation on the ESP32).
class MenuReturn {
public:
    MenuReturn(const MenuReturn&) = delete;
    MenuReturn& operator=(const MenuReturn&) = delete;
    virtual void returnToMenu() noexcept = 0;

protected:
    MenuReturn() = default;
    ~MenuReturn() = default;
};

// The contract between the tasks that ask (web, buttons) and the SIO task that runs. Each request
// gets a ticket; its result is kept under that ticket until the asker takes it, once.
class ControlMailbox {
public:
    ControlMailbox(const ControlMailbox&) = delete;
    ControlMailbox& operator=(const ControlMailbox&) = delete;

    // Asker. False: full, nothing posted.
    virtual bool post(const ControlRequest& request, uint32_t& ticket) noexcept = 0;
    bool post(ControlOp op, uint32_t& ticket) noexcept
    {
        ControlRequest request;
        request.op = op;
        return post(request, ticket);
    }
    // SIO task: the oldest request not yet taken. False: none.
    virtual bool take(ControlRequest& request, uint32_t& ticket) noexcept = 0;
    // SIO task: the final result of `ticket`.
    virtual void answer(uint32_t ticket, ControlResult result) noexcept = 0;
    // Asker: true, once, when `ticket` has its result.
    virtual bool result(uint32_t ticket, ControlResult& out) noexcept = 0;

protected:
    ControlMailbox() = default;
    ~ControlMailbox() = default;
};

// ControlMailbox for one task (the host tests): no synchronisation, never share it between tasks.
// The ESP32 implements the same contract over a FreeRTOS queue (T5).
class InlineControlMailbox final : public ControlMailbox {
public:
    static constexpr std::size_t kSlots = 4;

    InlineControlMailbox() = default;
    using ControlMailbox::post;
    bool post(const ControlRequest& request, uint32_t& ticket) noexcept override;
    bool take(ControlRequest& request, uint32_t& ticket) noexcept override;
    void answer(uint32_t ticket, ControlResult result) noexcept override;
    bool result(uint32_t ticket, ControlResult& out) noexcept override;

private:
    enum class Slot : uint8_t { Free, Asked, Taken, Answered };
    struct Entry {
        Slot slot = Slot::Free;
        ControlRequest request;
        uint32_t ticket = 0;
        ControlResult result = ControlResult::Idle;
    };
    Entry entries_[kSlots] = {};
    uint32_t next_ = 1;
};

// A lock between the task that asks (the web) and the SIO task (E2 T3). `waitMs` 0: try once;
// kForever: wait until it is free. The ESP32 gives a FreeRTOS mutex; the host tests a fake.
class ControlLock {
public:
    static constexpr uint32_t kForever = 0xFFFFFFFFu;
    ControlLock(const ControlLock&) = delete;
    ControlLock& operator=(const ControlLock&) = delete;
    virtual bool lock(uint32_t waitMs) noexcept = 0;
    virtual void unlock() noexcept = 0;

protected:
    ControlLock() = default;
    ~ControlLock() = default;
};

// InlineControlMailbox behind a lock, shared by the web task and the SIO task. Each side holds the lock
// only to copy one slot. The SIO task never waits to take (lock busy: nothing this step, the next step
// tries again) and waits to answer, so an answer is never lost. An asker waits at most kAskerWaitMs.
class GuardedControlMailbox final : public ControlMailbox {
public:
    static constexpr uint32_t kAskerWaitMs = 20;

    explicit GuardedControlMailbox(ControlLock& lock) noexcept : lock_(lock) {}
    using ControlMailbox::post;
    bool post(const ControlRequest& request, uint32_t& ticket) noexcept override
    {
        if (!lock_.lock(kAskerWaitMs)) {
            return false;
        }
        const bool posted = inner_.post(request, ticket);
        lock_.unlock();
        return posted;
    }
    bool take(ControlRequest& request, uint32_t& ticket) noexcept override
    {
        if (!lock_.lock(0)) {
            return false;
        }
        flushKept();
        const bool taken = inner_.take(request, ticket);
        lock_.unlock();
        return taken;
    }
    // N2 H2: the SIO task never waits. With the lock busy the answer is kept here (SIO task only) and goes in
    // the next time it holds the lock: never lost. At most kSlots answers are open at once.
    void answer(uint32_t ticket, ControlResult result) noexcept override
    {
        if (!lock_.lock(0)) {
            for (Kept& k : kept_) {
                if (!k.used) {
                    k = Kept{true, ticket, result};
                    return;
                }
            }
            return;  // more open answers than slots: cannot happen (each ticket has a slot)
        }
        flushKept();
        inner_.answer(ticket, result);
        lock_.unlock();
    }
    bool result(uint32_t ticket, ControlResult& out) noexcept override
    {
        if (!lock_.lock(kAskerWaitMs)) {
            return false;
        }
        const bool ready = inner_.result(ticket, out);
        lock_.unlock();
        return ready;
    }

private:
    struct Kept {
        bool used = false;
        uint32_t ticket = 0;
        ControlResult result = ControlResult::Idle;
    };
    void flushKept() noexcept  // with the lock held
    {
        for (Kept& k : kept_) {
            if (k.used) {
                inner_.answer(k.ticket, k.result);
                k.used = false;
            }
        }
    }
    ControlLock& lock_;
    InlineControlMailbox inner_;
    Kept kept_[InlineControlMailbox::kSlots] = {};
};

class ControlOps final : public ControlRequester {
public:
    // `tape` null: a package without the cassette (menu-sio).
    ControlOps(TapeDeck* tape, MenuReturn& menu) noexcept : tape_(tape), menu_(menu) {}
    ControlOps(const ControlOps&) = delete;
    ControlOps& operator=(const ControlOps&) = delete;

    // The cassette, once it is there (T5: the ESP32 publishes it after the station). Call it on the SIO
    // task with nothing running.
    void setTape(TapeDeck* tape) noexcept { tape_ = tape; }
    // E2: the menu that runs the drive and tape operations of the web. Call it on the SIO task.
    void setMenuOps(MenuOps* ops) noexcept { menuOps_ = ops; }

    ControlResult request(ControlOp op, bool motorOn) noexcept override;
    ControlResult poll() noexcept override;
    bool available(ControlOp op) const noexcept override
    {
        switch (op) {
        case ControlOp::ReturnToMenu:
            return true;
        case ControlOp::RewindTape:
            return tape_ != nullptr;
        case ControlOp::MountDrive:
        case ControlOp::UnmountDrive:
            return menuOps_ != nullptr;
        case ControlOp::MountTape:
        case ControlOp::EjectTape:
        default:
            return menuOps_ != nullptr && tape_ != nullptr;
        }
    }
    void step() noexcept;
    void serve(ControlMailbox& box, bool motorOn) noexcept;

private:
    ControlResult start(const ControlRequest& request, bool motorOn) noexcept;
    ControlResult running() noexcept;  // Pending, or the final result of the operation that ran
    TapeDeck* tape_;
    MenuReturn& menu_;
    MenuOps* menuOps_ = nullptr;
    bool inFlight_ = false;
    bool web_ = false;  // the operation running is the menu's (pollWeb), not the rewind
    bool fromBox_ = false;  // the operation running was asked through the mailbox
    uint32_t ticket_ = 0;
    ControlResult report_ = ControlResult::Idle;  // the menu's result step() took, poll() not yet handed out
};

}  // namespace rb::host
