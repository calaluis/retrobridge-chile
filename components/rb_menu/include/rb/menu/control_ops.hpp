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

class ControlOps final : public ControlRequester {
public:
    // `tape` null: a package without the cassette (menu-sio).
    ControlOps(TapeDeck* tape, MenuReturn& menu) noexcept : tape_(tape), menu_(menu) {}
    ControlOps(const ControlOps&) = delete;
    ControlOps& operator=(const ControlOps&) = delete;

    // The cassette, once it is there (T5: the ESP32 publishes it after the station). Call it on the SIO
    // task with nothing running.
    void setTape(TapeDeck* tape) noexcept { tape_ = tape; }

    ControlResult request(ControlOp op, bool motorOn) noexcept override;
    ControlResult poll() noexcept override;
    bool available(ControlOp op) const noexcept override
    {
        return op == ControlOp::ReturnToMenu || tape_ != nullptr;
    }
    void step() noexcept;
    void serve(ControlMailbox& box, bool motorOn) noexcept;

private:
    ControlResult start(ControlOp op, bool motorOn) noexcept;
    ControlResult running() noexcept;  // Pending, or the final result of the operation that ran

    TapeDeck* tape_;
    MenuReturn& menu_;
    bool inFlight_ = false;
    bool fromBox_ = false;  // the operation running was asked through the mailbox
    uint32_t ticket_ = 0;
    ControlResult report_ = ControlResult::Idle;  // the menu's result step() took, poll() not yet handed out
};

}  // namespace rb::host
