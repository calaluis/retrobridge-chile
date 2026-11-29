#include "rb/diag/lock_stats.hpp"

namespace rb::diag {

// Writers are serialised by the caller's lock, so load-compare-store loses no maximum. Written out in each
// function, so check_atomic_calls finds the release store in recordHold and recordWait themselves.
void LockStats::recordHold(uint32_t cycles) noexcept
{
    if (cycles > holdMax_.load(std::memory_order_relaxed)) {
        holdMax_.store(cycles, std::memory_order_release);
    }
}

void LockStats::recordWait(uint32_t us) noexcept
{
    if (us > waitMax_.load(std::memory_order_relaxed)) {
        waitMax_.store(us, std::memory_order_release);
    }
}

uint32_t LockStats::holdMaxCycles() const noexcept { return holdMax_.load(std::memory_order_acquire); }
uint32_t LockStats::waitMaxUs() const noexcept { return waitMax_.load(std::memory_order_acquire); }

}  // namespace rb::diag
