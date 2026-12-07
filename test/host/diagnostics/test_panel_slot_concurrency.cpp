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

// Byte i of the state signed with k: a 32-bit mix of k and the word index, so no two published states share
// any word (k never repeats in the run) and a copy mixing two of them cannot pass for whole.
unsigned char signedByte(uint32_t k, std::size_t i)
{
    const uint32_t w = k ^ (static_cast<uint32_t>(i / 4) * 0x9E3779B9u);
    return static_cast<unsigned char>(w >> (8 * (i % 4)));
}

void sign(PanelState& s, uint32_t k)
{
    unsigned char* b = reinterpret_cast<unsigned char*>(&s);
    for (std::size_t i = 0; i < sizeof s; ++i) {
        b[i] = signedByte(k, i);
    }
}

bool signedWhole(const PanelState& s)
{
    const unsigned char* b = reinterpret_cast<const unsigned char*>(&s);
    const uint32_t k = uint32_t{b[0]} | (uint32_t{b[1]} << 8) | (uint32_t{b[2]} << 16) | (uint32_t{b[3]} << 24);
    for (std::size_t i = 0; i < sizeof s; ++i) {
        if (b[i] != signedByte(k, i)) {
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
