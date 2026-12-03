#pragma once

// StoreTapeFiles (menu-cinta-red, plan §2): the cassette reads a tape brought over TNFS from its slot
// of the MemoryImageStore, by the slot's reserved name "*tnfs*<n>" (RoutedTapeFiles sends it here).
// open() opens the slot, so the loader cannot free it while the cassette reads it; close() closes it.
// Three tapes at most (mounted, being mounted, leaving), in fixed adapters: no allocation (ADR-011).
//
// In main/ (ADR-002): it joins rb_menu (the store) and rb_cassette (TapeFiles), two layers that do not
// include each other.
//
// open() and close() run on the cassette loop; read() on the loop and on the FSK loader's producer.
// A slot's bytes never change while it is open, so reads need no lock.

#include <cstddef>
#include <cstdint>
#include <mutex>

#include "rb/cassette/cassette_commands.hpp"
#include "rb/cassette/tape_source.hpp"
#include "rb/menu/memory_image_store.hpp"

namespace rb::host {

class StoreTapeFiles final : public rb::cassette::TapeFiles {
public:
    static constexpr std::size_t kOpen = 3;

    explicit StoreTapeFiles(MemoryImageStore& store) noexcept : store_(store) {}
    StoreTapeFiles(const StoreTapeFiles&) = delete;
    StoreTapeFiles& operator=(const StoreTapeFiles&) = delete;

    rb::cassette::TapeSource* open(const char* path) override
    {
        std::size_t slot = 0;
        if (path == nullptr || !parseTnfsLocation(path, slot)) {
            return nullptr;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        for (Tape& tape : tapes_) {
            if (tape.source == nullptr) {
                auto opened = store_.open(slot);  // NotFound: free slot; NoFreeSlot: already open
                if (!opened.ok()) {
                    return nullptr;
                }
                tape.source = opened.value();
                return &tape;
            }
        }
        return nullptr;
    }

    void close(rb::cassette::TapeSource* source) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Tape& tape : tapes_) {
            if (&tape == source && tape.source != nullptr) {
                store_.close(*tape.source);
                tape.source = nullptr;
                return;
            }
        }
    }

private:
    struct Tape final : rb::cassette::TapeSource {
        uint32_t size() const override { return source->size(); }
        bool read(uint32_t offset, rb::core::Span<uint8_t> dst) override { return source->readAt(offset, dst).ok(); }

        rb::domain::ImageByteSource* source = nullptr;
    };

    MemoryImageStore& store_;
    std::mutex mutex_;
    Tape tapes_[kOpen];
};

}  // namespace rb::host
