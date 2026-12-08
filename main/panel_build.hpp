#pragma once

// panel-control-web E1 (T3): the web panel's state, built from the menu's own objects (CA4: the same names as
// the 65XE menu; CA5, as changed by the owner in T4: C: in both packages, menu-sio saying it does not play). No ESP-IDF: the host tests build it. The SIO task calls it
// between two frames; it reads only objects that task owns, and the tape position the caller read already.

#include "rb/diag/panel_state.hpp"
#include "rb/menu/menu_controller.hpp"
#include "rb/menu/menu_sources.hpp"
#include "rb/menu/tape_progress.hpp"

namespace rb::menusio {

struct PanelInputs {
    const char* package;                       // "menu-sio" or "menu-sio-cinta"
    const char* version;                       // the firmware version
    bool sdPresent;
    uint32_t sdMb;                             // capacity of the card in MiB (0: unknown)
    const rb::host::MenuSources* sources;      // null until the network task's list is applied
    bool tapeOutput;                           // the package plays tapes (CONFIG_RB_MENU_SIO_TAPE_OUTPUT)
    bool tapeOnMenu;                           // the deck reached the menu (C: can hold a tape), either package
    bool tapePlays;                            // the deck's gates are open (DATA IN driven)
    bool motorOn;                              // the MOTOR line, as read
    rb::host::TapeProgress::Position tapeAt;   // read by the caller (tapePosition())
    uint8_t atari;                             // E2 T5: rb::host::AtariState, as the gate tells it
    bool d1Menu;                               // E2 T5: D1 serves the menu now
};

// Fills every field of `state` but `wifi` (diag_web fills it). `state` is cleared first.
void buildPanel(rb::diag::PanelState& state, const rb::host::MenuController& menu, const PanelInputs& in) noexcept;

}  // namespace rb::menusio
