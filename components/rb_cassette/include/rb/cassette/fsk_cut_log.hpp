#pragma once

// FskCutLog (issue #126, diagnosis only): the FSK runs the player cut and plays again from their gap,
// one event per replay, with its cause. Written for RetroBridge.
//
// - One writer (the task that runs CassettePlayer::tick, the cassette loop on the ESP32) and one reader
//   (one single task: on the ESP32, `cas cuts` on that same loop, only with the tape stopped; it may be
//   another task, so the log stays safe across two).
// - Fixed size, no allocation, no lock: 32-bit atomic loads and stores only (tools/ci/check_atomic_calls.py).
// - A reader that falls kSize events behind loses the oldest ones and is told how many.
// - It only observes: recording an event changes nothing in what the tape plays.

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace rb::cassette {

enum class FskCutCause : uint8_t {
    Dry,     // a real-time output went idle before the whole run was pushed (the player fell behind)
    Output,  // the output cut the run itself: WaveOut::cuts() moved (the RMT ran dry, or could not play)
    Loader,  // the loader failed after the signal had started
    Motor,   // MOTOR dropped with the signal started
    Switch,  // the outputs changed with the signal started (menu-cinta T9a.3)
};
constexpr std::size_t kFskCutCauses = 5;

const char* fskCutCauseName(FskCutCause cause) noexcept;

struct FskCutEvent {
    uint32_t number = 0;        // 1 for the first cut since the tape was loaded
    uint32_t timeMs = 0;        // the player's clock (esp_timer on the ESP32), in ms
    uint32_t segment = 0;       // the run's segment, from 0
    uint32_t offset = 0;        // the run's first value in the file
    // Run values the player had prepared for the FSK output when the run was cut. Counted a whole piece at
    // a time, when the piece is handed to the encoder and before it is sent: not what reached DATA IN, nor
    // what the Atari read.
    uint32_t valuesPrepared = 0;
    uint32_t runValues = 0;     // values in the whole run
    FskCutCause cause = FskCutCause::Dry;
};

class FskCutLog {
public:
    static constexpr uint32_t kSize = 16;

    // Writer only.
    void record(const FskCutEvent& event) noexcept;
    // Reader only. False when there is nothing new. Keeps the newest kSize events; `lost` grows by the
    // older ones overwritten before they could be read.
    bool take(FskCutEvent& out, uint32_t& lost) noexcept;
    // Reader only. Drops every event recorded so far, unread; the next take() sees only newer ones.
    void discard() noexcept;

private:
    static constexpr std::size_t kFields = 7;
    // One slot more than kept: the slot the writer fills next is never one the reader may be copying.
    static constexpr uint32_t kSlots = kSize + 1;
    std::atomic<uint32_t> slots_[kSlots][kFields] = {};
    std::atomic<uint32_t> written_{0};  // events recorded, published last (release)
    uint32_t read_ = 0;                 // reader's own
};

}  // namespace rb::cassette
