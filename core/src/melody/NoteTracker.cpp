#include "m2m/melody/NoteTracker.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace m2m
{

namespace
{
    constexpr float kSilentDb = -120.0f;
    constexpr float kStaleAttackMs = 150.0f; // an older level onset no longer counts as this note's attack
    constexpr float kOnsetLatchMs = 40.0f;   // how long an onset waits for a usable frame to retrigger
    constexpr float kRetriggerDipDb = 3.0f;  // the level must have dipped this much since the note began

    // Note lock.
    // The settle window counts as "settled" when its trimmed spread is at most
    // kLockSpreadCents AND its least-squares slope at most kLockMaxSlope.
    // The slope test is what keeps scoops from choosing the note: a scoop
    // moves 10-25 semitones/s, an unsteady singer's slow wander < 4.
    constexpr float kLockSpreadCents = 60.0f;
    constexpr float kLockMaxSlope = 4.5f;      // semitones per second
    constexpr double kLockCentreSeconds = 0.1;  // big-leap reference: one-pole average of the held pitch
    constexpr float kLockMaxExtraMs = 60.0f;   // not settled: choose anyway this long after the window filled
    constexpr float kLockSettleMinMs = 5.0f, kLockSettleMaxMs = 150.0f;

    // Note lock with vibrato.
    constexpr float kApproachSemis = 0.03f;    // a rise/fall this big into the settle window is an approach
    constexpr float kApproachBothSemis = 0.1f; // both this big: it may have been either
    constexpr float kProvisionalMs = 160.0f;   // a note reached by an approach: how long a swing back waits for the turn
    constexpr float kVibLeapMargin = 0.2f;     // vibrato leap band: at least the extent + this (semitones)
    constexpr float kTentativeMs = 160.0f;     // a single vibrato-like swing must be confirmed by the next within this
    constexpr float kTurnLateMs = 125.0f;      // never-settled note: its turn may come this long after the note-on
    constexpr float kVibHoldMs = 250.0f;       // the vibrato leap test stays on this long after vibrato was last present
    constexpr float kVibLeapSkipMs = 10.0f;    // a vibrato leap's first frames (the blurred step) do not count
    constexpr float kModelMarginSemis = 0.2f;  // the phase-model centre must be this far inside a note
    constexpr float kVibLeapMaxWaitMs = 120.0f; // a vibrato leap's new centre: chosen at the latest this long after the leap test
}

void NoteTracker::prepare (double sampleRate, int hopSamples) noexcept
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hop = std::max (0, hopSamples);
    vib.prepare (sr);
    updateDerived();
    reset();
}

void NoteTracker::setParams (const NoteTrackerParams& p) noexcept
{
    params = p;
    updateDerived();
}

std::int64_t NoteTracker::msToSamples (float ms) const noexcept
{
    if (! (ms > 0.0f))
        return 0;
    return static_cast<std::int64_t> (std::llround (static_cast<double> (ms) * 0.001 * sr));
}

std::int64_t NoteTracker::msToFrameSamples (float ms) const noexcept
{
    const auto samples = msToSamples (ms);
    if (hop <= 0)
        return samples;
    // Waits measured between frame times: round to the nearest whole number of
    // frames, so 10 ms at 44.1 kHz (441 samples) waits 5 hops of 88, not 6.
    const auto h = static_cast<std::int64_t> (hop);
    return (samples + h / 2) / h * h;
}

