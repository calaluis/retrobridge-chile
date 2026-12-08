#include "rb/diag/line_capture.hpp"

#include <cstdio>
#include <cstring>

namespace rb::diag {

void LineCapture::capture(const char* format, va_list args, bool sioTask) noexcept
{
    const uint64_t began = clock_();
    char raw[kFormatBuffer];
    const int formatted = std::vsnprintf(raw, sizeof raw, format, args);
    if (formatted <= 0) {
        return;
    }
    const bool cut = static_cast<std::size_t>(formatted) >= sizeof raw;
    const std::size_t length = cut ? sizeof raw - 1 : static_cast<std::size_t>(formatted);
    char level = '-';
    const std::size_t at = parseLevel(raw, length, level);
    char clean[LogEntry::kTextMax * LogRing::kMaxParts + 2];  // one byte over the slots: the ring counts a cut line
    const std::size_t kept = redactor_.apply(raw + at, length - at, clean, sizeof clean, cut);
    ring_.push(began, level, clean, kept);
    captures_.store(captures_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    const uint64_t took = clock_() - began;
    const uint32_t us = took > 0xffffffffu ? 0xffffffffu : static_cast<uint32_t>(took);
    if (us > maxUs_.load(std::memory_order_relaxed)) {
        maxUs_.store(us, std::memory_order_release);
    }
    if (sioTask) {
        sioCaptures_.store(sioCaptures_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
        if (us > sioMaxUs_.load(std::memory_order_relaxed)) {
            sioMaxUs_.store(us, std::memory_order_release);
            const std::size_t n = kept < kSlowestText ? kept : kSlowestText;
            std::memcpy(sioSlowest_, clean, n);
            sioSlowest_[n] = '\0';
        }
    }
}

}  // namespace rb::diag
