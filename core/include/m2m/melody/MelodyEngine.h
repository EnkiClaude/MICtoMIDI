#pragma once

#include "m2m/Engine.h"
#include "m2m/audio/EnvelopeFollower.h"
#include "m2m/audio/Preprocessor.h"
#include "m2m/melody/NoteTracker.h"
#include "m2m/melody/RetriggerDetector.h"
#include "m2m/melody/VibratoTracker.h"
#include "m2m/midi/VelocityMapper.h"
#include "m2m/pitch/MpmDetector.h"
#include "m2m/pitch/PitchSmoother.h"
#include "m2m/pitch/ScaleSnap.h"
#include "m2m/pitch/YinDetector.h"

#include <cstdint>
#include <vector>

namespace m2m
{

enum class PitchAlgorithm : std::uint8_t { Yin, Mpm };

/** How a held note follows the sung pitch.
    Free: the note follows the pitch (legato changes past the hysteresis band).
    Lock: "one note per syllable": the note is chosen once from the settled
          pitch after each (re-)articulation and is then held whatever the
          pitch does (see NoteTracker, "Note lock"). */
enum class PitchFollow : std::uint8_t { Free, Lock };

/** How the pitch bend follows the voice while a note is held.
    Follow: the bend follows the sung pitch (minus the dead zone).
    Hold:   the bend stays centred through vibrato, jitter and small drift,
            and follows only a deliberate move away from the note (see
            MelodyEngine, "Bend mode Hold"). */
enum class PitchBendMode : std::uint8_t { Follow, Hold };

/** All Melody Mode parameters (PLAN.md section 4). Defaults suit a singing voice. */
struct MelodyParams
{
    // Pitch detection
    // MPM: same accuracy as YIN on every m2m-cli scenario, ~10 ms less
    // latency and less CPU (docs/m2m-cli.md, "Detector choice").
    PitchAlgorithm detector     = PitchAlgorithm::Mpm;
    float minHz                 = 80.0f;   // >= 50; sets the analysis window (latency!)
    float maxHz                 = 1000.0f;
    float confidenceThreshold   = 0.6f;    // 0..1
    int   medianFrames          = 3;       // pitch smoothing: median length (1..15 frames)
    float smoothingMs           = 0.0f;    // pitch smoothing: extra one-pole time constant, 0 = off
    float highPassHz            = 60.0f;   // input high-pass (0 = DC blocker only)

    // Note tracking
    float onThresholdDb         = -45.0f;  // envelope level to start a note (dBFS)
    float offThresholdDb        = -55.0f;  // envelope level that releases a note (dBFS)
    float minNoteMs             = 40.0f;
    float changeHysteresisCents = 60.0f;   // vibrato/drift band around the note centre
    float minStableMs           = 10.0f;   // pitch must hold this long before note-on / change
    float releaseMs             = 30.0f;   // level/confidence must be gone this long for note-off
    bool  retriggerEnabled      = true;
    float retriggerSensitivity  = 0.5f;    // 0..1 (required envelope rise 20..4 dB; 0.5 -> 12 dB)

    // Output
    Scale scale                 = Scale::Off;
    int   scaleRoot             = 0;       // 0..11, 0 = C
    int   transpose             = 0;       // semitones
    int   channel               = 1;       // 1..16

    // Velocity
    float attackWindowMs        = 10.0f;   // peak level window after the onset (delays note-on)
    VelocityParams velocity     {};
    bool  useFixedVelocity      = false;   // true -> velocity.fixedVelocity always

    // Pitch follow (appended; Free = the behaviour before note lock existed)
    PitchFollow pitchFollow     = PitchFollow::Free;
    float lockSettleMs          = 15.0f;   // Lock: settled-pitch window that chooses the note (5..150)
    float lockLeapSemitones     = 1.2f;    // Lock: a jump beyond this (0 = never) ...
    float lockLeapMs            = 20.0f;   // ... held this long (then settled) still changes the note
    float lockRetriggerBoost    = 0.4f;    // Lock: added to retriggerSensitivity (soft re-articulations count)