void NoteTracker::updateDerived() noexcept
{
    minNoteSamples   = msToSamples (params.minNoteMs);
    minStableSamples = msToFrameSamples (params.minStableMs);
    releaseSamples   = msToSamples (params.releaseMs);
    attackSamples    = msToFrameSamples (params.attackWindowMs);
    onsetLatchSamples = msToSamples (kOnsetLatchMs);
    const float cents = std::isfinite (params.changeHysteresisCents) ? params.changeHysteresisCents : 60.0f;
    hysteresisSemis = std::clamp (cents, 1.0f, 1200.0f) / 100.0f;

    const float settle = std::isfinite (params.lockSettleMs) ? params.lockSettleMs : 40.0f;
    lockSettleSamples  = msToFrameSamples (std::clamp (settle, kLockSettleMinMs, kLockSettleMaxMs));
    lockMaxWaitSamples = lockSettleSamples + msToSamples (kLockMaxExtraMs);
    lockLeapSamples    = msToSamples (std::isfinite (params.lockLeapMs) ? std::clamp (params.lockLeapMs, 0.0f, 1000.0f) : 80.0f);
    lockLeapSemis      = std::isfinite (params.lockLeapSemitones) ? std::clamp (params.lockLeapSemitones, 0.0f, 48.0f) : 0.0f;
    provisionalSamples = msToSamples (kProvisionalMs);
    vibLeapMaxWaitSamples = msToSamples (kVibLeapMaxWaitMs);
    tentativeSamples = msToSamples (kTentativeMs);
    vibHoldSamples = msToSamples (kVibHoldMs);
    leapSkipSamples = msToSamples (kVibLeapSkipMs);
}

void NoteTracker::reset() noexcept
{
    st = State::Idle;
    note = -1;
    candidate = -1;
    candidateSince = 0;
    pendingSince = 0;
    noteOnTime = 0;
    releaseSince = -1;
    attackStart = -1;
    attackPeakDb = kSilentDb;
    levelArmed = true;
    latchedOnset = -1;
    activeMaxDb = activeDipDb = kSilentDb;
    peakWrite = 0;
    peakCount = 0;
    rawWrite = 0;
    rawCount = 0;
    lockClear();
    lockSince = 0;
    leapSince = -1;
    leapSide = 0;
    vib.reset();
    approachSign = 0;
    vibratoSeen = false;
    vibTentative = false;
    leapVibrato = false;
    vibValidFrom = 0;
}

bool NoteTracker::turnedBefore (std::int64_t leapStart, int side) const noexcept
{
    // The pitch had already turned at the note's own peak (or trough) before
    // this swing began: the note was chosen at a turning point. That
    // extremum lies in the settle window that chose the note (or, for a
    // note that never settled, up to half a vibrato period after it).
    if (vib.extremaCount() == 0 || vib.newestConfirmTime() >= leapStart)
        return false;
    if (vib.newestType() != -side) // a peak, then a swing down (or the reverse)
        return false;
    const std::int64_t e = vib.newestTime();
    const std::int64_t latest = noteOnTime + (approachSign == 2 ? msToSamples (kTurnLateMs) : static_cast<std::int64_t> (hop));
    return e >= noteOnTime - lockSettleSamples - hop && e <= latest;
}

float NoteTracker::leapBand() const noexcept
{
    return vibratoSeen ? std::max (lockLeapSemis, vibExtent + kVibLeapMargin) : lockLeapSemis;
}

int NoteTracker::approachOf (float median, std::int64_t now) const noexcept
{
    // The pitch range since Pending began: did the pitch rise or fall into
    // the settled window? (Any frame counts, the window's own too: a window
    // centred on a vibrato peak starts on its rising side.)
    float lo = median, hi = median;
    for (int i = 0; i < lockCount; ++i)
    {
        const auto k = static_cast<std::size_t> (i);
        if (lockTimes[k] >= lockSince && lockTimes[k] <= now)
        {
            lo = std::min (lo, lockPitches[k]);
            hi = std::max (hi, lockPitches[k]);
        }
    }
    const float rise = median - lo, fall = hi - median;
    if (std::max (rise, fall) < kApproachSemis)
        return 0;
    if (std::min (rise, fall) >= kApproachBothSemis)
        return 2; // came from both sides: a swing either way may be vibrato
    return rise >= fall ? 1 : -1;
}

