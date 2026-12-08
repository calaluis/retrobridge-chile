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
        bool plays;  // the package drives DATA IN (menu-sio-cinta with its gates open); menu-sio: never
        bool motor;  // the MOTOR line of the 65XE, read (GPIO36 input, M3a): on while the Atari asks for tape
        uint16_t segment;
        uint16_t total;
        bool fsk;         // panel-cinta-fsk: an FSK run plays at `segment`
        uint8_t percent;  // its share handed to the output, 0..100
        uint32_t atMs;    // panel-cinta-tiempo: time played
        uint32_t lenMs;   // the tape's length (0: none)
    };

    char package[24];  // "menu-sio" or "menu-sio-cinta"
    char version[16];  // the commit
    char wifi[16];     // a state word, as /api/status gives it
    bool sdPresent;
    uint32_t sdMb;  // the card's capacity in MiB; 0: unknown (not written)
    Drive drives[kDrives];
    uint8_t sourceCount;  // read up to kSources
    char sources[kSources][kSourceName];
    bool tapeCapable;  // the package plays tapes (CONFIG_RB_MENU_SIO_TAPE_OUTPUT): "tape_capable"
    bool hasTape;      // the deck reached the menu, in either package (owner, T4): only then is `tape` written
    Tape tape;
    // E2 T5: the 65XE state the web operations are refused by (rb::host::AtariState: 0 unknown, 1 off,
    // 2 in the menu, 3 a program runs or may), and whether D1 serves the menu now.
    uint8_t atari;
    bool d1Menu;
    // Filled by the HTTP task when it answers (never by the SIO task): the signal of the access point.
    bool hasRssi;
    int8_t rssi;  // dBm
};

// Writes the JSON to `out` and returns its length (terminated). Returns 0 when it does not fit, never a
// cut document. Allocates nothing. Every name at its longest, quotes included, fits 4096 bytes; names made
// only of '<', '>', '&' or '\'' (6 bytes each once escaped) may not, and then the result is 0.
std::size_t formatState(const PanelState& state, const Redactor& redactor, char* out, std::size_t cap) noexcept;

}  // namespace rb::diag
