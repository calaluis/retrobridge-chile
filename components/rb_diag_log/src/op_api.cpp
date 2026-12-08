#include "rb/diag/op_api.hpp"

#include <cstdio>
#include <cstring>

#include "rb/diag/dir_listing.hpp"

namespace rb::diag {

namespace {

constexpr const char* kText = "text/plain; charset=utf-8";
constexpr const char* kJson = "application/json";

constexpr const char* kOpNames[kOpCodes] = {"menu", "rewind", "mount", "unmount", "tape", "eject"};
constexpr const char* kResultNames[kOpResults] = {"idle",        "pending",   "done",        "no_tape",
                                                  "tape_in_use", "busy",      "unavailable", "failed",
                                                  "not_found",   "refused",   "atari_busy",  "atari_unknown"};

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

int hexValue(char c) noexcept
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// x-www-form-urlencoded value -> bytes. False: a bad escape, or more than `cap` bytes (`tooLong` set).
bool decode(const char* in, std::size_t length, char* out, std::size_t cap, std::size_t& written,
            bool& tooLong) noexcept
{
    written = 0;
    tooLong = false;
    for (std::size_t i = 0; i < length; ++i) {
        char c = in[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= length) {
                return false;
            }
            const int high = hexValue(in[i + 1]);
            const int low = hexValue(in[i + 2]);
            if (high < 0 || low < 0) {
                return false;
            }
            c = static_cast<char>(high * 16 + low);
            i += 2;
        }
        if (written >= cap) {
            tooLong = true;
            return false;
        }
        out[written++] = c;
    }
    return true;
}

bool parseNumber(const char* text, std::size_t length, uint32_t max, uint32_t& value) noexcept
{
    if (length == 0 || length > 10) {
        return false;
    }
    uint64_t v = 0;
    for (std::size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
        v = v * 10 + static_cast<uint64_t>(text[i] - '0');
    }
    if (v > max) {
        return false;
    }
    value = static_cast<uint32_t>(v);
    return true;
}

bool parseRid(const char* text, std::size_t length, uint8_t (&rid)[OpRegistry::kRidBytes]) noexcept
{
    if (length != OpRegistry::kRidBytes * 2) {
        return false;
    }
    for (std::size_t i = 0; i < OpRegistry::kRidBytes; ++i) {
        const int high = hexValue(text[2 * i]);
        const int low = hexValue(text[2 * i + 1]);
        if (high < 0 || low < 0) {
            return false;
        }
        rid[i] = static_cast<uint8_t>(high * 16 + low);
    }
    return true;
}

uint64_t fingerprintOf(const OpOrder& order) noexcept
{
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&](uint8_t byte) {
        h ^= byte;
        h *= 1099511628211ull;
    };
    mix(order.op);
    mix(order.drive);
    mix(static_cast<uint8_t>(order.source));
    mix(static_cast<uint8_t>(order.source >> 8));
    mix(static_cast<uint8_t>(order.pathLength));
    mix(static_cast<uint8_t>(order.pathLength >> 8));
    for (std::size_t i = 0; i < order.pathLength && i < OpOrder::kMaxPath; ++i) {
        mix(static_cast<uint8_t>(order.path[i]));
    }
    return h;
}

// "a.b.c.d" or "a.b.c.d:port", digits only: a rebound name (attacker.example) is never the panel's Host.
bool ipv4Host(const char* host) noexcept
{
    int dots = 0;
    int digits = 0;
    const char* p = host;
    for (; *p != '\0' && *p != ':'; ++p) {
        if (*p == '.') {
            if (digits == 0) {
                return false;
            }
            ++dots;
            digits = 0;
        } else if (*p >= '0' && *p <= '9' && digits < 3) {
            ++digits;
        } else {
            return false;
        }
    }
    if (dots != 3 || digits == 0) {
        return false;
    }
    if (*p == ':') {
        ++p;
        int port = 0;
        for (; *p >= '0' && *p <= '9' && port < 6; ++p) {
            ++port;
        }
        return port > 0 && *p == '\0';
    }
    return true;
}

bool needsPath(uint8_t op) noexcept
{
    return op == static_cast<uint8_t>(OpCode::Mount) || op == static_cast<uint8_t>(OpCode::Tape);
}

}  // namespace

const char* OpApi::opName(uint8_t op) noexcept { return op < kOpCodes ? kOpNames[op] : "?"; }
const char* OpApi::resultName(uint8_t result) noexcept { return result < kOpResults ? kResultNames[result] : "?"; }

