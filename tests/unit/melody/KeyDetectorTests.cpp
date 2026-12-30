#include "m2m/melody/KeyDetector.h"
#include "m2m/melody/MelodyEngine.h"
#include "MelodySignals.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>
#include <vector>

using namespace m2m;

namespace
{
    struct N
    {
        int degree;     // scale degree index 0..6 (7 = octave)
        double seconds;
    };

    constexpr int majorSteps[] { 0, 2, 4, 5, 7, 9, 11, 12 };
    constexpr int minorSteps[] { 0, 2, 3, 5, 7, 8, 10, 12 };

    // A tune that stresses the tonic and the fifth, like most melodies do:
    // starts and ends on the tonic, passes through every scale degree.
    const std::vector<N> tonalTune { { 0, 0.6 }, { 2, 0.3 }, { 4, 0.6 }, { 3, 0.2 }, { 2, 0.3 }, { 1, 0.2 },
                                     { 0, 0.5 }, { 4, 0.4 }, { 5, 0.25 }, { 6, 0.2 }, { 7, 0.6 }, { 4, 0.4 },
                                     { 1, 0.25 }, { 0, 0.8 } };

    std::string name (Key k)
    {
        return std::string (KeyDetector::rootName (k.root)) + " " + KeyDetector::modeName (k.scale);
    }

    void addTune (KeyDetector& d, Key k, const std::vector<N>& tune, int octaveNote = 60, int reps = 1)
    {
        const auto* steps = k.scale == Scale::NaturalMinor ? minorSteps : majorSteps;
        for (int r = 0; r < reps; ++r)
            for (const auto& n : tune)
                d.addNote (octaveNote + k.root + steps[n.degree], n.seconds);
    }
}

TEST_CASE ("KeyDetector: finds all 24 keys from a tonal tune", "[key]")
{
    int correct = 0;
    for (const auto scale : { Scale::Major, Scale::NaturalMinor })
        for (int root = 0; root < 12; ++root)
        {
            KeyDetector d;
            const Key k { scale, root };
            addTune (d, k, tonalTune, 48, 2);
            const auto e = d.estimate();
            INFO (name (k) << " -> " << name (e.key) << " conf " << e.confidence);
            CHECK (e.valid);
            CHECK (e.key == k);
            CHECK (e.runnerUp != e.key);
            CHECK (e.correlation >= e.runnerUpCorrelation);
            CHECK (e.confidence > 0.3f);
            correct += e.key == k ? 1 : 0;
        }
    CHECK (correct == 24);
}

TEST_CASE ("KeyDetector: relative major / minor are told apart by the stressed notes", "[key]")
{
    // The same seven pitch classes (C major = A minor), three ways.
    SECTION ("bare scale run, equal lengths: C major or A minor, the other is the runner-up, low confidence")
    {
        KeyDetector d;
        for (int r = 0; r < 3; ++r)
            for (int n : { 60, 62, 64, 65, 67, 69, 71 })
                d.addNote (n, 0.4);
        const auto e = d.estimate();
        const Key c { Scale::Major, 0 }, a { Scale::NaturalMinor, 9 };
        INFO (name (e.key) << " / " << name (e.runnerUp) << " conf " << e.confidence);
        CHECK (e.valid);
        CHECK ((e.key == c || e.key == a));
        CHECK ((e.runnerUp == c || e.runnerUp == a));
        CHECK (e.confidence < 0.5f);
    }
    SECTION ("A and E stressed: A minor")
    {
        KeyDetector d;
        for (auto [n, s] : { std::pair { 57, 1.0 }, { 59, 0.3 }, { 60, 0.6 }, { 62, 0.3 }, { 64, 0.9 }, { 65, 0.3 },
                             { 67, 0.25 }, { 64, 0.4 }, { 60, 0.4 }, { 57, 1.2 } })
            d.addNote (n, s);
        const auto e = d.estimate();
        INFO (name (e.key) << " / " << name (e.runnerUp));
        CHECK (e.key == Key { Scale::NaturalMinor, 9 });
        // Runner-up: the relative (C major) or parallel (A major) key; KK
        // profiles rate both close.
        CHECK ((e.runnerUp == Key { Scale::Major, 0 } || e.runnerUp == Key { Scale::Major, 9 }));
    }
    SECTION ("C and G stressed: C major")
    {
        KeyDetector d;
        for (auto [n, s] : { std::pair { 60, 1.0 }, { 62, 0.3 }, { 64, 0.6 }, { 65, 0.3 }, { 67, 0.9 }, { 69, 0.3 },
                             { 71, 0.25 }, { 67, 0.4 }, { 64, 0.4 }, { 60, 1.2 } })
            d.addNote (n, s);
        const auto e = d.estimate();
        INFO (name (e.key) << " / " << name (e.runnerUp));
        CHECK (e.key == Key { Scale::Major, 0 });
        CHECK ((e.runnerUp == Key { Scale::NaturalMinor, 9 } || e.runnerUp == Key { Scale::NaturalMinor, 0 }));
    }
}