    // Pitch-bend output (appended; off = no bend messages at all, the
    // behaviour before pitch bend existed). See MelodyEngine, "Pitch bend".
    bool  pitchBendEnabled      = false;
    int   pitchBendRange        = 2;       // semitones; must match the receiving synth (1..24)
    float pitchBendDeadZoneCents = 15.0f;  // |sung - note| below this stays centred (0..100)
    float pitchBendSmoothingMs  = 10.0f;   // one-pole on the deviation (0..200, 0 = off)
    float pitchBendAmount       = 1.0f;    // 0..1, scales the bend (1 = follow the voice exactly)
    // Appended; Follow + vibrato 1 = the bend before these existed (bit-identical).
    PitchBendMode pitchBendMode = PitchBendMode::Follow;
    float pitchBendVibrato      = 1.0f;    // 0..1, how much of detected vibrato is bent (0 = flat note, glides only)
};

/** Melody Mode: monophonic voice -> MIDI notes. Deterministic DSP only.

    Pipeline (per sample): Preprocessor (DC + high-pass) -> ring buffer and
    envelope follower. Every `hopSize()` samples (96 at 48 kHz, scaled with
    the sample rate, counted from reset) one analysis frame runs:
    YIN/MPM -> confidence gate -> PitchSmoother (median, cents domain) ->
    NoteTracker (uses ScaleSnap) ; level path: envelope dB + RetriggerDetector.
    Velocity comes from VelocityMapper on the attack-window peak.
    Transpose and channel are applied at output.

    Events are stamped at the sample that completed their analysis hop, so
    output is identical for any host block size. process()/setParams() never
    allocate, lock or do I/O.

    Held notes are tracked by what was actually delivered: a NoteOn that does
    not fit into the MidiEventBuffer is not considered sounding, and a NoteOff
    that does not fit is retried at the start of the next process() or
    flush() (no new note starts before it is out). reset() and prepare()
    do not emit, but a note sounding at that moment is released at the start
    of the next process()/flush(). So every delivered NoteOn gets a NoteOff.

    Pitch bend (params.pitchBendEnabled): while a note sounds, every analysis
    hop compares the smoothed sung pitch with the tracker's note (after scale
    snap, before transpose): deviation d in semitones -> one-pole smoothing
    (pitchBendSmoothingMs) -> dead zone -> * amount -> clamp to +/- range ->
    14-bit value (8192 + d / range * 8192). The dead zone is soft: |d| below
    dz gives 0, dz..2dz ramps from 0 to 2dz, beyond 2dz the bend is exact
    (continuous, and a slide of a semitone still lands in tune).
    Thinning: at most one bend per 4 ms (2 hops), and only if the value moved
    by >= ~1 cent (or returned exactly to centre / hit a limit): a 6 Hz
    +/-50 ct vibrato gives ~250 messages/s, a steady note almost none. Unvoiced frames hold the
    last bend. A centre bend is sent right before a NoteOn (same offset)
    whenever the last bend sent was not centre or the receiver's state is
    unknown (no bend sent yet by this engine, or the channel changed;
    reset()/prepare() keep what was sent, so a receiver left centred is
    not recentred again). A NoteOff keeps the bend for
    250 ms (the synth's release tail keeps its pitch instead of jumping),
    then a centre is sent if no note started; a NoteOn recentres first anyway.
    flush() recentres after its NoteOff; reset()/prepare() recentre at the
    start of the next process()/flush(); disabling bend while bent sends a
    centre at the next hop. With bend never enabled nothing is ever sent.

    Vibrato amount (pitchBendVibrato < 1): a VibratoTracker on the smoothed
    pitch finds vibrato (peaks and troughs 40-125 ms apart, swing 60-250 ct,
    so +-30..125 ct at 4-12.5 Hz). While it is present the pitch is split
    into its centre (the tracker's centre, one-pole 40 ms) and the vibrato
    part r = pitch - centre, and the part of r inside the vibrato band
    (+-(1.5 extent + 20 ct)) is scaled by pitchBendVibrato; anything beyond
    the band (a glide) passes unchanged. A move beyond the band also ends
    the vibrato split until vibrato is found again after it. The split fades
    in over 60 ms and out over 25 ms (no jumps). Vibrato is found about one
    period after it starts, so its first cycle still passes; narrower
    vibrato is not detected (the dead zone handles most of it).

    Bend mode Hold: a centre estimate of the deviation (the vibrato centre
    while vibrato is present, otherwise a 60 ms one-pole of the deviation)
    must stay beyond max (50 ct, 2 x dead zone) for 50 ms before the bend
    engages (fading in over 30 ms); it disengages (fading out over 60 ms)
    once the estimate has stayed inside max (25 ct, dead zone) for 100 ms.
    While disengaged the bend is centred; while engaged it is the Follow
    bend (with the vibrato amount). Every NoteOn starts disengaged. So a
    held note with vibrato or jitter keeps the bend centred and a slide in
    Note lock comes through about 50-100 ms late. Neither setting changes
    the notes or the note-on timing. */
class MelodyEngine final : public IEngine
{
public:
    MelodyEngine();

    void prepare (double sampleRate, int maxBlockSize) override;
    void reset() noexcept override;
    void process (const float* mono, int numSamples, MidiEventBuffer& out) noexcept override;
    void flush (MidiEventBuffer& out, int sampleOffset = 0) noexcept override;

    /** Typical note-on delay for the current params (mid-range voice):
        detection + max (wait + one median frame, attack window) + one hop,
        where wait is minStableMs (Free) or lockSettleMs (Lock; a scoop or
        unsteady start can take up to 60 ms longer),
        where detection is window/2 for YIN (it needs the tone in the oldest
        half of the window) and window/4 for MPM (an empirical fit: its
        normalised autocorrelation is confident ~1-2 periods of the tone
        after the onset, a few ms for a mid-range voice; notes near minHz
        take ~2 of their periods with a soft attack, e.g. ~25 ms at 82 Hz). */
    int latencySamples() const noexcept override;

