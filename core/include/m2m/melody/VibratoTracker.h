#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace m2m
{

/** Streaming vibrato detector: finds the peaks and troughs of a pitch track
    and, when they look like vibrato, gives its centre and extent.

    - Extrema are confirmed with a hysteresis of 15 cents: a peak is the
      highest pitch since the last trough, confirmed once the pitch has
      fallen 15 cents below it (the reverse for a trough). Its time is the
      time of the extreme frame, not of the confirmation.
    - Vibrato is present when the last three extrema (they always alternate)
      are 40-125 ms apart (a rate of 4-12.5 Hz), each peak - trough swing
      is 60-250 cents (an extent of +-30 to +-125 cents; a wider swing is a
      pitch step, not vibrato), and the newest one is recent.
    - centre() = (e0 + 2 e1 + e2) / 4 over those three extrema (the midpoint
      of the two peak-trough pairs, which cancels a linear drift);
      extent() = the mean half swing (semitones).

    JUCE-free, allocation-free, real-time safe. */
class VibratoTracker
{
public:
    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    /** Feed one pitch frame (semitones); times must not decrease. */
    void push (std::int64_t t, float pitch) noexcept;

    /** Vibrato present at time t (three valid extrema, the newest recent). */
    bool present (std::int64_t t) const noexcept;

    /** The two newest extrema form one valid vibrato half-cycle (a weaker
        test than present(), for when only one swing has been seen). */
    bool halfCycle (std::int64_t t) const noexcept;

    float centre() const noexcept;      // valid when present()
    float halfCycleCentre() const noexcept; // midpoint of the two newest extrema
    float extent() const noexcept;      // valid when present()
    float halfCycleExtent() const noexcept;

    int extremaCount() const noexcept { return count; }
    /** +1 peak, -1 trough, 0 none; and its time. */
    int newestType() const noexcept { return count > 0 ? ext[static_cast<std::size_t> (count - 1)].type : 0; }
    std::int64_t newestTime() const noexcept { return count > 0 ? ext[static_cast<std::size_t> (count - 1)].t : -1; }
    /** With three extrema: the middle one, and the mean spacing (half a period). */
    std::int64_t middleTime() const noexcept { return count == 3 ? ext[1].t : -1; }
    int middleType() const noexcept { return count == 3 ? ext[1].type : 0; }
    std::int64_t meanGap() const noexcept { return count == 3 ? (ext[2].t - ext[0].t) / 2 : 0; }
    std::int64_t oldestTime() const noexcept { return count > 0 ? ext[0].t : -1; }
    /** When the newest extremum was confirmed (the frame that turned away from it). */
    std::int64_t newestConfirmTime() const noexcept { return count > 0 ? ext[static_cast<std::size_t> (count - 1)].confirmed : -1; }

private:
    struct Extremum
    {
        std::int64_t t = 0;
        float p = 0.0f;
        int type = 0;
        std::int64_t confirmed = 0;
    };

    void add (std::int64_t t, float p, int type, std::int64_t now) noexcept;
    bool validGap (std::int64_t dt) const noexcept;
    static bool validSwing (float a, float b) noexcept;
    bool fresh (std::int64_t t) const noexcept;

    double sr = 48000.0;
    std::int64_t minGap = 0, maxGap = 0;
    std::array<Extremum, 3> ext {};   // oldest first
    int count = 0;
    int dir = 0;                      // +1 rising (tracking a peak), -1 falling, 0 not started
    bool started = false;
    float hi = 0.0f, lo = 0.0f;
    std::int64_t hiT = 0, loT = 0, firstT = 0;
};

} // namespace m2m
