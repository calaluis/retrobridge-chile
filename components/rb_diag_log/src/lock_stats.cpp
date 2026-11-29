#include "rb/diag/lock_stats.hpp"

namespace rb::diag {

namespace {

// Writers are serialised by the caller's lock, so load-compare-store loses no maximum.
void raise(std::atomic<uint32_t>& max, uint32_t value) noexcept
{
    if (value > max.load(std::memory_order_relaxed)) {
        max.store(value, std::memory_order_release);
    }
}

}  // namespace

void LockStats::recordHold(uint32_t cycles) noexcept { raise(holdMax_, cycles); }
void LockStats::recordWait(uint32_t us) noexcept { raise(waitMax_, us); }
uint32_t LockStats::holdMaxCycles() const noexcept { return holdMax_.load(std::memory_order_acquire); }
uint32_t LockStats::waitMaxUs() const noexcept { return waitMax_.load(std::memory_order_acquire); }

}  // namespace rb::diag
