#include "rb/diag/panel_state.hpp"

#include <cinttypes>
#include <cstdio>
#include <cstring>

#include "rb/diag/redactor.hpp"

namespace rb::diag {

namespace {

// Appends to a fixed buffer; once anything does not fit, every later append is refused.
class Out {
public:
    Out(char* out, std::size_t cap) noexcept : out_(out), cap_(cap) {}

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

    // A JSON string from at most `max` bytes of `text`: redacted like a log line, at most `max` - 1 bytes
    // after redaction, then only printable ASCII. A name that filled its field was cut upstream, so a secret
    // may start in its last bytes: the redactor is told (inputCut). '"' and '\' are escaped; '<', '>', '&'
    // and '\'' go out as \u00XX, so no name is markup even on a page that mishandles it (the page uses
    // textContent). Bytes above 0x7e become '?'.
    void string(const Redactor& redactor, const char* text, std::size_t max) noexcept
    {
        std::size_t length = 0;
        while (length < max && text[length] != '\0') {
            ++length;
        }
        char clean[PanelState::kName] = {};
        const std::size_t cap = max < sizeof clean ? max : sizeof clean;
        const std::size_t n = redactor.apply(text, length, clean, cap, length + 1 >= max);
        put('"');
        for (std::size_t i = 0; i < n; ++i) {
            const unsigned char c = static_cast<unsigned char>(clean[i]);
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
        if (failed_ || used_ + 1 >= cap_) {  // keep one byte for the terminator
            failed_ = true;
            return;
        }
        out_[used_++] = c;
    }

    char* out_;
    std::size_t cap_;
    std::size_t used_ = 0;
    bool failed_ = false;
};

}  // namespace

std::size_t formatState(const PanelState& s, const Redactor& redactor, char* out, std::size_t cap) noexcept
{
    Out o(out, cap);
    o.raw("{\"package\":");
    o.string(redactor, s.package, sizeof s.package);
    o.raw(",\"version\":");
    o.string(redactor, s.version, sizeof s.version);
    o.raw(",\"wifi\":");
    o.string(redactor, s.wifi, sizeof s.wifi);
    o.raw(",\"sd\":");
    o.boolean(s.sdPresent);
    o.raw(",\"drives\":[");
    for (std::size_t i = 0; i < PanelState::kDrives; ++i) {
        const PanelState::Drive& d = s.drives[i];
        o.raw(i == 0 ? "{\"n\":" : ",{\"n\":");
        o.number(static_cast<unsigned>(i + 1));
        o.raw(",\"name\":");
        o.string(redactor, d.name, sizeof d.name);
        o.raw(",\"present\":");
        o.boolean(d.present);
        o.raw(",\"ro\":");
        o.boolean(d.writeProtected);
        o.raw("}");
    }
    o.raw("],\"sources\":[");
    const std::size_t sources = s.sourceCount < PanelState::kSources ? s.sourceCount : PanelState::kSources;
    for (std::size_t i = 0; i < sources; ++i) {
        if (i != 0) {
            o.raw(",");
        }
        o.string(redactor, s.sources[i], sizeof s.sources[i]);
    }
    o.raw("],\"tape_capable\":");
    o.boolean(s.hasTape);
    if (s.hasTape) {
        o.raw(",\"tape\":{\"name\":");
        o.string(redactor, s.tape.name, sizeof s.tape.name);
        o.raw(",\"mounted\":");
        o.boolean(s.tape.mounted);
        o.raw(",\"segment\":");
        o.number(s.tape.segment);
        o.raw(",\"total\":");
        o.number(s.tape.total);
        o.raw("}");
    }
    o.raw("}");
    return o.finish();
}

}  // namespace rb::diag
