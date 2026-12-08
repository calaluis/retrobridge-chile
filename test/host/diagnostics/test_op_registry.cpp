// panel-control-web E2, T1 (plan rev. 3, 2.3): the web's orders by rid and ticket.
#include <unity.h>

#include <cstdint>

#include "rb/diag/op_registry.hpp"

using rb::diag::OpRegistry;

namespace {

using Rid = uint8_t[OpRegistry::kRidBytes];

void ridOf(Rid& rid, uint8_t seed)
{
    for (std::size_t i = 0; i < OpRegistry::kRidBytes; ++i) {
        rid[i] = static_cast<uint8_t>(seed + i);
    }
}

}  // namespace

void setUp() {}
void tearDown() {}

void test_a_new_rid_gets_a_ticket_and_stays_pending()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    TEST_ASSERT_TRUE(reg.admit(rid, 0xAB, 2, 2, 1000, ticket) == OpRegistry::Admit::New);
    TEST_ASSERT_EQUAL_UINT32(1, ticket);
    TEST_ASSERT_EQUAL_UINT32(1, reg.pending());
    const OpRegistry::View v = reg.byTicket(77, ticket, 1000);
    TEST_ASSERT_TRUE(v.state == OpRegistry::State::Pending);
    TEST_ASSERT_EQUAL_UINT8(2, v.op);
    TEST_ASSERT_EQUAL_UINT8(2, v.drive);
}

void test_the_same_rid_and_data_gets_the_same_ticket_and_nothing_new()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t first = 0;
    uint32_t again = 0;
    reg.admit(rid, 0xAB, 2, 2, 1000, first);
    TEST_ASSERT_TRUE(reg.admit(rid, 0xAB, 2, 2, 1500, again) == OpRegistry::Admit::Same);
    TEST_ASSERT_EQUAL_UINT32(first, again);
    reg.finish(first, 3, 2000);
    TEST_ASSERT_TRUE(reg.admit(rid, 0xAB, 2, 2, 2500, again) == OpRegistry::Admit::Same);  // also once finished
    TEST_ASSERT_EQUAL_UINT32(first, again);
}

void test_the_same_rid_with_other_data_is_a_conflict()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 0xAB, 2, 2, 1000, ticket);
    uint32_t other = 99;
    TEST_ASSERT_TRUE(reg.admit(rid, 0xAC, 2, 2, 1100, other) == OpRegistry::Admit::Conflict);
    TEST_ASSERT_EQUAL_UINT32(99, other);  // untouched
    TEST_ASSERT_EQUAL_UINT32(ticket, reg.pending());
}

void test_a_second_order_while_one_is_pending_is_busy()
{
    OpRegistry reg(77);
    Rid a;
    Rid b;
    ridOf(a, 1);
    ridOf(b, 50);
    uint32_t ticket = 0;
    reg.admit(a, 1, 2, 2, 1000, ticket);
    uint32_t second = 0;
    TEST_ASSERT_TRUE(reg.admit(b, 2, 3, 3, 1100, second) == OpRegistry::Admit::Busy);
    reg.finish(ticket, 3, 1200);
    TEST_ASSERT_TRUE(reg.admit(b, 2, 3, 3, 1300, second) == OpRegistry::Admit::New);
    TEST_ASSERT_EQUAL_UINT32(2, second);
}

void test_a_pending_order_never_expires()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 1, 2, 2, 1000, ticket);
    const uint32_t muchLater = 1000 + 10 * OpRegistry::kKeepMs;
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, muchLater).state == OpRegistry::State::Pending);
    TEST_ASSERT_TRUE(reg.byRid(rid, muchLater).state == OpRegistry::State::Pending);
    reg.finish(ticket, 5, muchLater);
    const OpRegistry::View v = reg.byRid(rid, muchLater + 1);
    TEST_ASSERT_TRUE(v.state == OpRegistry::State::Done);
    TEST_ASSERT_EQUAL_UINT8(5, v.result);
}

void test_a_finished_order_is_kept_two_minutes_then_unknown()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 1, 2, 2, 1000, ticket);
    reg.finish(ticket, 3, 2000);
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, 2000 + OpRegistry::kKeepMs).state == OpRegistry::State::Done);
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, 2001 + OpRegistry::kKeepMs).state == OpRegistry::State::Unknown);
    TEST_ASSERT_TRUE(reg.byRid(rid, 2001 + OpRegistry::kKeepMs).state == OpRegistry::State::Unknown);
}

void test_a_ticket_of_another_boot_is_never_found()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 1, 2, 2, 1000, ticket);
    TEST_ASSERT_TRUE(reg.byTicket(76, ticket, 1000).state == OpRegistry::State::Unknown);
    TEST_ASSERT_TRUE(reg.byTicket(77, 0, 1000).state == OpRegistry::State::Unknown);
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket + 1, 1000).state == OpRegistry::State::Unknown);
}

