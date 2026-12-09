#pragma once

// CassettePlayer (spec cassette-cas, C104, AC5): plays an indexed tape like a real
// cassette, through three ports the platform provides (MotorIn, ByteOut, WaveOut).
//
// - The tape moves only while MOTOR is on. Each segment waits its gap first.
// - Data: the rate is sent when it changes, then the record's bytes paced at 10 bits per
//   byte by the clock (start bit, 8 data bits, stop bit), at most 512 per send, read from
//   the tape as they go. MOTOR off freezes the record where it is; it goes on from there.
//   A refused send does not move the tape and the refused time is not owed.
//   (Logic of C002, by the same author.)
// - Fsk: the run's loader starts as the gap begins; after the gap the signal waits for the
//   loader's start gate, then its portions are pushed to WaveOut, which plays them at its
//   own pace. MOTOR off in the gap or before the gate opens freezes, as for a record, and
//   the loader keeps loading. If MOTOR drops once the signal has started, the signal stops
//   at once, DATA IN goes back to idle mark (WaveOut::stop) and the loader stops; when
//   MOTOR comes back, the same run is played again from its gap. Adapted from the owner's own code (FujiNet PR #1804, commit
//   7d84b91, cassette_fsk_stop_tx; PR #1756, cassette.cpp: "replay the same run from the
//   same point next call"), under ADR-012 amendment 1.
// - Underrun (cassette-cas-paridad D1): a real-time WaveOut that goes idle before the run has
//   been pushed whole ran dry mid-run. The signal is not resumed from the middle: the run is
//   played again from its gap, as the owner's beta does on CassetteFSKStatus::underrun (FujiNet
//   PR #1773, FSKNext::underrun). A run is whole once every value of its length was pushed, even
//   before the loader says Final. A cut after the last push (in FskDrain) is seen through
//   WaveOut::cuts(), read when the signal starts: idle() alone would take it as the run's end.
//
// tick() runs on the cassette loop and never allocates (ADR-011). The loader's producer
// (FskLoader::step) runs elsewhere: another task on the ESP32, the test in the host.

#include <cstdint>

#include "rb/cassette/cas_index.hpp"
#include "rb/cassette/fsk_cut_log.hpp"
#include "rb/cassette/fsk_loader.hpp"
#include "rb/cassette/fsk_wave.hpp"
#include "rb/cassette/tape_source.hpp"
#include "rb/core/span.hpp"

namespace rb::cassette {

// The Atari's MOTOR line.
class MotorIn {
public:
    virtual bool on() const = 0;

protected:
    ~MotorIn() = default;
};

// Bytes on DATA IN at a rate (UART on the ESP32).
class ByteOut {
public:
    virtual bool setBaud(uint32_t baud) = 0;                     // false: try again later
    virtual bool send(rb::core::Span<const uint8_t> bytes) = 0;  // false: busy, nothing taken
    // Everything sent has left DATA IN (menu-cinta T9a.4): nothing in a ring, a FIFO or the shift
    // register. A ByteOut that cannot tell answers false.
    virtual bool drained() const = 0;
    // Issue #126: the hardware sets the pace of what send() takes (a UART: each byte leaves at the line's rate).
    // The player then offers a record's bytes as fast as they are taken and ends the record only once drained().
    // False (the default): the player paces the bytes by its own clock, as a tape would (DiscardByteOut).
    virtual bool paced() const { return false; }

protected:
    ~ByteOut() = default;
};

// The FSK signal on DATA IN (RMT on the ESP32).
class WaveOut {
public:
    virtual bool push(const FskPortion& portion) = 0;  // false: queue full, nothing taken
    virtual bool idle() const = 0;                      // everything pushed has played
    virtual void stop() = 0;                            // drop the queue, DATA IN to idle mark
    // Plays at the signal's own pace (the RMT): idle() before the player has pushed the whole run
    // means the signal ran dry mid-run. False for outputs that play at once or drive nothing.
    virtual bool realTime() const { return false; }
    // Runs this output ended before their end (ran dry, or could not play), counted since it was
    // built and never reset. idle() cannot tell a cut from an end; this can (review H1, PR #121).
    virtual uint32_t cuts() const { return 0; }
    // Portions taken by push() and not played yet (panel-cinta-fsk, display only). 0: plays at once.
    virtual uint32_t queued() const { return 0; }

protected:
    ~WaveOut() = default;
};

enum class PlayerPhase : uint8_t { Gap, Bytes, FskWait, FskPlay, FskDrain, End };

class CassettePlayer {
public:
    static constexpr uint32_t kMaxSend = 512;
    static constexpr uint64_t kBitsPerByte = 10;
    static constexpr uint64_t kUsPerSecond = 1000000;

