#include "rb/diag/log_ring.hpp"

#include <cstring>

namespace rb::diag {

namespace {

// Holds the ring's lock for one scope; every hold copies at most one slot.
class Hold {
public:
    explicit Hold(RingLock& lock) noexcept : lock_(lock) { lock_.lock(); }
    ~Hold() { lock_.unlock(); }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;

private:
    RingLock& lock_;
};

}  // namespace

LogRing::LogRing(LogEntry* slots, std::size_t capacity, RingLock& lock) noexcept
    : slots_(slots), capacity_(static_cast<uint32_t>(capacity)), lock_(lock)
{
}

uint32_t LogRing::push(uint64_t timeUs, char level, const char* text, std::size_t length) noexcept
{
    constexpr std::size_t kMax = LogEntry::kTextMax * kMaxParts;
    const bool cut = length > kMax;
    std::size_t left = cut ? kMax : length;
    Hold hold(lock_);
    const uint32_t first = next_;
    do {
        const std::size_t kept = left > LogEntry::kTextMax ? LogEntry::kTextMax : left;
        const uint32_t seq = next_++;
        LogEntry& slot = slots_[seq % capacity_];
        slot.timeUs = timeUs;
        slot.seq = seq;
        slot.level = seq == first ? level : LogEntry::kContinuation;
        slot.length = static_cast<uint8_t>(kept);
        std::memcpy(slot.text, text, kept);
        slot.text[kept] = '\0';
        if (seq > capacity_) {
            ++dropped_;  // the slot held line seq - capacity, never to be read again
        }
        text += kept;
        left -= kept;
    } while (left > 0);
    if (cut) {
        ++truncated_;
    }
    return first;
}

LogRing::Read LogRing::read(uint32_t seq, LogEntry& out) const noexcept
{
    Hold hold(lock_);
    if (seq >= next_) {
        return Read::End;
    }
    const uint32_t oldest = next_ > capacity_ ? next_ - capacity_ : 1;
    if (seq < oldest) {
        return Read::Gone;
    }
    out = slots_[seq % capacity_];
    return Read::Ok;
}

RingStats LogRing::stats() const noexcept
{
    Hold hold(lock_);
    const uint32_t oldest = next_ > capacity_ ? next_ - capacity_ : 1;
    return RingStats{capacity_, next_, oldest, dropped_, truncated_};
}

}  // namespace rb::diag
