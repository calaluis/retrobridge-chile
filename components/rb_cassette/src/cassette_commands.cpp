#include "rb/cassette/cassette_commands.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace rb::cassette {

namespace {

constexpr std::size_t kPathMax = 256;
constexpr const char* kUsage = "usage: cas mount <path> | status | cuts | eject | rewind";
constexpr const char* kBusy = "busy: the last tape is still closing";

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

const char* skipSpaces(const char* s)
{
    while (isSpace(*s)) {
        ++s;
    }
    return s;
}

// True if `s` is `word` followed by a space or the end; `rest` is what follows, spaces skipped.
bool takeWord(const char* s, const char* word, const char*& rest)
{
    const std::size_t length = std::strlen(word);
    if (std::strncmp(s, word, length) != 0 || (s[length] != '\0' && !isSpace(s[length]))) {
        return false;
    }
    rest = skipSpaces(s + length);
    return true;
}

void reply(rb::core::Span<char> out, const char* format, ...)
{
    if (out.size() == 0) {
        return;
    }
    va_list args;
    va_start(args, format);
    (void)std::vsnprintf(out.data(), out.size(), format, args);
    va_end(args);
}

// The file name without its folders, cut to fit `name`.
void baseName(const char* path, char (&name)[CassetteCommands::kNameMax])
{
    const char* base = path;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    (void)std::snprintf(name, sizeof(name), "%s", base);
}

const char* phaseName(PlayerPhase phase)
{
    switch (phase) {
    case PlayerPhase::Gap:
        return "gap";
    case PlayerPhase::Bytes:
        return "data";
    case PlayerPhase::FskWait:
        return "fsk loading";
    case PlayerPhase::FskPlay:
    case PlayerPhase::FskDrain:
        return "fsk";
    case PlayerPhase::End:
        return "end";
    }
    return "?";
}

}  // namespace

CassetteCommands::CassetteCommands(CassettePlayer& player, FskLoader& loader, TapeFiles& files,
                                   rb::core::Span<CasSegment> tableA, rb::core::Span<CasSegment> tableB) noexcept
    : player_(player), loader_(loader), files_(files), active_(tableA), spare_(tableB)
{
}

void CassetteCommands::run(const char* args, const MotorIn& motor, WaveOut& wave, rb::core::Span<char> out) noexcept
{
    (void)closeRetired();
    const char* line = skipSpaces(args == nullptr ? "" : args);
    const char* rest = nullptr;
    if (takeWord(line, "mount", rest)) {
        mount(rest, wave, out);
    } else if (takeWord(line, "status", rest) && *rest == '\0') {
        status(motor, out);
    } else if (takeWord(line, "cuts", rest) && *rest == '\0') {
        cuts(motor, wave, out);
    } else if (takeWord(line, "eject", rest) && *rest == '\0') {
        eject(wave, out);
    } else if (takeWord(line, "rewind", rest) && *rest == '\0') {
        rewind(motor, wave, out);
    } else {
        reply(out, "%s", kUsage);
    }
}

void CassetteCommands::mount(const char* args, WaveOut& wave, rb::core::Span<char> out) noexcept
{
    // The path is the rest of the line without its trailing spaces: names may have spaces.
    std::size_t length = std::strlen(args);
    while (length > 0 && isSpace(args[length - 1])) {
        --length;
    }
    if (length == 0) {
        reply(out, "usage: cas mount <path>");
        return;
    }
    if (length >= kPathMax) {
        reply(out, "path too long");
        return;
    }
    char path[kPathMax];
    std::memcpy(path, args, length);
    path[length] = '\0';

    if (!closeRetired()) {
        reply(out, "%s", kBusy);
        return;
    }
    TapeSource* fresh = files_.open(path);
    if (fresh == nullptr) {
        reply(out, "cannot open %s", path);
        return;
    }
    char name[kNameMax];
    baseName(path, name);
    const CasIndexResult index = CasIndex::build(*fresh, spare_);
    if (index.status != CasStatus::Ok) {
        files_.close(fresh);  // the mounted tape stays as it was
        switch (index.status) {
        case CasStatus::Unsupported:
            reply(out, "%s: pwm blocks are not supported", name);
            break;
        case CasStatus::Full:
            reply(out, "%s: too many blocks (max %u)", name, static_cast<unsigned>(spare_.size()));
            break;
        case CasStatus::ReadError:
            reply(out, "%s: read error", name);
            break;
        default:
            reply(out, "%s: not a valid .cas (FUJI header, cut block or baud 0)", name);
            break;
        }
        return;
    }

    unsigned data = 0;
    unsigned fsk = 0;
    for (uint32_t i = 0; i < index.count; ++i) {
        if (spare_[i].kind == SegmentKind::Data) {
            ++data;
        } else {
            fsk += spare_[i].chunks;
        }
    }
    player_.load(*fresh, rb::core::Span<const CasSegment>(spare_.data(), index.count), wave);
    // Issue #126, H3: the new tape's diagnosis starts clean, as load() does with the counters. Only here,
    // once the mount succeeded: a mount that fails keeps the mounted tape and its evidence.
    if (FskCutLog* log = player_.cutLog()) {
        log->discard();
    }
    cutsLost_ = 0;
    const rb::core::Span<CasSegment> table = active_;
    active_ = spare_;
    spare_ = table;
    TapeSource* old = source_;
    source_ = fresh;
    count_ = index.count;
    ++generation_;
    std::memcpy(name_, name, sizeof(name_));
    if (old != nullptr) {
        retired_ = old;
        (void)closeRetired();
    }
    reply(out, "mounted %s: %u data, %u fsk", name_, data, fsk);
}

