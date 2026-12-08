#pragma once
// diag-web (CONFIG_RB_DIAG_WEB): the log panel at http://<FujiNet>/logs, read-only, local network only.
//
//   * installCapture(): first line of app_main. Every esp_log line also goes, redacted, to a RAM ring
//     (rb_diag_log), then to the console as before. No allocation, file or network in the hook: the SIO
//     task pays one vsnprintf and one 128-byte copy inside a critical section per line.
//   * addSecret(): the Wi-Fi station hands the network name and key; they never reach the ring.
//   * watchSioTask(): the SIO task names itself, so its captures are timed apart. A summary line with every
//     measure (capture, SIO task, critical section, drops, cuts) is logged every 30 s when one changes.
//   * startServer(): the network task, once it has an IP. Reads /sd/retrobridge-diag.txt (one token line);
//     without a valid token nothing listens. The HTTP task runs on core 0 at low priority, away from the SIO
//     task (core 1).
//   * panelWanted() / publishPanel(): the SIO task, and only it, hands the panel state (panel-control-web E1)
//     through a lock-free seqlock (rb::diag::PanelSlot): no wait, lock or allocation. /api/state reads it.
// Without CONFIG_RB_DIAG_WEB the calls do nothing (panelWanted() is false). The lines live only in RAM: a reset clears them.
#include <cstddef>

#include "rb/diag/panel_state.hpp"

namespace rb::host {
class ControlMailbox;
}

namespace rb::menusio::diagweb {

void installCapture() noexcept;
void watchSioTask(void* task) noexcept;  // a TaskHandle_t
void addSecret(const char* secret, std::size_t length) noexcept;
void startServer() noexcept;
// E2 T4: the mailbox the web orders go through (the SIO task serves it). Before the first IP.
void setControlMailbox(rb::host::ControlMailbox* box) noexcept;
bool panelWanted() noexcept;                               // the server listens: worth building a state
// Fills `state.wifi` (the station's state word), then publishes unless the slot already holds it.
void publishPanel(rb::diag::PanelState& state) noexcept;  // the SIO task only

}  // namespace rb::menusio::diagweb
