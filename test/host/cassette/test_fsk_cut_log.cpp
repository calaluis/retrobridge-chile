// FskCutLog (issue #126): events come out in order and whole, none is invented, a reader that falls
// behind is told how many it lost, and nothing is allocated.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

#include "rb/cassette/fsk_cut_log.hpp"
#include "unity.h"

using rb::cassette::FskCutCause;
using rb::cassette::FskCutEvent;
using rb::cassette::FskCutLog;
using rb::cassette::fskCutCauseName;

namespace {
unsigned long g_allocations = 0;
void* counted(std::size_t size) noexcept
{
    ++g_allocations;
    return std::malloc(size == 0 ? 1 : size);
}
}  // namespace

void* operator new(std::size_t size)
{
    void* p = counted(size);
    if (p == nullptr) {
        std::abort();
    }
    return p;
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return counted(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return counted(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
FskCutEvent event(uint32_t number, FskCutCause cause)
{
    FskCutEvent e;
    e.number = number;
    e.timeMs = 1000u + number;
    e.segment = 80u + number;
    e.offset = 0x10000u + number;
    e.valuesPrepared = 1536u + number;
    e.runValues = 9000u + number;
    e.cause = cause;
    return e;
}
}  // namespace

void setUp() {}
void tearDown() {}

void test_an_empty_log_gives_nothing()
{
    FskCutLog log;
    FskCutEvent out;
    uint32_t lost = 0;
    TEST_ASSERT_FALSE(log.take(out, lost));
    TEST_ASSERT_FALSE(log.take(out, lost));
    TEST_ASSERT_EQUAL_UINT32(0, lost);
}

void test_events_come_out_whole_and_in_order()
{
    FskCutLog log;
    log.record(event(1, FskCutCause::Dry));
    log.record(event(2, FskCutCause::Motor));
    log.record(event(3, FskCutCause::Switch));
    FskCutEvent out;
    uint32_t lost = 0;
    for (uint32_t n = 1; n <= 3; ++n) {
        TEST_ASSERT_TRUE(log.take(out, lost));
        const FskCutEvent expected = event(n, n == 1 ? FskCutCause::Dry : n == 2 ? FskCutCause::Motor : FskCutCause::Switch);
        TEST_ASSERT_EQUAL_UINT32(expected.number, out.number);
        TEST_ASSERT_EQUAL_UINT32(expected.timeMs, out.timeMs);
        TEST_ASSERT_EQUAL_UINT32(expected.segment, out.segment);
        TEST_ASSERT_EQUAL_UINT32(expected.offset, out.offset);
        TEST_ASSERT_EQUAL_UINT32(expected.valuesPrepared, out.valuesPrepared);
        TEST_ASSERT_EQUAL_UINT32(expected.runValues, out.runValues);
        TEST_ASSERT_EQUAL(static_cast<int>(expected.cause), static_cast<int>(out.cause));
    }
    TEST_ASSERT_FALSE(log.take(out, lost));  // read once: never given twice
    TEST_ASSERT_EQUAL_UINT32(0, lost);
}

void test_a_reader_that_falls_behind_is_told_what_it_lost()
{
    FskCutLog log;
    const uint32_t total = FskCutLog::kSize + 3;
    for (uint32_t n = 1; n <= total; ++n) {
        log.record(event(n, FskCutCause::Output));
    }
    FskCutEvent out;
    uint32_t lost = 0;
    TEST_ASSERT_TRUE(log.take(out, lost));
    TEST_ASSERT_EQUAL_UINT32(3, lost);
    TEST_ASSERT_EQUAL_UINT32(4, out.number);  // the oldest still kept
    uint32_t last = out.number;
    uint32_t given = 1;
    while (log.take(out, lost)) {
        TEST_ASSERT_EQUAL_UINT32(last + 1, out.number);
        last = out.number;
        ++given;
    }
    TEST_ASSERT_EQUAL_UINT32(FskCutLog::kSize, given);
    TEST_ASSERT_EQUAL_UINT32(total, last);
    TEST_ASSERT_EQUAL_UINT32(3, lost);
}

void test_reading_between_writes_loses_nothing()
{
    FskCutLog log;
    FskCutEvent out;
    uint32_t lost = 0;
    for (uint32_t n = 1; n <= 3 * FskCutLog::kSize; ++n) {
        log.record(event(n, FskCutCause::Loader));
        TEST_ASSERT_TRUE(log.take(out, lost));
        TEST_ASSERT_EQUAL_UINT32(n, out.number);
        TEST_ASSERT_FALSE(log.take(out, lost));
    }
    TEST_ASSERT_EQUAL_UINT32(0, lost);
}

// H3: a new tape drops what the last one left, read or not, and losses do not grow; newer events come out.
void test_discard_drops_every_event_so_far()
{
    FskCutLog log;
    for (uint32_t n = 1; n <= FskCutLog::kSize + 4; ++n) {
        log.record(event(n, FskCutCause::Dry));
    }
    log.discard();
    FskCutEvent out;
    uint32_t lost = 0;
    TEST_ASSERT_FALSE(log.take(out, lost));
    TEST_ASSERT_EQUAL_UINT32(0, lost);
    log.record(event(FskCutLog::kSize + 5, FskCutCause::Motor));
    TEST_ASSERT_TRUE(log.take(out, lost));
    TEST_ASSERT_EQUAL_UINT32(FskCutLog::kSize + 5, out.number);
    TEST_ASSERT_EQUAL_UINT32(0, lost);
    TEST_ASSERT_FALSE(log.take(out, lost));
}

void test_record_and_take_never_allocate()
{
    static FskCutLog log;  // built before counting
    FskCutEvent out;
    uint32_t lost = 0;
    const unsigned long before = g_allocations;
    for (uint32_t n = 1; n <= 40; ++n) {
        log.record(event(n, FskCutCause::Dry));
    }
    while (log.take(out, lost)) {
    }
    TEST_ASSERT_EQUAL_UINT64(before, g_allocations);
}

void test_every_cause_has_its_own_name()
{
    TEST_ASSERT_EQUAL_STRING("dry", fskCutCauseName(FskCutCause::Dry));
    TEST_ASSERT_EQUAL_STRING("output", fskCutCauseName(FskCutCause::Output));
    TEST_ASSERT_EQUAL_STRING("loader", fskCutCauseName(FskCutCause::Loader));
    TEST_ASSERT_EQUAL_STRING("motor", fskCutCauseName(FskCutCause::Motor));
    TEST_ASSERT_EQUAL_STRING("switch", fskCutCauseName(FskCutCause::Switch));
    TEST_ASSERT_EQUAL_STRING("?", fskCutCauseName(static_cast<FskCutCause>(9)));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_an_empty_log_gives_nothing);
    RUN_TEST(test_events_come_out_whole_and_in_order);
    RUN_TEST(test_a_reader_that_falls_behind_is_told_what_it_lost);
    RUN_TEST(test_reading_between_writes_loses_nothing);
    RUN_TEST(test_discard_drops_every_event_so_far);
    RUN_TEST(test_record_and_take_never_allocate);
    RUN_TEST(test_every_cause_has_its_own_name);
    return UNITY_END();
}
