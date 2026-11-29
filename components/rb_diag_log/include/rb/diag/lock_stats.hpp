#pragma once
// diag-web (review PR #129, H1): the longest hold of the ring's critical section and the longest wait to enter
// it. The lock records them while it holds the section, so writers never race each other; the HTTP and summary
// tasks read them without the lock. Both are std::atomic<uint32_t> with plain 32-bit accesses only (release
// store, acquire load): no read-modify-write, so no libatomic and no lock on Xtensa
// (tools/ci/check_atomic_calls.py --expect lockstats).

#include <atomic>
#include <cstdint>

namespace rb::diag {

class LockStats {
public:
    // With the lock held: one writer at a time.
    void recordHold(uint32_t cycles) noexcept;
    void recordWait(uint32_t us) noexcept;

    // From any task.
    uint32_t holdMaxCycles() const noexcept;
    uint32_t waitMaxUs() const noexcept;

private:
    std::atomic<uint32_t> holdMax_{0};
    std::atomic<uint32_t> waitMax_{0};
};

}  // namespace rb::diag