bool NoteTracker::pendingInsideVibrato (float centre, float extent) const noexcept
{
    // Every pitch since Pending began lies inside the vibrato band.
    const float band = extent + kVibLeapMargin;
    for (int i = 0; i < lockCount; ++i)
    {
        const auto k = static_cast<std::size_t> (i);
        if (lockTimes[k] >= lockSince && std::abs (lockPitches[k] - centre) > band)
            return false;
    }
    return true;
}

void NoteTracker::lockPush (std::int64_t t, float pitch) noexcept
{
    lockPitches[static_cast<std::size_t> (lockWrite)] = pitch;
    lockTimes[static_cast<std::size_t> (lockWrite)] = t;
    lockWrite = (lockWrite + 1) % lockHistory;
    lockCount = std::min (lockCount + 1, lockHistory);
}

float NoteTracker::lockMedian (std::int64_t since, float& spread, float& slope) noexcept
{
    int n = 0;
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (int i = 0; i < lockCount; ++i)
    {
        const auto k = static_cast<std::size_t> (i);
        if (lockTimes[k] > since)
        {
            const double tt = static_cast<double> (lockTimes[k] - since) / sr;
            const double pp = static_cast<double> (lockPitches[k]);
            sx += tt; sy += pp; sxx += tt * tt; sxy += tt * pp;
            lockSorted[static_cast<std::size_t> (n++)] = lockPitches[k];
        }
    }
    slope = 0.0f;
    if (n == 0)
    {
        spread = 0.0f;
        return 0.0f;
    }
    // Least-squares slope (semitones per second).
    const double dn = static_cast<double> (n);
    const double den = dn * sxx - sx * sx;
    if (n >= 3 && den > 0.0)
        slope = static_cast<float> ((dn * sxy - sx * sy) / den);
    std::sort (lockSorted.begin(), lockSorted.begin() + n);
    // Trimmed spread (10 % each side): one stray frame does not count.
    const int trim = n / 10;
    spread = lockSorted[static_cast<std::size_t> (n - 1 - trim)] - lockSorted[static_cast<std::size_t> (trim)];
    const auto mid = static_cast<std::size_t> (n / 2);
    return (n % 2 == 1) ? lockSorted[mid] : 0.5f * (lockSorted[mid - 1] + lockSorted[mid]);
}

void NoteTracker::startAttack (std::int64_t t) noexcept
{
    attackStart = t;
    attackPeakDb = kSilentDb;
}

bool NoteTracker::withinBand (float pitch, int centre) const noexcept
{
    return std::abs (pitch - static_cast<float> (centre)) <= hysteresisSemis;
}

std::int64_t NoteTracker::rawRunStart (int c, std::int64_t t) const noexcept
{
    // The newest entry is the current frame (time t). Walk back while the raw
    // pitch stays in the band: the median smoother delays a clean step by up
    // to half its length, but the pitch was already there.
    std::int64_t since = t;
    for (int i = 0; i < rawCount; ++i)
    {
        const auto k = static_cast<std::size_t> ((rawWrite - 1 - i + rawHistory) % rawHistory);
        if (! withinBand (rawPitches[k], c))
            break;
        since = std::min (since, rawTimes[k]);
    }
    return since;
}

float NoteTracker::recentPeakDb (std::int64_t t) const noexcept
{
    float peak = kSilentDb;
    for (int i = 0; i < peakCount; ++i)
    {
        const auto k = static_cast<std::size_t> (i);
        if (t - peakTimes[k] <= attackSamples)
            peak = std::max (peak, peakDbs[k]);
    }
    return peak;
}

float NoteTracker::peakSince (std::int64_t start) const noexcept
{
    float peak = kSilentDb;
    for (int i = 0; i < peakCount; ++i)
    {
        const auto k = static_cast<std::size_t> (i);
        if (peakTimes[k] >= start && peakTimes[k] - start <= attackSamples)
            peak = std::max (peak, peakDbs[k]);
    }
    return peak;
}

