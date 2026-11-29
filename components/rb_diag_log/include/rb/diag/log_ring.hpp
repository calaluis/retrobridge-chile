#pragma once
// diag-web: the log lines of the firmware kept in RAM for the web panel. A fixed array of fixed-size slots:
// push() never allocates and never waits for a reader longer than one slot copy. The oldest line is
// overwritten when the ring is full, and dropped() counts those lines. Nothing here touches a file.

#include <cstddef>
#include <cstdint>

namespace rb::diag {

// The ring's mutual exclusion. The firmware uses a FreeRTOS critical section (a few microseconds per slot);
// the host tests use std::mutex.
class RingLock {
public:
    virtual void lock() noexcept = 0;
    virtual void unlock() noexcept = 0;

protected:
    ~RingLock() = default;
};

struct LogEntry {
    static constexpr std::size_t kTextMax = 113;
    static constexpr char kContinuation = '+';  // the level of a slot that goes on with the previous line
    uint64_t timeUs;  // monotonic, since boot
    uint32_t seq;     // 1, 2, 3, ...
    char level;       // 'E', 'W', 'I', 'D', 'V' or '-'
    uint8_t length;   // bytes of text, without the terminator
    char text[kTextMax + 1];
};
static_assert(sizeof(LogEntry) == 128, "one slot is 128 bytes");

struct RingStats {
    uint32_t capacity;
    uint32_t nextSeq;    // the seq the next push() gets
    uint32_t oldestSeq;  // the oldest seq still kept (== nextSeq when empty)
    uint32_t dropped;    // lines overwritten before anyone could read them
    uint32_t truncated;  // lines cut to kMaxParts slots
};

class LogRing {
public:
    enum class Read { Ok, Gone, End };
    static constexpr std::size_t kMaxParts = 2;  // slots one line may take; beyond that it is cut

    LogRing(LogEntry* slots, std::size_t capacity, RingLock& lock) noexcept;
    LogRing(const LogRing&) = delete;
    LogRing& operator=(const LogRing&) = delete;

    // Copies `text` into the next slots, kTextMax bytes each, at most kMaxParts, in one hold of the lock. The
    // slots after the first carry level kContinuation and the same time. Returns the first seq.
    uint32_t push(uint64_t timeUs, char level, const char* text, std::size_t length) noexcept;

    // Copies line `seq` into `out`: Gone if it was overwritten, End if it does not exist yet.
    Read read(uint32_t seq, LogEntry& out) const noexcept;

    RingStats stats() const noexcept;

private:
    LogEntry* slots_;
    uint32_t capacity_;
    RingLock& lock_;
    uint32_t next_ = 1;
    uint32_t dropped_ = 0;
    uint32_t truncated_ = 0;
};

}  // namespace rb::diag
