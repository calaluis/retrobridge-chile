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
    static constexpr std::size_t kFormatBuffer = 256;  // on the caller's stack, with the cleaned copy

    using Clock = uint64_t (*)();  // monotonic microseconds

    LineCapture(LogRing& ring, const Redactor& redactor, Clock clock) noexcept
        : ring_(ring), redactor_(redactor), clock_(clock)
    {
    }

    // One esp_log call. `args` is consumed (pass a va_copy). `sioTask`: the caller is the SIO task, whose
    // captures are also counted and timed apart (its priority means no other task inflates its time).
    void capture(const char* format, va_list args, bool sioTask) noexcept;

    uint32_t captures() const noexcept { return captures_.load(std::memory_order_relaxed); }
    uint32_t maxCaptureUs() const noexcept { return maxUs_.load(std::memory_order_relaxed); }
    uint32_t sioCaptures() const noexcept { return sioCaptures_.load(std::memory_order_relaxed); }
    uint32_t sioMaxCaptureUs() const noexcept { return sioMaxUs_.load(std::memory_order_relaxed); }
    // N2 (diagnostic): the first kSlowestText bytes of the slowest SIO line, already redacted (as /logs shows
    // it). Written by the SIO task only; a reader racing a new maximum may see a mixed text, never a secret.
    static constexpr std::size_t kSlowestText = 40;
    const char* sioSlowestText() const noexcept { return sioSlowest_; }
    // N2 (diagnostic): the boot sets the SIO maximum (first capture, cold); zeroed once after it, the next
    // maximum is the one of idle, browsing and web orders. A race with the SIO task may lose that one value.
    void resetSioMax() noexcept { sioMaxUs_.store(0, std::memory_order_release); }

private:
    LogRing& ring_;
    const Redactor& redactor_;
    Clock clock_;
    // Diagnostics only: plain 32-bit loads and release stores (no read-modify-write, so no libatomic on Xtensa;
    // tools/ci/check_atomic_calls.py --expect capture). Two
    // tasks logging at the same instant may lose one count or one maximum; the ring itself is exact.
    std::atomic<uint32_t> captures_{0};
    std::atomic<uint32_t> maxUs_{0};
    std::atomic<uint32_t> sioCaptures_{0};  // the SIO task only: a single writer
    std::atomic<uint32_t> sioMaxUs_{0};
    char sioSlowest_[kSlowestText + 1] = {};
};

}  // namespace rb::diag
