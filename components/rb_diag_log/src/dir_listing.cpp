#include "rb/diag/dir_listing.hpp"

#include <cstring>

#include "json_out.hpp"

namespace rb::diag {

namespace {

bool printable(char c) noexcept
{
    const unsigned char u = static_cast<unsigned char>(c);
    return u >= 0x20 && u <= 0x7e;
}

char lower(char c) noexcept { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool endsWith(const char* name, std::size_t length, const char* ext) noexcept
{
    const std::size_t n = std::strlen(ext);
    if (length <= n) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (lower(name[length - n + i]) != ext[i]) {
            return false;
        }
    }
    return true;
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

// Decodes value[0..length) into out (cap bytes, terminated). False on a bad escape, a NUL or no room.
bool decode(const char* value, std::size_t length, char* out, std::size_t cap, std::size_t& n) noexcept
{
    n = 0;
    for (std::size_t i = 0; i < length; ++i) {
        char c = value[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= length) {
                return false;
            }
            const int hi = hexValue(value[i + 1]);
            const int lo = hexValue(value[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            c = static_cast<char>(hi * 16 + lo);
            i += 2;
        }
        if (c == '\0' || n + 1 >= cap) {
            return false;
        }
        out[n++] = c;
    }
    out[n] = '\0';
    return true;
}

}  // namespace

// "/" or "/A/B" (a trailing '/' already dropped): every component non-empty, printable, without '\', and not
// starting with '.' (so no "." or ".."). N2 H3: /api/op checks its paths with it too.
bool validPath(const char* path, std::size_t length) noexcept
{
    if (length == 0 || path[0] != '/') {
        return false;
    }
    if (length == 1) {
        return true;
    }
    bool start = true;
    for (std::size_t i = 1; i < length; ++i) {
        const char c = path[i];
        if (c == '/') {
            if (start) {
                return false;  // "//"
            }
            start = true;
            continue;
        }
        if (!printable(c) || c == '\\' || (start && c == '.')) {
            return false;
        }
        start = false;
    }
    return !start;
}

bool listableName(const char* name, std::size_t length, bool dir, bool tapes) noexcept
{
    if (length == 0 || length > DirQuery::kMaxName || name[0] == '.') {
        return false;
    }
    for (std::size_t i = 0; i < length; ++i) {
        if (!printable(name[i]) || name[i] == '/' || name[i] == '\\') {
            return false;
        }
    }
    if (dir) {
        return true;
    }
    return endsWith(name, length, ".atr") || endsWith(name, length, ".xex") ||
           (tapes && endsWith(name, length, ".cas"));
}

bool parseDirQuery(const char* query, DirQuery& out) noexcept
{
    out = DirQuery{};
    out.path[0] = '/';
    if (query == nullptr) {
        return false;  // src is required
    }
    bool seenSrc = false;
    bool seenPath = false;
    bool seenAfter = false;
    const char* p = query;
    while (*p != '\0') {
        const char* end = std::strchr(p, '&');
        const std::size_t length = end != nullptr ? static_cast<std::size_t>(end - p) : std::strlen(p);
        const char* eq = static_cast<const char*>(std::memchr(p, '=', length));
        if (eq != nullptr) {
            const std::size_t keyLength = static_cast<std::size_t>(eq - p);
            const char* value = eq + 1;
            const std::size_t valueLength = length - keyLength - 1;
            if (keyLength == 3 && std::strncmp(p, "src", 3) == 0) {
                if (seenSrc || valueLength != 1 || value[0] < '1' || value[0] > '0' + static_cast<int>(DirQuery::kMaxSource)) {
                    return false;
                }
                seenSrc = true;
                out.src = static_cast<unsigned>(value[0] - '0');
            } else if (keyLength == 4 && std::strncmp(p, "path", 4) == 0) {
                std::size_t n = 0;
                if (seenPath || !decode(value, valueLength, out.path, sizeof out.path, n)) {
                    return false;
                }
                seenPath = true;
                if (n > 1 && out.path[n - 1] == '/') {
                    out.path[--n] = '\0';
                }
                if (!validPath(out.path, n)) {
                    return false;
                }
            } else if (keyLength == 5 && std::strncmp(p, "after", 5) == 0) {
                char cursor[DirQuery::kMaxName + 3] = {};
                std::size_t n = 0;
                if (seenAfter || !decode(value, valueLength, cursor, sizeof cursor, n) || n < 3 || cursor[1] != ':' ||
                    (cursor[0] != 'd' && cursor[0] != 'f')) {
                    return false;
                }
                seenAfter = true;
                out.hasAfter = true;
                out.afterDir = cursor[0] == 'd';
                if (!listableName(cursor + 2, n - 2, out.afterDir, true)) {
                    return false;
                }
                std::memcpy(out.after, cursor + 2, n - 2);
                out.after[n - 2] = '\0';
            }
        }
        if (end == nullptr) {
            break;
        }
        p = end + 1;
    }
    return seenSrc;
}

int compareEntries(const char* a, bool aDir, const char* b, bool bDir) noexcept
{
    if (aDir != bDir) {
        return aDir ? -1 : 1;
    }
    for (std::size_t i = 0;; ++i) {
        const char x = lower(a[i]);
        const char y = lower(b[i]);
        if (x != y) {
            return static_cast<unsigned char>(x) < static_cast<unsigned char>(y) ? -1 : 1;
        }
        if (x == '\0') {
            break;
        }
    }
    const int raw = std::strcmp(a, b);
    return raw < 0 ? -1 : (raw > 0 ? 1 : 0);
}

void DirPage::reset(const DirQuery& query, bool tapes, const Redactor* redactor) noexcept
{
    count_ = 0;
    total_ = 0;
    later_ = 0;
    tapes_ = tapes;
    redactor_ = redactor;
    hasAfter_ = query.hasAfter;
    afterDir_ = query.afterDir;
    std::memcpy(after_, query.after, sizeof after_);
}

bool DirPage::afterCursor(const char* name, bool dir) const noexcept
{
    return !hasAfter_ || compareEntries(name, dir, after_, afterDir_) > 0;
}

void DirPage::offer(const char* name, std::size_t length, bool dir) noexcept
{
    if (name == nullptr || !listableName(name, length, dir, tapes_)) {
        return;
    }
    char copy[DirQuery::kMaxName + 1];
    std::memcpy(copy, name, length);
    copy[length] = '\0';
    if (redactor_ != nullptr) {
        char clean[DirQuery::kMaxName + 1];
        const std::size_t n = redactor_->apply(copy, length, clean, sizeof clean);
        if (n != length || std::memcmp(clean, copy, length) != 0) {
            return;  // the redactor would change it: not listed
        }
    }
    ++total_;
    if (!afterCursor(copy, dir)) {
        return;
    }
    ++later_;
    std::size_t at = count_;
    while (at > 0 && compareEntries(copy, dir, entries_[at - 1].name, entries_[at - 1].dir) < 0) {
        --at;
    }
    if (at >= kPageEntries) {
        return;  // after every kept entry, and the page is full
    }
    const std::size_t last = count_ < kPageEntries ? count_ : kPageEntries - 1;
    for (std::size_t i = last; i > at; --i) {
        entries_[i] = entries_[i - 1];
    }
    std::memcpy(entries_[at].name, copy, length + 1);
    entries_[at].dir = dir;
    if (count_ < kPageEntries) {
        ++count_;
    }
}

std::size_t formatDir(const DirQuery& query, const DirPage& page, char* out, std::size_t cap) noexcept
{
    detail::JsonOut o(out, cap);
    o.raw("{\"src\":");
    o.number(query.src);
    o.raw(",\"path\":");
    o.escaped(query.path, std::strlen(query.path));
    o.raw(",\"entries\":[");
    if (o.failed()) {
        return o.finish();
    }
    o.reserve(sizeof "],\"total\":4294967295,\"more\":false}");
    std::size_t emitted = 0;
    for (std::size_t i = 0; i < page.count(); ++i) {
        const std::size_t mark = o.mark();
        o.raw(i == 0 ? "{\"name\":" : ",{\"name\":");
        o.escaped(page.entry(i).name, std::strlen(page.entry(i).name));
        o.raw(",\"dir\":");
        o.boolean(page.entry(i).dir);
        o.raw("}");
        if (o.failed()) {
            o.rewind(mark);
            break;
        }
        ++emitted;
    }
    o.reserve(0);
    if (emitted == 0 && page.count() != 0) {
        return 0;  // not even one entry fits: never a page that cannot advance
    }
    o.raw("],\"total\":");
    o.number(page.total());
    o.raw(",\"more\":");
    o.boolean(page.more() || emitted < page.count());
    o.raw("}");
    return o.finish();
}

}  // namespace rb::diag
