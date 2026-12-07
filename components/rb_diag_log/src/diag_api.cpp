#include "rb/diag/diag_api.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace rb::diag {

namespace {

constexpr const char* kText = "text/plain; charset=utf-8";
constexpr const char* kHtml = "text/html; charset=utf-8";
constexpr const char* kJson = "application/json";
constexpr std::size_t kHeaderRoom = 72;  // "#next=... oldest=... dropped=... lost=...\n" with 10-digit numbers

bool tokenChar(char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
           c == '~' || c == '-';
}

std::size_t copyText(const char* text, char* out, std::size_t cap) noexcept
{
    if (cap == 0) {
        return 0;
    }
    std::size_t n = std::strlen(text);
    if (n >= cap) {
        n = cap - 1;
    }
    std::memcpy(out, text, n);
    out[n] = '\0';
    return n;
}

}  // namespace

bool isLocalIpv4(uint32_t a) noexcept
{
    return (a >> 24) == 10 || (a >> 24) == 127 || (a >> 20) == ((172u << 4) | 1u) || (a >> 16) == ((192u << 8) | 168u) ||
           (a >> 16) == ((169u << 8) | 254u);
}

bool parseSince(const char* query, uint32_t& since) noexcept
{
    since = 0;
    if (query == nullptr) {
        return true;
    }
    const char* p = query;
    while (*p != '\0') {
        if (std::strncmp(p, "since=", 6) == 0) {
            p += 6;
            uint64_t value = 0;
            std::size_t digits = 0;
            while (*p >= '0' && *p <= '9') {
                value = value * 10 + static_cast<uint64_t>(*p - '0');
                if (++digits > 10 || value > 0xffffffffu) {
                    return false;
                }
                ++p;
            }
            if (digits == 0 || (*p != '\0' && *p != '&')) {
                return false;
            }
            since = static_cast<uint32_t>(value);
            return true;
        }
        p = std::strchr(p, '&');
        if (p == nullptr) {
            break;
        }
        ++p;
    }
    return true;
}

std::size_t formatSummary(const RingStats& r, const StatusInfo& s, char* out, std::size_t cap) noexcept
{
    const int n = std::snprintf(out, cap,
                                "diag web: captura max %" PRIu32 " us en %" PRIu32 " lineas; tarea SIO max %" PRIu32
                                " us en %" PRIu32 " lineas; cerrojo retenido max %" PRIu32 " us, espera max %" PRIu32
                                " us; lineas %" PRIu32 ", descartadas %" PRIu32 ", cortadas %" PRIu32,
                                s.maxCaptureUs, s.captures, s.sioMaxCaptureUs, s.sioCaptures, s.lockHoldMaxUs,
                                s.lockWaitMaxUs, r.nextSeq - 1, r.dropped, r.truncated);
    if (n <= 0 || cap == 0) {
        return 0;
    }
    return static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : cap - 1;
}

DiagApi::Config DiagApi::configure(const char* fileText, std::size_t length) noexcept
{
    std::memset(token_, 0, sizeof token_);
    tokenLength_ = 0;
    failures_ = 0;
    lockedUntilUs_ = 0;
    while (length > 0 && (fileText[length - 1] == '\n' || fileText[length - 1] == '\r')) {
        --length;
    }
    if (length == 0) {
        return Config::NoToken;
    }
    if (length < kMinToken || length > kMaxToken) {
        return Config::BadToken;
    }
    for (std::size_t i = 0; i < length; ++i) {
        if (!tokenChar(fileText[i])) {
            return Config::BadToken;
        }
    }
    std::memcpy(token_, fileText, length);
    tokenLength_ = length;
    return Config::Enabled;
}

// Constant time over kMaxToken bytes: the time does not tell how many leading bytes matched.
bool DiagApi::tokenMatches(const char* token) const noexcept
{
    if (token == nullptr) {
        return false;
    }
    std::size_t length = 0;
    while (length <= kMaxToken && token[length] != '\0') {
        ++length;
    }
    unsigned diff = length == tokenLength_ ? 0u : 1u;
    for (std::size_t i = 0; i < kMaxToken; ++i) {
        const char given = i < length ? token[i] : '\0';
        diff |= static_cast<unsigned>(static_cast<unsigned char>(given) ^ static_cast<unsigned char>(token_[i]));
    }
    return diff == 0;
}

