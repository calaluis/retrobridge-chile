// RoutedTapeFiles (menu-cinta-red, plan §2): the cassette opens a tape by name; a name that starts
// with the reserved prefix goes to the network tapes, every other one to the microSD. close() gives
// each tape back to the TapeFiles that opened it.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "rb/cassette/cassette_commands.hpp"
#include "rb/cassette/routed_tape_files.hpp"
#include "rb/cassette/tape_source.hpp"
#include "unity.h"

using rb::cassette::MemoryTapeSource;
using rb::cassette::RoutedTapeFiles;
using rb::cassette::TapeFiles;
using rb::cassette::TapeSource;

namespace {

// Opens any name into one of two tapes; records what it was asked.
class RecordingFiles final : public TapeFiles {
public:
    TapeSource* open(const char* path) override
    {
        opened.emplace_back(path);
        if (refuse) {
            return nullptr;
        }
        return used[0] ? &tapes[1] : &tapes[0];
    }
    void close(TapeSource* source) override
    {
        closed.push_back(source);
    }

    bool refuse = false;
    bool used[2] = {};
    std::vector<std::string> opened;
    std::vector<TapeSource*> closed;
    uint8_t bytes[4] = {'F', 'U', 'J', 'I'};
    MemoryTapeSource tapes[2] = {MemoryTapeSource(rb::core::Span<const uint8_t>(bytes, 4)),
                                 MemoryTapeSource(rb::core::Span<const uint8_t>(bytes, 4))};
};

}  // namespace

void setUp(void) {}
void tearDown(void) {}

static void test_a_reserved_name_goes_to_the_network_tapes(void)
{
    RecordingFiles local;
    RecordingFiles net;
    RoutedTapeFiles files(local, net, "*tnfs*");
    TapeSource* tape = files.open("*tnfs*3");
    TEST_ASSERT_TRUE(tape == &net.tapes[0]);
    TEST_ASSERT_EQUAL_size_t(1, net.opened.size());
    TEST_ASSERT_EQUAL_STRING("*tnfs*3", net.opened[0].c_str());
    TEST_ASSERT_EQUAL_size_t(0, local.opened.size());
}

static void test_any_other_name_goes_to_the_microsd(void)
{
    RecordingFiles local;
    RecordingFiles net;
    RoutedTapeFiles files(local, net, "*tnfs*");
    TEST_ASSERT_TRUE(files.open("KARATE.CAS") == &local.tapes[0]);
    TEST_ASSERT_TRUE(files.open("tnfs*1.cas") == &local.tapes[0]);  // the prefix only at the start
    TEST_ASSERT_EQUAL_size_t(2, local.opened.size());
    TEST_ASSERT_EQUAL_size_t(0, net.opened.size());
}

static void test_close_goes_back_to_who_opened_the_tape(void)
{
    RecordingFiles local;
    RecordingFiles net;
    RoutedTapeFiles files(local, net, "*tnfs*");
    TapeSource* fromNet = files.open("*tnfs*0");
    TapeSource* fromCard = files.open("NAVE.CAS");
    files.close(fromNet);
    files.close(fromCard);
    files.close(nullptr);  // nothing to give back
    TEST_ASSERT_EQUAL_size_t(1, net.closed.size());
    TEST_ASSERT_TRUE(net.closed[0] == fromNet);
    TEST_ASSERT_EQUAL_size_t(1, local.closed.size());
    TEST_ASSERT_TRUE(local.closed[0] == fromCard);
}

static void test_a_refused_open_says_so(void)
{
    RecordingFiles local;
    RecordingFiles net;
    net.refuse = true;
    RoutedTapeFiles files(local, net, "*tnfs*");
    TEST_ASSERT_NULL(files.open("*tnfs*9"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_a_reserved_name_goes_to_the_network_tapes);
    RUN_TEST(test_any_other_name_goes_to_the_microsd);
    RUN_TEST(test_close_goes_back_to_who_opened_the_tape);
    RUN_TEST(test_a_refused_open_says_so);
    return UNITY_END();
}
