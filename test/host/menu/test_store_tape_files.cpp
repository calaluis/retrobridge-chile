// StoreTapeFiles (menu-cinta-red, plan §2): the cassette reads a tape brought over TNFS from its
// slot of the MemoryImageStore, by the reserved name "*tnfs*<n>". An open tape keeps its slot: the
// loader cannot free it until the cassette closes it. Three tapes at most, as the cassette needs.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "rb/menu/memory_image_store.hpp"
#include "rb/menu/store_tape_files.hpp"
#include "unity.h"

using rb::cassette::TapeSource;
using rb::host::ImageBuffer;
using rb::host::MemoryImageStore;
using rb::host::StoreTapeFiles;

namespace {

std::size_t adopt(MemoryImageStore& store, const std::vector<uint8_t>& bytes)
{
    auto slot = store.adopt(ImageBuffer::copyOf(rb::core::Span<const uint8_t>(bytes.data(), bytes.size())));
    TEST_ASSERT_TRUE(slot.ok());
    return slot.value();
}

std::vector<uint8_t> tape(std::size_t size)
{
    std::vector<uint8_t> bytes(size);
    for (std::size_t i = 0; i < size; ++i) {
        bytes[i] = static_cast<uint8_t>(i * 7 + 1);
    }
    return bytes;
}

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_ten_slots_and_a_reserved_name_for_each(void)
{
    TEST_ASSERT_EQUAL_size_t(10, MemoryImageStore::kSlots);
    std::size_t slot = 0;
    TEST_ASSERT_TRUE(rb::host::parseTnfsLocation("*tnfs*9", slot));
    TEST_ASSERT_EQUAL_size_t(9, slot);
}

static void test_reads_the_tape_of_a_slot(void)
{
    MemoryImageStore store;
    StoreTapeFiles files(store);
    const std::vector<uint8_t> bytes = tape(3000);
    const std::size_t slot = adopt(store, bytes);
    char name[16];
    std::snprintf(name, sizeof name, "*tnfs*%u", static_cast<unsigned>(slot));
    TapeSource* source = files.open(name);
    TEST_ASSERT_NOT_NULL(source);
    TEST_ASSERT_EQUAL_UINT32(3000, source->size());
    uint8_t read[100];
    TEST_ASSERT_TRUE(source->read(2900, rb::core::Span<uint8_t>(read, sizeof read)));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(bytes.data() + 2900, read, sizeof read);
    TEST_ASSERT_FALSE(source->read(2901, rb::core::Span<uint8_t>(read, sizeof read)));  // past the end
    files.close(source);
}

static void test_an_open_tape_keeps_its_slot_until_closed(void)
{
    MemoryImageStore store;
    StoreTapeFiles files(store);
    const std::size_t slot = adopt(store, tape(64));
    char name[16];
    std::snprintf(name, sizeof name, "*tnfs*%u", static_cast<unsigned>(slot));
    TapeSource* source = files.open(name);
    TEST_ASSERT_NOT_NULL(source);
    TEST_ASSERT_FALSE(store.release(slot));  // the cassette still reads it
    files.close(source);
    TEST_ASSERT_TRUE(store.release(slot));
}

static void test_a_free_slot_or_another_name_does_not_open(void)
{
    MemoryImageStore store;
    StoreTapeFiles files(store);
    TEST_ASSERT_NULL(files.open("*tnfs*4"));      // nothing in slot 4
    TEST_ASSERT_NULL(files.open("KARATE.CAS"));   // not a slot name
    TEST_ASSERT_NULL(files.open("*tnfs*12"));     // not one digit
    TEST_ASSERT_NULL(files.open(nullptr));
}

static void test_three_tapes_at_most_then_a_closed_one_frees_its_place(void)
{
    MemoryImageStore store;
    StoreTapeFiles files(store);
    TapeSource* open[4] = {};
    for (int i = 0; i < 4; ++i) {
        const std::size_t slot = adopt(store, tape(16));
        char name[16];
        std::snprintf(name, sizeof name, "*tnfs*%u", static_cast<unsigned>(slot));
        open[i] = files.open(name);
    }
    TEST_ASSERT_NOT_NULL(open[0]);
    TEST_ASSERT_NOT_NULL(open[1]);
    TEST_ASSERT_NOT_NULL(open[2]);
    TEST_ASSERT_NULL(open[3]);
    TEST_ASSERT_TRUE(store.release(3));  // refused, so the fourth slot was never kept open
    files.close(open[1]);
    TEST_ASSERT_NOT_NULL(files.open("*tnfs*1"));
}

static void test_the_same_slot_twice_is_refused(void)
{
    MemoryImageStore store;
    StoreTapeFiles files(store);
    const std::size_t slot = adopt(store, tape(16));
    char name[16];
    std::snprintf(name, sizeof name, "*tnfs*%u", static_cast<unsigned>(slot));
    TapeSource* first = files.open(name);
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NULL(files.open(name));  // one holder at a time, as with a drive
    files.close(first);
    TEST_ASSERT_NOT_NULL(files.open(name));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_ten_slots_and_a_reserved_name_for_each);
    RUN_TEST(test_reads_the_tape_of_a_slot);
    RUN_TEST(test_an_open_tape_keeps_its_slot_until_closed);
    RUN_TEST(test_a_free_slot_or_another_name_does_not_open);
    RUN_TEST(test_three_tapes_at_most_then_a_closed_one_frees_its_place);
    RUN_TEST(test_the_same_slot_twice_is_refused);
    return UNITY_END();
}
