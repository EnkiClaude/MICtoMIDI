#pragma once

#include "m2m/melody/VibratoTracker.h"
#include "m2m/pitch/ScaleSnap.h"

#include <array>
#include <cstdint>

namespace m2m
{

/** One analysis frame as seen by the NoteTracker. */
struct TrackerFrame
{
    std::int64_t time = 0;     // absolute sample position of the decision
    float pitch = 0.0f;        // smoothed fractional MIDI pitch (ignored if !voiced)
    float rawPitch = 0.0f;     // the same frame before smoothing (0 = not given: use pitch)
    float confidence = 0.0f;   // 0..1
    bool voiced = false;       // detector found a pitch (before the confidence test)
    float levelDb = -120.0f;   // envelope level, dBFS
    float peakDb = -120.0f;    // peak |x| over this hop, dBFS (for velocity)
    bool onset = false;        // amplitude onset detected in this hop
};

/** Note event produced by the tracker (before transpose/channel/velocity mapping). */
struct TrackerEvent
{
    bool noteOn = false;
    int note = 0;              // snapped MIDI note (untransposed)
    float peakDb = -120.0f;    // attack peak level for velocity (note-on only)
    std::int64_t time = 0;
};

struct NoteTrackerParams
{
    float confidenceThreshold   = 0.6f;
    float onThresholdDb         = -45.0f;
    float offThresholdDb        = -55.0f;
    float minNoteMs             = 40.0f;
    float changeHysteresisCents = 60.0f;
    float minStableMs           = 10.0f;
    float releaseMs             = 30.0f;
    float attackWindowMs        = 10.0f;
    bool  retriggerEnabled      = true;

    // Note lock ("one note per syllable"); see the class comment.
    bool  lock                  = false;
    float lockSettleMs          = 15.0f;   // pitch window that chooses a locked note
    float lockLeapSemitones     = 1.2f;    // big-leap escape: jump > this (0 = off) ...
    float lockLeapMs            = 20.0f;   // ... held this long changes the locked note
};

/** Monophonic note state machine (PLAN.md section 4): Idle -> Pending -> Active.

    - Idle -> Pending: voiced, confidence >= threshold, level >= on-threshold.
    - Pending -> Active (Note On): the snapped candidate note is held for
      minStableMs (pitch never leaves +/- changeHysteresis of it) AND the attack
      window (attackWindowMs from the onset) has elapsed. Velocity peak = max
      hop peak inside the attack window.
    - Pending -> Idle: unvoiced/low confidence or level < off-threshold.
    - Active, legato change: pitch further than changeHysteresis from the note
      centre, snapping to another note, held there for minStableMs ->
      Note Off(old) + Note On(new) at the same time, off first.
    - Active, retrigger: amplitude onset (if enabled) after the level has
      dipped >= 3 dB below the note's maximum so far -> Note Off now, back to
      Pending; the same note restarts after the stability/attack wait. (An
      onset during the note's own rising attack is not a retrigger.)
    - Active -> Idle: level < off-threshold or confidence lost, continuously for
      releaseMs.
    - Notes are never shorter than minNoteMs (off/change/retrigger wait).

    Note lock (params.lock): the pitch only chooses the note at its start.
    - Pending -> Active: the note is chosen from the pitch AFTER it settles:
      once the last lockSettleMs of frames (since Pending began) are
      settled - trimmed spread <= 60 cents AND least-squares slope <= 4.5
      semitones/s - the note is the snapped median of that window. A scoop
      or fall into the note moves faster than that, so it does not choose
      the note; it delays the note-on until the pitch arrives. If the pitch
      never settles (wide vibrato), the note is chosen 60 ms after the window
      filled, from the median since the onset. The attack window applies.
    - Active: pitch movement never changes the note (no legato change).
      The note ends on release (as above) or on a retrigger (amplitude
      re-onset), which starts a new note chosen afresh by the same rule.
    - Big-leap escape (lockLeapSemitones > 0): a pitch further than
      lockLeapSemitones from where the note is sung (a 100 ms one-pole
      average of its pitch, so vibrato and wander never count), on the same side, for lockLeapMs
      (level above the on-threshold) and then settled by the same rule ->
      Note Off(old) + Note On(new) at the same time, so wider legato
      intervals still come through without a re-articulation. Smaller pitch
      movement (wander, vibrato, semitone steps) never changes the note.
    - Vibrato (VibratoTracker: peaks and troughs 40-125 ms apart, swing
      60-250 cents): while it is present, the leap reference is the
      vibrato's centre, the leap band is at least its extent + 20 cents, and
      a leap's new note is chosen from where the new centre must be (within
      one extent of every pitch since the leap began), not from a "settled"
      window, which on vibrato is a peak or trough. A note chosen while
      vibrato is present (after a re-articulation) is its centre's note.
      Vibrato at full depth from the very first frame: the first settled
      window is the first peak or trough (it cannot be told from the end of
      a scoop without waiting), so the note may be the one next to the
      centre; it is still held as one note: when the note was reached by a
      fast approach, a swing back past the leap band in its first 160 ms
      waits for the turn, and a turn that makes a vibrato half-cycle moves
      the leap reference to its midpoint instead of changing the note.

    Invariants: at most one note sounding; every On is followed by an Off
    (flush() ends a held note); event times never decrease. Real-time safe. */
class NoteTracker
{
public:
    enum class State : std::uint8_t { Idle, Pending, Active };