// Issue #126: the runs the player cut and played again, after the position. ", cuts 0" when none; the
// causes only when there is one. Appended, so the reply still starts "<name>: " (CasTapeDeck).
void appendCuts(const CassettePlayer& player, rb::core::Span<char> out) noexcept
{
    const std::size_t used = std::strlen(out.data());
    if (used + 1 >= out.size()) {
        return;
    }
    const rb::core::Span<char> rest(out.data() + used, out.size() - used);
    if (player.fskCuts() == 0) {
        reply(rest, ", cuts 0");
        return;
    }
    reply(rest, ", cuts %u (dry %u, output %u, loader %u, motor %u, switch %u)",
          static_cast<unsigned>(player.fskCuts()), static_cast<unsigned>(player.fskCuts(FskCutCause::Dry)),
          static_cast<unsigned>(player.fskCuts(FskCutCause::Output)),
          static_cast<unsigned>(player.fskCuts(FskCutCause::Loader)),
          static_cast<unsigned>(player.fskCuts(FskCutCause::Motor)),
          static_cast<unsigned>(player.fskCuts(FskCutCause::Switch)));
}

void CassetteCommands::status(const MotorIn& motor, rb::core::Span<char> out) const noexcept
{
    const char* motorText = motor.on() ? "on" : "off";
    if (source_ == nullptr) {
        reply(out, "no tape, motor %s", motorText);  // MOTOR is worth seeing before a tape (AC9)
        return;
    }
    if (position_ != nullptr) {
        if (position_->atEnd()) {
            reply(out, "%s: end, motor %s", name_, motorText);
        } else {
            reply(out, "%s: segment %u/%u, %s, motor %s", name_, static_cast<unsigned>(position_->segment() + 1),
                  static_cast<unsigned>(count_), position_->phase(), motorText);
        }
        return;
    }
    if (player_.atEnd()) {
        reply(out, "%s: end, motor %s", name_, motorText);
        appendCuts(player_, out);
        return;
    }
    reply(out, "%s: segment %u/%u, %s, motor %s%s", name_, static_cast<unsigned>(player_.segment() + 1),
          static_cast<unsigned>(count_), phaseName(player_.phase()), motorText,
          player_.blocked() ? ", run too big" : "");
    appendCuts(player_, out);
}

// Issue #126, H1: the next cut the player logged, one per call. Nothing is printed while the tape plays:
// the console would share the time of a signal going out. Read on the loop, as the player writes it.
void CassetteCommands::cuts(const MotorIn& motor, const WaveOut& wave, rb::core::Span<char> out) noexcept
{
    FskCutLog* log = player_.cutLog();
    if (log == nullptr) {
        reply(out, "cuts: not logged");
        return;
    }
    if (motor.on() || !wave.idle()) {
        reply(out, "cuts: tape playing (%s); ask with the tape stopped", motor.on() ? "motor on" : "signal on");
        return;
    }
    FskCutEvent cut;
    if (!log->take(cut, cutsLost_)) {
        if (cutsLost_ == 0) {
            reply(out, "cuts: none");
        } else {
            reply(out, "cuts: none, %u lost", static_cast<unsigned>(cutsLost_));
        }
        return;
    }
    reply(out, "cut %u (%s) at %u ms: segment %u, offset %u, prepared %u of %u values",
          static_cast<unsigned>(cut.number), fskCutCauseName(cut.cause), static_cast<unsigned>(cut.timeMs),
          static_cast<unsigned>(cut.segment + 1), static_cast<unsigned>(cut.offset),
          static_cast<unsigned>(cut.valuesPrepared), static_cast<unsigned>(cut.runValues));
    if (cutsLost_ != 0) {
        const std::size_t used = std::strlen(out.data());
        if (used + 1 < out.size()) {
            reply(rb::core::Span<char>(out.data() + used, out.size() - used), ", %u lost",
                  static_cast<unsigned>(cutsLost_));
        }
    }
}

void CassetteCommands::eject(WaveOut& wave, rb::core::Span<char> out) noexcept
{
    if (source_ == nullptr) {
        reply(out, "no tape");
        return;
    }
    if (!closeRetired()) {
        reply(out, "%s", kBusy);
        return;
    }
    player_.unload(wave);
    retired_ = source_;
    source_ = nullptr;
    count_ = 0;
    ++generation_;
    reply(out, "ejected %s", name_);
    name_[0] = '\0';
    (void)closeRetired();
}

void CassetteCommands::rewind(const MotorIn& motor, WaveOut& wave, rb::core::Span<char> out) noexcept
{
    if (source_ == nullptr) {
        reply(out, "no tape");
        return;
    }
    // control-rebobinado-cas T0 (CA3): MOTOR is read here, on the task that plays the tape, so it cannot
    // move between this read and the rewind. With MOTOR on the tape is playing: it stays where it is.
    if (motor.on()) {
        reply(out, "motor on");
        return;
    }
    player_.rewind(wave);
    ++generation_;
    reply(out, "rewound %s", name_);
}

// The producer is done with a tape once it is no longer loading it: stopped, failed, final,
// or already loading another one (the player starts it only after the previous one stopped).
bool CassetteCommands::closeRetired() noexcept
{
    if (retired_ == nullptr) {
        return true;
    }
    if (loader_.state() == LoaderState::Loading && loader_.source() == retired_) {
        return false;
    }
    files_.close(retired_);
    retired_ = nullptr;
    return true;
}

}  // namespace rb::cassette
