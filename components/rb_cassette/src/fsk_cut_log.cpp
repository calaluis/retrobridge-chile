#include "rb/cassette/fsk_cut_log.hpp"

namespace rb::cassette {

const char* fskCutCauseName(FskCutCause cause) noexcept
{
    switch (cause) {
    case FskCutCause::Dry:
        return "dry";
    case FskCutCause::Output:
        return "output";
    case FskCutCause::Loader:
        return "loader";
    case FskCutCause::Motor:
        return "motor";
    case FskCutCause::Switch:
        return "switch";
    }
    return "?";
}

// The slot is filled before the count that publishes it (release); the reader loads the count (acquire)
// before the slot. All plain 32-bit loads and stores: no read-modify-write, no lock.
void FskCutLog::record(const FskCutEvent& event) noexcept
{
    const uint32_t n = written_.load(std::memory_order_relaxed);
    std::atomic<uint32_t>* slot = slots_[n % kSlots];
    slot[0].store(event.number, std::memory_order_relaxed);
    slot[1].store(event.timeMs, std::memory_order_relaxed);
    slot[2].store(event.segment, std::memory_order_relaxed);
    slot[3].store(event.offset, std::memory_order_relaxed);
    slot[4].store(event.valuesPrepared, std::memory_order_relaxed);
    slot[5].store(event.runValues, std::memory_order_relaxed);
    slot[6].store(static_cast<uint32_t>(event.cause), std::memory_order_relaxed);
    written_.store(n + 1, std::memory_order_release);
}

void FskCutLog::discard() noexcept
{
    read_ = written_.load(std::memory_order_acquire);
}

bool FskCutLog::take(FskCutEvent& out, uint32_t& lost) noexcept
{
    for (;;) {
        const uint32_t written = written_.load(std::memory_order_acquire);
        if (written - read_ > kSize) {
            lost += written - read_ - kSize;  // overwritten before they were read
            read_ = written - kSize;
        }
        if (read_ == written) {
            return false;
        }
        const std::atomic<uint32_t>* slot = slots_[read_ % kSlots];
        FskCutEvent copy;
        copy.number = slot[0].load(std::memory_order_relaxed);
        copy.timeMs = slot[1].load(std::memory_order_relaxed);
        copy.segment = slot[2].load(std::memory_order_relaxed);
        copy.offset = slot[3].load(std::memory_order_relaxed);
        copy.valuesPrepared = slot[4].load(std::memory_order_relaxed);
        copy.runValues = slot[5].load(std::memory_order_relaxed);
        copy.cause = static_cast<FskCutCause>(slot[6].load(std::memory_order_relaxed));
        std::atomic_thread_fence(std::memory_order_acquire);
        // The writer fills slot read_ % kSlots again only for event read_ + kSlots, once it has published
        // read_ + kSlots events before it (written - read_ > kSize). Seen after the copy: not trusted.
        if (written_.load(std::memory_order_relaxed) - read_ > kSize) {
            ++lost;
            ++read_;
            continue;
        }
        ++read_;
        out = copy;
        return true;
    }
}

}  // namespace rb::cassette
