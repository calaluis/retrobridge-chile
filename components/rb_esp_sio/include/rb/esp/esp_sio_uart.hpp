#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "rb/sio/sio_line_transport.hpp"

namespace rb::esp {

// The physical SIO line of the FujiNet 1.3 (menu-sio-fisico T4): UART2 at 19200
// 8N1, TX on DATA IN (GPIO21, to a 74LS07 open collector), RX on DATA OUT
// (GPIO33, from a 74LS07, internal pull-up: the schematic shows none), COMMAND
// as an input-only level (GPIO39, R11 pull-up). It only exists in the menu-sio
// test package: the normal firmware never transmits on SIO (H4).
//
// COMMAND is polled once per tick (CONFIG_FREERTOS_HZ=1000) while the wait is
// long, and every 50 us in its last millisecond. The transport discards stale
// input before each wait, so a fall seen up to one tick late loses nothing:
// the UART keeps the frame bytes. The COMMAND -> reply latency is logged by
// SioLineTransport (risk R1 of the plan).
class EspSioUart final : public rb::sio::SioUartPort {
public:
    struct Pins {
        int command;  // 39
        int dataOut;  // 33: the Atari transmits, UART RX
        int dataIn;   // 21: the FujiNet transmits, UART TX
    };

    static constexpr int kUartRxBuffer = 1024;
    static constexpr int kUartTxBuffer = 0;  // uart_write_bytes() blocks until the FIFO takes everything
    // menu-cinta decision 3: the TX ring the disk installs once at boot when the cassette shares UART2
    // (T9a.7). write() ends at the same line time with it: the ring empty first, then uart_wait_tx_done() (issue #125).
    static constexpr int kSharedTxRing = 2048;
    static constexpr uint32_t kTxDoneMarginMs = 20;
    // Issue #125 (fix/sio-tx-anillo): what uart_get_tx_buffer_free_size() leaves out of an EMPTY ring (ESP-IDF 6.1,
    // uart.c): the 8-byte item header and the description item (8 + 12). Any item still in the ring caps the bound
    // at the ring's max item size (about half the ring), so "free + 28 == ring" tells an empty ring apart exactly.
    // The same reading as EspDataIn's kTxRingIdleCost; CI pins ESP-IDF 6.1 (another IDF reads as never empty:
    // write() then times out and says so, it never ends early).
    static constexpr std::size_t kTxRingIdleCost = 8 + 8 + 12;

    // Issue #125 (PR #124): why write() failed, for the console. Written by the SIO task only, read by
    // the console task: atomics, each field read on its own (review of PR #124, H1). Only aligned 32-bit
    // loads and stores; lock-freedom is checked on the host only, as in data_in_handover.hpp.
    struct WriteFailures {
        std::atomic<uint32_t> notReady{0};    // not installed, or parked for the cassette
        std::atomic<uint32_t> shortWrite{0};  // uart_write_bytes() took fewer bytes
        std::atomic<uint32_t> txNotDone{0};   // the bytes were not out within the line time + kTxDoneMarginMs
        std::atomic<uint32_t> lastBytes{0};   // the size of the last failed write
        std::atomic<uint32_t> lastWaitMs{0};  // how long the last shortWrite or txNotDone write() took
        std::atomic<uint32_t> maxWriteMs{0};  // the longest write(), failed or not; not a command's latency
        // Issue #125: a read() while parked returns 0 bytes (counted as a short frame upstream).
        std::atomic<uint32_t> readsWhileParked{0};
        std::atomic<uint32_t> parkedNow{0};  // 1 while parked, published for the console
    };
    const WriteFailures& writeFailures() const noexcept { return failures_; }

    explicit EspSioUart(Pins pins, int txRing = kUartTxBuffer) noexcept : pins_(pins), txRing_(txRing) {}
    EspSioUart(const EspSioUart&) = delete;
    EspSioUart& operator=(const EspSioUart&) = delete;

    // Installs UART2 and sets the pins. False (and nothing installed) on failure.
    bool begin() noexcept;
    void end() noexcept;
    bool ready() const noexcept { return ready_; }
    // menu-cinta T9a.7b (plan decision 1): DATA IN lent to the cassette without deleting UART2.
    // park(): only with the TX empty (false otherwise: try again next step); then the line neither writes
    // nor reads frames. resume(): back to the disk's rate, checked (within 2 %), 8N1 checked, the input
    // flushed; false (still parked) if any step fails. Neither installs, deletes nor allocates.
    bool park() noexcept;
    bool resume() noexcept;
    bool parked() const noexcept { return parked_; }
    int txRing() const noexcept { return txRing_; }

    // Levels for the console (`sio status`): true = high (idle).
    bool commandHigh() const noexcept;
    bool dataOutHigh() const noexcept;

    bool waitCommandLevel(bool asserted, uint32_t timeoutUs) override;
    rb::core::Result<std::size_t> read(rb::core::Span<uint8_t> out, uint32_t timeoutUs) override;
    rb::core::Result<void> write(rb::core::Span<const uint8_t> bytes) override;
    void flushInput() override;
    void idleLine() override;

private:
    bool flushed() noexcept;  // the one uart_flush_input(): true only if the input was emptied
    // Issue #125: ESP-IDF 6.1's uart_wait_tx_done() never looks at the TX ring, only at the FIFO and the TX state
    // machine, so with the ring it can say "done" before the interrupt has moved the bytes to the FIFO.
    bool txRingEmpty() const noexcept;  // true without a ring
    // The bytes written since startUs are on the wire within budgetMs: without a ring, exactly the old single
    // uart_wait_tx_done(budget); with it, the ring empty first (polled once per tick, bounded), then the line.
    bool txDone(int64_t startUs, uint32_t budgetMs) noexcept;

    Pins pins_;
    int txRing_;
    bool ready_ = false;
    bool parked_ = false;
    WriteFailures failures_{};
};

}  // namespace rb::esp
