#include "rb/cassette/cassette_player.hpp"

namespace rb::cassette {

namespace {

constexpr uint64_t kByteCost = CassettePlayer::kBitsPerByte * CassettePlayer::kUsPerSecond;  // in us * baud

}  // namespace

void CassettePlayer::load(TapeSource& source, rb::core::Span<const CasSegment> segments, WaveOut& wave) noexcept
{
    cutFsk(wave);
    source_ = &source;
    segments_ = segments;
    sentBaud_ = 0;
    fskRestarts_ = 0;
    fskUnderruns_ = 0;
    for (uint32_t& n : cuts_) {
        n = 0;
    }
    cutsTotal_ = 0;
    totalMs_ = 0;
    for (const CasSegment& s : segments) {
        totalMs_ += s.ms;
    }
    doneMs_ = 0;
    segment_ = 0;
    enterSegment();
}

void CassettePlayer::unload(WaveOut& wave) noexcept
{
    cutFsk(wave);
    source_ = nullptr;
    segments_ = {};
    totalMs_ = 0;
    doneMs_ = 0;
    segment_ = 0;
    enterSegment();
}

void CassettePlayer::rewind(WaveOut& wave) noexcept
{
    cutFsk(wave);
    sentBaud_ = 0;
    doneMs_ = 0;
    segment_ = 0;
    enterSegment();
}

uint32_t CassettePlayer::elapsedMs() const noexcept
{
    if (!loaded() || atEnd()) {
        return totalMs_;
    }
    const CasSegment& s = segments_[segment_];
    uint64_t us = phaseUs_;  // in the gap
    if (phase_ == PlayerPhase::Bytes) {
        us = uint64_t{s.gapMs} * 1000u + uint64_t{sentInRecord_} * 10000000u / s.baud;
    } else if (phase_ == PlayerPhase::FskWait) {
        us = uint64_t{s.gapMs} * 1000u;
    } else if (phase_ == PlayerPhase::FskPlay || phase_ == PlayerPhase::FskDrain) {
        us = uint64_t{s.gapMs} * 1000u + (lastNowUs_ - signalAtUs_);
    }
    const uint64_t ms = us / 1000u;
    return doneMs_ + static_cast<uint32_t>(ms < s.ms ? ms : s.ms);
}

uint32_t CassettePlayer::runPercent() const noexcept
{
    if (atEnd() || segments_[segment_].kind != SegmentKind::Fsk) {
        return kNoRun;
    }
    if (phase_ != PlayerPhase::FskPlay && phase_ != PlayerPhase::FskDrain) {
        return 0;  // wave_ is reset when the signal starts
    }
    uint64_t taken = wave_.valuesDone();
    if (taken != 0 && (havePortion_ || wave_.midValue())) {
        --taken;  // the value WaveOut has not taken whole yet
    }
    const uint32_t waiting = lastWave_ != nullptr ? lastWave_->queued() : 0u;
    taken = taken > waiting ? taken - waiting : 0u;  // a portion is a value but for long ones: never ahead
    const uint64_t runValues = segments_[segment_].length / 2u;
    if (runValues == 0 || taken >= runValues) {
        return 100;
    }
    return static_cast<uint32_t>(taken * 100u / runValues);
}

void CassettePlayer::enterSegment() noexcept
{
    phase_ = PlayerPhase::Gap;
    phaseUs_ = 0;
    budgetUs_ = 0;
    scaled_ = 0;
    sentInRecord_ = 0;
    pacedInRecord_ = 0;
    buffered_ = 0;
    loaderStarted_ = false;
    valueAt_ = 0;
    pieceOpen_ = false;
    havePortion_ = false;
    pushedInRun_ = false;
    blocked_ = false;
}

void CassettePlayer::nextSegment() noexcept
{
    const uint64_t carry = budgetUs_;
    const bool preloaded = preloaded_;
    preloaded_ = false;
    doneMs_ += segments_[segment_].ms;
    ++segment_;
    enterSegment();
    budgetUs_ = carry;           // leftover tape time goes on into the next segment
    loaderStarted_ = preloaded;  // A2.1: the run's loader was started while the record drained
}

// Stops a run that is loading or playing: no more signal, DATA IN to idle mark, the
// producer stops. Nothing to do for a record.
void CassettePlayer::cutFsk(WaveOut& wave) noexcept
{
    dropPreload();
    if (loaderStarted_) {
        loader_.requestStop();
    }
    if (phase_ == PlayerPhase::FskPlay || phase_ == PlayerPhase::FskDrain) {
        wave.stop();
    }
    loaderStarted_ = false;
}

void CassettePlayer::tick(uint64_t nowUs, const MotorIn& motor, ByteOut& bytes, WaveOut& wave) noexcept
{
    lastWave_ = &wave;
    const bool on = motor.on();
    // Only time with MOTOR on at both ends counts; a clock that goes back counts nothing.
    const uint64_t delta = haveNow_ && motorWasOn_ && on && nowUs > lastNowUs_ ? nowUs - lastNowUs_ : 0;
    if (!haveNow_ || nowUs > lastNowUs_) {
        lastNowUs_ = nowUs;
    }
    haveNow_ = true;
    const bool dropped = motorWasOn_ && !on;
    motorWasOn_ = on;
    if (!loaded() || atEnd()) {
        return;
    }
    if (dropped && phase_ == PlayerPhase::FskDrain && wave.idle() && !wasCut(wave)) {
        // The run had already played to its end: nothing to cut or replay.
        loaderStarted_ = false;
        nextSegment();
    } else if (dropped && (phase_ == PlayerPhase::FskPlay || phase_ == PlayerPhase::FskDrain)) {
        // The signal had started, or the output cut it: stop it now and play the run again from its
        // gap (PR #1804; review H1 of PR #121).
        const bool cut = wasCut(wave);
        if (cut) {
            ++fskUnderruns_;
        }
        noteCut(cut ? FskCutCause::Output : FskCutCause::Motor);
        restartRun(wave);
        return;
    }
    if (atEnd()) {
        return;
    }
    if (!on && emptiedWithMotorOff(bytes)) {
        // Issue #126 (H6.1): every byte of the record was taken by the live paced output and UART2 is empty (S2):
        // the record is delivered, as FujiNet writes a record and flushes it whatever MOTOR does. Nothing else in
        // this tick: no clock, no tape read, no send; the next gap counts only with MOTOR on.
        deliver();
        return;
    }

    const CasSegment& first = segments_[segment_];
    if (first.kind == SegmentKind::Fsk && phase_ == PlayerPhase::Gap && !loaderStarted_) {
        // Load during the gap, even with MOTOR off (the owner preloads before playing).
        (void)startLoader(first);
    }
    if (!on || blocked_) {
        return;  // MOTOR off: the stopped time never counts
    }
    budgetUs_ += delta;

    while (!atEnd()) {
        const CasSegment& segment = segments_[segment_];
        if (segment.kind == SegmentKind::Fsk && phase_ == PlayerPhase::Gap && !loaderStarted_ &&
            !startLoader(segment)) {
            phaseUs_ += budgetUs_;  // the gap goes on while the previous producer stops
            budgetUs_ = 0;
            const uint64_t gapUs = static_cast<uint64_t>(segment.gapMs) * 1000u;
            phaseUs_ = phaseUs_ < gapUs ? phaseUs_ : gapUs;
            return;
        }
        switch (phase_) {
        case PlayerPhase::Gap: {
            const uint64_t need = static_cast<uint64_t>(segment.gapMs) * 1000u - phaseUs_;
            if (budgetUs_ < need) {
                phaseUs_ += budgetUs_;
                budgetUs_ = 0;
                return;
            }
            budgetUs_ -= need;
            phaseUs_ = 0;
            phase_ = segment.kind == SegmentKind::Data ? PlayerPhase::Bytes : PlayerPhase::FskWait;
            scaled_ = 0;
            continue;
        }
        case PlayerPhase::Bytes:
            if (!playBytes(segment, bytes)) {
                preloadNextRun();
                return;
            }
            nextSegment();
            continue;
        case PlayerPhase::FskWait: {
            budgetUs_ = 0;  // the signal sets its own pace
            const StartGate gate = loader_.startGate();
            if (gate == StartGate::Waiting) {
                return;
            }
            if (gate == StartGate::Failed) {
                // Fail safe, as the owner's: load the same run again.
                loaderStarted_ = false;
                (void)startLoader(segment);
                return;
            }
            wave_.reset();
            signalAtUs_ = lastNowUs_;
            cutsAtStart_ = wave.cuts();
            phase_ = PlayerPhase::FskPlay;
            continue;
        }
        case PlayerPhase::FskPlay: {
            budgetUs_ = 0;
            const bool cut = wasCut(wave);
            if ((pushedInRun_ && wave.realTime() && wave.idle()) || cut) {
                ++fskUnderruns_;  // ran dry mid-run: played again from its gap, never resumed
                noteCut(cut ? FskCutCause::Output : FskCutCause::Dry);
                restartRun(wave);
                return;
            }
            const FskProgress progress = playFsk(wave);
            if (progress == FskProgress::More) {
                return;
            }
            if (progress == FskProgress::Failed) {
                // The loader failed after the signal started: fail safe, as the owner's,
                // the same run again from its gap.
                noteCut(FskCutCause::Loader);
                restartRun(wave);
                return;
            }
            phase_ = PlayerPhase::FskDrain;
            continue;
        }
        case PlayerPhase::FskDrain:
            budgetUs_ = 0;
            if (wasCut(wave)) {
                ++fskUnderruns_;  // cut after the last push: its end never reached DATA IN (H1)
                noteCut(FskCutCause::Output);
                restartRun(wave);
                return;
            }
            if (!wave.idle()) {
                return;
            }
            loaderStarted_ = false;
            nextSegment();
            continue;
        case PlayerPhase::End:
            return;
        }
    }
}

bool CassettePlayer::ended(const ByteOut& bytes, const WaveOut& wave) const noexcept
{
    return loaded() && atEnd() && bytes.drained() && wave.idle();
}

void CassettePlayer::changeOutputs(WaveOut& previous, bool previousDrove) noexcept
{
    sentBaud_ = 0;  // the new ByteOut has not been given the rate
    dropPreload();  // A2.1: a change of output stops the preload; S1 on the new output starts it again
    if (!loaded() || atEnd()) {
        return;
    }
    const bool runStarted = phase_ == PlayerPhase::FskPlay || phase_ == PlayerPhase::FskDrain;
    if (!previousDrove) {
        // Nothing of the current segment reached DATA IN: one already begun is played again, whole.
        if (runStarted) {
            noteCut(FskCutCause::Switch);
            restartRun(previous);
        } else if (phase_ == PlayerPhase::Bytes && sentInRecord_ > 0) {
            enterSegment();
        }
        return;
    }
    if (phase_ == PlayerPhase::FskDrain && previous.idle() && !wasCut(previous)) {
        // The run already played to its end on the old output: nothing to cut or replay.
        loaderStarted_ = false;
        nextSegment();
    } else if (phase_ == PlayerPhase::FskPlay || phase_ == PlayerPhase::FskDrain) {
        // The signal had started on the old output, or the old output cut it: stop it there, the
        // whole run again on the new one.
        const bool cut = wasCut(previous);
        if (cut) {
            ++fskUnderruns_;
        }
        noteCut(cut ? FskCutCause::Output : FskCutCause::Switch);
        restartRun(previous);
    }
}

// Sends the record's bytes the clock allows. True once the whole record is out.
bool CassettePlayer::playBytes(const CasSegment& segment, ByteOut& bytes) noexcept
{
    if (sentBaud_ != segment.baud) {
        if (!bytes.setBaud(segment.baud)) {
            return false;  // try again on the next tick
        }
        sentBaud_ = segment.baud;
    }
    if (bytes.paced()) {
        return playBytesPaced(segment, bytes);
    }
    buffered_ = 0;  // the clocked path reads the tape itself
    scaled_ += budgetUs_ * segment.baud;
    budgetUs_ = 0;
    while (sentInRecord_ < segment.length) {
        const uint64_t remaining = segment.length - sentInRecord_;
        uint64_t count = scaled_ / kByteCost;
        count = count < remaining ? count : remaining;
        count = count < kMaxSend ? count : kMaxSend;
        if (count == 0) {
            return false;
        }
        const rb::core::Span<uint8_t> part(buffer_, static_cast<std::size_t>(count));
        if (!source_->read(segment.offset + sentInRecord_, part) || !bytes.send(part)) {
            // The tape does not move, and the refused time is not owed: no burst afterwards.
            scaled_ = scaled_ < kByteCost ? scaled_ : kByteCost;
            return false;
        }
        scaled_ -= count * kByteCost;
        sentInRecord_ += static_cast<uint32_t>(count);
    }
    budgetUs_ = scaled_ / segment.baud;  // leftover time carries into the next segment
    scaled_ = 0;
    return true;
}

// Issue #126 (design b47c199, alternative A): the output's hardware sets the pace, so the record goes out as fast
// as send() takes it, as FujiNet writes a record whole and flushes it. Each tick offers the next bytes; a refused
// offer is halved down to one byte, so the offers follow the output's effective room without assuming it (with
// kMaxSend = 512, at most ten refusals a tick, then one success per size). A refusal takes nothing and owes no time.
// The record ends only once drained(): its last byte has left the line, and the next gap counts from then.
bool CassettePlayer::playBytesPaced(const CasSegment& segment, ByteOut& bytes) noexcept
{
    budgetUs_ = 0;  // the line keeps the record's time: none is carried into the next gap
    scaled_ = 0;
    uint32_t offer = kMaxSend;
    while (sentInRecord_ < segment.length) {
        if (buffered_ == 0) {
            const uint32_t remaining = segment.length - sentInRecord_;
            const uint32_t count = remaining < kMaxSend ? remaining : kMaxSend;
            if (!source_->read(segment.offset + sentInRecord_, rb::core::Span<uint8_t>(buffer_, count))) {
                return false;  // the tape does not move: try again on the next tick
            }
            buffered_ = count;
        }
        offer = offer < buffered_ ? offer : buffered_;
        while (!bytes.send(rb::core::Span<const uint8_t>(buffer_, offer))) {
            if (offer == 1) {
                return false;  // nothing fits now: the rest on the next tick
            }
            offer = (offer + 1) / 2;
        }
        sentInRecord_ += offer;
        pacedInRecord_ += offer;
        buffered_ -= offer;
        for (uint32_t i = 0; i < buffered_; ++i) {
            buffer_[i] = buffer_[i + offer];
        }
    }
    return bytes.drained();
}

// Starts the loader for `segment` once the previous producer is no longer inside step()
// (FskLoader::start is not thread-safe with step): while a stop is pending the state stays
// Loading, and only the producer moves it on. False while waiting, or if blocked.
// Issue #126 (H6.1): the record is in S2 on the live line. Never a gap-only record, never from S0 (a byte not
// taken), never with bytes another output took (the discard output, or a clocked one), never with UART2 not empty.
bool CassettePlayer::emptiedWithMotorOff(const ByteOut& bytes) const noexcept
{
    return takenByThePacedLine() && bytes.paced() && bytes.drained();
}

bool CassettePlayer::takenByThePacedLine() const noexcept
{
    if (!loaded() || atEnd()) {
        return false;
    }
    const CasSegment& segment = segments_[segment_];
    return phase_ == PlayerPhase::Bytes && segment.kind == SegmentKind::Data && segment.length > 0 &&
           sentInRecord_ == segment.length && pacedInRecord_ == segment.length;
}

void CassettePlayer::deliver() noexcept
{
    budgetUs_ = 0;
    scaled_ = 0;
    nextSegment();
}

// Issue #126 (A2.1): every byte of the record is on the live paced line (S1) and the next segment is an FSK run:
// start its loader now (FskLoader::start reads nothing and touches no pin; the producer reads). Nothing is pushed
// before drained(): the run's phases come only after the record ends. A start that fails is left to the gap, as before.
void CassettePlayer::preloadNextRun() noexcept
{
    if (preloaded_ || blocked_ || !takenByThePacedLine() || segment_ + 1 >= segments_.size()) {
        return;
    }
    const CasSegment& next = segments_[segment_ + 1];
    if (next.kind != SegmentKind::Fsk || loader_.state() == LoaderState::Loading) {
        return;
    }
    preloaded_ = loader_.start(*source_, next);
}

void CassettePlayer::dropPreload() noexcept
{
    if (preloaded_) {
        loader_.requestStop();
        preloaded_ = false;
    }
}

void CassettePlayer::lineEmptied() noexcept
{
    if (takenByThePacedLine()) {
        deliver();
    }
}

bool CassettePlayer::wasCut(const WaveOut& wave) const noexcept
{
    return wave.realTime() && wave.cuts() != cutsAtStart_;
}

bool CassettePlayer::startLoader(const CasSegment& segment) noexcept
{
    if (blocked_) {
        return false;
    }
    if (loader_.state() == LoaderState::Loading) {
        return false;  // the previous run's producer has not stopped yet
    }
    loaderStarted_ = loader_.start(*source_, segment);
    blocked_ = !loaderStarted_;
    return loaderStarted_;
}

// Issue #126, diagnosis only: called right before restartRun(), while the cut run's place is still known.
// Counts and copies; no allocation, no lock, and nothing it does changes what plays.
void CassettePlayer::noteCut(FskCutCause cause) noexcept
{
    const auto i = static_cast<std::size_t>(cause);
    if (i < kFskCutCauses) {
        ++cuts_[i];
    }
    ++cutsTotal_;
    if (cutLog_ == nullptr || atEnd()) {
        return;
    }
    const CasSegment& segment = segments_[segment_];
    FskCutEvent event;
    event.number = cutsTotal_;
    event.timeMs = static_cast<uint32_t>(lastNowUs_ / 1000u);
    event.segment = segment_;
    event.offset = segment.offset;
    event.valuesPrepared = valueAt_;
    event.runValues = segment.length / 2u;
    event.cause = cause;
    cutLog_->record(event);
}

void CassettePlayer::restartRun(WaveOut& wave) noexcept
{
    cutFsk(wave);
    ++fskRestarts_;
    enterSegment();
}

// Pushes every published portion WaveOut takes.
CassettePlayer::FskProgress CassettePlayer::playFsk(WaveOut& wave) noexcept
{
    for (;;) {
        if (havePortion_) {
            if (!wave.push(portion_)) {
                return FskProgress::More;  // queue full: the same portion first, next time
            }
            havePortion_ = false;
            pushedInRun_ = true;
        }
        if (pieceOpen_) {
            if (wave_.next(portion_)) {
                havePortion_ = true;
                continue;
            }
            pieceOpen_ = false;
        }
        const rb::core::Span<const uint8_t> piece = loader_.piece(valueAt_);
        if (piece.size() == 0) {
            const LoaderState state = loader_.state();
            const uint64_t runValues = segments_[segment_].length / 2u;
            if ((state == LoaderState::Final && valueAt_ >= loader_.published()) || valueAt_ >= runValues) {
                return FskProgress::Done;  // every value of the run was pushed
            }
            if (state == LoaderState::Failed || state == LoaderState::Stopped) {
                return FskProgress::Failed;
            }
            return FskProgress::More;  // the loader is behind
        }
        wave_.setValues(piece);
        valueAt_ += static_cast<uint32_t>(piece.size() / 2u);
        pieceOpen_ = true;
    }
}

}  // namespace rb::cassette
