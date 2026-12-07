#include "panel_tnfs.hpp"

#include <cstring>

namespace rb::menusio {

using rb::core::ErrorCode;
using rb::core::Failure;
using rb::core::Result;
using rb::core::Span;
using rb::diag::DirPage;
using rb::diag::DirQuery;
using rb::diag::DirResult;
using rb::net_tnfs::TnfsResult;

Result<void> DeadlinePort::send(Span<const uint8_t> datagram)
{
    if (clock_.nowMicros() >= deadlineUs_) {
        return Failure{ErrorCode::TransportError};
    }
    return inner_.send(datagram);
}

Result<std::size_t> DeadlinePort::receive(Span<uint8_t> out, uint32_t timeoutUs)
{
    const uint64_t now = clock_.nowMicros();
    if (now >= deadlineUs_) {
        // Not Timeout: the client would ask again for the rest of its wait, at once and forever, as no time passes.
        // A failed port ends the attempt; with send failing too, the attempts run out without waiting.
        return Failure{ErrorCode::TransportError};
    }
    const uint64_t left = deadlineUs_ - now;
    return inner_.receive(out, left < timeoutUs ? static_cast<uint32_t>(left) : timeoutUs);
}

namespace {

class Stop final : public rb::net_tnfs::CancelCheck {
public:
    Stop(rb::net_tnfs::TnfsClock& clock, uint64_t deadlineUs) noexcept : clock_(clock), deadlineUs_(deadlineUs) {}
    bool cancelled() override { return clock_.nowMicros() >= deadlineUs_; }

private:
    rb::net_tnfs::TnfsClock& clock_;
    uint64_t deadlineUs_;
};

class Visitor final : public rb::net_tnfs::DirVisitor {
public:
    Visitor(Stop& stop, DirPage& page, char* candidates, std::size_t cap, std::size_t& used, bool& overflow) noexcept
        : stop_(stop), page_(page), candidates_(candidates), cap_(cap), used_(used), overflow_(overflow)
    {
    }
    bool cancelled() override { return stop_.cancelled(); }
    void restart() override
    {
        page_.restart();
        used_ = 0;
        overflow_ = false;
    }
    bool entry(Span<const uint8_t> name) override
    {
        const char* text = reinterpret_cast<const char*>(name.data());
        const std::size_t length = name.size();
        if (rb::diag::listableName(text, length, false, true)) {
            page_.offer(text, length, false);  // an image name: a file, as the menu shows it
        } else if (rb::diag::listableName(text, length, true, true)) {
            if (used_ + length + 1 > cap_) {
                overflow_ = true;
                return false;  // stop reading: the answer is TooLarge whatever comes next
            }
            std::memcpy(candidates_ + used_, text, length);
            used_ += length;
            candidates_[used_++] = '\0';
        }
        return true;
    }

private:
    Stop& stop_;
    DirPage& page_;
    char* candidates_;
    std::size_t cap_;
    std::size_t& used_;
    bool& overflow_;
};

}  // namespace

DirResult TnfsPageLister::list(rb::net_tnfs::TnfsClient& client, rb::net_tnfs::TnfsClock& clock, uint64_t deadlineUs,
                               const char* path, DirPage& page) noexcept
{
    used_ = 0;
    overflow_ = false;
    Stop stop(clock, deadlineUs);
    Visitor visitor(stop, page, candidates_, sizeof candidates_, used_, overflow_);
    const TnfsResult listed = client.listDir(path, visitor);
    if (overflow_) {
        return DirResult::TooLarge;
    }
    switch (listed) {
    case TnfsResult::Ok:
        break;
    case TnfsResult::NotOpened:
        return DirResult::NotFound;
    case TnfsResult::NoResponse:
    case TnfsResult::Cancelled:
        return DirResult::NoResponse;
    case TnfsResult::Malformed:
    case TnfsResult::Rejected:
        return DirResult::Unavailable;
    }
    // STAT each name that may be a folder. A name that went away (NotOpened) or is a file is left out: a file
    // without an image extension is not listed anyway.
    const bool root = std::strcmp(path, "/") == 0;
    for (std::size_t at = 0; at < used_;) {
        const char* name = candidates_ + at;
        const std::size_t length = std::strlen(name);
        at += length + 1;
        if ((root ? 0 : std::strlen(path)) + 1 + length > rb::net_tnfs::kMaxPath) {
            continue;  // TNFS cannot name it: left out (header: known limits)
        }
        char full[DirQuery::kMaxPath + 1 + DirQuery::kMaxName + 1];
        std::memcpy(full, path, root ? 0 : std::strlen(path));
        std::size_t n = root ? 0 : std::strlen(path);
        full[n++] = '/';
        std::memcpy(full + n, name, length + 1);
        const rb::net_tnfs::StatResult st = client.stat(full, &stop);
        if (st.result == TnfsResult::Ok) {
            if (st.isDirectory) {
                page.offer(name, length, true);
            }
        } else if (st.result == TnfsResult::NoResponse || st.result == TnfsResult::Cancelled) {
            return DirResult::NoResponse;
        }
    }
    return DirResult::Ok;
}

}  // namespace rb::menusio
