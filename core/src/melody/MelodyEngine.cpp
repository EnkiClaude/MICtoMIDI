#include "m2m/melody/MelodyEngine.h"

#include "m2m/audio/MathUtil.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace m2m
{

namespace
{
    constexpr float kEnvAttackMs = 1.0f;
    constexpr float kEnvReleaseMs = 20.0f;
    constexpr float kOnsetLookbackMs = 40.0f;
    constexpr float kOnsetRefractoryMs = 60.0f;
    constexpr float kSilentDb = -120.0f;
    // Analysis hop at 48 kHz (scaled with the sample rate): 2 ms, so the
    // stability and attack waits land on whole frames and a note-on is
    // quantised to 2 ms (128 = 2.67 ms cost ~1 ms of note-on latency).
    constexpr double kHopAt48k = 96.0;
    // Pitch bend: a new value is sent only if it moved by at least this many
    // cents (thins the stream; 1 cent is below what anyone hears).
    constexpr float kBendStepCents = 1.0f;
    // ... and at most once per this interval (rounded to whole hops: 2 hops
    // at the 2 ms hop). Without it a 6 Hz +/-50 ct vibrato sends ~335 bends/s
    // (nearly every hop); with it <= 250/s, still ~40 updates per cycle.
    constexpr double kBendMinIntervalMs = 4.0;
    // After a NoteOff the bend is held this long (the synth's release tail
    // keeps its pitch instead of jumping), then recentred if no note started.
    constexpr double kBendRecentreMs = 250.0;

    std::size_t idx (int i) noexcept { return static_cast<std::size_t> (i); }
}

MelodyEngine::MelodyEngine()
{
    prepare (48000.0, 512);
}

void MelodyEngine::prepare (double sampleRate, int maxBlockSize)
{
    sr = sampleRate > 0.0 ? sampleRate : 48000.0;
    hop = std::max (16, static_cast<int> (std::lround (kHopAt48k * sr / 48000.0)));

    pre.prepare (sr);
    follower.prepare (sr);
    follower.setTimes (kEnvAttackMs, kEnvReleaseMs);
    yin.prepare (sr, kLowestPitchHz);
    mpm.prepare (sr, kLowestPitchHz);
    tracker.prepare (sr, hop);
    onsets.prepare (hop / sr);

    const int maxWindow = pitchWindowSize (sr, kLowestPitchHz);
    const int ringSize = nextPowerOfTwo (maxWindow + hop);
    ring.assign (idx (ringSize), 0.0f);
    ringMask = ringSize - 1;
    frame.assign (idx (maxWindow), 0.0f);
    scratch.assign (idx (std::max (64, maxBlockSize)), 0.0f);

    prepared = true;
    applyParams();
    reset();
}

void MelodyEngine::reset() noexcept
{
    pre.reset();
    follower.reset();
    smoother.reset();
    tracker.reset();
    onsets.reset();
    std::fill (ring.begin(), ring.end(), 0.0f);
    ringWrite = 0;
    samplesProcessed = 0;
    hopCounter = 0;
    hopPeak = 0.0f;
    // A note still sounding is released by the next process()/flush().
    if (sentNote >= 0 && pendingOffNote < 0)
    {
        pendingOffNote = sentNote;
        pendingOffChannel = sentChannel;
    }
    sentNote = -1;
    sentBaseNote = -1;
    lastVel = 0;
    // A bent receiver is recentred by the next process()/flush().
    if (bendKnown && lastBend != MidiEvent::bendCentre)
        bendCentrePending = true;
    bendSmoothInit = false;
    bendHopsSinceSend = bendIntervalHops;
    telemetryHz = telemetryMidi = telemetryConfidence = 0.0f;
    telemetryLevelDb = kSilentDb;
}

void MelodyEngine::setParams (const MelodyParams& p) noexcept
{
    params = p;
    applyParams();
}

void MelodyEngine::applyParams() noexcept
{
    if (! prepared)
        return;

    pre.setHighPassHz (params.highPassHz);
    yin.setRange (params.minHz, params.maxHz);
    mpm.setRange (params.minHz, params.maxHz);

    const int oldMedian = smoother.getMedianLength();
    smoother.setMedianLength (params.medianFrames);
    if (oldMedian != smoother.getMedianLength())
        smoother.reset();
    smoother.setOnePoleCoefficient (PitchSmoother::coefficientFor (params.smoothingMs, sr / hop));
    bendRecentreHops = std::max (1, static_cast<int> (std::lround (kBendRecentreMs * 0.001 * sr / hop)));
    bendIntervalHops = std::max (1, static_cast<int> (std::lround (kBendMinIntervalMs * 0.001 * sr / hop)));
    bendCoeff = PitchSmoother::coefficientFor (std::clamp (params.pitchBendSmoothingMs, 0.0f, 200.0f), sr / hop);

    NoteTrackerParams tp;
    tp.confidenceThreshold   = params.confidenceThreshold;
    tp.onThresholdDb         = params.onThresholdDb;
    tp.offThresholdDb        = std::min (params.offThresholdDb, params.onThresholdDb);
    tp.minNoteMs             = params.minNoteMs;
    tp.changeHysteresisCents = params.changeHysteresisCents;
    tp.minStableMs           = params.minStableMs;
    tp.releaseMs             = params.releaseMs;
    tp.attackWindowMs        = params.attackWindowMs;
    tp.retriggerEnabled      = params.retriggerEnabled;
    tp.lock                  = params.pitchFollow == PitchFollow::Lock;
    tp.lockSettleMs          = params.lockSettleMs;
    tp.lockLeapSemitones     = params.lockLeapSemitones;
    tp.lockLeapMs            = params.lockLeapMs;
    tracker.setParams (tp);
    tracker.setScale (params.scale, params.scaleRoot);

    // Lock mode: the pitch never ends a note, so re-articulations are the
    // only note boundary and a softer one must count.
    float sensitivity = params.retriggerSensitivity;
    if (params.pitchFollow == PitchFollow::Lock && std::isfinite (params.lockRetriggerBoost))
        sensitivity += std::max (0.0f, params.lockRetriggerBoost);
    onsets.setParams (RetriggerDetector::riseDbForSensitivity (std::min (sensitivity, 1.0f)),
                      kOnsetLookbackMs, kOnsetRefractoryMs, params.onThresholdDb);

    auto v = params.velocity;
    if (params.useFixedVelocity)
        v.sensitivity = 0.0f;
    velocityMapper.setParams (v);
}

IPitchDetector& MelodyEngine::detector() noexcept
{
    if (params.detector == PitchAlgorithm::Mpm)
        return mpm;
    return yin;
}

int MelodyEngine::windowSize() const noexcept
{
    return params.detector == PitchAlgorithm::Mpm ? mpm.windowSize() : yin.windowSize();
}

int MelodyEngine::latencySamples() const noexcept
{
    const auto ms = [this] (float v) { return v > 0.0f ? static_cast<double> (v) * 0.001 * sr : 0.0; };
    const bool lock = params.pitchFollow == PitchFollow::Lock;
    const double stable = ms (lock ? std::clamp (params.lockSettleMs, 5.0f, 150.0f) : params.minStableMs)
                        + (params.medianFrames > 1 ? hop : 0);
    const double wait = std::max (stable, ms (params.attackWindowMs));
    const double detection = windowSize() * (params.detector == PitchAlgorithm::Mpm ? 0.25 : 0.5);
    return static_cast<int> (std::lround (detection + wait + hop));
}

int MelodyEngine::pitchBendValueFor (float semitones) const noexcept
{
    if (! std::isfinite (semitones))
        return MidiEvent::bendCentre;
    const float range = static_cast<float> (std::clamp (params.pitchBendRange, 1, 24));
    const float dz = std::clamp (params.pitchBendDeadZoneCents, 0.0f, 100.0f) * 0.01f;
    const float amount = std::isfinite (params.pitchBendAmount) ? std::clamp (params.pitchBendAmount, 0.0f, 1.0f) : 1.0f;

    // Soft dead zone: 0 below dz, a ramp from 0 to 2dz over dz..2dz, exact beyond.
    const float a = std::abs (semitones);
    float b = a;
    if (a < dz)
        b = 0.0f;
    else if (a < 2.0f * dz)
        b = 2.0f * (a - dz);
    b = std::min (b * amount, range);

    const float v = std::copysign (b, semitones) / range * 8192.0f;
    return std::clamp (static_cast<int> (std::lround (v)) + static_cast<int> (MidiEvent::bendCentre),
                       0, static_cast<int> (MidiEvent::bendMax));
}

bool MelodyEngine::sendBendCentre (int offset, MidiEventBuffer& out) noexcept
{
    if (! out.push (MidiEvent::pitchBend (bendChannel, MidiEvent::bendCentre, offset)))
        return false;
    lastBend = MidiEvent::bendCentre;
    bendKnown = true;
    bendCentrePending = false;
    bendHopsSinceSend = 0;
    bendIdleHops = 0;
    return true;
}

void MelodyEngine::updatePitchBend (bool usable, float pitch, int offset, MidiEventBuffer& out) noexcept
{
    if (! params.pitchBendEnabled)
    {
        // Turned off while bent: leave the receiver in tune.
        if (bendKnown && lastBend != MidiEvent::bendCentre)
            sendBendCentre (offset, out);
        return;
    }
    if (bendHopsSinceSend < bendIntervalHops)
        ++bendHopsSinceSend;
    if (sentNote < 0 || sentBaseNote < 0)
    {
        // No note: hold the bend through the release tail, then recentre.
        if (bendKnown && lastBend != MidiEvent::bendCentre && ++bendIdleHops >= bendRecentreHops)
            sendBendCentre (offset, out);
        return;
    }
    bendIdleHops = 0;
    if (! usable)
        return; // unvoiced: hold the last bend

    const float dev = pitch - static_cast<float> (sentBaseNote);
    if (! bendSmoothInit)
    {
        bendSmoothed = dev;
        bendSmoothInit = true;
    }
    else
    {
        bendSmoothed = dev + bendCoeff * (bendSmoothed - dev);
    }

    const int value = pitchBendValueFor (bendSmoothed);
    const float range = static_cast<float> (std::clamp (params.pitchBendRange, 1, 24));
    const int step = std::max (1, static_cast<int> (std::lround (kBendStepCents * 0.01f / range * 8192.0f)));
    const bool changed = ! bendKnown || bendChannel != sentChannel
                      || std::abs (value - lastBend) >= step
                      || (value != lastBend && (value == MidiEvent::bendCentre
                                                || value == 0 || value == MidiEvent::bendMax));
    if (! changed || bendHopsSinceSend < bendIntervalHops)
        return;
    if (out.push (MidiEvent::pitchBend (sentChannel, value, offset)))
    {
        bendHopsSinceSend = 0;
        lastBend = value;
        bendChannel = sentChannel;
        bendKnown = true;
    }
}

bool MelodyEngine::retryPendingOff (int offset, MidiEventBuffer& out) noexcept
{
    if (pendingOffNote < 0)
        return true;
    if (! out.push ({ MidiEvent::Type::NoteOff, static_cast<std::uint8_t> (pendingOffChannel),
                      static_cast<std::uint8_t> (pendingOffNote), 0, offset }))
        return false;
    pendingOffNote = -1;
    return true;
}

void MelodyEngine::sendNoteOff (int offset, MidiEventBuffer& out) noexcept
{
    if (sentNote < 0)
        return;
    if (! out.push ({ MidiEvent::Type::NoteOff, static_cast<std::uint8_t> (sentChannel),
                      static_cast<std::uint8_t> (sentNote), 0, offset }))
    {
        pendingOffNote = sentNote;
        pendingOffChannel = sentChannel;
    }
    sentNote = -1;
    sentBaseNote = -1;
}

void MelodyEngine::process (const float* mono, int numSamples, MidiEventBuffer& out) noexcept
{
    retryPendingOff (0, out);
    if (bendCentrePending && pendingOffNote < 0)
        sendBendCentre (0, out);
    if (mono == nullptr || numSamples <= 0)
        return;

    const int chunkMax = static_cast<int> (scratch.size());
    int done = 0;
    while (done < numSamples)
    {
        const int len = std::min (chunkMax, numSamples - done);
        pre.process (mono + done, scratch.data(), len);

        for (int i = 0; i < len; ++i)
        {
            const float s = scratch[idx (i)];
            ring[idx (ringWrite)] = s;
            ringWrite = (ringWrite + 1) & ringMask;

            follower.process (s);
            hopPeak = std::max (hopPeak, std::abs (s));
            ++samplesProcessed;

            if (++hopCounter >= hop)
            {
                hopCounter = 0;
                analyseFrame (done + i, out);
            }
        }
        done += len;
    }
}

void MelodyEngine::analyseFrame (int offsetInBlock, MidiEventBuffer& out) noexcept
{
    auto& det = detector();
    const int n = det.windowSize();

    // Linearise the newest n samples.
    const int start = (ringWrite - n) & ringMask;
    const int firstPart = std::min (n, static_cast<int> (ring.size()) - start);
    std::copy (ring.begin() + start, ring.begin() + start + firstPart, frame.begin());
    std::copy (ring.begin(), ring.begin() + (n - firstPart), frame.begin() + firstPart);

    const PitchEstimate est = det.detect (frame.data(), n);
    const bool usable = est.isVoiced() && est.confidence >= params.confidenceThreshold;

    TrackerFrame f;
    f.time = samplesProcessed - 1;
    f.voiced = est.isVoiced();
    f.confidence = est.confidence;
    f.levelDb = gainToDb (follower.current(), kSilentDb);
    f.peakDb = gainToDb (hopPeak, kSilentDb);
    f.onset = onsets.process (f.levelDb);
    hopPeak = 0.0f;

    if (usable)
    {
        f.rawPitch = static_cast<float> (hzToMidi (est.hz));
        f.pitch = smoother.process (f.rawPitch);
    }
    else
    {
        smoother.reset();
        f.pitch = 0.0f;
    }

    telemetryHz = usable ? est.hz : 0.0f;
    telemetryMidi = usable ? f.pitch : 0.0f;
    telemetryConfidence = est.confidence;
    telemetryLevelDb = f.levelDb;

    TrackerEvent events[NoteTracker::maxEventsPerFrame];
    const int count = tracker.process (f, events);
    for (int i = 0; i < count; ++i)
        emit (events[i], offsetInBlock, out);

    updatePitchBend (usable, f.pitch, offsetInBlock, out);
}

void MelodyEngine::emit (const TrackerEvent& e, int offset, MidiEventBuffer& out) noexcept
{
    if (e.noteOn)
    {
        sendNoteOff (offset, out); // never two notes at once (legato change: off first)

        // A NoteOff still waiting for buffer space must go out first;
        // otherwise this note is dropped (never two notes at once).
        if (! retryPendingOff (offset, out))
            return;

        const int note = std::clamp (e.note + params.transpose, 0, 127);
        const int channel = std::clamp (params.channel, 1, 16);

        // Pitch bend: the note starts in tune (centre right before it, same
        // offset). If that does not fit, the note is dropped too.
        if (bendCentrePending || (bendKnown && lastBend != MidiEvent::bendCentre))
            if (! sendBendCentre (offset, out)) // (on the channel that was bent)
                return;
        if (params.pitchBendEnabled && (! bendKnown || bendChannel != channel))
        {
            bendChannel = channel; // receiver state on this channel unknown
            if (! sendBendCentre (offset, out))
                return;
        }

        lastVel = velocityMapper.map (e.peakDb);
        if (out.push ({ MidiEvent::Type::NoteOn, static_cast<std::uint8_t> (channel),
                        static_cast<std::uint8_t> (note), static_cast<std::uint8_t> (lastVel), offset }))
        {
            sentNote = note;
            sentBaseNote = e.note;
            sentChannel = channel;
            bendSmoothInit = false;
        }
    }
    else
    {
        sendNoteOff (offset, out);
    }
}

void MelodyEngine::flush (MidiEventBuffer& out, int sampleOffset) noexcept
{
    retryPendingOff (sampleOffset, out);

    TrackerEvent events[NoteTracker::maxEventsPerFrame];
    const int count = tracker.flush (samplesProcessed, events);
    for (int i = 0; i < count; ++i)
        emit (events[i], sampleOffset, out);

    if (sentNote >= 0)
    {
        TrackerEvent off;
        emit (off, sampleOffset, out);
    }
    // Leave the receiver in tune (stop, bypass, mode switch).
    if (bendCentrePending || (bendKnown && lastBend != MidiEvent::bendCentre))
        if (pendingOffNote >= 0 || ! sendBendCentre (sampleOffset, out))
            bendCentrePending = true; // no room: after the NoteOff, next process()/flush()
    bendSmoothInit = false;
    smoother.reset();
}

} // namespace m2m
