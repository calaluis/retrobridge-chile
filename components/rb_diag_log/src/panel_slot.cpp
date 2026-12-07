#include "rb/diag/panel_slot.hpp"

#include <cstring>

namespace rb::diag {

namespace {

constexpr std::size_t chunk(std::size_t word) noexcept
{
    return sizeof(PanelState) - word * 4 < 4 ? sizeof(PanelState) - word * 4 : 4;
}

}  // namespace

void PanelSlot::begin() noexcept
{
    const uint32_t s = seq_.load(std::memory_order_relaxed);
    seq_.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
}

void PanelSlot::write(const PanelState& state) noexcept
{
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&state);
    for (std::size_t i = 0; i < kWords; ++i) {
        uint32_t w = 0;
        std::memcpy(&w, bytes + i * 4, chunk(i));
        words_[i].store(w, std::memory_order_relaxed);
    }
}

void PanelSlot::end() noexcept
{
    const uint32_t s = seq_.load(std::memory_order_relaxed) + 1;
    seq_.store(s != 0 ? s : 2, std::memory_order_release);  // after the wrap, skip 0 ("never published")
}

bool PanelSlot::holds(const PanelState& state) const noexcept
{
    if (seq_.load(std::memory_order_relaxed) == 0) {
        return false;
    }
    const unsigned char* bytes = reinterpret_cast<const unsigned char*>(&state);
    for (std::size_t i = 0; i < kWords; ++i) {
        uint32_t w = 0;
        std::memcpy(&w, bytes + i * 4, chunk(i));
        if (words_[i].load(std::memory_order_relaxed) != w) {
            return false;
        }
    }
    return true;
}

bool PanelSlot::read(PanelState& out, Yield yield, void (*afterCopy)(void*), void* context) const noexcept
{
    unsigned char* bytes = reinterpret_cast<unsigned char*>(&out);
    for (unsigned attempt = 0; attempt < kReadAttempts; ++attempt) {
        if (attempt != 0 && yield != nullptr) {
            yield();
        }
        const uint32_t s1 = seq_.load(std::memory_order_acquire);
        if (s1 == 0) {
            return false;  // never published
        }
        if ((s1 & 1u) != 0) {
            continue;  // a write in progress
        }
        for (std::size_t i = 0; i < kWords; ++i) {
            const uint32_t w = words_[i].load(std::memory_order_relaxed);
            std::memcpy(bytes + i * 4, &w, chunk(i));
        }
        if (afterCopy != nullptr) {
            afterCopy(context);
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq_.load(std::memory_order_relaxed) == s1) {
            return true;
        }
    }
    return false;
}

}  // namespace rb::diag
