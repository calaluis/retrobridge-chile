#include "rb/diag/panel_state.hpp"

#include <cstring>

#include "rb/diag/redactor.hpp"

#include "json_out.hpp"

namespace rb::diag {

namespace {

// A JSON string from at most `max` bytes of `text`: redacted like a log line, at most `max` - 1 bytes after
// redaction, then escaped (JsonOut::escaped). A name that filled its field was cut upstream, so a secret may
// start in its last bytes: the redactor is told (inputCut).
class Out : public detail::JsonOut {
public:
    using JsonOut::JsonOut;

    void string(const Redactor& redactor, const char* text, std::size_t max) noexcept
    {
        std::size_t length = 0;
        while (length < max && text[length] != '\0') {
            ++length;
        }
        char clean[PanelState::kName] = {};
        const std::size_t cap = max < sizeof clean ? max : sizeof clean;
        const std::size_t n = redactor.apply(text, length, clean, cap, length + 1 >= max);
        escaped(clean, n);
    }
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
    if (s.hasRssi) {
        o.raw(",\"rssi\":");
        if (s.rssi < 0) {
            o.raw("-");
        }
        o.number(static_cast<unsigned>(s.rssi < 0 ? -s.rssi : s.rssi));
    }
    o.raw(",\"sd\":");
    o.boolean(s.sdPresent);
    if (s.sdMb != 0) {
        o.raw(",\"sd_mb\":");
        o.number(s.sdMb);
    }
    static constexpr const char* kAtari[] = {"unknown", "off", "menu", "running"};
    o.raw(",\"atari\":\"");
    o.raw(kAtari[s.atari < 4 ? s.atari : 0]);
    o.raw("\",\"d1_menu\":");
    o.boolean(s.d1Menu);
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
    o.boolean(s.tapeCapable);
    if (s.hasTape) {
        o.raw(",\"tape\":{\"name\":");
        o.string(redactor, s.tape.name, sizeof s.tape.name);
        o.raw(",\"mounted\":");
        o.boolean(s.tape.mounted);
        o.raw(",\"plays\":");
        o.boolean(s.tape.plays);
        o.raw(",\"motor\":");
        o.boolean(s.tape.motor);
        o.raw(",\"segment\":");
        o.number(s.tape.segment);
        o.raw(",\"total\":");
        o.number(s.tape.total);
        if (s.tape.fsk) {
            o.raw(",\"run\":");
            o.number(s.tape.percent);
        }
        if (s.tape.lenMs != 0) {
            o.raw(",\"at\":");
            o.number(s.tape.atMs);
            o.raw(",\"len\":");
            o.number(s.tape.lenMs);
        }
        o.raw("}");
    }
    o.raw("}");
    return o.finish();
}

}  // namespace rb::diag