int NoteTracker::flush (std::int64_t time, TrackerEvent* out) noexcept
{
    int count = 0;
    if (st == State::Active)
        out[count++] = { false, note, kSilentDb, time };

    st = State::Idle;
    note = -1;
    candidate = -1;
    releaseSince = -1;
    latchedOnset = -1;
    lockClear();
    leapSince = -1;
    leapVibrato = false;
    vib.reset();
    return count;
}

int NoteTracker::process (const TrackerFrame& f, TrackerEvent* out) noexcept
{
    const std::int64_t t = f.time;
    int count = 0;

    // Velocity bookkeeping.
    peakDbs[static_cast<std::size_t> (peakWrite)] = f.peakDb;
    peakTimes[static_cast<std::size_t> (peakWrite)] = t;
    peakWrite = (peakWrite + 1) % peakHistory;
    peakCount = std::min (peakCount + 1, peakHistory);

    const bool usable = f.voiced && f.confidence >= params.confidenceThreshold;
    const bool levelOn = f.levelDb >= params.onThresholdDb;
    const bool levelLost = f.levelDb < params.offThresholdDb;

    // Raw pitch run (consecutive usable frames) for the stability timer.
    if (usable)
    {
        rawPitches[static_cast<std::size_t> (rawWrite)] = f.rawPitch > 0.0f ? f.rawPitch : f.pitch;
        rawTimes[static_cast<std::size_t> (rawWrite)] = t;
        rawWrite = (rawWrite + 1) % rawHistory;
        rawCount = std::min (rawCount + 1, rawHistory);
    }
    else
    {
        rawCount = 0;
    }

    // Attack window start: an amplitude onset, or the level crossing the
    // on-threshold after having been below the off-threshold.
    if (levelLost)
        levelArmed = true;
    if (st != State::Active && (f.onset || (levelArmed && levelOn)))
        startAttack (t);
    if (levelOn)
        levelArmed = false;

    if (attackStart >= 0 && t - attackStart <= attackSamples)
        attackPeakDb = std::max (attackPeakDb, f.peakDb);

    // Level contour of the sounding note: its maximum so far and the lowest
    // level since that maximum. A retrigger needs a dip: an amplitude onset
    // while the note's own attack is still rising (a vowel swelling after a
    // consonant, a slow attack) is the same note, not a new one.
    if (st == State::Active)
    {
        if (f.levelDb > activeMaxDb)
            activeMaxDb = activeDipDb = f.levelDb;
        else
            activeDipDb = std::min (activeDipDb, f.levelDb);
    }

    // While a note sounds, remember an onset briefly: the detector's confidence
    // often dips during the amplitude step itself, so the retrigger is applied
    // on the next usable frame.
    if (st == State::Active && f.onset && activeMaxDb - activeDipDb >= kRetriggerDipDb)
        latchedOnset = t;

    if (params.lock)
        return processLock (f, usable, levelOn, levelLost, out);

    auto tryNoteOn = [&]
    {
        if (t - candidateSince >= minStableSamples && t - attackStart >= attackSamples)
        {
            out[count++] = { true, candidate, attackPeakDb, t };
            note = candidate;
            candidate = -1;
            noteOnTime = t;
            releaseSince = -1;
            latchedOnset = -1;
            activeMaxDb = activeDipDb = f.levelDb;
            st = State::Active;
        }
    };

    switch (st)
    {
        case State::Idle:
        {
            if (! (usable && levelOn))
                break;

            if (attackStart < 0 || t - attackStart > msToSamples (kStaleAttackMs))
            {
                startAttack (t);
                attackPeakDb = f.peakDb;
            }

            st = State::Pending;
            candidate = snapper.snap (f.pitch);
            candidateSince = t;
            pendingSince = t;
            tryNoteOn();
            break;
        }

        case State::Pending:
        {
            if (! usable || levelLost)
            {
                st = State::Idle;
                candidate = -1;
                break;
            }

            if (! withinBand (f.pitch, candidate))
            {
                const int c = snapper.snap (f.pitch);
                if (c != candidate)
                {
                    candidate = c;
                    candidateSince = std::max (rawRunStart (c, t), pendingSince);
                }
            }
            tryNoteOn();
            break;
        }

        case State::Active:
        {
            const std::int64_t age = t - noteOnTime;

            if (! usable || levelLost)
            {
                candidate = -1;
                if (releaseSince < 0)
                    releaseSince = t;
                if (t - releaseSince >= releaseSamples && age >= minNoteSamples)
                {
                    out[count++] = { false, note, kSilentDb, t };
                    note = -1;
                    releaseSince = -1;
                    latchedOnset = -1;
                    st = State::Idle;
                }
                break;
            }
            releaseSince = -1;

            if (latchedOnset >= 0 && t - latchedOnset > onsetLatchSamples)
                latchedOnset = -1;

            if (latchedOnset >= 0 && params.retriggerEnabled && age >= minNoteSamples)
            {
                // Retrigger: end the note now, restart after the attack window
                // (which began at the onset).
                out[count++] = { false, note, kSilentDb, t };
                candidate = withinBand (f.pitch, note) ? note : snapper.snap (f.pitch);
                candidateSince = t;
                pendingSince = t;
                note = -1;
                st = State::Pending;
                startAttack (latchedOnset);
                attackPeakDb = peakSince (latchedOnset);
                latchedOnset = -1;
                break;
            }

            // Legato change.
            if (withinBand (f.pitch, note))
            {
                candidate = -1;
                break;
            }

            const int c = snapper.snap (f.pitch);
            if (c == note)
            {
                candidate = -1;
                break;
            }

            if (candidate < 0 || (c != candidate && ! withinBand (f.pitch, candidate)))
            {
                candidate = c;
                candidateSince = t;
            }

            if (t - candidateSince >= minStableSamples && age >= minNoteSamples)
            {
                out[count++] = { false, note, kSilentDb, t };
                out[count++] = { true, candidate, recentPeakDb (t), t };
                note = candidate;
                candidate = -1;
                noteOnTime = t;
                activeMaxDb = activeDipDb = f.levelDb;
            }
            break;
        }
    }

    return count;
}