void test_the_oldest_finished_order_gives_its_place_never_a_pending_one()
{
    OpRegistry reg(77);
    uint32_t tickets[OpRegistry::kRecords + 1] = {};
    Rid rids[OpRegistry::kRecords + 1];
    for (std::size_t i = 0; i <= OpRegistry::kRecords; ++i) {
        ridOf(rids[i], static_cast<uint8_t>(20 * i));
        TEST_ASSERT_TRUE(reg.admit(rids[i], i, 2, 2, 1000 + 10 * i, tickets[i]) == OpRegistry::Admit::New);
        if (i < OpRegistry::kRecords) {
            reg.finish(tickets[i], 3, 1005 + 10 * i);
        }
    }
    // Nine orders, eight places: the first finished one gave its place; the last is pending and kept.
    TEST_ASSERT_TRUE(reg.byRid(rids[0], 1200).state == OpRegistry::State::Unknown);
    TEST_ASSERT_TRUE(reg.byRid(rids[1], 1200).state == OpRegistry::State::Done);
    TEST_ASSERT_TRUE(reg.byRid(rids[OpRegistry::kRecords], 1200).state == OpRegistry::State::Pending);
}

void test_a_withdrawn_order_is_forgotten_and_frees_the_turn()
{
    OpRegistry reg(77);
    Rid a;
    Rid b;
    ridOf(a, 1);
    ridOf(b, 50);
    uint32_t ticket = 0;
    reg.admit(a, 1, 2, 2, 1000, ticket);
    reg.withdraw(ticket);
    TEST_ASSERT_EQUAL_UINT32(0, reg.pending());
    TEST_ASSERT_TRUE(reg.byRid(a, 1000).state == OpRegistry::State::Unknown);
    uint32_t second = 0;
    TEST_ASSERT_TRUE(reg.admit(b, 2, 3, 3, 1100, second) == OpRegistry::Admit::New);
}

void test_finish_of_an_unknown_ticket_changes_nothing()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 1, 2, 2, 1000, ticket);
    reg.finish(ticket + 7, 3, 1100);
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, 1100).state == OpRegistry::State::Pending);
}

void test_the_two_minutes_hold_across_the_millisecond_wrap()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    const uint32_t nearEnd = 0xFFFFFFFFu - 1000;
    reg.admit(rid, 1, 2, 2, nearEnd, ticket);
    reg.finish(ticket, 3, nearEnd);
    const uint32_t wrapped = nearEnd + 5000;  // past 0: 4000 ms after the finish
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, wrapped).state == OpRegistry::State::Done);
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, nearEnd + OpRegistry::kKeepMs + 1).state == OpRegistry::State::Unknown);
}

void test_a_finish_stamped_after_the_read_is_not_old()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 1, 2, 2, 1000, ticket);
    reg.finish(ticket, 3, 5000);
    TEST_ASSERT_TRUE(reg.byTicket(77, ticket, 4990).state == OpRegistry::State::Done);  // clock read earlier
}

void test_withdraw_of_an_unknown_or_finished_ticket_changes_nothing()
{
    OpRegistry reg(77);
    Rid rid;
    ridOf(rid, 1);
    uint32_t ticket = 0;
    reg.admit(rid, 1, 2, 2, 1000, ticket);
    reg.withdraw(ticket + 3);
    TEST_ASSERT_EQUAL_UINT32(ticket, reg.pending());
    reg.finish(ticket, 3, 1100);
    reg.withdraw(ticket);  // finished: kept
    TEST_ASSERT_TRUE(reg.byRid(rid, 1200).state == OpRegistry::State::Done);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_a_new_rid_gets_a_ticket_and_stays_pending);
    RUN_TEST(test_the_same_rid_and_data_gets_the_same_ticket_and_nothing_new);
    RUN_TEST(test_the_same_rid_with_other_data_is_a_conflict);
    RUN_TEST(test_a_second_order_while_one_is_pending_is_busy);
    RUN_TEST(test_a_pending_order_never_expires);
    RUN_TEST(test_a_finished_order_is_kept_two_minutes_then_unknown);
    RUN_TEST(test_a_ticket_of_another_boot_is_never_found);
    RUN_TEST(test_the_oldest_finished_order_gives_its_place_never_a_pending_one);
    RUN_TEST(test_a_withdrawn_order_is_forgotten_and_frees_the_turn);
    RUN_TEST(test_finish_of_an_unknown_ticket_changes_nothing);
    RUN_TEST(test_the_two_minutes_hold_across_the_millisecond_wrap);
    RUN_TEST(test_a_finish_stamped_after_the_read_is_not_old);
    RUN_TEST(test_withdraw_of_an_unknown_or_finished_ticket_changes_nothing);
    return UNITY_END();
}
