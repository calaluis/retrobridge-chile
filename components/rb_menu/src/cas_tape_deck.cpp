#include "rb/menu/cas_tape_deck.hpp"

#include <cstdio>
#include <cstring>

namespace rb::host {

namespace {

constexpr std::size_t kLineMax = 160;    // CassetteService::kLineMax
constexpr std::size_t kReplyMax = 160;   // CassetteService::kReplyMax
constexpr std::size_t kCasNameMax = 63;  // CassetteCommands::kNameMax without the NUL: longer names are cut

bool startsWith(const char* text, const char* prefix) noexcept
{
    return std::strncmp(text, prefix, std::strlen(prefix)) == 0;
}

void copyName(char (&out)[CasTapeDeck::kNameMax], const char* name) noexcept
{
    std::snprintf(out, sizeof out, "%s", name == nullptr ? "" : name);
}

}  // namespace

CasMountReply classifyMountReply(const char* reply) noexcept
{
    if (reply == nullptr || reply[0] == '\0') {
        return CasMountReply::NoReply;
    }
    if (startsWith(reply, "mounted ")) {
        return CasMountReply::Mounted;
    }
    if (startsWith(reply, "busy")) {
        return CasMountReply::Busy;
    }
    if (std::strstr(reply, ": too many blocks") != nullptr) {
        return CasMountReply::TooBig;
    }
    return CasMountReply::Invalid;
}

RewindState classifyRewindReply(const char* reply, const char* name) noexcept
{
    if (reply == nullptr || reply[0] == '\0') {
        return RewindState::Failed;  // no reply in time: nobody knows where the tape is
    }
    if (std::strcmp(reply, "no tape") == 0) {
        return RewindState::NoTape;
    }
    if (std::strcmp(reply, "motor on") == 0) {
        return RewindState::MotorOn;
    }
    constexpr const char* kRewound = "rewound ";
    if (name == nullptr || name[0] == '\0' || std::strlen(name) > kCasNameMax || !startsWith(reply, kRewound)) {
        return RewindState::Failed;  // a name the cassette cut cannot be confirmed
    }
    return std::strcmp(reply + std::strlen(kRewound), name) == 0 ? RewindState::Rewound : RewindState::Failed;
}

StatusHolds statusHolds(const char* reply, const char* name) noexcept
{
    // "cas status": "<name>: segment ..." or "<name>: end, ..."; "no tape, ..." when empty.
    if (reply == nullptr || name == nullptr || name[0] == '\0') {
        return StatusHolds::No;
    }
    std::size_t length = std::strlen(name);
    if (length > kCasNameMax) {
        length = kCasNameMax;
    }
    if (std::strncmp(reply, name, length) != 0 || reply[length] != ':') {
        return StatusHolds::No;
    }
    // A name cut by the cassette cannot be told from another one with the same first 63 bytes.
    return std::strlen(name) > kCasNameMax ? StatusHolds::Unknown : StatusHolds::Yes;
}

bool CasTapeDeck::mount(const char* name) noexcept
{
    pump();
    if (inFlight_ != Op::None || restoreWaiting_ || ejectWaiting_ || report_ != TapeState::Idle
        || rewindReport_ != RewindState::Idle) {
        return false;
    }
    if (!channel_.available()) {
        report_ = TapeState::NoMemory;
        return true;
    }
    if (name == nullptr || name[0] == '\0' || std::strlen(name) >= kNameMax) {
        report_ = TapeState::Invalid;
        return true;
    }
    copyName(asked_, name);
    copyName(previous_, loaded_);
    cancelled_ = false;
    busyLeft_ = kBusyRetries;
    statusLeft_ = kStatusRetries;
    return post(Op::Mount, "mount", asked_);
}

TapeState CasTapeDeck::poll() noexcept
{
    pump();
    if (report_ != TapeState::Idle) {
        const TapeState state = report_;
        report_ = TapeState::Idle;
        return state;
    }
    const bool loading = inFlight_ == Op::Mount || inFlight_ == Op::MountStatus;
    return loading && !cancelled_ ? TapeState::Pending : TapeState::Idle;
}

bool CasTapeDeck::rewind() noexcept
{
    pump();
    if (inFlight_ != Op::None || restoreWaiting_ || ejectWaiting_ || report_ != TapeState::Idle
        || rewindReport_ != RewindState::Idle) {
        return false;
    }
    if (!channel_.available()) {
        rewindReport_ = RewindState::Failed;
        return true;
    }
    rewindDropped_ = false;
    busyLeft_ = kBusyRetries;
    return post(Op::Rewind, "rewind", nullptr);
}

RewindState CasTapeDeck::pollRewind() noexcept
{
    pump();
    if (rewindReport_ != RewindState::Idle) {
        const RewindState state = rewindReport_;
        rewindReport_ = RewindState::Idle;
        return state;
    }
    return inFlight_ == Op::Rewind && !rewindDropped_ ? RewindState::Pending : RewindState::Idle;
}

void CasTapeDeck::cancel() noexcept
{
    if (inFlight_ == Op::Mount || inFlight_ == Op::MountStatus) {
        cancelled_ = true;
    }
    if (report_ == TapeState::Ready) {
        // pump() already took "mounted", poll() has not handed it out: the cassette holds the new
        // tape the menu no longer wants (review of PR #85, 2).
        undo();
        sendWaiting();
    }
    report_ = TapeState::Idle;
}

void CasTapeDeck::eject() noexcept
{
    if (inFlight_ == Op::Mount || inFlight_ == Op::MountStatus) {
        cancelled_ = true;  // review 2 of PR #85: the load in flight must not come back as Ready
    }
    previous_[0] = '\0';  // whatever comes back from a load or a restore goes out too
    report_ = TapeState::Idle;
    rewindReport_ = RewindState::Idle;  // the tape leaves C:: a rewind result says nothing about it
    if (inFlight_ == Op::Rewind) {
        rewindDropped_ = true;
    }
    loaded_[0] = '\0';
    restoreWaiting_ = false;
    ejectWaiting_ = true;
    busyLeft_ = kBusyRetries;
    sendWaiting();
}

void CasTapeDeck::pump() noexcept
{
    if (inFlight_ != Op::None) {
        char reply[kReplyMax];
        if (channel_.receive(reply, sizeof reply)) {
            onReply(reply);
        }
    }
    sendWaiting();
}

bool CasTapeDeck::post(Op op, const char* verb, const char* name) noexcept
{
    char line[kLineMax];
    if (name == nullptr) {
        std::snprintf(line, sizeof line, "%s", verb);
    } else {
        std::snprintf(line, sizeof line, "%s %s", verb, name);
    }
    if (!channel_.send(line)) {
        return false;
    }
    inFlight_ = op;
    return true;
}

void CasTapeDeck::onReply(const char* reply) noexcept
{
    const Op done = inFlight_;
    inFlight_ = Op::None;
    const CasMountReply kind = classifyMountReply(reply);
    switch (done) {
    case Op::Mount:
        // A cancelled load that got "busy": the cassette did not change; nothing to retry or undo.
        if (kind == CasMountReply::Busy && busyLeft_ > 0 && !cancelled_) {
            --busyLeft_;
            (void)post(Op::Mount, "mount", asked_);
            return;
        }
        if (kind == CasMountReply::NoReply) {
            // The service may still finish the mount: ask what the cassette holds (review 3).
            (void)post(Op::MountStatus, "status", nullptr);
            return;
        }
        mountDone(kind == CasMountReply::Mounted ? Outcome::Taken : Outcome::NotTaken, kind);
        return;
    case Op::MountStatus: {
        if (kind == CasMountReply::NoReply) {
            if (statusLeft_ > 0) {
                --statusLeft_;
                (void)post(Op::MountStatus, "status", nullptr);
                return;
            }
            mountDone(Outcome::Unknown, kind);  // review 2, 3: never the false "not valid"
            return;
        }
        const StatusHolds holds = statusHolds(reply, asked_);
        mountDone(holds == StatusHolds::Yes ? Outcome::Taken
                  : holds == StatusHolds::No ? Outcome::NotTaken
                                             : Outcome::Unknown,
                  CasMountReply::Invalid);
        return;
    }
    case Op::Restore:
        if (ejectWaiting_) {
            return;  // review 3 of PR #85, 2: an eject was asked; the restore is dropped, the eject goes
        }
        if (kind == CasMountReply::Busy && busyLeft_ > 0) {
            --busyLeft_;
            (void)post(Op::Restore, "mount", previous_);
            return;
        }
        if (kind == CasMountReply::NoReply) {
            (void)post(Op::RestoreStatus, "status", nullptr);
            return;
        }
        restoreDone(kind == CasMountReply::Mounted ? Outcome::Taken : Outcome::NotTaken);
        return;
    case Op::RestoreStatus: {
        if (ejectWaiting_) {
            return;
        }
        if (kind == CasMountReply::NoReply) {
            if (statusLeft_ > 0) {
                --statusLeft_;
                (void)post(Op::RestoreStatus, "status", nullptr);
                return;
            }
            restoreDone(Outcome::Unknown);  // review 3, 1: not confirmed is not failed
            return;
        }
        const StatusHolds holds = statusHolds(reply, previous_);
        restoreDone(holds == StatusHolds::Yes ? Outcome::Taken
                    : holds == StatusHolds::No ? Outcome::NotTaken
                                               : Outcome::Unknown);
        return;
    }
    case Op::Eject:
        if ((kind == CasMountReply::Busy || kind == CasMountReply::NoReply) && busyLeft_ > 0) {
            --busyLeft_;
            ejectWaiting_ = true;  // the tape may still be in: eject again (review 1)
        }
        return;
    case Op::Rewind:
        if (rewindDropped_) {
            rewindDropped_ = false;  // an eject was asked: it goes now, the rewind says nothing
            return;
        }
        if (kind == CasMountReply::Busy && busyLeft_ > 0) {
            --busyLeft_;
            if (!post(Op::Rewind, "rewind", nullptr)) {
                rewindReport_ = RewindState::Failed;
            }
            return;
        }
        rewindReport_ = classifyRewindReply(reply, loaded_);
        return;
    case Op::None:
    default:
        return;
    }
}

void CasTapeDeck::mountDone(Outcome outcome, CasMountReply kind) noexcept
{
    if (cancelled_) {
        cancelled_ = false;
        if (outcome != Outcome::NotTaken) {
            undo();  // the cassette has (or may have) the tape the menu no longer wants
        }
        return;
    }
    if (outcome == Outcome::Unknown) {
        report_ = TapeState::Unconfirmed;  // loaded_ stays: what the deck last knew for sure
        return;
    }
    if (outcome == Outcome::Taken) {
        copyName(loaded_, asked_);
        report_ = TapeState::Ready;
        return;
    }
    report_ = kind == CasMountReply::TooBig ? TapeState::NoMemory : TapeState::Invalid;
}

void CasTapeDeck::restoreDone(Outcome outcome) noexcept
{
    if (outcome != Outcome::NotTaken) {
        // Taken, or not confirmed either way (review 3 of PR #85, 1): the old tape may well be
        // back, so it is what the deck believes; ejecting it would break the cancel's promise.
        copyName(loaded_, previous_);
        return;
    }
    // The old tape is gone: the cassette still holds the one the menu dropped. Take it out.
    loaded_[0] = '\0';
    ejectWaiting_ = true;
    busyLeft_ = kBusyRetries;
}

void CasTapeDeck::undo() noexcept
{
    copyName(loaded_, previous_);
    busyLeft_ = kBusyRetries;
    statusLeft_ = kStatusRetries;
    if (previous_[0] != '\0') {
        restoreWaiting_ = true;
    } else {
        ejectWaiting_ = true;
    }
}

void CasTapeDeck::sendWaiting() noexcept
{
    if (inFlight_ != Op::None) {
        return;
    }
    if (restoreWaiting_) {
        if (post(Op::Restore, "mount", previous_)) {
            restoreWaiting_ = false;
        }
        return;
    }
    if (ejectWaiting_ && post(Op::Eject, "eject", nullptr)) {
        ejectWaiting_ = false;
    }
}

}  // namespace rb::host
