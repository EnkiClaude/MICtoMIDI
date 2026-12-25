#include "m2m/melody/VibratoTracker.h"

#include <cmath>

namespace m2m
{

namespace
{
    constexpr float kHysteresis = 0.15f;              // semitones: a smaller wiggle is not an extremum
    constexpr double kMinGapSeconds = 0.040;          // half a period at 12.5 Hz
    constexpr double kMaxGapSeconds = 0.125;          // half a period at 4 Hz
    // Peak - trough, semitones: an extent of +-30 to +-125 cents. A wider
    // swing is a pitch step (a whole tone plus vibrato is >= 2.6), not vibrato.
    constexpr float kMinSwing = 0.6f, kMaxSwing = 2.5f;
}

void VibratoTracker::prepare (double sampleRate) noexcept
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    minGap = static_cast<std::int64_t> (std::llround (kMinGapSeconds * sr));
    maxGap = static_cast<std::int64_t> (std::llround (kMaxGapSeconds * sr));
    reset();
}

void VibratoTracker::reset() noexcept
{
    count = 0;
    dir = 0;
    started = false;
}

void VibratoTracker::add (std::int64_t t, float p, int type, std::int64_t now) noexcept
{
    if (count == static_cast<int> (ext.size()))
    {
        ext[0] = ext[1];
        ext[1] = ext[2];
        --count;
    }
    ext[static_cast<std::size_t> (count++)] = { t, p, type, now };
}

void VibratoTracker::push (std::int64_t t, float pitch) noexcept
{
    if (! std::isfinite (pitch))
        return;

    if (! started)
    {
        started = true;
        hi = lo = pitch;
        hiT = loT = firstT = t;
        dir = 0;
        return;
    }

    if (dir == 0)
    {
        // Not started: the start of the track is no extremum (nothing was
        // seen before it), so only the direction is found here.
        if (pitch > hi) { hi = pitch; hiT = t; }
        if (pitch < lo) { lo = pitch; loT = t; }
        if (hi - lo >= kHysteresis)
        {
            // The newer of the two decides the direction. The older one is an
            // extremum only if the track moved towards it first (it is not
            // the very first frame).
            if (hiT > loT)
            {
                if (loT > firstT)
                    add (loT, lo, -1, t);
                dir = 1;
                lo = pitch;
                loT = t;
            }
            else
            {
                if (hiT > firstT)
                    add (hiT, hi, 1, t);
                dir = -1;
                hi = pitch;
                hiT = t;
            }
        }
        return;
    }

    if (dir > 0)
    {
        if (pitch > hi)
        {
            hi = pitch;
            hiT = t;
        }
        else if (pitch <= hi - kHysteresis)
        {
            add (hiT, hi, 1, t);
            dir = -1;
            lo = pitch;
            loT = t;
        }
    }
    else
    {
        if (pitch < lo)
        {
            lo = pitch;
            loT = t;
        }
        else if (pitch >= lo + kHysteresis)
        {
            add (loT, lo, -1, t);
            dir = 1;
            hi = pitch;
            hiT = t;
        }
    }
}

bool VibratoTracker::validGap (std::int64_t dt) const noexcept
{
    return dt >= minGap && dt <= maxGap;
}

bool VibratoTracker::validSwing (float a, float b) noexcept
{
    const float s = std::abs (a - b);
    return s >= kMinSwing && s <= kMaxSwing;
}

bool VibratoTracker::fresh (std::int64_t t) const noexcept
{
    if (count < 2)
        return false;
    const auto& b = ext[static_cast<std::size_t> (count - 1)];
    const auto& a = ext[static_cast<std::size_t> (count - 2)];
    return t - b.t <= 2 * (b.t - a.t);
}

bool VibratoTracker::halfCycle (std::int64_t t) const noexcept
{
    if (count < 2 || ! fresh (t))
        return false;
    const auto& b = ext[static_cast<std::size_t> (count - 1)];
    const auto& a = ext[static_cast<std::size_t> (count - 2)];
    return validGap (b.t - a.t) && validSwing (a.p, b.p);
}

bool VibratoTracker::present (std::int64_t t) const noexcept
{
    if (count < 3 || ! fresh (t))
        return false;
    return validGap (ext[1].t - ext[0].t) && validGap (ext[2].t - ext[1].t)
        && validSwing (ext[0].p, ext[1].p) && validSwing (ext[1].p, ext[2].p);
}

float VibratoTracker::centre() const noexcept
{
    if (count < 3)
        return halfCycleCentre();
    return 0.25f * (ext[0].p + 2.0f * ext[1].p + ext[2].p);
}

float VibratoTracker::halfCycleCentre() const noexcept
{
    if (count < 2)
        return count == 1 ? ext[0].p : 0.0f;
    return 0.5f * (ext[static_cast<std::size_t> (count - 1)].p + ext[static_cast<std::size_t> (count - 2)].p);
}

float VibratoTracker::extent() const noexcept
{
    if (count < 3)
        return halfCycleExtent();
    return 0.25f * (std::abs (ext[1].p - ext[0].p) + std::abs (ext[2].p - ext[1].p));
}

float VibratoTracker::halfCycleExtent() const noexcept
{
    if (count < 2)
        return 0.0f;
    return 0.5f * std::abs (ext[static_cast<std::size_t> (count - 1)].p - ext[static_cast<std::size_t> (count - 2)].p);
}

} // namespace m2m