int NoteTracker::processLock (const TrackerFrame& f, bool usable, bool levelOn, bool levelLost,
                              TrackerEvent* out) noexcept
{
    const std::int64_t t = f.time;
    int count = 0;

    // Pending: wait until the pitch has settled, then choose the note once.
    auto settle = [&]
    {
        if (t - lockSince < lockSettleSamples || t - attackStart < attackSamples)
            return;
        float spread = 0.0f, slope = 0.0f;
        float median = 0.0f;
        approachSign = 0;
        vibratoSeen = false;
        vibTentative = false;
        if (vib.present (t) && pendingInsideVibrato (vib.centre(), vib.extent()))
        {
            // Vibrato already running (a re-articulation inside it): its centre.
            // (Not when the pitch since the onset left the vibrato band: those
            // extrema belong to the previous note, the new one is elsewhere.)
            median = vib.centre();
            vibratoSeen = true;
            vibPresentTime = t;
            vibExtent = vib.extent();
        }
        else
        {
            median = lockMedian (t - lockSettleSamples, spread, slope);
            const bool settled = spread * 100.0f <= kLockSpreadCents && std::abs (slope) <= kLockMaxSlope;
            if (settled)
            {
                approachSign = approachOf (median, t);
            }
            else
            {
                if (t - lockSince < lockMaxWaitSamples)
                    return;
                // Never settled (wide vibrato, a slow scoop): the median of the
                // newer half since the onset (past the start of a scoop, still
                // long enough to average vibrato).
                median = lockMedian (lockSince + (t - lockSince) / 2, spread, slope);
                approachSign = 2; // the pitch kept moving: a swing either way may be vibrato
            }
        }

        note = snapper.snap (median);
        lockCentre = median;
        lockCentreTime = t;
        centrePausedSince = -1;
        out[count++] = { true, note, attackPeakDb, t };
        candidate = -1;
        noteOnTime = t;
        releaseSince = -1;
        latchedOnset = -1;
        leapSince = -1;
        leapVibrato = false;
        activeMaxDb = activeDipDb = f.levelDb;
        st = State::Active;
    };

    auto beginPending = [&]
    {
        st = State::Pending;
        lockClear();
        lockSince = t;
        lockPush (t, f.pitch);
    };

    switch (st)
    {
        case State::Idle:
        {
            if (! (usable && levelOn))
                break;

            if (attackStart < 0 || t - attackStart > msToSamples (kStaleAttackMs))
            {
                startAttack (t);
                attackPeakDb = f.peakDb;
            }
            vib.reset();
            vib.push (t, f.pitch);
            beginPending();
            settle();
            break;
        }

        case State::Pending:
        {
            if (! usable || levelLost)
            {
                st = State::Idle;
                lockClear();
                break;
            }
            lockPush (t, f.pitch);
            vib.push (t, f.pitch);
            settle();
            break;
        }

        case State::Active:
        {
            const std::int64_t age = t - noteOnTime;

            if (! usable || levelLost)
            {
                leapSince = -1;
                leapVibrato = false;
                if (releaseSince < 0)
                    releaseSince = t;
                if (t - releaseSince >= releaseSamples && age >= minNoteSamples)
                {
                    out[count++] = { false, note, kSilentDb, t };
                    note = -1;
                    releaseSince = -1;
                    latchedOnset = -1;
                    st = State::Idle;
                }
                break;
            }
            releaseSince = -1;
            lockPush (t, f.pitch);
            vib.push (t, f.pitch);

            if (latchedOnset >= 0 && t - latchedOnset > onsetLatchSamples)
                latchedOnset = -1;

            if (latchedOnset >= 0 && params.retriggerEnabled && age >= minNoteSamples)
            {
                // Re-articulation: end the note now; the next one is chosen
                // afresh from the settled pitch after this onset.
                out[count++] = { false, note, kSilentDb, t };
                note = -1;
                startAttack (latchedOnset);
                attackPeakDb = peakSince (latchedOnset);
                latchedOnset = -1;
                leapSince = -1;
                leapVibrato = false;
                beginPending();
                settle();
                break;
            }

            // Big-leap escape; otherwise the pitch never changes the note.
            // (Not in a fading tail: the pitch of a decaying note is unreliable.)
            if (lockLeapSemis <= 0.0f || ! levelOn)
            {
                leapSince = -1;
                leapVibrato = false;
                break;
            }

            // Vibrato: the leap reference is its centre.
            // (Extrema from before a leap belong to the old note.)
            const bool vibNow = vib.present (t) && vib.oldestTime() >= vibValidFrom;
            if (vibNow)
            {
                vibratoSeen = true;
                vibTentative = false;
                vibPresentTime = t;
                // Phase model for a leap: anchored at the middle extremum
                // (the newest may have been confirmed by a step).
                anchorTime = vib.middleTime();
                anchorType = vib.middleType();
                anchorHalfPeriod = vib.meanGap();
                anchorExtent = vib.extent();
                vibExtent = vib.extent();
                lockCentre = vib.centre();
                lockCentreTime = t;
                centrePausedSince = -1;
            }
            else if (approachSign != 0 && ! vibratoSeen && t - noteOnTime <= provisionalSamples
                     && vib.halfCycle (t) && vib.newestTime() > noteOnTime)
            {
                // The note was chosen at the end of a fast approach and the
                // pitch has turned back like vibrato: it was chosen at a
                // vibrato peak (or trough). Hold it; the leap reference is
                // the midpoint of the swing.
                vibratoSeen = true;
                vibTentative = true;
                tentativeSince = t;
                tentativeOldCentre = lockCentre;
                vibExtent = vib.halfCycleExtent();
                lockCentre = vib.halfCycleCentre();
                lockCentreTime = t;
                centrePausedSince = -1;
                leapSince = -1;
            }
            else if (vibTentative && t - tentativeSince > tentativeSamples)
            {
                // That swing was not followed by another: it was a step, not
                // vibrato. Back to the old reference (the leap test resumes).
                vibTentative = false;
                vibratoSeen = false;
                lockCentre = tentativeOldCentre;
                lockCentreTime = t;
                centrePausedSince = -1;
            }

            // (Also just after it stopped being "present": a step inside the
            // vibrato breaks the run of valid extrema at once.)
            if (vibNow || leapVibrato || (vibratoSeen && ! vibTentative && t - vibPresentTime <= vibHoldSamples))
            {
                count += vibratoLeap (f, age, out + count);
                break;
            }

            // Distance from where the note is actually sung (a slow average
            // of its pitch), not from the note number: vibrato or wander
            // around a note chosen near its edge must not look like a leap.
            const float band = leapBand();
            const float d = f.pitch - lockCentre;
            const int side = d > band ? 1 : (d < -band ? -1 : 0);
            if (side == 0)
            {
                leapSince = -1;
                // The average follows wander and vibrato, but pauses (up to
                // 100 ms) while the pitch is on its way out: a portamento
                // into a leap must not drag the reference along.
                if (std::abs (d) > 0.5f * band)
                {
                    if (centrePausedSince < 0)
                        centrePausedSince = t;
                    if (static_cast<double> (t - centrePausedSince) < kLockCentreSeconds * sr)
                        break;
                }
                else
                {
                    centrePausedSince = -1;
                }
                const double dt = static_cast<double> (t - lockCentreTime) / sr;
                const auto a = static_cast<float> (1.0 - std::exp (-dt / kLockCentreSeconds));
                lockCentre += a * (f.pitch - lockCentre);
                lockCentreTime = t;
                break;
            }
            if (leapSince < 0 || side != leapSide)
            {
                leapSince = t;
                leapSide = side;
            }
            // A note reached by a fast approach: a swing back may be the turn
            // of a vibrato, so wait (up to kProvisionalMs) for the turn.
            if (approachSign != 0 && ! vibratoSeen && t - noteOnTime <= provisionalSamples
                && turnedBefore (leapSince, side))
                break;
            if (t - leapSince >= lockLeapSamples && age >= minNoteSamples)
            {
                // Choose the new note like a fresh one: from the settled
                // pitch, so a portamento does not pick a passing note.
                const std::int64_t since = std::max (leapSince - 1, t - lockSettleSamples);
                float spread = 0.0f, slope = 0.0f;
                const float median = lockMedian (since, spread, slope);
                const bool settled = spread * 100.0f <= kLockSpreadCents && std::abs (slope) <= kLockMaxSlope;
                if (! settled && t - leapSince < lockLeapSamples + lockMaxWaitSamples - lockSettleSamples)
                    break;

                leapSince = -1;
                // The settled pitch itself must be a leap (not a passing
                // note of a portamento, nor a return towards the note).
                if (std::abs (median - lockCentre) <= lockLeapSemis)
                    break;
                const int c = snapper.snap (median);
                lockCentre = median;
                lockCentreTime = t;
                centrePausedSince = -1;
                if (c != note)
                {
                    out[count++] = { false, note, kSilentDb, t };
                    out[count++] = { true, c, recentPeakDb (t), t };
                    note = c;
                    vibValidFrom = t;
                    noteOnTime = t;
                    approachSign = 0;
                    vibratoSeen = false;
                    vibTentative = false;
                    activeMaxDb = activeDipDb = f.levelDb;
                }
            }
            break;
        }
    }

    return count;
}

