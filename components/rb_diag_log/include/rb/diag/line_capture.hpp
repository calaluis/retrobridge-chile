#pragma once
// diag-web: the body of the esp_log vprintf hook. capture() formats one esp_log call on the caller's stack,
// strips the level prefix, redacts it and pushes it to the ring. No allocation, no file, no network: it is
// safe in the SIO task. The hook then hands the same call to the console, unchanged.

#include <atomic>
#include <cstdarg>
#include <cstddef>
#include <cstdint>

#include "rb/diag/log_ring.hpp"
#include "rb/diag/redactor.hpp"

namespace rb::diag {

class LineCapture {
public:
    static constexpr std::size_t kFormatBuffer = 192;  // on the caller's stack, with the cleaned copy

    using Clock = uint64_t (*)();  // monotonic microseconds

    LineCapture(LogRing& ring, const Redactor& redactor, Clock clock) noexcept
        : ring_(ring), redactor_(redactor), clock_(clock)
    {
    }

    // One esp_log call. `args` is consumed (pass a va_copy).
    void capture(const char* format, va_list args) noexcept;

    uint32_t captures() const noexcept { return captures_.load(std::memory_order_relaxed); }
    uint32_t maxCaptureUs() const noexcept { return maxUs_.load(std::memory_order_relaxed); }

private:
    LogRing& ring_;
    const Redactor& redactor_;
    Clock clock_;
    // Diagnostics only: plain 32-bit loads and release stores (no read-modify-write, so no libatomic on Xtensa;
    // tools/ci/check_atomic_calls.py --expect capture). Two
    // tasks logging at the same instant may lose one count or one maximum; the ring itself is exact.
    std::atomic<uint32_t> captures_{0};
    std::atomic<uint32_t> maxUs_{0};
};

}  // namespace rb::diag