std::size_t DiagApi::formatLogs(uint32_t since, char* out, std::size_t cap) const noexcept
{
    const RingStats stats = ring_.stats();
    const uint32_t first = since == 0 ? 1 : since;
    uint32_t lost = first < stats.oldestSeq ? stats.oldestSeq - first : 0;
    uint32_t seq = first < stats.oldestSeq ? stats.oldestSeq : first;
    std::size_t used = 0;  // lines, written from out + kHeaderRoom, then moved after the header
    if (cap > kHeaderRoom) {
        char* lines = out + kHeaderRoom;
        const std::size_t room = cap - kHeaderRoom - 1;
        LogEntry entry{};
        for (std::size_t served = 0; served < kMaxLinesPerCall;) {
            const LogRing::Read read = ring_.read(seq, entry);
            if (read == LogRing::Read::End) {
                break;
            }
            if (read == LogRing::Read::Gone) {  // overwritten while this call ran
                const uint32_t oldest = ring_.stats().oldestSeq;
                lost += oldest - seq;
                seq = oldest;
                continue;
            }
            char line[LogEntry::kTextMax + 48];
            const int n = std::snprintf(line, sizeof line, "%" PRIu32 "\t%" PRIu64 "\t%c\t%s\n", entry.seq, entry.timeUs,
                                        entry.level, entry.text);
            if (n <= 0 || used + static_cast<std::size_t>(n) > room) {
                break;
            }
            std::memcpy(lines + used, line, static_cast<std::size_t>(n));
            used += static_cast<std::size_t>(n);
            ++seq;
            ++served;
        }
    }
    char header[kHeaderRoom];
    const int h = std::snprintf(header, sizeof header, "#next=%" PRIu32 " oldest=%" PRIu32 " dropped=%" PRIu32
                                                       " lost=%" PRIu32 "\n",
                                seq, stats.oldestSeq, stats.dropped, lost);
    const std::size_t headerLength = h > 0 ? static_cast<std::size_t>(h) : 0;
    if (cap <= kHeaderRoom) {
        return copyText(header, out, cap);
    }
    std::memmove(out + headerLength, out + kHeaderRoom, used);
    std::memcpy(out, header, headerLength);
    out[headerLength + used] = '\0';
    return headerLength + used;
}

std::size_t DiagApi::formatStatus(const StatusInfo& s, char* out, std::size_t cap) const noexcept
{
    char wifi[24] = {};
    const char* from = s.wifi != nullptr ? s.wifi : "";
    for (std::size_t i = 0, o = 0; from[i] != '\0' && o + 1 < sizeof wifi; ++i) {
        const char c = from[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ' ') {
            wifi[o++] = c;
        }
    }
    const RingStats r = ring_.stats();
    const int n = std::snprintf(
        out, cap,
        "{\"ram_only\":true,\"uptime_ms\":%" PRIu64 ",\"heap_free\":%" PRIu32 ",\"heap_min\":%" PRIu32
        ",\"wifi\":\"%s\",\"capacity\":%" PRIu32 ",\"next\":%" PRIu32 ",\"oldest\":%" PRIu32 ",\"dropped\":%" PRIu32
        ",\"truncated\":%" PRIu32 ",\"captures\":%" PRIu32 ",\"max_capture_us\":%" PRIu32 ",\"sio_captures\":%" PRIu32
        ",\"sio_max_capture_us\":%" PRIu32 ",\"lock_hold_max_us\":%" PRIu32 ",\"lock_wait_max_us\":%" PRIu32
        ",\"http_stack_free_min\":%" PRIu32 ",\"requests\":%" PRIu32 ",\"refused\":%" PRIu32 "}",
        s.uptimeUs / 1000u, s.heapFree, s.heapMin, wifi, r.capacity, r.nextSeq, r.oldestSeq, r.dropped, r.truncated,
        s.captures, s.maxCaptureUs, s.sioCaptures, s.sioMaxCaptureUs, s.lockHoldMaxUs, s.lockWaitMaxUs,
        s.httpStackFreeMin, requests_, refused_);
    if (n <= 0 || cap == 0) {
        return 0;
    }
    return static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : cap - 1;
}