OpApi::Config OpApi::configure(const char* fileText, std::size_t length) noexcept
{
    std::memset(token_, 0, sizeof token_);
    tokenLength_ = 0;
    while (length > 0 && (fileText[length - 1] == '\n' || fileText[length - 1] == '\r')) {
        --length;
    }
    if (length == 0) {
        return Config::NoToken;
    }
    if (length < DiagApi::kMinToken || length > DiagApi::kMaxToken) {
        return Config::BadToken;
    }
    for (std::size_t i = 0; i < length; ++i) {
        if (!tokenChar(fileText[i])) {
            return Config::BadToken;
        }
    }
    char text[DiagApi::kMaxToken + 1] = {};
    std::memcpy(text, fileText, length);
    const bool same = read_.readTokenMatches(text);
    std::memset(text, 0, sizeof text);
    if (same) {
        return Config::SameAsRead;  // one token would serve for both: actions stay off
    }
    std::memcpy(token_, fileText, length);
    tokenLength_ = length;
    return Config::Enabled;
}

bool OpApi::writeMatches(const char* token) const noexcept
{
    if (token == nullptr || tokenLength_ == 0) {
        return false;
    }
    std::size_t length = 0;
    while (length <= DiagApi::kMaxToken && token[length] != '\0') {
        ++length;
    }
    unsigned diff = length == tokenLength_ ? 0u : 1u;
    for (std::size_t i = 0; i < DiagApi::kMaxToken; ++i) {
        const char given = i < length ? token[i] : '\0';
        diff |= static_cast<unsigned>(static_cast<unsigned char>(given) ^ static_cast<unsigned char>(token_[i]));
    }
    return diff == 0;
}

void OpApi::collect(uint32_t nowMs) noexcept
{
    if (!pending_) {
        return;
    }
    uint8_t result = 0;
    if (!sink_.result(pendingBox_, result)) {
        return;
    }
    pending_ = false;
    registry_.finish(pendingTicket_, result, nowMs);
    if (log_ != nullptr) {
        const OpRegistry::View view = registry_.byTicket(registry_.boot(), pendingTicket_, nowMs);
        log_(registry_.boot(), pendingTicket_, view.op, view.drive, result);
    }
}

OpApi::Response OpApi::precheck(const Head& head, char* out, std::size_t cap) noexcept
{
    const auto reply = [&](int code, const char* text) { return Response{code, kText, out, copyText(text, out, cap)}; };
    if (!read_.enabled()) {
        return reply(503, "diag web apagado\n");
    }
    if (!enabled()) {
        return reply(403, "acciones apagadas: sin token de escritura valido\n");
    }
    if (!head.peerKnown || !isLocalIpv4(head.peerIpv4)) {
        return reply(403, "solo red local\n");
    }
    if (head.contentLength > kMaxBody) {
        return reply(413, "cuerpo demasiado grande\n");  // before anything else: the firmware closes, never drains
    }
    if (read_.lockedOut(head.nowUs)) {
        return reply(429, "bloqueado: demasiados tokens incorrectos\n");
    }
    const bool readOk = read_.readTokenMatches(head.readToken);  // both always compared: same time
    const bool writeOk = writeMatches(head.writeToken);
    if (!readOk) {
        read_.noteFailure(head.nowUs);
        return reply(403, "token incorrecto\n");
    }
    if (!writeOk) {
        read_.noteWriteFailure(head.nowUs);  // N2 H4: counted apart; a good read never clears it
        return reply(403, "token incorrecto\n");
    }
    read_.noteSuccess();
    read_.noteWriteSuccess();
    // CSRF: Origin exactly "http://" + Host, Host an IPv4 address. Absent, "null" or another: refused.
    bool originOk = !head.headerTooLong && head.origin != nullptr && head.host != nullptr && ipv4Host(head.host);
    if (originOk) {
        const std::size_t hostLength = std::strlen(head.host);
        originOk = std::strlen(head.origin) == 7 + hostLength && std::strncmp(head.origin, "http://", 7) == 0 &&
                   std::memcmp(head.origin + 7, head.host, hostLength) == 0;
    }
    if (!originOk) {
        return reply(403, "origen no permitido\n");
    }
    return Response{0, kText, out, 0};
}

