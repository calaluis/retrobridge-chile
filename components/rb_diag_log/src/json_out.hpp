#pragma once
// Internal to rb_diag_log: appends JSON to a fixed buffer; once anything does not fit, every later append is
// refused, unless the caller rewinds to a mark taken before (a list that keeps only the items that fit).

#include <cstddef>
#include <cstdio>

namespace rb::diag::detail {

class JsonOut {
public:
    JsonOut(char* out, std::size_t cap) noexcept : out_(out), cap_(cap) {}

    void raw(const char* text) noexcept
    {
        for (std::size_t i = 0; text[i] != '\0'; ++i) {
            put(text[i]);
        }
    }
    void number(unsigned value) noexcept
    {
        char digits[12];
        std::snprintf(digits, sizeof digits, "%u", value);
        raw(digits);
    }
    void boolean(bool value) noexcept { raw(value ? "true" : "false"); }

    // A JSON string of `n` bytes: '"' and '\' escaped; '<', '>', '&' and '\'' as \u00XX, so no name is markup
    // even on a page that mishandles it (the pages use textContent); control bytes and bytes above 0x7e as '?'.
    void escaped(const char* text, std::size_t n) noexcept
    {
        put('"');
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            if (c == '"' || c == '\\') {
                put('\\');
                put(static_cast<char>(c));
            } else if (c == '<' || c == '>' || c == '&' || c == '\'') {
                static constexpr char kHex[] = "0123456789abcdef";
                raw("\\u00");
                put(kHex[c >> 4]);
                put(kHex[c & 0xf]);
            } else {
                put((c < 0x20 || c > 0x7e) ? '?' : static_cast<char>(c));
            }
        }
        put('"');
    }

    bool failed() const noexcept { return failed_; }
    std::size_t mark() const noexcept { return used_; }
    void rewind(std::size_t mark) noexcept
    {
        used_ = mark;
        failed_ = false;
    }
    // Reserves `bytes` at the end (for a closing part written after a list); 0 releases it.
    void reserve(std::size_t bytes) noexcept { reserved_ = bytes; }

    std::size_t finish() noexcept
    {
        if (failed_ || used_ >= cap_) {
            if (cap_ != 0) {
                out_[0] = '\0';
            }
            return 0;
        }
        out_[used_] = '\0';
        return used_;
    }

private:
    void put(char c) noexcept
    {
        if (failed_ || used_ + 1 + reserved_ >= cap_) {  // keep one byte for the terminator
            failed_ = true;
            return;
        }
        out_[used_++] = c;
    }

    char* out_;
    std::size_t cap_;
    std::size_t used_ = 0;
    std::size_t reserved_ = 0;
    bool failed_ = false;
};

}  // namespace rb::diag::detail
