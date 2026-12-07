// panel-control-web E1, T2: PanelSlot with a real writer and a real reader. Built with ThreadSanitizer in the CI
// (RB_TSAN=ON): any data race fails the run. Every published state is signed (all its bytes derive from one
// number), so a torn copy accepted as whole would be caught here.
#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>

#include "rb/diag/panel_slot.hpp"
#include "unity.h"

using rb::diag::PanelSlot;
using rb::diag::PanelState;

void setUp(void) {}
void tearDown(void) {}

namespace {

void sign(PanelState& s, uint32_t k)
{
    unsigned char* b = reinterpret_cast<unsigned char*>(&s);
    for (std::size_t i = 0; i < sizeof s; ++i) {
        b[i] = static_cast<unsigned char>((k * 31u + i) & 0xffu);
    }
}

bool signedWhole(const PanelState& s)
{
    const unsigned char* b = reinterpret_cast<const unsigned char*>(&s);
    const unsigned k0 = b[0];  // (k * 31) & 0xff
    for (std::size_t i = 0; i < sizeof s; ++i) {
        if (b[i] != static_cast<unsigned char>((k0 + i) & 0xffu)) {
            return false;
        }
    }
    return true;
}

}  // namespace

void test_a_reader_never_accepts_a_torn_state(void)
{
    static PanelSlot slot;
    static PanelState first;
    sign(first, 1);
    slot.publish(first);

    std::atomic<bool> stop{false};
    std::thread writer([&] {
        static PanelState s;
        for (uint32_t k = 2; k < 20000; ++k) {
            sign(s, k);
            slot.publish(s);
        }
        stop.store(true, std::memory_order_release);
    });

    static PanelState out;
    unsigned accepted = 0;
    unsigned torn = 0;
    while (!stop.load(std::memory_order_acquire)) {
        if (slot.read(out, [] { std::this_thread::yield(); })) {
            ++accepted;
            if (!signedWhole(out)) {
                ++torn;
            }
        }
    }
    writer.join();
    TEST_ASSERT_TRUE(slot.read(out));
    TEST_ASSERT_TRUE(signedWhole(out));
    TEST_ASSERT_EQUAL_UINT(0u, torn);
    TEST_ASSERT_GREATER_THAN(0u, accepted);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_reader_never_accepts_a_torn_state);
    return UNITY_END();
}
