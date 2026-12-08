#pragma once

// panel-control-web E2 T4 (plan rev. 3, 2.3-2.4): POST /api/op and GET /api/op. Pure C++17: the firmware
// reads the headers and the body (main/diag_web.cpp) and hands each order to the SIO task through OpSink.
// Two independent tokens: X-RB-Token (read, DiagApi) and X-RB-Write (this class), each compared only with
// its own file, in constant time. The Origin must be exactly "http://" + Host. One web order at a time.

#include <cstddef>
#include <cstdint>

#include "rb/diag/diag_api.hpp"
#include "rb/diag/op_registry.hpp"
#include "rb/diag/redactor.hpp"

namespace rb::diag {

// The operation codes, in the order of rb::host::ControlOp (the firmware checks it at compile time).
enum class OpCode : uint8_t { Menu, Rewind, Mount, Unmount, Tape, Eject };
inline constexpr std::size_t kOpCodes = 6;
// The result codes, in the order of rb::host::ControlResult (checked the same way).
inline constexpr std::size_t kOpResults = 12;

struct OpOrder {
    static constexpr std::size_t kMaxPath = 255;
    uint8_t op = 0;
    uint8_t drive = 0;      // 1-8 for D1-D8, 0 for C: or none
    uint16_t source = 0;    // 1 microSD, 2-8 TNFS; 0 none
    uint16_t pathLength = 0;
    char path[kMaxPath + 1] = {};
};

// The SIO side, as the firmware gives it (the control mailbox).
class OpSink {
public:
    OpSink(const OpSink&) = delete;
    OpSink& operator=(const OpSink&) = delete;
    virtual bool available(uint8_t op) const noexcept = 0;
    // False: the mailbox is full or busy now; nothing was posted.
    virtual bool post(const OpOrder& order, uint32_t& boxTicket) noexcept = 0;
    // True, once, with the final result of `boxTicket`.
    virtual bool result(uint32_t boxTicket, uint8_t& result) noexcept = 0;

protected:
    OpSink() = default;
    ~OpSink() = default;
};

class OpApi {
public:
    static constexpr std::size_t kMaxBody = 1024;  // worst case 835 B (plan 2.4)
    static constexpr uint32_t kMaxFailures = 5;
    static constexpr uint64_t kLockoutUs = 60u * 1000u * 1000u;

    enum class Config { Enabled, NoToken, BadToken, SameAsRead };

    struct Head {
        const char* readToken = nullptr;   // X-RB-Token
        const char* writeToken = nullptr;  // X-RB-Write
        const char* origin = nullptr;
        const char* host = nullptr;
        bool headerTooLong = false;        // a header did not fit the firmware's buffer: refused
        bool peerKnown = false;
        uint32_t peerIpv4 = 0;
        uint64_t nowUs = 0;
        std::size_t contentLength = 0;
    };

    // One order's memory: the firmware takes it from PSRAM and frees it after the answer.
    struct Work {
        char body[kMaxBody + 1] = {};
        OpOrder order;
    };

    using Response = DiagApi::Response;
    using FinishLog = void (*)(uint32_t boot, uint32_t ticket, uint8_t op, uint8_t drive, uint8_t result);

    OpApi(const DiagApi& read, OpRegistry& registry, OpSink& sink) noexcept
        : read_(read), registry_(registry), sink_(sink)
    {
    }
    OpApi(const OpApi&) = delete;
    OpApi& operator=(const OpApi&) = delete;

    // The write token file. Same text as the read token: actions stay off (SameAsRead).
    Config configure(const char* fileText, std::size_t length) noexcept;
    bool enabled() const noexcept { return tokenLength_ != 0; }
    void setRedactor(const Redactor* redactor) noexcept { redactor_ = redactor; }
    void setLog(FinishLog log) noexcept { log_ = log; }

    // Status 0: go on and read the body. Anything else: send it as is (the body is not read).
    Response precheck(const Head& head, char* out, std::size_t cap) noexcept;
    // `work.body` holds `length` bytes of the body. Checks the head again.
    Response post(const Head& head, Work& work, std::size_t length, char* out, std::size_t cap) noexcept;
    // GET /api/op: no query (are actions on?), ?ticket=<boot>.<n> or ?rid=<32 hex>. Read token only.
    Response get(const char* query, const char* readToken, bool peerKnown, uint32_t peerIpv4, uint64_t nowUs,
                 char* out, std::size_t cap) noexcept;
    // The pending order's result, if the SIO task gave it. Every request calls it first.
    void collect(uint32_t nowMs) noexcept;

    static const char* opName(uint8_t op) noexcept;
    static const char* resultName(uint8_t result) noexcept;

private:
    bool writeMatches(const char* token) const noexcept;
    bool lockedOut(uint64_t nowUs) const noexcept { return nowUs < lockedUntilUs_; }
    void fail(uint64_t nowUs) noexcept;
    std::size_t viewJson(const OpRegistry::View& view, char* out, std::size_t cap) const noexcept;

    const DiagApi& read_;
    OpRegistry& registry_;
    OpSink& sink_;
    const Redactor* redactor_ = nullptr;
    FinishLog log_ = nullptr;
    char token_[DiagApi::kMaxToken + 1] = {};
    std::size_t tokenLength_ = 0;
    uint32_t failures_ = 0;
    uint64_t lockedUntilUs_ = 0;
    bool pending_ = false;
    uint32_t pendingTicket_ = 0;
    uint32_t pendingBox_ = 0;
};

}  // namespace rb::diag