TEST_CASE ("KeyDetector: confidence needs material and a clear key", "[key]")
{
    const Key k { Scale::Major, 7 };

    KeyDetector little;
    little.addNote (67, 0.5);
    little.addNote (71, 0.4);
    little.addNote (74, 0.5);
    CHECK_FALSE (little.estimate().valid);           // < kMinSeconds
    CHECK (little.estimate().confidence == 0.0f);

    KeyDetector once, often;
    addTune (once, k, tonalTune, 60, 1);
    addTune (often, k, tonalTune, 60, 4);
    const auto e1 = once.estimate(), e4 = often.estimate();
    CHECK (e1.valid);
    CHECK (e1.key == k);
    CHECK (e4.key == k);
    CHECK (e4.confidence > e1.confidence);           // more material -> more confident
    CHECK (e4.confidence <= 1.0f);
    // Same proportions: the same correlations.
    CHECK (std::abs (e4.correlation - e1.correlation) < 1.0e-5f);

    // All twelve pitch classes equally: no key, confidence ~0.
    KeyDetector chromatic;
    for (int r = 0; r < 2; ++r)
        for (int n = 60; n < 72; ++n)
            chromatic.addNote (n, 0.4);
    const auto ec = chromatic.estimate();
    CHECK (ec.confidence < 0.05f);
    CHECK (std::abs (ec.correlation) < 0.05f);

    // Two pitch classes only: not valid.
    KeyDetector two;
    for (int r = 0; r < 5; ++r)
    {
        two.addNote (60, 0.5);
        two.addNote (67, 0.5);
    }
    CHECK_FALSE (two.estimate().valid);
}

TEST_CASE ("KeyDetector: reset, setHistogram and pitch weighting", "[key]")
{
    KeyDetector d;
    addTune (d, { Scale::NaturalMinor, 4 }, tonalTune, 60, 2);
    REQUIRE (d.totalSeconds() > 0.0);
    REQUIRE (d.estimate().valid);

    // A snapshot carries the whole estimate.
    KeyDetector copy;
    copy.setHistogram (d.histogram());
    CHECK (copy.estimate().key == d.estimate().key);
    CHECK (std::abs (copy.totalSeconds() - d.totalSeconds()) < 1.0e-9);

    d.reset();
    CHECK (d.totalSeconds() == 0.0);
    CHECK_FALSE (d.estimate().valid);
    for (double v : d.histogram())
        CHECK (v == 0.0);

    // Fractional pitches: full weight within 30 ct, none at 50 ct.
    d.addPitch (60.2f, 1.0);   // C, full
    d.addPitch (61.75f, 1.0);  // D, 25 ct flat: full
    d.addPitch (63.6f, 1.0);   // E (40 ct flat): half
    d.addPitch (64.5f, 1.0);   // halfway: nothing
    d.addPitch (0.0f, 1.0);    // unvoiced
    d.addPitch (std::nanf (""), 1.0);
    d.addPitch (65.0f, -1.0);  // negative duration
    d.addPitch (67.0f, 1.0, 0.5f); // level weight
    const auto& h = d.histogram();
    CHECK (std::abs (h[0] - 1.0) < 1.0e-9);
    CHECK (std::abs (h[2] - 1.0) < 1.0e-9);
    CHECK (std::abs (h[4] - 0.5) < 1.0e-4); // 63.6f is not exact
    CHECK (h[5] == 0.0);
    CHECK (std::abs (h[7] - 0.5) < 1.0e-9);
    CHECK (std::abs (d.totalSeconds() - 3.0) < 1.0e-4);

    // addMelodyFrame counts only while a note sounds.
    KeyDetector f;
    f.addMelodyFrame (62.0f, false, 1.0);
    CHECK (f.totalSeconds() == 0.0);
    f.addMelodyFrame (62.0f, true, 1.0);
    CHECK (f.histogram()[2] == 1.0);
}

TEST_CASE ("KeyDetector: transposing the tune transposes the key", "[key]")
{
    for (int shift = 0; shift < 12; ++shift)
    {
        KeyDetector d;
        for (auto [n, s] : { std::pair { 57, 1.0 }, { 60, 0.5 }, { 64, 0.8 }, { 62, 0.3 }, { 60, 0.3 }, { 59, 0.3 },
                             { 57, 0.6 }, { 64, 0.5 }, { 65, 0.3 }, { 67, 0.3 }, { 69, 0.8 } })
            d.addNote (n + shift, s);
        CHECK (d.estimate().key == Key { Scale::NaturalMinor, (9 + shift) % 12 });
    }
}