bool NoteTracker::vibratoModelCentre (std::int64_t t, float& centre) noexcept
{
    // The vibrato as last seen (extent, half period, the time of a peak or
    // trough), carried on through the leap: pitch - vibrato = the new centre.
    // Used only when the extrapolation is short and the result is clearly
    // inside one note.
    if (anchorHalfPeriod <= 0 || t - anchorTime > 3 * anchorHalfPeriod)
        return false;
    int n = 0;
    for (int i = 0; i < lockCount; ++i)
    {
        const auto k = static_cast<std::size_t> (i);
        if (lockTimes[k] >= leapSince + leapSkipSamples && lockTimes[k] <= t)
        {
            const double ph = std::numbers::pi * static_cast<double> (lockTimes[k] - anchorTime)
                            / static_cast<double> (anchorHalfPeriod);
            const auto v = static_cast<float> (anchorType * static_cast<double> (anchorExtent) * std::cos (ph));
            lockSorted[static_cast<std::size_t> (n++)] = lockPitches[k] - v;
        }
    }
    if (n < 3)
        return false;
    std::sort (lockSorted.begin(), lockSorted.begin() + n);
    centre = lockSorted[static_cast<std::size_t> (n / 2)];
    return snapper.snap (centre - kModelMarginSemis) == snapper.snap (centre + kModelMarginSemis);
}