    static constexpr int maxEventsPerFrame = 2;

    /** hopSamples: the spacing of the frame times (0 = unknown). When given,
        the waits compared between frame times (minStableMs, attackWindowMs,
        lockSettleMs) are rounded to the nearest whole number of frames. */
    void prepare (double sampleRate, int hopSamples = 0) noexcept;
    void setParams (const NoteTrackerParams& p) noexcept;
    const NoteTrackerParams& getParams() const noexcept { return params; }

    void setScale (Scale s, int root) noexcept { snapper.setScale (s, root); }
    const ScaleSnap& scaleSnap() const noexcept { return snapper; }

    void reset() noexcept;

    /** Process one frame; writes up to maxEventsPerFrame events, returns count.
        Frame times must not decrease. */
    int process (const TrackerFrame& f, TrackerEvent* out) noexcept;

    /** Ends a sounding note at `time` (0 or 1 events) and returns to Idle. */
    int flush (std::int64_t time, TrackerEvent* out) noexcept;

    State state() const noexcept { return st; }
    int activeNote() const noexcept { return st == State::Active ? note : -1; }

private:
    std::int64_t msToSamples (float ms) const noexcept;
    std::int64_t msToFrameSamples (float ms) const noexcept;
    void updateDerived() noexcept;
    void startAttack (std::int64_t t) noexcept;
    float recentPeakDb (std::int64_t t) const noexcept;
    float peakSince (std::int64_t start) const noexcept;
    bool withinBand (float pitch, int centre) const noexcept;

    /** Free mode: when the candidate becomes `c` at frame time t, the time
        since which the raw (unsmoothed) pitch has been in c's band without a
        break (at most back to the start of the current usable run). */
    std::int64_t rawRunStart (int c, std::int64_t t) const noexcept;

    // Note lock helpers.
    void lockClear() noexcept { lockCount = 0; lockWrite = 0; }
    void lockPush (std::int64_t t, float pitch) noexcept;
    /** Median of the frames newer than `since`; spread = max - min (semitones). */
    float lockMedian (std::int64_t since, float& spread, float& slope) noexcept;
    int processLock (const TrackerFrame& f, bool usable, bool levelOn, bool levelLost, TrackerEvent* out) noexcept;

    NoteTrackerParams params;
    ScaleSnap snapper;
    double sr = 48000.0;
    int hop = 0;

