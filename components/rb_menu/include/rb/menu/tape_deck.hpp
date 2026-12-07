#pragma once

// The cassette as the menu sees it (spec menu-cinta, plan §3). Every call runs on the
// menu (SIO) thread and returns without waiting: reading a tape happens elsewhere, and
// the menu polls. A tape becomes the one on C: only when poll() says Ready; a tape
// that cannot be read (Invalid, NoMemory) or a cancelled load leaves the deck holding
// the tape it had (AC6).

#include <cstdint>

namespace rb::host {

enum class TapeState : uint8_t {
    Idle,      // no load in progress
    Pending,   // the tape asked for is being read
    Ready,     // the tape asked for is now the one on C:
    Invalid,   // not a tape this cassette can play
    NoMemory,  // no room to hold the tape
    // The cassette did not answer: nobody knows whether it took the tape. C: does not change
    // (review 2 of PR #85).
    Unconfirmed,
};

// control-rebobinado-cas T1: the result of a rewind. Rewound only when the cassette said it rewound
// the tape on C:; the tape on C: never changes with a rewind.
enum class RewindState : uint8_t {
    Idle,     // no rewind in progress, or its result was already handed out
    Pending,  // asked, the cassette has not answered yet
    Rewound,  // the tape on C: is back at its beginning
    NoTape,   // the cassette holds no tape
    MotorOn,  // MOTOR was on when the cassette ran it: the tape plays and stays where it is
    Failed,   // no reply in time, another tape named, or a reply that confirms nothing
};

class TapeDeck {
public:
    TapeDeck(const TapeDeck&) = delete;
    TapeDeck& operator=(const TapeDeck&) = delete;

    // Starts reading the tape `name` (a name of the microSD root). False: busy, nothing started.
    virtual bool mount(const char* name) noexcept = 0;
    // The state of the load mount() started; Idle when none is in progress.
    virtual TapeState poll() noexcept = 0;
    // Drops the load in progress; the tape on C: stays.
    virtual void cancel() noexcept = 0;
    // Takes the tape out of C:.
    virtual void eject() noexcept = 0;
    // True if this package may play a tape (M3a and H4 approved): without them a tape can be
    // put on C: but never plays (AC8).
    virtual bool gatesOpen() const noexcept = 0;
    // Asks for the tape on C: to go back to its beginning, mounted as it is. False: busy (a load,
    // an eject or a rewind in flight, or a result not yet handed out), nothing asked.
    virtual bool rewind() noexcept = 0;
    // The result of the rewind rewind() asked, handed out once; Idle when there is none.
    virtual RewindState pollRewind() noexcept = 0;

protected:
    TapeDeck() = default;
    ~TapeDeck() = default;
};

}  // namespace rb::host