int NoteTracker::vibratoLeap (const TrackerFrame& f, std::int64_t age, TrackerEvent* out) noexcept
{
    const std::int64_t t = f.time;
    if (! leapVibrato || leapSince < 0)
    {
        const float band = leapBand();
        const float d = f.pitch - lockCentre;
        const int side = d > band ? 1 : (d < -band ? -1 : 0);
        if (side == 0)
        {
            leapSince = -1;
            leapVibrato = false;
            return 0;
        }
        leapSince = t;
        leapSide = side;
        leapVibrato = true;
        leapRangeStarted = false;
        leapExtent = vibExtent;
        leapHi = leapLo = f.pitch;
        return 0;
    }

    // The range of the pitch since the leap began, past the first few frames
    // (the detector and smoother still blur the step there).
    if (t - leapSince >= leapSkipSamples)
    {
        if (! leapRangeStarted)
        {
            leapHi = leapLo = f.pitch;
            leapRangeStarted = true;
        }
        leapHi = std::max (leapHi, f.pitch);
        leapLo = std::min (leapLo, f.pitch);
    }

    // Back across the old centre: it was a (misjudged) vibrato swing.
    if ((f.pitch - lockCentre) * static_cast<float> (leapSide) < 0.0f)
    {
        leapSince = -1;
        leapVibrato = false;
        return 0;
    }
    if (t - leapSince < lockLeapSamples || age < minNoteSamples || ! leapRangeStarted)
        return 0;

    // The new centre is within one extent of every pitch since the leap
    // began. Choose its note once that whole interval snaps to one note
    // (or the pitch range is wider than the vibrato, or after a wait).
    const float lo = leapHi - leapExtent, hi = leapLo + leapExtent;
    float c = 0.0f;
    float model = 0.0f;
    if (lo >= hi)
        c = 0.5f * (leapHi + leapLo);
    else if (snapper.snap (lo) == snapper.snap (hi) || t - leapSince >= lockLeapSamples + vibLeapMaxWaitSamples)
        c = 0.5f * (lo + hi);
    else if (vibratoModelCentre (t, model))
        c = std::clamp (model, lo, hi);
    else
        return 0;

    leapSince = -1;
    leapVibrato = false;
    if (std::abs (c - lockCentre) <= lockLeapSemis)
        return 0;

    int count = 0;
    const int n = snapper.snap (c);
    lockCentre = c;
    lockCentreTime = t;
    centrePausedSince = -1;
    if (n != note)
    {
        out[count++] = { false, note, kSilentDb, t };
        out[count++] = { true, n, recentPeakDb (t), t };
        note = n;
        vibValidFrom = t;
        noteOnTime = t;
        approachSign = 0;
        activeMaxDb = activeDipDb = f.levelDb;
    }
    return count;
}

} // namespace m2m
