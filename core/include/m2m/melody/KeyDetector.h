#pragma once

#include "m2m/pitch/ScaleSnap.h"

#include <array>
#include <cstdint>

namespace m2m
{

/** One key: a ScaleSnap scale and its root pitch class (0 = C). */
struct Key
{
    Scale scale = Scale::Major;
    int root = 0;

    bool operator== (const Key&) const = default;
};

/** A key estimate (see KeyDetector::estimate()). */
struct KeyEstimate
{
    bool valid = false;            // enough material to suggest a key at all
    Key key {};                    // best key (Major or NaturalMinor)
    Key runnerUp {};               // the second best key (always a different key)
    float correlation = 0.0f;      // Pearson r of the histogram with the best key profile (-1..1)
    float runnerUpCorrelation = 0.0f;
    float confidence = 0.0f;       // 0..1, see KeyDetector
    double seconds = 0.0;          // weighted material heard (seconds)
    int pitchClasses = 0;          // pitch classes with a noticeable share
};

/** Key detection for "Listen for key" (deterministic DSP, no ML).

    Accumulates a duration-weighted (optionally level-weighted) pitch-class
    histogram of what is sung, and correlates it with the 24
    Krumhansl-Kessler key profiles (12 major, 12 natural minor; Krumhansl
    1990, "Cognitive Foundations of Musical Pitch"). The best correlation
    wins; the second best is reported as the runner-up (usually the
    relative major/minor, which shares every note and differs only in which
    notes are stressed, or the parallel one, which shares tonic and fifth).

    Passive: it only reads pitches/notes; it never changes the notes, the
    scale or the timing of anything. The state is a fixed-size array: no
    allocation at all, every method is real-time safe (noexcept, no locks,
    no I/O), so the plugin feeds it on the audio thread.

    Fractional pitches count towards their nearest pitch class with full
    weight within 30 cents of it, fading to zero at 50 cents (glides and
    out-of-tune transitions count little).

    Confidence (0..1) = margin * amount, where
      margin = clamp ((r_best - r_runnerUp) / 0.15, 0, 1)
      amount = clamp (seconds / kFullConfidenceSeconds, 0, 1)
    A melody that stresses its tonic gives a clear margin; a bare scale run
    or an ambiguous phrase (relative major vs minor) gives a small one.
    valid needs at least kMinSeconds of material and 3 pitch classes. */
class KeyDetector
{
public:
    using Histogram = std::array<double, 12>;

    static constexpr double kMinSeconds = 1.5;
    static constexpr double kFullConfidenceSeconds = 8.0;
    static constexpr float kMarginForFullConfidence = 0.15f;

    void reset() noexcept;

    /** Adds `seconds` of a sung fractional MIDI pitch (<= 0 or non-finite:
        ignored) with an extra weight (e.g. a level weight; 1 = duration only). */
    void addPitch (float midiPitch, double seconds, float weight = 1.0f) noexcept;

    /** Adds `seconds` of a held MIDI note. */
    void addNote (int midiNote, double seconds, float weight = 1.0f) noexcept;

    /** What the plugin and m2m-cli feed per audio block: the engine's
        smoothed pitch while a note sounds (noteActive), for `seconds`. The
        unsnapped sung pitch is used (not the output note), so scale snap and
        transpose do not bias the estimate. */
    void addMelodyFrame (float pitchMidi, bool noteActive, double seconds) noexcept
    {
        if (noteActive)
            addPitch (pitchMidi, seconds);
    }

    const Histogram& histogram() const noexcept { return hist; }
    double totalSeconds() const noexcept { return total; }

    /** Replaces the state (e.g. with a snapshot from another thread). */
    void setHistogram (const Histogram& h) noexcept;

    KeyEstimate estimate() const noexcept { return estimateFrom (hist); }
    static KeyEstimate estimateFrom (const Histogram& h) noexcept;

    /** Pearson correlation of a histogram with a key's profile (Major or
        NaturalMinor; other scales use the profile of their family). */
    static float correlation (const Histogram& h, Key key) noexcept;

    // --- "Sing in notes": learn the notes that were sung ---------------------

    /** Bit pc (0 = C) set for every pitch class held at least minSeconds
        and at least minShare of the total. */
    std::uint16_t learnedPitchClasses (double minSeconds = 0.3, double minShare = 0.03) const noexcept;

    /** The ScaleSnap scale (any but Off) + root that contains every pitch
        class of `absoluteMask` with the fewest extra notes; ties go to the
        key that correlates best with `h` (so the tonic the singer stressed
        wins), then to the scale enum order. Returns {Off, 0} for an empty
        mask or if no scale contains it (then chromatic is the only fit). */
    static Key fitScale (std::uint16_t absoluteMask, const Histogram& h) noexcept;

    // --- Applying a suggestion ----------------------------------------------

    /** The scale/root to set when the user applies `suggested` while the
        scale parameter is `current`: if `current` belongs to the suggested
        key's family (major: Major, Major pentatonic, Mixolydian; minor:
        Natural/Harmonic minor, Minor pentatonic, Blues, Dorian), the scale
        type is kept and only the root moves; otherwise (incl. Off) the
        suggested Major / Natural minor is used. */
    static Key keyToApply (Scale current, Key suggested) noexcept;

    static bool isMinorFamily (Scale s) noexcept;

    /** "A minor", "F# major" (sharps, like the plugin's root names). */
    static const char* rootName (int pc) noexcept;
    static const char* modeName (Scale s) noexcept; // "major" / "minor" / ScaleSnap scale name

private:
    Histogram hist {};
    double total = 0.0;
};

} // namespace m2m
