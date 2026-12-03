#pragma once

// RoutedTapeFiles (menu-cinta-red, plan §2): the cassette's tapes come from two places. A name that
// starts with `prefix` ("*tnfs*<n>": a tape brought over TNFS, held in memory) goes to `net`; every
// other name goes to `local` (the microSD). close() gives each tape back to the TapeFiles that opened
// it. '*' cannot appear in a FAT file name, so no file of the microSD is ever routed to `net`.
//
// open() and close() run on the cassette loop, as CassetteCommands calls them. No allocation.

#include <cstddef>
#include <cstring>

#include "rb/cassette/cassette_commands.hpp"

namespace rb::cassette {

class RoutedTapeFiles final : public TapeFiles {
public:
    static constexpr std::size_t kNetOpen = 4;  // the cassette holds 3 at most (mounted, new, leaving)

    RoutedTapeFiles(TapeFiles& local, TapeFiles& net, const char* prefix) noexcept
        : local_(local), net_(net), prefix_(prefix)
    {
    }

    TapeSource* open(const char* path) override
    {
        if (path == nullptr) {
            return nullptr;
        }
        if (std::strncmp(path, prefix_, std::strlen(prefix_)) != 0) {
            return local_.open(path);
        }
        for (TapeSource*& held : netOpen_) {
            if (held == nullptr) {
                held = net_.open(path);
                return held;
            }
        }
        return nullptr;  // never: the cassette closes a tape before it opens a fourth one
    }

    void close(TapeSource* source) override
    {
        if (source == nullptr) {
            return;
        }
        for (TapeSource*& held : netOpen_) {
            if (held == source) {
                held = nullptr;
                net_.close(source);
                return;
            }
        }
        local_.close(source);
    }

private:
    TapeFiles& local_;
    TapeFiles& net_;
    const char* prefix_;
    TapeSource* netOpen_[kNetOpen] = {};
};

}  // namespace rb::cassette
