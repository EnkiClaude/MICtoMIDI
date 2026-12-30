#include "m2m/melody/KeyDetector.h"

#include <algorithm>
#include <cmath>

namespace m2m
{

namespace
{
    // Krumhansl-Kessler probe-tone ratings, index 0 = tonic.
    constexpr std::array<double, 12> kMajorProfile { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09,
                                                     2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    constexpr std::array<double, 12> kMinorProfile { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53,
                                                     2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };

    int wrapPc (int pc) noexcept { return ((pc % 12) + 12) % 12; }

    double pearson (const KeyDetector::Histogram& h, const std::array<double, 12>& profile, int root) noexcept
    {
        double mh = 0.0, mp = 0.0;
        for (int i = 0; i < 12; ++i)
        {
            mh += h[(size_t) i];
            mp += profile[(size_t) i];
        }
        mh /= 12.0;
        mp /= 12.0;

        double sxy = 0.0, sxx = 0.0, syy = 0.0;
        for (int pc = 0; pc < 12; ++pc)
        {
            const double x = h[(size_t) pc] - mh;
            const double y = profile[(size_t) wrapPc (pc - root)] - mp;
            sxy += x * y;
            sxx += x * x;
            syy += y * y;
        }
        if (sxx <= 0.0 || syy <= 0.0)
            return 0.0;
        return sxy / std::sqrt (sxx * syy);
    }

    int countPitchClasses (const KeyDetector::Histogram& h, double total) noexcept
    {
        int n = 0;
        for (double v : h)
            if (total > 0.0 && v >= 0.04 * total)
                ++n;
        return n;
    }

    double sum (const KeyDetector::Histogram& h) noexcept
    {
        double s = 0.0;
        for (double v : h)
            s += v;
        return s;
    }

    int popcount12 (unsigned m) noexcept
    {
        int n = 0;
        for (int i = 0; i < 12; ++i)
            n += (int) ((m >> i) & 1u);
        return n;
    }

    unsigned rotateToAbsolute (std::uint16_t relMask, int root) noexcept
    {
        unsigned out = 0;
        for (int i = 0; i < 12; ++i)
            if ((relMask >> i) & 1u)
                out |= 1u << wrapPc (i + root);
        return out;
    }
}

void KeyDetector::reset() noexcept
{
    hist.fill (0.0);
    total = 0.0;
}

void KeyDetector::addPitch (float midiPitch, double seconds, float weight) noexcept
{
    if (! (midiPitch > 0.0f) || ! std::isfinite (midiPitch) || ! (seconds > 0.0) || ! std::isfinite (seconds)
        || ! (weight > 0.0f) || ! std::isfinite (weight))
        return;

    const double p = (double) midiPitch;
    const double nearest = std::round (p);
    const double off = std::abs (p - nearest); // 0 .. 0.5 semitones
    const double inTune = std::clamp ((0.5 - off) / 0.2, 0.0, 1.0);
    if (inTune <= 0.0)
        return;

    const double w = seconds * (double) weight * inTune;
    hist[(size_t) wrapPc ((int) nearest)] += w;
    total += w;
}

void KeyDetector::addNote (int midiNote, double seconds, float weight) noexcept
{
    if (midiNote < 0 || ! (seconds > 0.0) || ! std::isfinite (seconds) || ! (weight > 0.0f) || ! std::isfinite (weight))
        return;
    const double w = seconds * (double) weight;
    hist[(size_t) wrapPc (midiNote)] += w;
    total += w;
}

void KeyDetector::setHistogram (const Histogram& h) noexcept
{
    total = 0.0;
    for (size_t i = 0; i < 12; ++i)
    {
        hist[i] = std::isfinite (h[i]) && h[i] > 0.0 ? h[i] : 0.0;
        total += hist[i];
    }
}

float KeyDetector::correlation (const Histogram& h, Key key) noexcept
{
    const auto& profile = isMinorFamily (key.scale) ? kMinorProfile : kMajorProfile;
    return (float) pearson (h, profile, wrapPc (key.root));
}

KeyEstimate KeyDetector::estimateFrom (const Histogram& h) noexcept
{
    KeyEstimate e;
    e.seconds = sum (h);
    e.pitchClasses = countPitchClasses (h, e.seconds);
    if (! (e.seconds > 0.0))
        return e;

    // Fixed order (major C..B, then minor C..B); strict '>' keeps the first
    // of equal scores, so the result is deterministic.
    double best = -2.0, second = -2.0;
    Key bestKey, secondKey;
    for (int m = 0; m < 2; ++m)
    {
        const Scale s = m == 0 ? Scale::Major : Scale::NaturalMinor;
        for (int root = 0; root < 12; ++root)
        {
            const double r = pearson (h, m == 0 ? kMajorProfile : kMinorProfile, root);
            if (r > best)
            {
                second = best;
                secondKey = bestKey;
                best = r;
                bestKey = { s, root };
            }
            else if (r > second)
            {
                second = r;
                secondKey = { s, root };
            }
        }
    }

    e.key = bestKey;
    e.runnerUp = secondKey;
    e.correlation = (float) best;
    e.runnerUpCorrelation = (float) second;

    const double margin = std::clamp ((best - second) / (double) kMarginForFullConfidence, 0.0, 1.0);
    const double amount = std::clamp (e.seconds / kFullConfidenceSeconds, 0.0, 1.0);
    e.confidence = (float) (margin * amount);
    e.valid = e.seconds >= kMinSeconds && e.pitchClasses >= 3;
    if (! e.valid)
        e.confidence = 0.0f;
    return e;
}

std::uint16_t KeyDetector::learnedPitchClasses (double minSeconds, double minShare) const noexcept
{
    std::uint16_t mask = 0;
    if (! (total > 0.0))
        return mask;
    for (int pc = 0; pc < 12; ++pc)
    {
        const double v = hist[(size_t) pc];
        if (v >= minSeconds && v >= minShare * total)
            mask = (std::uint16_t) (mask | (1u << pc));
    }
    return mask;
}

Key KeyDetector::fitScale (std::uint16_t absoluteMask, const Histogram& h) noexcept
{
    const unsigned want = absoluteMask & 0x0FFFu;
    if (want == 0)
        return { Scale::Off, 0 };

    Key best { Scale::Off, 0 };
    int bestExtra = 13;
    double bestR = -2.0;
    for (int s = 1; s < kNumScales; ++s) // every scale but Off
    {
        const auto scale = (Scale) s;
        const auto rel = ScaleSnap::intervalMask (scale);
        for (int root = 0; root < 12; ++root)
        {
            const unsigned abs = rotateToAbsolute (rel, root);
            if ((abs & want) != want)
                continue;
            const int extra = popcount12 (abs) - popcount12 (want);
            const double r = correlation (h, { scale, root });
            if (extra < bestExtra || (extra == bestExtra && r > bestR))
            {
                bestExtra = extra;
                bestR = r;
                best = { scale, root };
            }
        }
    }
    return best;
}

bool KeyDetector::isMinorFamily (Scale s) noexcept
{
    switch (s)
    {
        case Scale::NaturalMinor:
        case Scale::HarmonicMinor:
        case Scale::MinorPentatonic:
        case Scale::Blues:
        case Scale::Dorian:
            return true;
        case Scale::Off:
        case Scale::Major:
        case Scale::MajorPentatonic:
        case Scale::Mixolydian:
            return false;
    }
    return false;
}

Key KeyDetector::keyToApply (Scale current, Key suggested) noexcept
{
    const bool minor = isMinorFamily (suggested.scale);
    const int root = wrapPc (suggested.root);
    if (current != Scale::Off && isMinorFamily (current) == minor)
        return { current, root };
    return { minor ? Scale::NaturalMinor : Scale::Major, root };
}

const char* KeyDetector::rootName (int pc) noexcept
{
    static constexpr const char* names[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return names[wrapPc (pc)];
}

const char* KeyDetector::modeName (Scale s) noexcept
{
    switch (s)
    {
        case Scale::Off:             return "chromatic";
        case Scale::Major:           return "major";
        case Scale::NaturalMinor:    return "minor";
        case Scale::HarmonicMinor:   return "harmonic minor";
        case Scale::MajorPentatonic: return "major pentatonic";
        case Scale::MinorPentatonic: return "minor pentatonic";
        case Scale::Blues:           return "blues";
        case Scale::Dorian:          return "dorian";
        case Scale::Mixolydian:      return "mixolydian";
    }
    return "";
}

} // namespace m2m