    /** Real-time safe. A note held across a transpose/channel change is
        released with the values it was started with. */
    void setParams (const MelodyParams& p) noexcept;
    const MelodyParams& getParams() const noexcept { return params; }

    int hopSize() const noexcept { return hop; }
    int windowSize() const noexcept;
    double sampleRate() const noexcept { return sr; }

    // Telemetry (valid after process(); read on the audio thread or copy out).
    float currentFrequencyHz() const noexcept { return telemetryHz; }       // 0 if unvoiced
    float currentPitchMidi() const noexcept   { return telemetryMidi; }     // smoothed, 0 if unvoiced
    float currentConfidence() const noexcept  { return telemetryConfidence; }
    float inputLevelDb() const noexcept       { return telemetryLevelDb; }
    int   activeNote() const noexcept         { return sentNote; }         // output note, -1 if none
    int   lastVelocity() const noexcept       { return lastVel; }
    int   lastPitchBend() const noexcept      { return lastBend; }         // 14-bit, 8192 = centre

    /** The bend value for a deviation of `semitones` from the note with the
        current params (dead zone, amount, range; no smoothing). Exposed for tests. */
    int pitchBendValueFor (float semitones) const noexcept;

private:
    void applyParams() noexcept;
    void analyseFrame (int offsetInBlock, MidiEventBuffer& out) noexcept;
    void emit (const TrackerEvent& e, int offset, MidiEventBuffer& out) noexcept;
    void sendNoteOff (int offset, MidiEventBuffer& out) noexcept;
    bool retryPendingOff (int offset, MidiEventBuffer& out) noexcept;
    bool sendBendCentre (int offset, MidiEventBuffer& out) noexcept;
    void updatePitchBend (bool usable, float pitch, std::int64_t t, int offset, MidiEventBuffer& out) noexcept;
    float shapeBendDeviation (float pitch, std::int64_t t) noexcept;
    void resetBendShape() noexcept;
    IPitchDetector& detector() noexcept;

    MelodyParams params;
    double sr = 48000.0;
    int hop = 96;
    bool prepared = false;

    Preprocessor pre;
    EnvelopeFollower follower;
    YinDetector yin;
    MpmDetector mpm;
    PitchSmoother smoother;
    NoteTracker tracker;
    RetriggerDetector onsets;
    VelocityMapper velocityMapper;

    std::vector<float> scratch;   // preprocessed block chunk
    std::vector<float> ring;      // power-of-two history
    std::vector<float> frame;     // linearised analysis window
    int ringMask = 0;
    int ringWrite = 0;

    std::int64_t samplesProcessed = 0;
    int hopCounter = 0;
    float hopPeak = 0.0f;

    int sentNote = -1;
    int sentChannel = 1;
    // A NoteOff that did not fit into the output buffer (or a note still
    // sounding at reset()): sent first thing in the next process()/flush().
    int pendingOffNote = -1;
    int pendingOffChannel = 1;
    int lastVel = 0;

    // Pitch bend state.
    int sentBaseNote = -1;        // tracker note (untransposed) of the sounding note
    int lastBend = MidiEvent::bendCentre;
    int bendChannel = 1;          // channel the last bend went to
    bool bendKnown = false;       // receiver's bend is known to equal lastBend
    bool bendCentrePending = false; // reset(): recentre at the next process()/flush()
    bool bendSmoothInit = false;
    float bendSmoothed = 0.0f;    // smoothed deviation (semitones)
    float bendCoeff = 0.0f;       // one-pole coefficient per hop
    int bendIntervalHops = 2;     // minimum hops between two bends
    int bendHopsSinceSend = 0;    // hops since the last bend (saturates at bendIntervalHops)
    int bendRecentreHops = 125;   // no note for this long -> recentre
    int bendIdleHops = 0;         // hops without a note while bent

    // Vibrato amount and Hold mode (see the class comment).
    VibratoTracker bendVib;
    float vibWeight = 0.0f;       // 0..1, how much the vibrato split applies (fades)
    float vibCentre = 0.0f;       // smoothed vibrato centre (MIDI pitch)
    float vibBand = 0.0f;         // semitones around the centre that count as vibrato
    std::int64_t vibBreakTime = -1; // a move beyond the band: vibrato counts only from extrema after this
    float vibCentreCoeff = 0.0f, vibFadeIn = 0.0f, vibFadeOut = 0.0f;
    bool holdInit = false;
    bool holdEngaged = false;
    int holdCount = 0;            // hops the engage / release condition has held
    float holdSlow = 0.0f;        // slow one-pole of the deviation (semitones)
    float holdGain = 0.0f;        // 0..1, fades with holdEngaged
    float holdSlowCoeff = 0.0f, holdGainIn = 0.0f, holdGainOut = 0.0f;
    int holdEngageHops = 25, holdReleaseHops = 50;

    float telemetryHz = 0.0f, telemetryMidi = 0.0f, telemetryConfidence = 0.0f;
    float telemetryLevelDb = -120.0f;
};

} // namespace m2m
