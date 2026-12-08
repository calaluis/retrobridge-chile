#include "rb/menu/control_ops.hpp"

namespace rb::host {

namespace {

ControlResult fromRewind(RewindState state) noexcept
{
    switch (state) {
    case RewindState::Pending:
        return ControlResult::Pending;
    case RewindState::Rewound:
        return ControlResult::Done;
    case RewindState::NoTape:
        return ControlResult::NoTape;
    case RewindState::MotorOn:
        return ControlResult::TapeInUse;
    case RewindState::Idle:  // the deck lost the result (an eject came): nothing was confirmed
    case RewindState::Failed:
    default:
        return ControlResult::Failed;
    }
}

}  // namespace

uint64_t fingerprint(const ControlRequest& request) noexcept
{
    uint64_t hash = 14695981039346656037ULL;
    const auto mix = [&hash](uint8_t byte) {
        hash ^= byte;
        hash *= 1099511628211ULL;
    };
    mix(static_cast<uint8_t>(request.op));
    mix(request.drive);
    mix(static_cast<uint8_t>(request.source & 0xFF));
    mix(static_cast<uint8_t>(request.source >> 8));
    // The length as sent first (review of T1: two oversize paths must not look alike); the bytes read stop
    // at kMaxPath. The producer sets pathLength = strlen(path) and refuses longer paths (T4).
    mix(static_cast<uint8_t>(request.pathLength & 0xFF));
    mix(static_cast<uint8_t>(request.pathLength >> 8));
    const std::size_t length = request.pathLength <= ControlRequest::kMaxPath ? request.pathLength : ControlRequest::kMaxPath;
    for (std::size_t i = 0; i < length; ++i) {
        mix(static_cast<uint8_t>(request.path[i]));
    }
    return hash;
}

// ---- InlineControlMailbox ----

bool InlineControlMailbox::post(const ControlRequest& request, uint32_t& ticket) noexcept
{
    for (Entry& entry : entries_) {
        if (entry.slot == Slot::Free) {
            entry.slot = Slot::Asked;
            entry.request = request;
            entry.ticket = next_;
            entry.result = ControlResult::Idle;
            ticket = next_;
            next_ = next_ == UINT32_MAX ? 1 : next_ + 1;  // 0 is never a ticket
            return true;
        }
    }
    return false;
}

bool InlineControlMailbox::take(ControlRequest& request, uint32_t& ticket) noexcept
{
    Entry* oldest = nullptr;
    for (Entry& entry : entries_) {
        // Tickets grow: the smallest one asked is the oldest (a wrap past UINT32_MAX is not reached).
        if (entry.slot == Slot::Asked && (oldest == nullptr || entry.ticket < oldest->ticket)) {
            oldest = &entry;
        }
    }
    if (oldest == nullptr) {
        return false;
    }
    oldest->slot = Slot::Taken;
    request = oldest->request;
    ticket = oldest->ticket;
    return true;
}

void InlineControlMailbox::answer(uint32_t ticket, ControlResult result) noexcept
{
    for (Entry& entry : entries_) {
        if (entry.slot == Slot::Taken && entry.ticket == ticket) {
            entry.slot = Slot::Answered;
            entry.result = result;
            return;
        }
    }
}

bool InlineControlMailbox::result(uint32_t ticket, ControlResult& out) noexcept
{
    for (Entry& entry : entries_) {
        if (entry.slot == Slot::Answered && entry.ticket == ticket) {
            out = entry.result;
            entry = Entry{};
            return true;
        }
    }
    return false;
}

// ---- ControlOps ----

ControlResult ControlOps::start(const ControlRequest& request, bool motorOn) noexcept
{
    const ControlOp op = request.op;
    if (op != ControlOp::ReturnToMenu && !available(op)) {
        return ControlResult::Unavailable;
    }
    switch (op) {
    case ControlOp::ReturnToMenu:
        menu_.returnToMenu();
        return ControlResult::Done;
    case ControlOp::RewindTape:
        if (tape_ == nullptr) {
            return ControlResult::Unavailable;
        }
        if (fromBox_) {
            // E2 (plan 2.2): the web rewinds only with the 65XE off or in the menu, as the menu's R.
            if (menuOps_ == nullptr) {
                return ControlResult::AtariUnknown;  // no gate to ask: refuse
            }
            const ControlResult gate = menuOps_->gate();
            if (gate != ControlResult::Idle) {
                return gate;
            }
        }
        if (motorOn) {
            return ControlResult::TapeInUse;  // quick refusal; the cassette checks again when it runs
        }
        if (!tape_->rewind()) {
            return ControlResult::Busy;
        }
        inFlight_ = true;
        return running();
    case ControlOp::MountTape:
    case ControlOp::EjectTape:
        if (motorOn) {
            return ControlResult::TapeInUse;  // the tape plays: untouched
        }
        [[fallthrough]];
    case ControlOp::MountDrive:
    case ControlOp::UnmountDrive: {
        const ControlResult result = menuOps_->startWeb(request);  // checks the 65XE state itself
        if (result == ControlResult::Pending) {
            web_ = true;
            inFlight_ = true;
        }
        return result;
    }
    default:
        return ControlResult::Unavailable;
    }
}

ControlResult ControlOps::running() noexcept
{
    const ControlResult result = web_ ? menuOps_->pollWeb() : fromRewind(tape_->pollRewind());
    if (result != ControlResult::Pending) {
        inFlight_ = false;
        web_ = false;
    }
    return result;
}

ControlResult ControlOps::request(ControlOp op, bool motorOn) noexcept
{
    ControlRequest request;
    request.op = op;
    if (op == ControlOp::ReturnToMenu) {
        return start(request, motorOn);  // never waits for a rewind: it does not touch the tape (T5)
    }
    if (inFlight_ || report_ != ControlResult::Idle) {
        return ControlResult::Busy;
    }
    fromBox_ = false;
    return start(request, motorOn);
}

ControlResult ControlOps::poll() noexcept
{
    if (inFlight_ && !fromBox_) {
        return running();  // Pending, or the final result once: nothing runs after it
    }
    const ControlResult result = report_;  // finished by step() while the menu did not poll
    report_ = ControlResult::Idle;
    return result;
}

void ControlOps::step() noexcept
{
    if (inFlight_ && !fromBox_) {
        const ControlResult result = running();
        if (result != ControlResult::Pending) {
            report_ = result;  // kept for the menu's next poll()
        }
    }
}

void ControlOps::serve(ControlMailbox& box, bool motorOn) noexcept
{
    step();
    if (inFlight_ && fromBox_) {
        const ControlResult result = running();
        if (result == ControlResult::Pending) {
            return;
        }
        box.answer(ticket_, result);
    }
    if (inFlight_) {
        return;  // the menu's operation runs: the mailbox waits
    }
    ControlRequest request;
    uint32_t ticket = 0;
    if (!box.take(request, ticket)) {
        return;
    }
    fromBox_ = true;
    ticket_ = ticket;
    const ControlResult result = start(request, motorOn);
    if (result != ControlResult::Pending) {
        box.answer(ticket, result);
    }
}

}  // namespace rb::host
