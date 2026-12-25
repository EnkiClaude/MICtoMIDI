#pragma once

#include "m2m/audio/Fft.h"

#include <cmath>
#include <vector>

namespace m2m
{

/** Result of one pitch analysis frame. hz == 0 means unvoiced (no usable
    periodicity); confidence is then also 0. */
struct PitchEstimate
{
    float hz = 0.0f;
    float confidence = 0.0f; // 0..1, higher = more periodic

    bool isVoiced() const noexcept { return hz > 0.0f; }
};

/** Lowest minimum frequency any detector is prepared for by default. Buffers
    are sized for this so later range changes never reallocate. */
inline constexpr float kLowestPitchHz = 50.0f;

/** Analysis window rule:

        maxLag     = ceil (sampleRate / minHz) + 2      (one period of minHz + interpolation margin)
        windowSize = 2 * maxLag                          (YIN: ~2 periods of minHz)
        windowSize = ceil (1.4 * maxLag)                 (MPM: ~1.4 periods of minHz)

    YIN compares the first half of its window against lags up to maxLag, so
    the oldest maxLag + period samples must contain the tone. MPM's
    normalised autocorrelation runs over the whole window, so it only needs
    the lag plus some overlap: 1.4 periods is the shortest window that keeps
    every m2m-cli melody scenario exact (1.3 starts to lose glide notes in
    Note lock), and a shorter window holds less pre-onset silence, so notes
    are found sooner (docs/m2m-cli.md, "Low voices"). */
inline int pitchMaxLag (double sampleRate, float minHz) noexcept
{
    return static_cast<int> (std::ceil (sampleRate / static_cast<double> (minHz))) + 2;
}

/** YIN window (also the largest window of any detector). */
inline int pitchWindowSize (double sampleRate, float minHz) noexcept
{
    return 2 * pitchMaxLag (sampleRate, minHz);
}

/** MPM window length in multiples of maxLag. */
inline constexpr double kMpmWindowLags = 1.4;

inline int mpmWindowSize (double sampleRate, float minHz) noexcept
{
    return static_cast<int> (std::ceil (kMpmWindowLags * pitchMaxLag (sampleRate, minHz)));
}

/** Monophonic F0 estimator.

    Lifecycle: prepare() allocates for the worst case (lowestMinHz). setRange()
    and detect() are real-time safe and never allocate. */
class IPitchDetector
{
public:
    virtual ~IPitchDetector() = default;

    /** Allocates everything needed for any range with minHz >= lowestMinHz. */
    virtual void prepare (double sampleRate, float lowestMinHz = kLowestPitchHz) = 0;

    /** Search range in Hz. minHz is clamped to the prepared lowest value and
        maxHz to [minHz * 1.5, sampleRate / 4]. Real-time safe. */
    virtual void setRange (float minHz, float maxHz) noexcept = 0;

    /** Number of samples detect() wants (pitchWindowSize() / mpmWindowSize()). */
    virtual int windowSize() const noexcept = 0;

    /** Analyse the most recent windowSize() samples of window[0..n). Returns
        unvoiced if n < windowSize(). Real-time safe. */
    virtual PitchEstimate detect (const float* window, int n) noexcept = 0;
};

/** Internal helper: one prepared Fft per power-of-two size so the detectors can
    use the smallest transform for the current range without reallocating. */
class FftBank
{
public:
    void prepare (int maxSize)
    {
        ffts.clear();
        int s = 64;
        while (s < maxSize)
            s *= 2;
        maxFftSize = s;
        for (int size = 64; size <= maxFftSize; size *= 2)
        {
            ffts.emplace_back();
            ffts.back().prepare (size);
        }
    }

    /** Smallest prepared transform with size >= minSize (or the largest). */
    Fft& get (int minSize) noexcept
    {
        std::size_t i = 0;
        while (i + 1 < ffts.size() && ffts[i].size() < minSize)
            ++i;
        return ffts[i];
    }

    int maxSize() const noexcept { return maxFftSize; }

private:
    std::vector<Fft> ffts;
    int maxFftSize = 64;
};

} // namespace m2m
