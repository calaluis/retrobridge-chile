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
        bool fsk = false;      // panel-cinta-fsk: an FSK run plays at `segment`
        uint32_t percent = 0;  // its share handed to the output, 0..100
        uint32_t atMs = 0;     // panel-cinta-tiempo: time played
        uint32_t lenMs = 0;    // the tape's length (0: none)
    };
    // panel-cinta-tiempo: display only; the length changes only with the tape, so the two words may come from
    // two ticks without harm.
    void publishTime(uint32_t atMs, uint32_t lenMs) noexcept
    {
        at_.store(atMs, std::memory_order_release);
        len_.store(lenMs, std::memory_order_release);
    }
    // panel-cinta-fsk: `run` is the FSK run's percent (above 100: 100), or 0xff for none. It goes in a second word
    // with its segment, and is read only with the same segment: never the percent of one segment on another.
    void publishPosition(uint32_t segment, uint32_t total, uint32_t run = 0xff) noexcept
    {
        const uint32_t s = segment < 0xffffu ? segment : 0xffffu;
        const uint32_t t = total < 0xffffu ? total : 0xffffu;
        const uint32_t r = run == 0xffu ? 0xffu : (run < 100u ? run : 100u);
        run_.store((s << 8) | r, std::memory_order_release);
        position_.store((s << 16) | t, std::memory_order_release);
    }
    Position position() const noexcept
    {
        const uint32_t word = position_.load(std::memory_order_acquire);
        const uint32_t run = run_.load(std::memory_order_acquire);
        Position p{word >> 16, word & 0xffffu};
        p.fsk = (run >> 8) == p.segment && (run & 0xffu) != 0xffu;
        p.percent = p.fsk ? (run & 0xffu) : 0;
        p.atMs = at_.load(std::memory_order_acquire);
        p.lenMs = len_.load(std::memory_order_acquire);
        return p;
    }

private:
    std::atomic<bool> ended_{false};
    std::atomic<uint32_t> position_{0};
    std::atomic<uint32_t> run_{0xff};
    std::atomic<uint32_t> at_{0};
    std::atomic<uint32_t> len_{0};
};

#ifndef ESP_PLATFORM
static_assert(std::atomic<bool>::is_always_lock_free, "TapeProgress must not take a lock");
static_assert(std::atomic<uint32_t>::is_always_lock_free, "TapeProgress must not take a lock");
#endif

}  // namespace rb::host
