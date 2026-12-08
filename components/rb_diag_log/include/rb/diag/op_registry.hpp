#pragma once
// OpRegistry (panel-control-web E2, plan rev. 3, 2.3): the web's orders, by request id (rid) and ticket.
//
//   - A rid seen again with the same fingerprint gets the same ticket and nothing new runs (idempotent);
//     with another fingerprint it is a conflict (HTTP 422) and nothing runs.
//   - One web order at a time: a new rid while one is pending is Busy (HTTP 409).
//   - A pending order never expires and is never replaced. A finished one is kept kKeepMs, or until a
//     newer order needs its place (the oldest finished goes first); with one pending at a time and
//     kRecords places there is always a place.
//   - A ticket is <boot>.<n>: `boot` is chosen at power-on, `n` grows from 1. A ticket of another boot is
//     never found.
//
// Pure, no allocation (ADR-011). Not thread-safe: only the HTTP task uses it. Operation, drive and result
// are the caller's codes (rb::host::ControlOp / ControlResult), kept as bytes so rb_diag_log does not
// depend on rb_menu.
#include <cstddef>
#include <cstdint>

namespace rb::diag {

class OpRegistry {
public:
    static constexpr std::size_t kRecords = 8;
    static constexpr std::size_t kRidBytes = 16;  // 128 bits, sent as 32 hex digits
    static constexpr uint32_t kKeepMs = 120000;   // a finished order is kept 2 min

    enum class Admit : uint8_t {
        New,       // recorded: post it to the SIO task under `ticket`
        Same,      // this rid with the same data: `ticket` is its ticket, nothing new to post
        Conflict,  // this rid with other data: nothing runs (422)
        Busy,      // another order is pending: nothing runs (409)
    };
    enum class State : uint8_t {
        Unknown,  // never seen, another boot, or finished more than kKeepMs ago
        Pending,
        Done,     // `result` holds the final result
    };
    struct View {
        State state = State::Unknown;
        uint8_t op = 0;
        uint8_t drive = 0;
        uint8_t result = 0;
        uint32_t ticket = 0;
    };

    explicit OpRegistry(uint32_t boot) noexcept : boot_(boot) {}
    OpRegistry(const OpRegistry&) = delete;
    OpRegistry& operator=(const OpRegistry&) = delete;

    uint32_t boot() const noexcept { return boot_; }

    Admit admit(const uint8_t (&rid)[kRidBytes], uint64_t fingerprint, uint8_t op, uint8_t drive, uint32_t nowMs,
                uint32_t& ticket) noexcept;
    // The pending order `ticket` was not posted (the mailbox was full): forget it, as if never asked.
    void withdraw(uint32_t ticket) noexcept;
    // The SIO task's final result for `ticket`.
    void finish(uint32_t ticket, uint8_t result, uint32_t nowMs) noexcept;
    View byTicket(uint32_t boot, uint32_t ticket, uint32_t nowMs) noexcept;
    View byRid(const uint8_t (&rid)[kRidBytes], uint32_t nowMs) noexcept;
    // The ticket of the pending order, 0 when none.
    uint32_t pending() const noexcept;

private:
    struct Record {
        bool used = false;
        bool done = false;
        uint8_t rid[kRidBytes] = {};
        uint64_t fingerprint = 0;
        uint32_t ticket = 0;
        uint8_t op = 0;
        uint8_t drive = 0;
        uint8_t result = 0;
        uint32_t finishedMs = 0;
    };
    // Milliseconds since `thenMs`; a `thenMs` ahead of `nowMs` (two clock reads) counts as 0, not as ~49 days.
    static uint32_t age(uint32_t nowMs, uint32_t thenMs) noexcept
    {
        const uint32_t d = nowMs - thenMs;
        return d > 0x80000000u ? 0 : d;
    }
    // Frees the finished records older than kKeepMs.
    void expire(uint32_t nowMs) noexcept;
    View view(const Record* record) const noexcept;

    Record records_[kRecords] = {};
    uint32_t boot_;
    uint32_t next_ = 1;
};

}  // namespace rb::diag
