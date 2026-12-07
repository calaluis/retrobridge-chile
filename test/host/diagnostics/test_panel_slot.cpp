// panel-control-web E1, T2: PanelSlot, the seqlock that carries PanelState from the SIO task to the HTTP task
// (plan panel-control-web-e1 §2). Deterministic cases; the two-thread case is test_panel_slot_concurrency (TSan).
#include <cstdio>
#include <cstring>
#include <type_traits>

#include "rb/diag/panel_slot.hpp"
#include "unity.h"

using rb::diag::PanelSlot;
using rb::diag::PanelState;

void setUp(void) {}
void tearDown(void) {}

namespace {

int g_yields = 0;
void countYield() { ++g_yields; }

PanelState named(const char* name)
{
    PanelState s{};
    std::snprintf(s.drives[0].name, sizeof s.drives[0].name, "%s", name);
    s.drives[0].present = true;
    s.sourceCount = 1;
    std::snprintf(s.sources[0], sizeof s.sources[0], "%s", "microSD");
    return s;
}

}  // namespace

void test_the_slot_is_lock_free_words_only(void)
{
    TEST_ASSERT_TRUE(std::is_trivially_copyable<PanelState>::value);
    TEST_ASSERT_TRUE(std::atomic<uint32_t>::is_always_lock_free);
}

void test_nothing_is_read_before_the_first_publish(void)
{
    static PanelSlot slot;
    static PanelState out;
    g_yields = 0;
    TEST_ASSERT_FALSE(slot.read(out, countYield));
}

void test_a_published_state_reads_back_whole(void)
{
    static PanelSlot slot;
    static PanelState out;
    const PanelState in = named("Aztec Challenge (1983).atr");
    slot.publish(in);
    TEST_ASSERT_TRUE(slot.read(out));
    TEST_ASSERT_EQUAL_MEMORY(&in, &out, sizeof in);
}

void test_the_newest_publish_wins(void)
{
    static PanelSlot slot;
    static PanelState out;
    slot.publish(named("ONE"));
    slot.publish(named("TWO"));
    TEST_ASSERT_TRUE(slot.read(out));
    TEST_ASSERT_EQUAL_STRING("TWO", out.drives[0].name);
}

// A write in progress (odd sequence): the reader gives up after kReadAttempts, yielding between them,
// and leaves no half state behind as a success.
void test_a_write_in_progress_is_refused_after_bounded_attempts(void)
{
    static PanelSlot slot;
    static PanelState out;
    slot.publish(named("OLD"));
    slot.begin();
    g_yields = 0;
    TEST_ASSERT_FALSE(slot.read(out, countYield));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(PanelSlot::kReadAttempts) - 1, g_yields);
    slot.write(named("NEW"));
    slot.end();
    TEST_ASSERT_TRUE(slot.read(out));
    TEST_ASSERT_EQUAL_STRING("NEW", out.drives[0].name);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_slot_is_lock_free_words_only);
    RUN_TEST(test_nothing_is_read_before_the_first_publish);
    RUN_TEST(test_a_published_state_reads_back_whole);
    RUN_TEST(test_the_newest_publish_wins);
    RUN_TEST(test_a_write_in_progress_is_refused_after_bounded_attempts);
    return UNITY_END();
}