    explicit CassettePlayer(FskLoader& loader) noexcept : loader_(loader) {}

    // `source` and `segments` (from CasIndex) stay owned by the caller while loaded.
    void load(TapeSource& source, rb::core::Span<const CasSegment> segments, WaveOut& wave) noexcept;
    void unload(WaveOut& wave) noexcept;
    void rewind(WaveOut& wave) noexcept;

    void tick(uint64_t nowUs, const MotorIn& motor, ByteOut& bytes, WaveOut& wave) noexcept;

    // The owner passes other outputs to tick() from now on (menu-cinta T9a.3). Called between two
    // ticks, so no send() or push() is ever in progress: every byte goes whole to one output.
    // `previousDrove`: the old outputs reached DATA IN (false for discard).
    // - The rate is sent again to the new ByteOut before its first byte.
    // - From outputs that drove DATA IN: a record goes on from the byte where it is (nothing lost or
    //   sent twice); an FSK signal already started on `previous` is cut there (stop(), DATA IN to idle
    //   mark) and the run is played again from its gap, as for a MOTOR drop; a run that had already
    //   played to its end is not played again.
    // - From outputs that did not (review of PR #102): the Atari got nothing of the current segment, so
    //   a record or run already begun is played again, whole, from its gap, even if discard "played"
    //   it to its end.
    void changeOutputs(WaveOut& previous, bool previousDrove) noexcept;

    // Issue #126 (H6.2): the live line that carried the record was given back with UART2 empty (giveBack() == Uart,
    // CassetteTick::answer()). A record whose every byte that line took (S1) is delivered: the next segment, no
    // clock, no read, no send. Anything else (S0, a record another output took, a run, a gap) is left as it is.
    void lineEmptied() noexcept;

    bool loaded() const noexcept { return source_ != nullptr; }
    // The tape has played to its end and nothing of it is still on its way out (menu-cinta T9a.4,
    // TapeProgress): a tape is loaded, its last part is done, `bytes` is drained and `wave` is idle.
    // False again after rewind() or unload(). Pass the outputs the last tick played into.
    bool ended(const ByteOut& bytes, const WaveOut& wave) const noexcept;
    bool atEnd() const noexcept { return segment_ >= segments_.size(); }
    uint32_t segment() const noexcept { return segment_; }
    uint32_t segmentCount() const noexcept { return static_cast<uint32_t>(segments_.size()); }
    // panel-cinta-fsk (display only): the share, 0..100, of the current FSK run's values played: taken whole by
    // WaveOut (N2, PR #141) less the portions still in its queue (queued(), of the last tick's output); 0 in its
    // gap, before its gate or after a replay restarts it. kNoRun on a record, at the end or with no tape.
    static constexpr uint32_t kNoRun = 0xff;
    // panel-cinta-tiempo (display only), in ms: the tape's length (CasSegment::ms, gaps included) and the time it
    // has played: segments done, plus the current one's gap, its bytes sent, or the real time since its FSK signal
    // started (never past the segment). A run played again starts again; the end gives the length.
    uint32_t totalMs() const noexcept { return totalMs_; }
    uint32_t elapsedMs() const noexcept;
    uint32_t runPercent() const noexcept;
    PlayerPhase phase() const noexcept { return atEnd() ? PlayerPhase::End : phase_; }
    uint32_t fskRestarts() const noexcept { return fskRestarts_; }
    uint32_t fskUnderruns() const noexcept { return fskUnderruns_; }  // runs replayed: the signal ran dry
    // Issue #126 (diagnosis only): every run cut and played again from its gap, one per replay, by cause;
    // reset by load(). The log, when set, gets one event per cut; it is never read here.
    void setCutLog(FskCutLog* log) noexcept { cutLog_ = log; }
    FskCutLog* cutLog() const noexcept { return cutLog_; }
    uint32_t fskCuts() const noexcept { return cutsTotal_; }
    uint32_t fskCuts(FskCutCause cause) const noexcept
    {
        const auto i = static_cast<std::size_t>(cause);
        return i < kFskCutCauses ? cuts_[i] : 0;
    }
    // A run that does not fit the loader's bank: the tape cannot go past it.
    bool blocked() const noexcept { return blocked_; }

private:
    void enterSegment() noexcept;
    void nextSegment() noexcept;
    enum class FskProgress : uint8_t { More, Done, Failed };

