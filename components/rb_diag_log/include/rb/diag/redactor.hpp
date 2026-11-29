#pragma once
// diag-web: what a log line may not carry into the ring. Before a line is stored:
//   * every registered secret (the Wi-Fi network name and key) becomes "<oculto>";
//   * every MAC (six hex pairs split by ':' or '-') becomes "xx:xx:xx:xx:xx:xx";
//   * every IPv4 address (four dotted decimal groups) becomes "x.x.x.x";
//   * ANSI colour codes go away and other control bytes (tab, CR, LF) become a space.
// A line cut short by the capture buffer may end with the first bytes of a secret: those are hidden too.

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace rb::diag {

// "I (1234) tag: text" -> level 'I' and the text from "tag:". A line without that prefix keeps its text
// and gets level '-'. Returns the offset of the text in `line`.
std::size_t parseLevel(const char* line, std::size_t length, char& level) noexcept;

class Redactor {
public:
    static constexpr std::size_t kMaxSecrets = 2;
    static constexpr std::size_t kMaxSecret = 64;

    // One writer (the network task), any number of readers: a secret is written first and published by a
    // release store of the count, so apply() never sees a half-written one. Returns false when full or
    // when `length` is 0 or above kMaxSecret. A secret already held is not added twice.
    bool addSecret(const char* secret, std::size_t length) noexcept;

    // Writes the cleaned line to `out` (always terminated, at most cap - 1 bytes). Returns its length.
    // `inputCut`: `in` was truncated by the caller, so a secret may start in its last bytes.
    std::size_t apply(const char* in, std::size_t length, char* out, std::size_t cap,
                      bool inputCut = false) const noexcept;

private:
    char secrets_[kMaxSecrets][kMaxSecret] = {};
    std::size_t lengths_[kMaxSecrets] = {};
    std::atomic<uint32_t> count_{0};
};

}  // namespace rb::diag
