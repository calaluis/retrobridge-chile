// Host stand-in for rb_esp_cassette's gpio_route.cpp: the GPIO matrix as fake_idf models it.
#include "fake_idf.hpp"
#include "hal/uart_ll.h"
#include "rb/esp/gpio_route.hpp"

namespace rb::esp {

OutputRoute readOutputRoute(int pin) noexcept
{
    const auto& s = fake_idf::state();
    OutputRoute route;
    if (s.routeForced) {
        route.signal = s.forcedSel;
        route.enabled = s.forcedEnabled;
    } else if (pin == s.pin) {
        route.signal = s.outSel;
        route.enabled = s.outEnabled;
    }
    return route;
}

uint32_t uart2TxSignal() noexcept { return fake_idf::kU2TxdOutIdx; }

}  // namespace rb::esp


// fake_uart_hw() and the uart_ll reads live in fake_idf.cpp (exp/126-uart-diag: EspSioUart uses them too).