OpApi::Response OpApi::post(const Head& head, Work& work, std::size_t length, char* out, std::size_t cap) noexcept
{
    const Response checked = precheck(head, out, cap);
    if (checked.status != 0) {
        return checked;
    }
    const auto reply = [&](int code, const char* text) { return Response{code, kText, out, copyText(text, out, cap)}; };
    if (length > kMaxBody) {
        return reply(413, "cuerpo demasiado grande\n");
    }
    work.body[length] = '\0';
    work.order = OpOrder{};
    OpOrder& order = work.order;
    uint8_t rid[OpRegistry::kRidBytes] = {};
    bool hasRid = false;
    bool hasOp = false;
    bool hasDrive = false;
    bool hasSource = false;
    bool hasPath = false;
    std::size_t at = 0;
    while (at < length) {
        std::size_t end = at;
        while (end < length && work.body[end] != '&') {
            ++end;
        }
        std::size_t eq = at;
        while (eq < end && work.body[eq] != '=') {
            ++eq;
        }
        if (eq == end) {
            return reply(400, "campo sin valor\n");
        }
        const char* key = work.body + at;
        const std::size_t keyLength = eq - at;
        const char* value = work.body + eq + 1;
        const std::size_t valueLength = end - eq - 1;
        const auto is = [&](const char* name) {
            return keyLength == std::strlen(name) && std::memcmp(key, name, keyLength) == 0;
        };
        if (is("path")) {
            if (hasPath) {
                return reply(400, "campo repetido\n");
            }
            hasPath = true;
            std::size_t written = 0;
            bool tooLong = false;
            if (!decode(value, valueLength, order.path, OpOrder::kMaxPath, written, tooLong)) {
                return reply(tooLong ? 414 : 400, tooLong ? "ruta demasiado larga\n" : "ruta invalida\n");
            }
            order.path[written] = '\0';
            order.pathLength = static_cast<uint16_t>(written);
        } else {
            char small[40];
            std::size_t written = 0;
            bool tooLong = false;
            if (!decode(value, valueLength, small, sizeof small - 1, written, tooLong)) {
                return reply(400, "valor invalido\n");
            }
            small[written] = '\0';
            if (std::strlen(small) != written) {
                return reply(400, "valor invalido\n");  // an inner NUL: op=menu%00x is not menu
            }
            uint32_t number = 0;
            if (is("rid")) {
                if (hasRid || !parseRid(small, written, rid)) {
                    return reply(400, "rid invalido\n");
                }
                hasRid = true;
            } else if (is("op")) {
                if (hasOp) {
                    return reply(400, "campo repetido\n");
                }
                for (std::size_t i = 0; i < kOpCodes; ++i) {
                    if (std::strcmp(small, kOpNames[i]) == 0) {
                        order.op = static_cast<uint8_t>(i);
                        hasOp = true;
                    }
                }
                if (!hasOp) {
                    return reply(400, "operacion desconocida\n");
                }
            } else if (is("drive")) {
                if (hasDrive || !parseNumber(small, written, 8, number)) {
                    return reply(400, "unidad invalida\n");
                }
                order.drive = static_cast<uint8_t>(number);
                hasDrive = true;
            } else if (is("src")) {
                if (hasSource || !parseNumber(small, written, 8, number) || number == 0) {
                    return reply(400, "fuente invalida\n");
                }
                order.source = static_cast<uint16_t>(number);
                hasSource = true;
            } else {
                return reply(400, "campo desconocido\n");
            }
        }
        at = end + 1;
    }
    if (!hasRid || !hasOp) {
        return reply(400, "faltan rid u op\n");
    }
    const auto op = static_cast<OpCode>(order.op);
    if (needsPath(order.op)) {
        if (!hasSource || !hasPath || order.pathLength == 0 || order.path[0] != '/') {
            return reply(400, "faltan fuente o ruta\n");
        }
        if (order.pathLength < 2 || !validPath(order.path, order.pathLength)) {  // N2 H3: /api/dir's rule
            return reply(400, "ruta invalida\n");
        }
        if (redactor_ != nullptr) {  // a name the listing would hide is not opened by its path either
            char clean[OpOrder::kMaxPath + 1];
            if (redactor_->apply(order.path, order.pathLength, clean, sizeof clean) != order.pathLength ||
                std::memcmp(clean, order.path, order.pathLength) != 0) {
                return reply(400, "ruta invalida\n");
            }
        }
    } else if (hasSource || hasPath) {
        return reply(400, "esta operacion no lleva fuente ni ruta\n");
    }
    const bool driveOk = op == OpCode::Mount     ? order.drive >= 1
                         : op == OpCode::Unmount ? order.drive >= 2
                                                 : !hasDrive || order.drive == 0;
    if (!driveOk) {
        return reply(400, "unidad invalida\n");
    }
    if (!sink_.available(order.op)) {
        return reply(503, "no disponible en este paquete\n");
    }
    const uint32_t nowMs = static_cast<uint32_t>(head.nowUs / 1000u);
    collect(nowMs);
    uint32_t ticket = 0;
    switch (registry_.admit(rid, fingerprintOf(order), order.op, order.drive, nowMs, ticket)) {
    case OpRegistry::Admit::Conflict:
        return reply(422, "rid ya usado con otros datos\n");
    case OpRegistry::Admit::Busy:
        return reply(409, "otra orden en curso\n");
    case OpRegistry::Admit::New: {
        uint32_t box = 0;
        if (!sink_.post(order, box)) {
            registry_.withdraw(ticket);
            return reply(503, "cola ocupada\n");
        }
        pending_ = true;
        pendingTicket_ = ticket;
        pendingBox_ = box;
        break;
    }
    case OpRegistry::Admit::Same:
    default:
        break;
    }
    const int n = std::snprintf(out, cap, "{\"ticket\":\"%lu.%lu\"}", static_cast<unsigned long>(registry_.boot()),
                                static_cast<unsigned long>(ticket));
    return Response{202, kJson, out, n > 0 && static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : 0};
}

