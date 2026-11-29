#pragma once
// exp/126-uart-diag (diagnosis of PR #128, not for merge): UART2 calls made by the cassette's DATA IN, so the
// SIO reply trace can tell whether another writer touched the line while a reply was going out. 32-bit
// counters only (no libatomic); relaxed, read as plain progress marks.

#include <atomic>
#include <cstdint>

namespace rb::core {

struct Uart2Activity {
    std::atomic<uint32_t> dataInWrites{0};  // EspDataIn: uart_write_bytes()
    std::atomic<uint32_t> dataInWaits{0};   // EspDataIn: uart_wait_tx_done(0), which takes the driver's tx_mux
};

inline Uart2Activity g_uart2Activity{};

inline void noteUart2(std::atomic<uint32_t>& counter) noexcept { counter.fetch_add(1, std::memory_order_relaxed); }

}  // namespace rb::core
