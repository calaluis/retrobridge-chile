// exp/126-uart-diag (diagnosis of PR #128): what analyzeTxTrace() reads from a sampled SIO reply.

#include "rb/esp/tx_trace.hpp"
#include "unity.h"

using rb::esp::kSampleRingEmpty;
using rb::esp::kSampleTxIdle;
using rb::esp::TxTrace;

namespace {

constexpr uint32_t kPeriod = 1000;

TxTrace g_trace;

void reset()
{
    g_trace = TxTrace{};
}

void add(uint32_t atUs, uint8_t fifo, uint8_t flags, uint16_t writes = 0, uint16_t waits = 0)
{
    auto& s = g_trace.samples[g_trace.count++];
    s.atUs = atUs;
    s.fifo = fifo;
    s.flags = flags;
    s.dataInWrites = writes;
    s.dataInWaits = waits;
}

// A 256-byte reply at 19200 (about 2 bytes a millisecond), sampled every 1 ms from `startUs` on, ending
// idle. As the driver does: the FIFO starts full, and the interrupt refills it only below 10 bytes.
void transmits(uint32_t startUs, uint32_t& t)
{
    int ring = 256 - 128;
    int fifo = 128;
    for (t = startUs; fifo > 0; t += kPeriod) {
        add(t, static_cast<uint8_t>(fifo), ring > 0 ? 0 : kSampleRingEmpty);
        fifo -= 2;
        if (fifo < 10 && ring > 0) {
            const int moved = ring < 128 - fifo ? ring : 128 - fifo;
            fifo += moved;
            ring -= moved;
        }
    }
    add(t, 0, kSampleTxIdle | kSampleRingEmpty);
}

}  // namespace

void setUp() { reset(); }
void tearDown() {}

void test_a_late_start_is_time_waiting_for_the_driver()
{
    add(0, 0, kSampleTxIdle);  // after uart_write_bytes(): data in the ring, nothing in the FIFO
    for (uint32_t t = 1000; t < 133000; t += kPeriod) {
        add(t, 0, kSampleTxIdle);
    }
    uint32_t end = 0;
    transmits(133000, end);
    const auto a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_INT64(133000, a.firstActiveUs);
    TEST_ASSERT_EQUAL_INT64(end, a.endUs);
    TEST_ASSERT_EQUAL_UINT32(133000, a.waitingDataUs);
    TEST_ASSERT_EQUAL_UINT32(133000, a.longestWaitingDataUs);
    TEST_ASSERT_EQUAL_UINT32(0, a.stoppedUs);
    TEST_ASSERT_EQUAL_UINT32(0, a.missedSamples);
}

void test_an_on_time_reply_has_no_wait_and_no_stop()
{
    uint32_t end = 0;
    transmits(0, end);
    const auto a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_INT64(0, a.firstActiveUs);
    TEST_ASSERT_EQUAL_INT64(end, a.endUs);
    TEST_ASSERT_EQUAL_UINT32(0, a.waitingDataUs);
    TEST_ASSERT_EQUAL_UINT32(0, a.stoppedUs);
}

void test_a_fifo_that_does_not_fall_is_a_stopped_line()
{
    add(0, 100, 0);
    add(1000, 98, 0);
    for (uint32_t t = 2000; t <= 22000; t += kPeriod) {
        add(t, 96, 0);  // 20 ms without a byte out
    }
    add(23000, 94, 0);
    add(24000, 0, kSampleTxIdle | kSampleRingEmpty);
    const auto a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_UINT32(20000, a.stoppedUs);
    TEST_ASSERT_EQUAL_UINT32(20000, a.longestStoppedUs);
    TEST_ASSERT_EQUAL_UINT32(0, a.waitingDataUs);
    TEST_ASSERT_EQUAL_INT64(24000, a.endUs);
}

void test_a_low_fifo_being_refilled_is_not_a_stop()
{
    add(0, 10, 0);
    add(1000, 10, 0);  // at the refill threshold the count can stay put while bytes go out
    add(2000, 0, kSampleTxIdle | kSampleRingEmpty);
    TEST_ASSERT_EQUAL_UINT32(0, rb::esp::analyzeTxTrace(g_trace, kPeriod).stoppedUs);
}

void test_gaps_count_missed_samples_and_other_writers_are_counted()
{
    g_trace.dataInWritesAtEntry = 65534;
    g_trace.dataInWaitsAtEntry = 7;
    add(0, 128, 0, 65534, 7);
    add(1000, 126, 0, 65534, 7);
    add(5000, 118, 0, 1, 9);  // three periods missed; the writes counter wrapped
    add(7000, 116, 0, 1, 9);  // one more
    add(8000, 0, kSampleTxIdle | kSampleRingEmpty, 1, 9);
    const auto a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_UINT32(4, a.missedSamples);
    TEST_ASSERT_EQUAL_UINT32(4000, a.maxGapUs);
    TEST_ASSERT_EQUAL_UINT16(3, a.dataInWrites);
    TEST_ASSERT_EQUAL_UINT16(2, a.dataInWaits);
}

void test_an_idle_line_with_data_still_in_the_ring_is_not_the_end()
{
    add(0, 20, 0);
    add(1000, 0, kSampleTxIdle);  // the FIFO ran dry mid-reply: the driver had not refilled it
    add(2000, 0, kSampleTxIdle);
    add(3000, 100, kSampleRingEmpty);
    add(4000, 0, kSampleTxIdle | kSampleRingEmpty);
    const auto a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_INT64(4000, a.endUs);
    TEST_ASSERT_EQUAL_UINT32(2000, a.waitingDataUs);
}

void test_a_trace_that_never_ends_has_no_end_and_an_empty_one_nothing()
{
    add(0, 0, kSampleTxIdle);
    add(1000, 50, 0);
    auto a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_INT64(1000, a.firstActiveUs);
    TEST_ASSERT_EQUAL_INT64(-1, a.endUs);
    reset();
    a = rb::esp::analyzeTxTrace(g_trace, kPeriod);
    TEST_ASSERT_EQUAL_INT64(-1, a.firstActiveUs);
    TEST_ASSERT_EQUAL_INT64(-1, a.endUs);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_late_start_is_time_waiting_for_the_driver);
    RUN_TEST(test_an_on_time_reply_has_no_wait_and_no_stop);
    RUN_TEST(test_a_fifo_that_does_not_fall_is_a_stopped_line);
    RUN_TEST(test_a_low_fifo_being_refilled_is_not_a_stop);
    RUN_TEST(test_gaps_count_missed_samples_and_other_writers_are_counted);
    RUN_TEST(test_an_idle_line_with_data_still_in_the_ring_is_not_the_end);
    RUN_TEST(test_a_trace_that_never_ends_has_no_end_and_an_empty_one_nothing);
    return UNITY_END();
}
