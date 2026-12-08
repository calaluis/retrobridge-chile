#pragma once
// diag-web: the read-only HTTP API of the log panel, without sockets. The firmware's HTTP server passes each
// request here and sends back what handle() wrote. Three paths, all GET, none with side effects:
//   /                        the control panel (HTML); no token needed, local network only
//   /logs                    the log viewer (HTML); no token needed, local network only
//   /api/logs?since=N        the lines from seq N (text), token in the X-RB-Token header
//   /api/status              counters and state (JSON), token in the X-RB-Token header
//   /api/state               the panel state (JSON, panel-control-web E1), token in the X-RB-Token header
//   /api/dir?src=&path=&after=  one page of a folder (JSON, E1 revision 4), token in the X-RB-Token header
// The service is off unless /sd/retrobridge-diag.txt holds a token (16..64 bytes of A-Z a-z 0-9 . _ ~ -).
// Only private IPv4 peers are served. After kMaxFailures wrong tokens, every API call is refused for
// kLockoutUs.

#include <cstddef>
#include <cstdint>

#include "rb/diag/dir_listing.hpp"
#include "rb/diag/log_ring.hpp"
#include "rb/diag/panel_state.hpp"
#include "rb/diag/redactor.hpp"

namespace rb::diag {

// 10/8, 172.16/12, 192.168/16, 169.254/16 and 127/8; `address` in host byte order.
bool isLocalIpv4(uint32_t address) noexcept;

// "since=N" anywhere in a query string ("a=b&since=12"). An empty or missing query gives 0.
// False for a malformed number.
bool parseSince(const char* query, uint32_t& since) noexcept;

// What the firmware knows besides the ring; strings are static or owned by the caller.
struct StatusInfo {
    uint64_t uptimeUs;
    uint32_t heapFree;
    uint32_t heapMin;
    const char* wifi;
    uint32_t captures;         // lines that went through the capture hook
    uint32_t maxCaptureUs;     // the longest capture (format, redact and copy), wall time, any task
    uint32_t sioCaptures;      // the same, for the SIO task alone
    uint32_t sioMaxCaptureUs;
    uint32_t lockHoldMaxUs;    // the longest hold of the ring's critical section
    uint32_t lockWaitMaxUs;    // the longest wait to enter it
    // Plan E1 section 3: the HTTP server task's stack never used so far (uxTaskGetStackHighWaterMark, bytes),
    // read on that task before each answer; 0 until the first request.
    uint32_t httpStackFreeMin = 0;
};

// One log line with every measure, for the periodic summary: the exported text keeps the evidence.
std::size_t formatSummary(const RingStats& ring, const StatusInfo& status, char* out, std::size_t cap) noexcept;

class DiagApi {
public:
    static constexpr std::size_t kMinToken = 16;
    static constexpr std::size_t kMaxToken = 64;
    static constexpr uint32_t kMaxFailures = 5;
    static constexpr uint64_t kLockoutUs = 60u * 1000u * 1000u;
    static constexpr std::size_t kMaxLinesPerCall = 32;

    enum class Config { Enabled, NoToken, BadToken };

    struct Request {
        const char* path;      // without the query
        const char* query;     // may be null
        const char* token;     // the X-RB-Token header, may be null
        bool peerKnown;
        uint32_t peerIpv4;     // host byte order
        uint64_t nowUs;
        // Read only for /api/state, after the same checks as /api/status. Either null: 503, empty body
        // (no state read yet, or the seqlock gave up).
        const PanelState* panel = nullptr;
        const Redactor* redactor = nullptr;  // /api/state, and /api/dir (names it would change are not listed)
        // Used only for /api/dir, after the token check: the folder is read only then. Either null: 503.
        DirSource* dirSource = nullptr;
        DirWork* dirWork = nullptr;
        bool tapes = false;  // the package has a tape: .cas is listed
        bool queryTooLong = false;  // the query did not fit the firmware's buffer: 414 after the token check
    };

    struct Response {
        int status;            // 200, 400, 401, 403, 404, 414, 429, 503, 504 or 507
        const char* type;      // the Content-Type
        const char* body;      // `out`, or the static page for /logs
        std::size_t length;    // bytes of body
    };

    explicit DiagApi(const LogRing& ring) noexcept : ring_(ring) {}

    // The text of retrobridge-diag.txt: one line, an optional CR/LF. Anything else leaves the API off.
    Config configure(const char* fileText, std::size_t length) noexcept;
    bool enabled() const noexcept { return tokenLength_ != 0; }
    // E2 T4: the read token, for /api/op (constant time). Never a way to learn it.
    bool readTokenMatches(const char* token) const noexcept { return tokenMatches(token); }
    // E2 T4 (review): one lockout for every token check, /api/op included: 5 failures in a row, 60 s.
    bool lockedOut(uint64_t nowUs) const noexcept { return nowUs < lockedUntilUs_; }
    void noteFailure(uint64_t nowUs) noexcept
    {
        if (++failures_ >= kMaxFailures) {
            failures_ = 0;
            lockedUntilUs_ = nowUs + kLockoutUs;
        }
    }
    void noteSuccess() noexcept { failures_ = 0; }
    // N2 H4: the write token's failures count apart: a good read token never clears them. Five lock both.
    void noteWriteFailure(uint64_t nowUs) noexcept
    {
        if (++writeFailures_ >= kMaxFailures) {
            writeFailures_ = 0;
            lockedUntilUs_ = nowUs + kLockoutUs;
        }
    }
    void noteWriteSuccess() noexcept { writeFailures_ = 0; }

    // `status` is read only for /api/status. `out` gets every body but the page (terminated when cap allows).
    Response handle(const Request& request, const StatusInfo& status, char* out, std::size_t cap) noexcept;

    uint32_t requests() const noexcept { return requests_; }
    uint32_t refused() const noexcept { return refused_; }

private:
    bool tokenMatches(const char* token) const noexcept;
    std::size_t formatLogs(uint32_t since, char* out, std::size_t cap) const noexcept;
    std::size_t formatStatus(const StatusInfo& status, char* out, std::size_t cap) const noexcept;

    const LogRing& ring_;
    char token_[kMaxToken + 1] = {};
    std::size_t tokenLength_ = 0;
    uint32_t failures_ = 0;
    uint32_t writeFailures_ = 0;
    uint64_t lockedUntilUs_ = 0;
    uint32_t requests_ = 0;
    uint32_t refused_ = 0;
};

// The pages (panel-control-web E1, T3b): one shell, the owner's mockup. The log viewer polls /api/logs and
// /api/status; the control panel at "/" polls /api/state. Static, in flash; no token needed to load them.
const char* logsPage() noexcept;
const char* panelPage() noexcept;

}  // namespace rb::diag
