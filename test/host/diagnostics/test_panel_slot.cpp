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

void test_the_reader_tries_four_times(void)
{
    TEST_ASSERT_EQUAL_UINT(4u, PanelSlot::kReadAttempts);
}

namespace {
struct Interrupter {
    PanelSlot* slot;
    int calls;
    int publishOn;  // publish during these many copies (from the first)
};
void interrupt(void* context)
{
    Interrupter& it = *static_cast<Interrupter*>(context);
    if (it.calls++ < it.publishOn) {
        it.slot->publish(named(it.calls == 1 ? "NEWER" : "NEWEST"));
    }
}
}  // namespace

// A copy that a publish overtook is thrown away and the next attempt takes the newer state.
void test_a_torn_copy_is_retried_and_the_newer_state_read(void)
{
    static PanelSlot slot;
    static PanelState out;
    slot.publish(named("OLD"));
    Interrupter it{&slot, 0, 1};
    g_yields = 0;
    TEST_ASSERT_TRUE(slot.read(out, countYield, interrupt, &it));
    TEST_ASSERT_EQUAL_INT(2, it.calls);
    TEST_ASSERT_EQUAL_INT(1, g_yields);
    TEST_ASSERT_EQUAL_STRING("NEWER", out.drives[0].name);
}

// Four torn copies in a row: false, after exactly four copies and three yields.
void test_four_torn_copies_give_up(void)
{
    static PanelSlot slot;
    static PanelState out;
    slot.publish(named("OLD"));
    Interrupter it{&slot, 0, 100};
    g_yields = 0;
    TEST_ASSERT_FALSE(slot.read(out, countYield, interrupt, &it));
    TEST_ASSERT_EQUAL_INT(4, it.calls);
    TEST_ASSERT_EQUAL_INT(3, g_yields);
}

// Every byte travels, the last partial word included, and nothing beyond the state is written.
void test_every_byte_travels_and_no_more(void)
{
    static PanelSlot slot;
    static PanelState in;
    static unsigned char guard[sizeof(PanelState) + 8];
    unsigned char* b = reinterpret_cast<unsigned char*>(&in);
    for (std::size_t i = 0; i < sizeof in; ++i) {
        b[i] = static_cast<unsigned char>(0x5a ^ i);
    }
    slot.publish(in);
    std::memset(guard, 0xaa, sizeof guard);
    PanelState* out = reinterpret_cast<PanelState*>(guard);
    TEST_ASSERT_TRUE(slot.read(*out));
    TEST_ASSERT_EQUAL_MEMORY(&in, guard, sizeof in);
    for (std::size_t i = sizeof in; i < sizeof guard; ++i) {
        TEST_ASSERT_EQUAL_HEX8(0xaa, guard[i]);
    }
}

// T3: the SIO task publishes only a state the slot does not hold yet (holds() is the writer's own read).
void test_the_writer_knows_what_the_slot_holds(void)
{
    PanelSlot slot;
    PanelState zero{};
    TEST_ASSERT_FALSE(slot.holds(zero));  // nothing published yet, not even an empty state
    const PanelState a = named("A.ATR");
    slot.publish(a);
    TEST_ASSERT_TRUE(slot.holds(a));
    PanelState b = a;
    reinterpret_cast<unsigned char*>(&b)[sizeof b - 1] ^= 1;  // the last byte (the tail word)
    TEST_ASSERT_FALSE(slot.holds(b));
    b = a;
    reinterpret_cast<unsigned char*>(&b)[0] ^= 1;
    TEST_ASSERT_FALSE(slot.holds(b));
    slot.publish(b);
    TEST_ASSERT_TRUE(slot.holds(b));
    TEST_ASSERT_FALSE(slot.holds(a));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_the_reader_tries_four_times);
    RUN_TEST(test_a_torn_copy_is_retried_and_the_newer_state_read);
    RUN_TEST(test_four_torn_copies_give_up);
    RUN_TEST(test_every_byte_travels_and_no_more);
    RUN_TEST(test_the_writer_knows_what_the_slot_holds);
    RUN_TEST(test_the_slot_is_lock_free_words_only);
    RUN_TEST(test_nothing_is_read_before_the_first_publish);
    RUN_TEST(test_a_published_state_reads_back_whole);
    RUN_TEST(test_the_newest_publish_wins);
    RUN_TEST(test_a_write_in_progress_is_refused_after_bounded_attempts);
    return UNITY_END();
}