std::size_t OpApi::viewJson(const OpRegistry::View& view, char* out, std::size_t cap) const noexcept
{
    const bool done = view.state == OpRegistry::State::Done;
    const int n = std::snprintf(out, cap, "{\"ticket\":\"%lu.%lu\",\"state\":\"%s\",\"op\":\"%s\",\"drive\":%u%s%s%s}",
                                static_cast<unsigned long>(registry_.boot()), static_cast<unsigned long>(view.ticket),
                                done ? "done" : "pending", opName(view.op), static_cast<unsigned>(view.drive),
                                done ? ",\"result\":\"" : "", done ? resultName(view.result) : "", done ? "\"" : "");
    return n > 0 && static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : 0;
}

OpApi::Response OpApi::get(const char* query, const char* readToken, bool peerKnown, uint32_t peerIpv4,
                           uint64_t nowUs, char* out, std::size_t cap) noexcept
{
    const auto reply = [&](int code, const char* type, const char* text) {
        return Response{code, type, out, copyText(text, out, cap)};
    };
    if (!read_.enabled()) {
        return reply(503, kText, "diag web apagado\n");
    }
    if (!peerKnown || !isLocalIpv4(peerIpv4)) {
        return reply(403, kText, "solo red local\n");
    }
    if (read_.lockedOut(nowUs)) {
        return reply(429, kText, "bloqueado: demasiados tokens incorrectos\n");
    }
    if (!read_.readTokenMatches(readToken)) {
        read_.noteFailure(nowUs);
        return reply(401, kText, "token incorrecto\n");
    }
    read_.noteSuccess();
    const uint32_t nowMs = static_cast<uint32_t>(nowUs / 1000u);
    collect(nowMs);
    if (query == nullptr || query[0] == '\0') {
        const int n = std::snprintf(out, cap, "{\"actions\":%s,\"tape\":%s}", enabled() ? "true" : "false",
                                    sink_.available(static_cast<uint8_t>(OpCode::Tape)) ? "true" : "false");
        return Response{200, kJson, out, n > 0 && static_cast<std::size_t>(n) < cap ? static_cast<std::size_t>(n) : 0};
    }
    OpRegistry::View view;
    const std::size_t length = std::strlen(query);
    if (length > 7 && std::strncmp(query, "ticket=", 7) == 0) {
        const char* text = query + 7;
        const char* dot = std::strchr(text, '.');
        uint32_t boot = 0;
        uint32_t ticket = 0;
        if (dot == nullptr || !parseNumber(text, static_cast<std::size_t>(dot - text), 0xFFFFFFFFu, boot) ||
            !parseNumber(dot + 1, std::strlen(dot + 1), 0xFFFFFFFFu, ticket)) {
            return reply(400, kText, "ticket invalido\n");
        }
        view = registry_.byTicket(boot, ticket, nowMs);
    } else if (length > 4 && std::strncmp(query, "rid=", 4) == 0) {
        uint8_t rid[OpRegistry::kRidBytes] = {};
        if (!parseRid(query + 4, length - 4, rid)) {
            return reply(400, kText, "rid invalido\n");
        }
        view = registry_.byRid(rid, nowMs);
    } else {
        return reply(400, kText, "consulta invalida\n");
    }
    if (view.state == OpRegistry::State::Unknown) {
        return reply(404, kJson, "{\"state\":\"unknown\"}");
    }
    const std::size_t n = viewJson(view, out, cap);
    return Response{n != 0 ? 200 : 503, kJson, out, n};
}

}  // namespace rb::diag
