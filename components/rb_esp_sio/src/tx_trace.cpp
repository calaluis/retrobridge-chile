#include "rb/esp/tx_trace.hpp"

namespace rb::esp {

TxTraceAnalysis analyzeTxTrace(const TxTrace& trace, uint32_t periodUs) noexcept
{
    TxTraceAnalysis a;
    if (trace.count == 0) {
        return a;
    }
    const std::size_t count = trace.count < kTxTraceSamples ? trace.count : kTxTraceSamples;
    uint32_t waitingRun = 0;
    uint32_t stoppedRun = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const TxSample& s = trace.samples[i];
        const bool idle = (s.flags & kSampleTxIdle) != 0;
        const bool ringEmpty = (s.flags & kSampleRingEmpty) != 0;
        if (a.firstActiveUs < 0 && (s.fifo > 0 || !idle)) {
            a.firstActiveUs = s.atUs;
        }
        if (a.firstActiveUs >= 0 && a.endUs < 0 && idle && ringEmpty) {
            a.endUs = s.atUs;
        }
        if (i + 1 == count) {
            break;
        }
        const TxSample& next = trace.samples[i + 1];
        const uint32_t dt = next.atUs - s.atUs;
        if (dt > a.maxGapUs) {
            a.maxGapUs = dt;
        }
        if (periodUs > 0 && i > 0 && dt * 2 > periodUs * 3) {
            a.missedSamples += (dt + periodUs / 2) / periodUs - 1;  // the interval i = 0 is not on the timer
        }
        if (a.endUs >= 0) {
            continue;  // the line is free: the rest is not this reply
        }
        if (idle && !ringEmpty) {
            waitingRun += dt;
            a.waitingDataUs += dt;
            a.longestWaitingDataUs = waitingRun > a.longestWaitingDataUs ? waitingRun : a.longestWaitingDataUs;
        } else {
            waitingRun = 0;
        }
        if (s.fifo > kStoppedFifo && next.fifo >= s.fifo) {
            stoppedRun += dt;
            a.stoppedUs += dt;
            a.longestStoppedUs = stoppedRun > a.longestStoppedUs ? stoppedRun : a.longestStoppedUs;
        } else {
            stoppedRun = 0;
        }
    }
    const TxSample& last = trace.samples[count - 1];
    a.dataInWrites = static_cast<uint16_t>(last.dataInWrites - trace.dataInWritesAtEntry);
    a.dataInWaits = static_cast<uint16_t>(last.dataInWaits - trace.dataInWaitsAtEntry);
    return a;
}

}  // namespace rb::esp
