#pragma once

// TapeProgress (spec menu-cinta, plan §2.4 and requirement 2, T9a.4): "the tape played to its end" crosses
// from the cassette task to the SIO task. The cassette publishes it on every tick from
// CassettePlayer::ended() (last part done AND its outputs empty); the SIO task reads it into
// DataInReadings.tapeEnded for rule 3 ("end of tape and MOTOR off -> disk"). One atomic: no lock, no
// allocation, never blocks either task.

#include <atomic>
#include <cstdint>

namespace rb::host {

class TapeProgress {
public:
    // Cassette task, every tick.
    void publish(bool ended) noexcept { ended_.store(ended, std::memory_order_release); }

    // SIO task.
    bool ended() const noexcept { return ended_.load(std::memory_order_acquire); }

    // panel-control-web E1 (T3): where the tape is, for the web panel only (no rule reads it). Cassette task,
    // every tick; any task reads it. Segment and total share one 32-bit word, so a reader never pairs the
    // segment of one tick with the total of another; each is held at 0xffff. Release/acquire like ended(), so
    // the CI check of cassette_ports.cpp sees the same barrier pattern (check_atomic_calls --expect progress).
    struct Position {
        uint32_t segment;  // from 0: the record that plays, or the next one; total once the tape has ended
        uint32_t total;
    };
    void publishPosition(uint32_t segment, uint32_t total) noexcept
    {
        const uint32_t s = segment < 0xffffu ? segment : 0xffffu;
        const uint32_t t = total < 0xffffu ? total : 0xffffu;
        position_.store((s << 16) | t, std::memory_order_release);
    }
    Position position() const noexcept
    {
        const uint32_t word = position_.load(std::memory_order_acquire);
        return Position{word >> 16, word & 0xffffu};
    }

private:
    std::atomic<bool> ended_{false};
    std::atomic<uint32_t> position_{0};
};

#ifndef ESP_PLATFORM
static_assert(std::atomic<bool>::is_always_lock_free, "TapeProgress must not take a lock");
static_assert(std::atomic<uint32_t>::is_always_lock_free, "TapeProgress must not take a lock");
#endif

}  // namespace rb::host
