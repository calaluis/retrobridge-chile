#pragma once
// panel-control-web E1: the read-only state of the web panel (plan panel-control-web-e1 §2).
// PanelState is a plain snapshot the SIO task fills; formatState writes it as the JSON of GET /api/state.
// No network field exists here: Wi-Fi is a state word ("connected"), never a name, key, MAC or IP (CA3).
// Every name also passes through the log's Redactor, so a file named like an IP or the network comes out
// redacted, as in the log. Without a tape deck the JSON has no "tape" key at all (CA5).

#include <cstddef>
#include <cstdint>

namespace rb::diag {

class Redactor;

struct PanelState {
    static constexpr std::size_t kDrives = 8;
    static constexpr std::size_t kName = 40;        // a menu line (39) + NUL
    static constexpr std::size_t kSources = 8;      // the microSD + MenuSources::kMaxSources (7)
    static constexpr std::size_t kSourceName = 33;  // MenuSources::kMaxName (32) + NUL

    struct Drive {
        char name[kName];
        bool present;
        bool writeProtected;
    };
    struct Tape {
        char name[kName];
        bool mounted;
        uint16_t segment;
        uint16_t total;
    };

    char package[24];  // "menu-sio" or "menu-sio-cinta"
    char version[16];  // the commit
    char wifi[16];     // a state word, as /api/status gives it
    bool sdPresent;
    uint32_t sdMb;  // the card's capacity in MiB; 0: unknown (not written)
    Drive drives[kDrives];
    uint8_t sourceCount;  // read up to kSources
    char sources[kSources][kSourceName];
    bool hasTape;  // the package has a tape deck: only then is `tape` written
    Tape tape;
    // Filled by the HTTP task when it answers (never by the SIO task): the signal of the access point.
    bool hasRssi;
    int8_t rssi;  // dBm
};

// Writes the JSON to `out` and returns its length (terminated). Returns 0 when it does not fit, never a
// cut document. Allocates nothing. Every name at its longest, quotes included, fits 4096 bytes; names made
// only of '<', '>', '&' or '\'' (6 bytes each once escaped) may not, and then the result is 0.
std::size_t formatState(const PanelState& state, const Redactor& redactor, char* out, std::size_t cap) noexcept;

}  // namespace rb::diag
