#include "panel_build.hpp"

#include <cstddef>
#include <cstring>

namespace rb::menusio {

namespace {

void copyName(char* to, std::size_t size, const char* from) noexcept
{
    std::size_t i = 0;
    for (; from != nullptr && from[i] != '\0' && i + 1 < size; ++i) {
        to[i] = from[i];
    }
    to[i] = '\0';
}

}  // namespace

void buildPanel(rb::diag::PanelState& state, const rb::host::MenuController& menu, const PanelInputs& in) noexcept
{
    std::memset(&state, 0, sizeof state);  // padding too: PanelSlot::holds() compares bytes
    copyName(state.package, sizeof state.package, in.package);
    copyName(state.version, sizeof state.version, in.version);
    state.sdPresent = in.sdPresent;
    state.sdMb = in.sdPresent ? in.sdMb : 0;
    for (unsigned n = 1; n <= rb::diag::PanelState::kDrives; ++n) {
        rb::diag::PanelState::Drive& d = state.drives[n - 1];
        const char* name = menu.driveName(n);
        d.present = name != nullptr;
        d.writeProtected = menu.driveLocked(n);
        copyName(d.name, sizeof d.name, name);
    }
    copyName(state.sources[0], sizeof state.sources[0], "SD");  // source 1, as the menu names it
    state.sourceCount = 1;
    if (in.sources != nullptr) {
        for (unsigned n = 2; n <= rb::host::MenuSources::kMaxSources + 1 && state.sourceCount < rb::diag::PanelState::kSources;
             ++n) {
            const char* server = in.sources->name(n);
            if (server != nullptr) {
                copyName(state.sources[state.sourceCount], sizeof state.sources[0], server);
                ++state.sourceCount;
            }
        }
    }
    state.tapeCapable = in.tapeOutput;
    state.atari = in.atari;
    state.d1Menu = in.d1Menu;
    state.hasTape = in.tapeOutput || in.tapeOnMenu;  // menu-sio-cinta: C: even before its deck, empty
    if (in.tapeOnMenu) {
        const char* tape = menu.tapeName();
        state.tape.mounted = tape != nullptr;
        state.tape.plays = in.tapeOutput && in.tapePlays;
        state.tape.motor = in.motorOn;
        copyName(state.tape.name, sizeof state.tape.name, tape);
        state.tape.segment = in.tapeAt.segment;
        state.tape.total = in.tapeAt.total;
        state.tape.fsk = in.tapeAt.fsk;
        state.tape.percent = static_cast<uint8_t>(in.tapeAt.percent);
        state.tape.atMs = in.tapeAt.atMs;
        state.tape.lenMs = in.tapeAt.lenMs;
    }
}

}  // namespace rb::menusio
