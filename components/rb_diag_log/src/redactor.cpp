#include "rb/diag/redactor.hpp"

#include <cstring>

namespace rb::diag {

namespace {

constexpr char kHidden[] = "<oculto>";
constexpr char kMac[] = "xx:xx:xx:xx:xx:xx";
constexpr char kIp[] = "x.x.x.x";

bool isDigit(char c) noexcept { return c >= '0' && c <= '9'; }
bool isHex(char c) noexcept { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isWord(char c) noexcept { return isHex(c) || (c >= 'g' && c <= 'z') || (c >= 'G' && c <= 'Z') || c == '_'; }

// An ANSI escape "ESC [ ... final" from `at`: its length, or 0.
std::size_t ansiLength(const char* in, std::size_t length, std::size_t at) noexcept
{
    if (in[at] != '\x1b' || at + 1 >= length || in[at + 1] != '[') {
        return 0;
    }
    std::size_t i = at + 2;
    while (i < length && !(in[i] >= '@' && in[i] <= '~')) {
        ++i;
    }
    return i < length ? i - at + 1 : length - at;
}

// Six hex pairs split by ':' or '-' at `at`, not inside a longer word.
bool macAt(const char* in, std::size_t length, std::size_t at) noexcept
{
    if (at + 17 > length || (at > 0 && isWord(in[at - 1])) || (at + 17 < length && isWord(in[at + 17]))) {
        return false;
    }
    const char sep = in[at + 2];
    if (sep != ':' && sep != '-') {
        return false;
    }
    for (std::size_t g = 0; g < 6; ++g) {
        const std::size_t p = at + g * 3;
        if (!isHex(in[p]) || !isHex(in[p + 1]) || (g < 5 && in[p + 2] != sep)) {
            return false;
        }
    }
    return true;
}

// Four dotted groups of 1..3 digits at `at`, not inside a longer number: its length, or 0.
std::size_t ipv4At(const char* in, std::size_t length, std::size_t at) noexcept
{
    if (at > 0 && (isDigit(in[at - 1]) || in[at - 1] == '.')) {
        return 0;
    }
    std::size_t i = at;
    for (int g = 0; g < 4; ++g) {
        std::size_t digits = 0;
        while (i < length && isDigit(in[i]) && digits < 4) {
            ++i;
            ++digits;
        }
        if (digits == 0 || digits > 3) {
            return 0;
        }
        if (g < 3) {
            if (i >= length || in[i] != '.') {
                return 0;
            }
            ++i;
        }
    }
    if (i < length && (isDigit(in[i]) || (in[i] == '.' && i + 1 < length && isDigit(in[i + 1])))) {
        return 0;
    }
    return i - at;
}

class Writer {
public:
    Writer(char* out, std::size_t cap) noexcept : out_(out), cap_(cap) {}
    void put(char c) noexcept
    {
        if (n_ + 1 < cap_) {
            out_[n_++] = c;
        }
    }
    void put(const char* s) noexcept
    {
        while (*s != '\0') {
            put(*s++);
        }
    }
    std::size_t finish() noexcept
    {
        if (cap_ != 0) {
            out_[n_] = '\0';
        }
        return n_;
    }

private:
    char* out_;
    std::size_t cap_;
    std::size_t n_ = 0;
};

}  // namespace

std::size_t parseLevel(const char* line, std::size_t length, char& level) noexcept
{
    level = '-';
    std::size_t i = 0;
    while (i < length) {
        const std::size_t skip = ansiLength(line, length, i);
        if (skip == 0) {
            break;
        }
        i += skip;
    }
    if (i + 3 >= length || std::strchr("EWIDV", line[i]) == nullptr || line[i + 1] != ' ' || line[i + 2] != '(') {
        return 0;
    }
    std::size_t j = i + 3;
    while (j < length && isDigit(line[j])) {
        ++j;
    }
    if (j == i + 3 || j + 1 >= length || line[j] != ')' || line[j + 1] != ' ') {
        return 0;
    }
    level = line[i];
    return j + 2;
}

bool Redactor::addSecret(const char* secret, std::size_t length) noexcept
{
    if (secret == nullptr || length == 0 || length > kMaxSecret) {
        return false;
    }
    const uint32_t n = count_.load(std::memory_order_relaxed);  // the only writer
    for (uint32_t k = 0; k < n; ++k) {
        if (lengths_[k] == length && std::memcmp(secrets_[k], secret, length) == 0) {
            return true;
        }
    }
    if (n >= kMaxSecrets) {
        return false;
    }
    std::memcpy(secrets_[n], secret, length);
    lengths_[n] = length;
    count_.store(n + 1, std::memory_order_release);
    return true;
}

std::size_t Redactor::apply(const char* in, std::size_t length, char* out, std::size_t cap,
                            bool inputCut) const noexcept
{
    Writer w(out, cap);
    while (length > 0 && (in[length - 1] == '\n' || in[length - 1] == '\r')) {
        --length;
    }
    const uint32_t secrets = count_.load(std::memory_order_acquire);
    std::size_t i = 0;
    while (i < length) {
        const std::size_t skip = ansiLength(in, length, i);
        if (skip != 0) {
            i += skip;
            continue;
        }
        bool hidden = false;
        for (uint32_t k = 0; k < secrets && !hidden; ++k) {
            const std::size_t len = lengths_[k];
            const std::size_t left = length - i;
            if ((left >= len && std::memcmp(in + i, secrets_[k], len) == 0) ||
                (inputCut && left < len && std::memcmp(in + i, secrets_[k], left) == 0)) {
                w.put(kHidden);
                i += left >= len ? len : left;
                hidden = true;
            }
        }
        if (hidden) {
            continue;
        }
        if (macAt(in, length, i)) {
            w.put(kMac);
            i += 17;
            continue;
        }
        const std::size_t ip = ipv4At(in, length, i);
        if (ip != 0) {
            w.put(kIp);
            i += ip;
            continue;
        }
        const char c = in[i++];
        w.put((static_cast<unsigned char>(c) < 0x20 || c == 0x7f) ? ' ' : c);
    }
    return w.finish();
}

}  // namespace rb::diag
