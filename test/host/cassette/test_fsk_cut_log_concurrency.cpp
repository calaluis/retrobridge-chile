// FskCutLog with two real threads (issue #126): a producer records while a consumer takes. Thousands of
// events lap the ring many times. Every event taken must be whole (all its fields match its number), in
// order, never twice, and what was lost must be exactly the numbers skipped. Fast and slow consumers. Every
// run is bounded by a deadline: a run that hangs fails instead of blocking the suite.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include "rb/cassette/fsk_cut_log.hpp"
#include "unity.h"

using rb::cassette::FskCutCause;
using rb::cassette::FskCutEvent;
using rb::cassette::FskCutLog;

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kDeadline = std::chrono::seconds(30);
constexpr uint32_t kEvents = 20000;  // > 1000 laps of the ring

// Every field derives from the number in a different way: a copy mixing two events cannot match.
FskCutEvent eventFor(uint32_t n)
{
    FskCutEvent e;
    e.number = n;
    e.timeMs = n * 7u + 3u;
    e.segment = n * 2654435761u;
    e.offset = ~n;
    e.valuesPrepared = n ^ 0x5A5A5A5Au;
    e.runValues = n * 31u + 17u;
    e.cause = static_cast<FskCutCause>(n % 5u);
    return e;
}

bool whole(const FskCutEvent& e)
{
    const FskCutEvent x = eventFor(e.number);
    return e.timeMs == x.timeMs && e.segment == x.segment && e.offset == x.offset &&
           e.valuesPrepared == x.valuesPrepared && e.runValues == x.runValues && e.cause == x.cause;
}

struct Pace {
    uint32_t producerEvery = 0;  // the producer sleeps after this many events (0: never)
    uint32_t producerUs = 0;
    uint32_t consumerEvery = 0;  // the consumer sleeps after this many events taken (0: never)
    uint32_t consumerUs = 0;
};

struct Outcome {
    uint32_t taken = 0;
    uint32_t lost = 0;
    uint32_t skipped = 0;     // numbers jumped over between two events taken
    uint32_t torn = 0;        // events whose fields do not all match their number
    uint32_t backwards = 0;   // events not newer than the one before (repeated or out of order)
    uint32_t last = 0;
    uint32_t recorded = 0;
    bool timedOut = false;
};

Outcome run(const Pace& pace)
{
    FskCutLog log;
    std::atomic<bool> go{false};
    std::atomic<bool> done{false};
    std::atomic<uint32_t> recorded{0};
    Outcome out;
    const Clock::time_point deadline = Clock::now() + kDeadline;

    std::thread producer([&] {
        while (!go.load(std::memory_order_acquire)) {
            if (Clock::now() > deadline) {
                break;
            }
            std::this_thread::yield();
        }
        uint32_t n = 1;
        for (; n <= kEvents; ++n) {
            log.record(eventFor(n));
            if (pace.producerEvery != 0 && n % pace.producerEvery == 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(pace.producerUs));
            }
            if (n % 256u == 0 && Clock::now() > deadline) {
                break;
            }
        }
        recorded.store(n > kEvents ? kEvents : n, std::memory_order_relaxed);
        done.store(true, std::memory_order_release);
    });
    go.store(true, std::memory_order_release);

    FskCutEvent e;
    for (;;) {
        if (Clock::now() > deadline) {
            out.timedOut = true;
            break;
        }
        // Read before take(): every record() happened before `done`, so once it is seen a take() that
        // finds nothing has drained the log.
        const bool finished = done.load(std::memory_order_acquire);
        if (log.take(e, out.lost)) {
            ++out.taken;
            if (!whole(e)) {
                ++out.torn;
            }
            if (e.number <= out.last) {
                ++out.backwards;
            } else {
                out.skipped += e.number - out.last - 1;
                out.last = e.number;
            }
            if (pace.consumerEvery != 0 && out.taken % pace.consumerEvery == 0) {
                std::this_thread::sleep_for(std::chrono::microseconds(pace.consumerUs));
            }
            continue;
        }
        if (finished) {
            break;
        }
        std::this_thread::yield();
    }
    producer.join();
    out.recorded = recorded.load(std::memory_order_relaxed);
    return out;
}

void expectExact(const Outcome& o)
{
    TEST_ASSERT_FALSE_MESSAGE(o.timedOut, "the run did not end before its deadline");
    TEST_ASSERT_EQUAL_UINT32(kEvents, o.recorded);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, o.torn, "an event came out with fields from another one");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, o.backwards, "an event came out twice or out of order");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(kEvents, o.last, "the newest event was not taken after the drain");
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(o.skipped, o.lost, "lost is not exactly the numbers skipped");
    TEST_ASSERT_EQUAL_UINT32(kEvents, o.taken + o.lost);
}

}  // namespace

void setUp() {}
void tearDown() {}

// The consumer takes as fast as it can while the producer records in bursts.
void test_fast_consumer_keeps_every_event_whole_and_counts_exactly()
{
    for (int round = 0; round < 5; ++round) {
        Pace pace;
        pace.producerEvery = 64;
        pace.producerUs = 20;
        expectExact(run(pace));
    }
}

// The producer never waits: the ring laps under a consumer that is taking at the same time.
void test_producer_flat_out_against_a_fast_consumer()
{
    for (int round = 0; round < 5; ++round) {
        expectExact(run(Pace{}));
    }
}

// The consumer sleeps often: the producer laps it many times; the losses must be counted exactly.
void test_slow_consumer_loses_old_events_and_counts_them_exactly()
{
    uint32_t lostTotal = 0;
    for (int round = 0; round < 5; ++round) {
        Pace pace;
        pace.producerEvery = 32;
        pace.producerUs = 10;
        pace.consumerEvery = 4;
        pace.consumerUs = 200;
        const Outcome o = run(pace);
        expectExact(o);
        lostTotal += o.lost;
    }
    TEST_ASSERT_TRUE_MESSAGE(lostTotal > 0, "the slow consumer was never lapped: the case was not exercised");
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_fast_consumer_keeps_every_event_whole_and_counts_exactly);
    RUN_TEST(test_producer_flat_out_against_a_fast_consumer);
    RUN_TEST(test_slow_consumer_loses_old_events_and_counts_them_exactly);
    return UNITY_END();
}