TEST_CASE ("KeyDetector: learn the sung notes and fit a scale", "[key]")
{
    SECTION ("C D E G A with C stressed -> C major pentatonic")
    {
        KeyDetector d;
        for (auto [n, s] : { std::pair { 60, 1.0 }, { 62, 0.5 }, { 64, 0.6 }, { 67, 0.8 }, { 69, 0.5 }, { 72, 0.8 } })
            d.addNote (n, s);
        d.addNote (65, 0.05); // a passing F, too short to count
        const auto mask = d.learnedPitchClasses();
        CHECK (mask == ((1 << 0) | (1 << 2) | (1 << 4) | (1 << 7) | (1 << 9)));
        CHECK (KeyDetector::fitScale (mask, d.histogram()) == Key { Scale::MajorPentatonic, 0 });
    }
    SECTION ("same notes with A stressed -> A minor pentatonic")
    {
        KeyDetector d;
        for (auto [n, s] : { std::pair { 57, 1.2 }, { 60, 0.5 }, { 62, 0.4 }, { 64, 0.9 }, { 67, 0.4 }, { 69, 1.0 } })
            d.addNote (n, s);
        const auto mask = d.learnedPitchClasses();
        CHECK (KeyDetector::fitScale (mask, d.histogram()) == Key { Scale::MinorPentatonic, 9 });
    }
    SECTION ("A C D D# E G -> A blues; seven notes of D major -> D major")
    {
        KeyDetector d;
        for (auto [n, s] : { std::pair { 57, 1.0 }, { 60, 0.5 }, { 62, 0.5 }, { 63, 0.4 }, { 64, 0.7 }, { 67, 0.5 } })
            d.addNote (n, s);
        CHECK (KeyDetector::fitScale (d.learnedPitchClasses(), d.histogram()) == Key { Scale::Blues, 9 });

        KeyDetector dm;
        addTune (dm, { Scale::Major, 2 }, tonalTune, 60, 2);
        CHECK (KeyDetector::fitScale (dm.learnedPitchClasses(), dm.histogram()) == Key { Scale::Major, 2 });
    }
    SECTION ("nothing or every note -> no scale")
    {
        KeyDetector d;
        CHECK (d.learnedPitchClasses() == 0);
        CHECK (KeyDetector::fitScale (0, d.histogram()).scale == Scale::Off);
        CHECK (KeyDetector::fitScale (0x0FFF, d.histogram()).scale == Scale::Off);
    }
}

TEST_CASE ("KeyDetector: applying a key keeps a matching scale type", "[key]")
{
    const Key aMinor { Scale::NaturalMinor, 9 }, gMajor { Scale::Major, 7 };
    CHECK (KeyDetector::keyToApply (Scale::Off, aMinor) == aMinor);
    CHECK (KeyDetector::keyToApply (Scale::Major, aMinor) == aMinor);
    CHECK (KeyDetector::keyToApply (Scale::MinorPentatonic, aMinor) == Key { Scale::MinorPentatonic, 9 });
    CHECK (KeyDetector::keyToApply (Scale::Blues, aMinor) == Key { Scale::Blues, 9 });
    CHECK (KeyDetector::keyToApply (Scale::Dorian, gMajor) == gMajor);
    CHECK (KeyDetector::keyToApply (Scale::MajorPentatonic, gMajor) == Key { Scale::MajorPentatonic, 7 });
    CHECK (KeyDetector::keyToApply (Scale::Mixolydian, gMajor) == Key { Scale::Mixolydian, 7 });
}

TEST_CASE ("KeyDetector: fed from the melody engine, E minor tune", "[key]")
{
    constexpr double sr = 48000.0;
    melodytest::Synth syn (sr);
    syn.setHarmonics ({ 1.0, 0.6, 0.4, 0.25, 0.15, 0.1 });
    syn.silence (0.2);
    // E minor: E G B A G F# E, B D C B A G F# E (slightly sharp/flat, with vibrato).
    const int notes[] { 64, 67, 71, 69, 67, 66, 64, 71, 74, 72, 71, 69, 67, 66, 64 };
    const double lens[] { 0.6, 0.3, 0.6, 0.25, 0.3, 0.25, 0.7, 0.4, 0.3, 0.3, 0.5, 0.25, 0.3, 0.25, 0.9 };
    for (int i = 0; i < 15; ++i)
    {
        const double detune = (i % 3 - 1) * 12.0; // -12 / 0 / +12 cents
        syn.tone (lens[i], 440.0 * std::exp2 ((notes[i] - 69 + detune / 100.0) / 12.0), -14.0f, 25.0, 5.5);
        syn.silence (0.06);
    }
    const auto& sig = syn.buffer();

    MelodyEngine eng;
    eng.prepare (sr, 512);
    KeyDetector key;
    MidiEventBuffer buf;
    buf.reserve (64);
    for (std::size_t pos = 0; pos < sig.size(); pos += 256)
    {
        const int n = (int) std::min<std::size_t> (256, sig.size() - pos);
        buf.clear();
        eng.process (sig.data() + pos, n, buf);
        key.addMelodyFrame (eng.currentPitchMidi(), eng.activeNote() >= 0, n / sr);
    }
    const auto e = key.estimate();
    INFO (name (e.key) << " conf " << e.confidence << " seconds " << e.seconds);
    CHECK (e.valid);
    CHECK (e.key == Key { Scale::NaturalMinor, 4 });
    CHECK (e.seconds > 5.0);
}
