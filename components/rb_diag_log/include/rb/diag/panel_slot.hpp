#pragma once
// panel-control-web E1: PanelSlot carries the PanelState from the SIO task (one writer) to the HTTP task
// (the reader) without a lock (plan panel-control-web-e1 §2).
//
// A seqlock whose payload is atomic too: the state travels as 32-bit words held in std::atomic<uint32_t>, so
// every access, the reader's included, is atomic and C++ sees no data race even when the reader copies words
// of two different states. Such a copy is detected by the sequence and thrown away.
//
//   writer: seq = s+1 (relaxed); release fence; words (relaxed); seq = s+2 (release)
//   reader: s1 = seq (acquire), odd -> retry; words (relaxed); acquire fence; s2 = seq (relaxed); s1 == s2
//
// The writer never waits, locks, allocates or turns interrupts off: ~180 relaxed stores. The reader tries at
// most kReadAttempts times, calling `yield` between attempts, then gives up (the route answers 503).
// Only 32-bit atomics: the CI checks the ESP32 object for __atomic_* calls (check_atomic_calls --expect panel).

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "rb/diag/panel_state.hpp"

namespace rb::diag {

class PanelSlot {
public:
    static constexpr unsigned kReadAttempts = 4;
    static constexpr std::size_t kWords = (sizeof(PanelState) + 3) / 4;
    using Yield = void (*)();

    // The writer: the SIO task only. publish() = begin(), write(), end(); the parts are public for the tests
    // of a write in progress.
    void publish(const PanelState& state) noexcept
    {
        begin();
        write(state);
        end();
    }
    void begin() noexcept;
    void write(const PanelState& state) noexcept;
    void end() noexcept;
    // The writer only: true when the last publish was exactly `state` (false before any). Relaxed loads of
    // the writer's own stores: the SIO task skips a publish that would change nothing.
    bool holds(const PanelState& state) const noexcept;

    // The reader: false before the first publish or after kReadAttempts torn or in-progress reads; `out` is
    // then not a state to use. `afterCopy` (tests only) runs between the copy and the sequence check.
    bool read(PanelState& out, Yield yield = nullptr, void (*afterCopy)(void*) = nullptr,
              void* context = nullptr) const noexcept;

private:
    static_assert(std::is_trivially_copyable<PanelState>::value, "PanelState travels as raw words");

    std::atomic<uint32_t> seq_{0};  // 0: never published; odd: a write in progress; never 0 again
    std::atomic<uint32_t> words_[kWords] = {};
};

}  // namespace rb::diag
