#pragma once

#include <atomic>

#include "rb/esp/tx_trace.hpp"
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
    // (T9a.7). write() ends at the same line time with it: it still waits for uart_wait_tx_done().
    static constexpr int kSharedTxRing = 2048;
    static constexpr uint32_t kTxDoneMarginMs = 20;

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

    // exp/126-uart-diag (diagnosis of PR #128, not for merge): UART2 as it was when a write() timed out
    // (txNotDone), and what the line did afterwards. write() only takes the snapshot: register and ring
    // reads, no log, no wait. pollTxTimeout() runs in another task, which prints it.
    struct TxTimeoutProbe {
        enum class After : uint8_t { Pending, Idle, Overtaken, StillBusy };
        uint32_t number = 0;       // which txNotDone this is
        uint32_t bytes = 0;        // size of the write
        uint32_t lineMs = 0;       // its line time at the disk's rate
        uint32_t elapsedUs = 0;    // write() start -> uart_wait_tx_done() gave up
        int txRing = 0;            // TX ring size; 0: no ring
        // uart_get_tx_buffer_free_size() at the timeout and with the ring empty (read at begin()). It is the
        // driver's bound for the next write, not the bytes left: it only says empty (== ringFreeEmpty) or
        // not. -1: no ring, or the call failed.
        int32_t ringFree = -1;
        int32_t ringFreeEmpty = -1;
        uint32_t fifoBytes = 0;    // bytes in the TX FIFO at the timeout (128 - uart_ll_get_txfifo_len())
        bool txIdle = false;       // uart_ll_is_tx_idle(): FIFO empty and the TX state machine idle
        uint32_t intRaw = 0;       // raw interrupt bits at the timeout
        uint32_t intEna = 0;       // enabled interrupt bits at the timeout
        // Raw UART2 configuration registers at the timeout (ESP32 uart_dev_t, read only): the rate divisor,
        // frame and clock (conf0), the idle time between bytes (idle_conf.tx_idle_num) and rs485_conf (the
        // ESP32 makes 2 stop bits with its dl1_en).
        uint32_t clkDiv = 0;
        uint32_t conf0 = 0;
        uint32_t idleConf = 0;
        uint32_t rs485Conf = 0;
        After after = After::Pending;
        // Timeout -> when the watcher saw `after`. Includes its poll period (1 tick) and its scheduling.
        uint32_t afterUs = 0;
        uint32_t dropped = 0;      // timeouts not captured so far (one probe at a time)
    };
    static constexpr uint32_t kProbeGiveUpMs = 2000;
    // From a task other than the SIO one. True once, with `out` filled, when the pending probe is
    // resolved: the line idle (FIFO, state machine and ring empty), another write() started, or
    // kProbeGiveUpMs passed.
    bool pollTxTimeout(TxTimeoutProbe& out) noexcept;

    // exp/126-uart-diag step 3: the timeline of every write() of kTraceMinBytes or more, sampled by a 1 ms
    // esp_timer into a fixed RAM slot; nothing is printed while it goes out. completedTxTrace() (another
    // task) returns a finished one (sampler ended and write() returned), or nullptr; releaseTxTrace() frees it.
    static constexpr std::size_t kTraceMinBytes = 64;
    static constexpr uint32_t kTracePeriodUs = 1000;
    static constexpr uint32_t kTraceMaxUs = 600000;
    const TxTrace* completedTxTrace() noexcept;
    void releaseTxTrace(const TxTrace* trace) noexcept;
    uint32_t skippedTxTraces() const noexcept { return traceSkipped_.load(std::memory_order_acquire); }
    void sampleTrace() noexcept;  // the esp_timer callback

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

    Pins pins_;
    int txRing_;
    bool ready_ = false;
    bool parked_ = false;
    WriteFailures failures_{};
    void captureTxTimeout(int64_t startUs, int64_t nowUs, uint32_t bytes, uint32_t lineMs) noexcept;
    TxTimeoutProbe probe_{};                   // owned by write() while probeState_ is 0, by the poller at 1
    std::atomic<uint32_t> probeState_{0};      // 0 free, 1 captured
    std::atomic<uint32_t> writesStarted_{0};   // written by the SIO task only
    std::atomic<uint32_t> probeDropped_{0};    // written by the SIO task only
    uint32_t probeWritesAtCapture_ = 0;
    int64_t probeTimeoutUs_ = 0;
    int32_t ringFreeEmpty_ = -1;
    void takeSample(TxTrace& trace, uint32_t atUs) noexcept;
    void* traceTimer_ = nullptr;                // esp_timer_handle_t
    std::atomic<uint32_t> traceSampling_{2};    // slot the sampler fills; 2: none
    std::atomic<uint32_t> traceBusy_[2]{};      // 1 from write() picking it until releaseTxTrace()
    std::atomic<uint32_t> traceWriteDone_[2]{};
    std::atomic<uint32_t> traceSamplerDone_[2]{};
    std::atomic<uint32_t> traceSkipped_{0};     // traced-size writes with both slots still busy
    int64_t traceEntryUs_ = 0;                  // published by the release store of traceSampling_
};

}  // namespace rb::esp