    std::int64_t minNoteSamples = 0, minStableSamples = 0, releaseSamples = 0, attackSamples = 0;
    std::int64_t onsetLatchSamples = 0;
    std::int64_t latchedOnset = -1;  // onset seen while Active, waiting for a usable frame
    float activeMaxDb = -120.0f;     // highest level since the note-on
    float activeDipDb = -120.0f;     // lowest level since that maximum
    float hysteresisSemis = 0.6f;

    State st = State::Idle;
    int note = -1;               // active note
    int candidate = -1;          // pending note / legato change candidate
    std::int64_t candidateSince = 0;
    std::int64_t pendingSince = 0;   // Free mode: when Pending began (the stability timer never starts earlier)
    std::int64_t noteOnTime = 0;
    std::int64_t releaseSince = -1;

    std::int64_t attackStart = -1;
    float attackPeakDb = -120.0f;
    bool levelArmed = true;      // level has been below the off-threshold since the last attack

    // Note lock: recent usable pitches (Pending: since it began; Active: for the leap rule).
    static constexpr int lockHistory = 128;
    std::array<float, lockHistory> lockPitches {};
    std::array<std::int64_t, lockHistory> lockTimes {};
    std::array<float, lockHistory> lockSorted {};
    int lockWrite = 0, lockCount = 0;
    std::int64_t lockSince = 0;       // Pending: when the settle window began
    std::int64_t leapSince = -1;      // Active: when the pitch left the leap band
    float lockCentre = 0.0f;          // Active: slow average of the held note's pitch (leap reference)
    std::int64_t lockCentreTime = 0;
    std::int64_t centrePausedSince = -1;
    int leapSide = 0;                 // +1 above, -1 below
    std::int64_t lockSettleSamples = 0, lockMaxWaitSamples = 0, lockLeapSamples = 0;
    float lockLeapSemis = 0.0f;

    // Note lock and vibrato (see the class comment).
    VibratoTracker vib;
    int approachSign = 0;             // the note was reached by a rise (+1) or fall (-1), or never settled (2)
    bool vibratoSeen = false;         // the held note has vibrato (leap reference = its centre)
    float vibExtent = 0.0f;           // its extent (semitones)
    bool vibTentative = false;        // vibratoSeen from one swing only (undone if no second swing follows)
    std::int64_t tentativeSince = 0, tentativeSamples = 0;
    float tentativeOldCentre = 0.0f;
    std::int64_t vibPresentTime = 0, vibHoldSamples = 0;
    std::int64_t vibValidFrom = 0;    // vibrato counts only from extrema after this (the last leap)
    std::int64_t leapSkipSamples = 0;
    bool leapRangeStarted = false;
    std::int64_t anchorTime = 0, anchorHalfPeriod = 0; // phase model of the last present vibrato
    int anchorType = 0;
    float anchorExtent = 0.0f;
    bool vibratoModelCentre (std::int64_t t, float& centre) noexcept;
    bool leapVibrato = false;         // the running leap test is the vibrato one
    float leapExtent = 0.0f, leapHi = 0.0f, leapLo = 0.0f;
    std::int64_t provisionalSamples = 0, vibLeapMaxWaitSamples = 0;
    float leapBand() const noexcept;
    bool turnedBefore (std::int64_t leapStart, int side) const noexcept;
    int approachOf (float median, std::int64_t now) const noexcept;
    bool pendingInsideVibrato (float centre, float extent) const noexcept;
    int vibratoLeap (const TrackerFrame& f, std::int64_t age, TrackerEvent* out) noexcept;

    // Raw pitches of the current run of usable frames (Free mode stability).
    static constexpr int rawHistory = 16;
    std::array<float, rawHistory> rawPitches {};
    std::array<std::int64_t, rawHistory> rawTimes {};
    int rawWrite = 0, rawCount = 0;

    // Recent hop peaks for the velocity of legato changes.
    static constexpr int peakHistory = 64;
    std::array<float, peakHistory> peakDbs {};
    std::array<std::int64_t, peakHistory> peakTimes {};
    int peakWrite = 0, peakCount = 0;
};

} // namespace m2m
