#pragma once
// exp/126-uart-diag (diagnosis of PR #128, not for merge): the timeline of one SIO reply on UART2, sampled
// by a 1 ms esp_timer while it goes out, and what it says. Plain data and arithmetic: no ESP-IDF here, so
// the analysis is tested on the host.

#include <cstddef>
#include <cstdint>

namespace rb::esp {

struct TxSample {
    uint32_t atUs = 0;           // since write() was entered (esp_timer, monotonic)
    uint8_t fifo = 0;            // bytes in the TX FIFO
    uint8_t flags = 0;           // kSampleTxIdle | kSampleRingEmpty
    uint16_t dataInWrites = 0;   // rb::core::uart2Activity() counters, low 16 bits, at this sample
    uint16_t dataInWaits = 0;
};
constexpr uint8_t kSampleTxIdle = 0x01;     // uart_ll_is_tx_idle(): FIFO empty and the TX state machine idle
constexpr uint8_t kSampleRingEmpty = 0x02;  // the ring bound reads as empty (it says empty or not, nothing more)

constexpr std::size_t kTxTraceSamples = 500;

struct TxTrace {
    uint32_t bytes = 0;
    uint32_t lineUs = 0;            // the reply's line time at the disk's rate
    uint32_t writeReturnUs = 0;     // uart_write_bytes() returned (entry is 0)
    uint32_t waitEndUs = 0;         // uart_wait_tx_done() returned
    bool ok = false;                // write() succeeded
    uint32_t timerStartCostUs = 0;  // esp_timer_start_periodic() in the SIO path
    uint32_t callbackMaxUs = 0;     // the longest sampler callback
    uint16_t dataInWritesAtEntry = 0;
    uint16_t dataInWaitsAtEntry = 0;
    std::size_t count = 0;          // samples taken (sample 0 right after uart_write_bytes() returned)
    bool full = false;              // stopped at kTxTraceSamples, not at the end of the line
    TxSample samples[kTxTraceSamples];
};

struct TxTraceAnalysis {
    int64_t firstActiveUs = -1;      // first sample with bytes in the FIFO or the TX busy; -1: none
    int64_t endUs = -1;              // first sample, once active, with the TX idle and the ring empty; -1: none
    uint32_t waitingDataUs = 0;      // TX idle with the ring not empty: the hardware waits for the driver
    uint32_t longestWaitingDataUs = 0;
    uint32_t stoppedUs = 0;          // more than kStoppedFifo bytes in the FIFO and none went out
    uint32_t longestStoppedUs = 0;
    uint32_t missedSamples = 0;      // periods without a sample (gaps of more than 1.5 periods)
    uint32_t maxGapUs = 0;
    uint16_t dataInWrites = 0;       // other writers' calls during the trace (wraps at 16 bits)
    uint16_t dataInWaits = 0;
};

// Above the driver's TX-empty threshold (10) the interrupt does not refill the FIFO, so a count that does not
// fall over a whole interval means no byte left the shift register.
constexpr uint8_t kStoppedFifo = 12;

TxTraceAnalysis analyzeTxTrace(const TxTrace& trace, uint32_t periodUs) noexcept;

}  // namespace rb::esp