    void cutFsk(WaveOut& wave) noexcept;
    void restartRun(WaveOut& wave) noexcept;
    void noteCut(FskCutCause cause) noexcept;  // before restartRun(): counts it and logs it, changes nothing
    bool startLoader(const CasSegment& segment) noexcept;
    bool playBytes(const CasSegment& segment, ByteOut& bytes) noexcept;  // true: segment done
    bool playBytesPaced(const CasSegment& segment, ByteOut& bytes) noexcept;  // true: all taken and drained
    bool emptiedWithMotorOff(const ByteOut& bytes) const noexcept;  // issue #126 (H6.1): S2 on the live line
    bool takenByThePacedLine() const noexcept;  // issue #126 (H6.1/H6.2): every byte taken by a paced output
    void deliver() noexcept;
    void preloadNextRun() noexcept;
    void dropPreload() noexcept;                    // issue #126 (H6.1/H6.2): the record counts as played
    bool wasCut(const WaveOut& wave) const noexcept;  // the output cut this run since its signal started
    FskProgress playFsk(WaveOut& wave) noexcept;

    FskLoader& loader_;
    TapeSource* source_ = nullptr;
    rb::core::Span<const CasSegment> segments_;
    uint32_t segment_ = 0;
    PlayerPhase phase_ = PlayerPhase::Gap;
    uint64_t phaseUs_ = 0;   // time already spent in the gap
    uint64_t budgetUs_ = 0;  // tape time not yet used
    uint64_t scaled_ = 0;    // in Bytes: unused time times the rate (us * baud)
    uint32_t sentInRecord_ = 0;
    uint32_t pacedInRecord_ = 0;  // issue #126 (H6.1): record bytes a paced output took
    uint32_t sentBaud_ = 0;  // 0: no rate sent since load or rewind
    uint64_t lastNowUs_ = 0;
    bool haveNow_ = false;
    bool motorWasOn_ = false;
    bool loaderStarted_ = false;
    bool preloaded_ = false;  // issue #126 (A2.1): the next run's loader was started in S1
    FskWave wave_;
    uint32_t valueAt_ = 0;     // next run value not handed to wave_ yet
    bool pieceOpen_ = false;   // wave_ holds a piece not fully played
    bool havePortion_ = false; // portion_ was refused by WaveOut: push it first
    bool pushedInRun_ = false; // WaveOut took a portion of this run since it (re)started
    uint32_t cutsAtStart_ = 0; // WaveOut::cuts() when this run's signal started
    FskPortion portion_{};
    uint32_t fskRestarts_ = 0;
    uint32_t fskUnderruns_ = 0;
    FskCutLog* cutLog_ = nullptr;
    const WaveOut* lastWave_ = nullptr;  // the last tick's output, read by runPercent() only
    uint32_t totalMs_ = 0;       // panel-cinta-tiempo: sum of the segments' ms
    uint32_t doneMs_ = 0;        // ms of the segments before segment_
    uint64_t signalAtUs_ = 0;    // when the current run's signal started (lastNowUs_)
    uint32_t cuts_[kFskCutCauses] = {};
    uint32_t cutsTotal_ = 0;
    bool blocked_ = false;
    uint8_t buffer_[kMaxSend] = {};
    uint32_t buffered_ = 0;  // paced: record bytes read into buffer_ (from sentInRecord_ on), not taken yet
};

}  // namespace rb::cassette