DiagApi::Response DiagApi::handle(const Request& request, const StatusInfo& status, char* out, std::size_t cap) noexcept
{
    const auto reply = [&](int code, const char* type, const char* text) {
        return Response{code, type, out, copyText(text, out, cap)};
    };
    if (!enabled()) {
        return reply(503, kText, "diag web apagado\n");
    }
    const char* path = request.path != nullptr ? request.path : "";
    const bool root = std::strcmp(path, "/") == 0;
    const bool page = root || std::strcmp(path, "/logs") == 0;
    const bool logs = std::strcmp(path, "/api/logs") == 0;
    const bool state = std::strcmp(path, "/api/status") == 0;
    const bool panel = std::strcmp(path, "/api/state") == 0;
    const bool dir = std::strcmp(path, "/api/dir") == 0;
    if (!page && !logs && !state && !panel && !dir) {
        return reply(404, kText, "no existe\n");
    }
    if (!request.peerKnown || !isLocalIpv4(request.peerIpv4)) {
        ++refused_;
        return reply(403, kText, "solo red local\n");
    }
    if (page) {
        const char* html = root ? panelPage() : logsPage();
        return Response{200, kHtml, html, std::strlen(html)};
    }
    if (request.nowUs < lockedUntilUs_) {
        ++refused_;
        return reply(429, kText, "bloqueado: demasiados tokens incorrectos\n");
    }
    if (!tokenMatches(request.token)) {
        ++refused_;
        if (++failures_ >= kMaxFailures) {
            failures_ = 0;
            lockedUntilUs_ = request.nowUs + kLockoutUs;
        }
        return reply(401, kText, "token incorrecto\n");
    }
    failures_ = 0;
    if (logs) {
        uint32_t since = 0;
        if (!parseSince(request.query, since)) {
            return reply(400, kText, "since invalido\n");
        }
        ++requests_;
        return Response{200, kText, out, formatLogs(since, out, cap)};
    }
    if (panel) {
        const std::size_t n = request.panel != nullptr && request.redactor != nullptr
                                  ? formatState(*request.panel, *request.redactor, out, cap)
                                  : 0;
        if (n == 0) {  // no state, or it does not fit: never a cut document
            if (cap != 0) {
                out[0] = '\0';
            }
            return Response{503, kJson, out, 0};
        }
        ++requests_;
        return Response{200, kJson, out, n};
    }
    if (dir) {  // no body but on 200: the page tells the cases apart by the code
        const auto empty = [&](int code) {
            if (cap != 0) {
                out[0] = '\0';
            }
            return Response{code, kJson, out, 0};
        };
        if (request.dirWork == nullptr || request.dirSource == nullptr) {
            return empty(503);
        }
        if (request.queryTooLong) {
            return empty(414);
        }
        DirWork& work = *request.dirWork;
        if (!parseDirQuery(request.query, work.query)) {
            return empty(400);
        }
        if (request.redactor != nullptr) {  // a folder the listing would hide is not opened by its path either
            char clean[DirQuery::kMaxPath + 1];
            const std::size_t length = std::strlen(work.query.path);
            if (request.redactor->apply(work.query.path, length, clean, sizeof clean) != length ||
                std::memcmp(clean, work.query.path, length) != 0) {
                return empty(400);
            }
        }
        work.page.reset(work.query, request.tapes, request.redactor);
        switch (request.dirSource->list(work.query.src, work.query.path, work.page)) {
        case DirResult::Ok:
            break;
        case DirResult::NoSource:
        case DirResult::NotFound:
            return empty(404);
        case DirResult::NoResponse:
            return empty(504);
        case DirResult::Unavailable:
            return empty(503);
        case DirResult::TooLarge:
            return empty(507);
        }
        const std::size_t n = formatDir(work.query, work.page, out, cap);
        if (n == 0) {
            return empty(503);
        }
        ++requests_;
        return Response{200, kJson, out, n};
    }
    ++requests_;
    return Response{200, kJson, out, formatStatus(status, out, cap)};
}

}  // namespace rb::diag
