// Melody pitch-bend output (MelodyParams::pitchBend*): bend math, dead zone,
// clamping, 14-bit encoding, centre before NoteOn, recentring, Lock mode,
// message rate and block-size invariance.

#include "m2m/melody/MelodyEngine.h"
#include "m2m/test/Scenarios.h"
#include "MelodySignals.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

using namespace m2m;
using namespace m2m::melodytest;

namespace
{
    constexpr double sr = 48000.0;
    constexpr int centre = MidiEvent::bendCentre;

    MelodyParams bendParams (PitchFollow follow = PitchFollow::Free)
    {
        MelodyParams p;
        p.pitchFollow = follow;
        p.pitchBendEnabled = true;
        return p;
    }

    std::vector<float> voice (double seconds, double hz, double vibCents, double vibHz)
    {
        Synth s (sr);
        s.setHarmonics ({ 1.0, 0.5, 0.3, 0.2 });
        s.silence (0.1);
        s.tone (seconds, hz, -12.0f, vibCents, vibHz);
        s.silence (0.2);
        return s.buffer();
    }

    std::vector<AbsEvent> run (const std::vector<float>& sig, const MelodyParams& p, int block = 256)
    {
        MelodyEngine e;
        e.setParams (p);
        e.prepare (sr, 4096);
        return runEngine (e, sig, block);
    }

    std::vector<AbsEvent> bends (const std::vector<AbsEvent>& ev)
    {
        std::vector<AbsEvent> b;
        for (const auto& e : ev)
            if (e.type == MidiEvent::Type::PitchBend)
                b.push_back (e);
        return b;
    }

    /** Every NoteOn starts in tune: a centre bend directly before it (same
        time) or the last bend sent was already centre. */
    bool notesStartCentred (const std::vector<AbsEvent>& ev)
    {
        int last = -1; // unknown
        for (std::size_t i = 0; i < ev.size(); ++i)
        {
            if (ev[i].type == MidiEvent::Type::PitchBend)
                last = ev[i].bend;
            else if (ev[i].type == MidiEvent::Type::NoteOn && last != centre)
                return false;
        }
        return true;
    }
}

TEST_CASE ("PitchBend: 14-bit encoding at range 2 / 12 / 24", "[melody][bend]")
{
    MelodyEngine e;
    auto p = bendParams();
    p.pitchBendDeadZoneCents = 0.0f;

    p.pitchBendRange = 2;
    e.setParams (p);
    CHECK (e.pitchBendValueFor (0.0f) == 8192);
    CHECK (e.pitchBendValueFor (1.0f) == 12288);
    CHECK (e.pitchBendValueFor (-1.0f) == 4096);
    CHECK (e.pitchBendValueFor (2.0f) == 16383); // +range clamps to the top value
    CHECK (e.pitchBendValueFor (-2.0f) == 0);
    CHECK (e.pitchBendValueFor (0.5f) == 8192 + 2048);

    p.pitchBendRange = 12;
    e.setParams (p);
    CHECK (e.pitchBendValueFor (1.0f) == 8192 + 683);
    CHECK (e.pitchBendValueFor (-12.0f) == 0);
    CHECK (e.pitchBendValueFor (6.0f) == 8192 + 4096);

    p.pitchBendRange = 24;
    e.setParams (p);
    CHECK (e.pitchBendValueFor (1.0f) == 8192 + 341);
    CHECK (e.pitchBendValueFor (-24.0f) == 0);
    CHECK (e.pitchBendValueFor (12.0f) == 8192 + 4096);

    // Out-of-range settings are clamped (1..24).
    p.pitchBendRange = 0;
    e.setParams (p);
    CHECK (e.pitchBendValueFor (1.0f) == 16383);
    p.pitchBendRange = 99;
    e.setParams (p);
    CHECK (e.pitchBendValueFor (24.0f) == 16383);
}

TEST_CASE ("PitchBend: dead zone, amount and clamping", "[melody][bend]")
{
    MelodyEngine e;
    auto p = bendParams();
    p.pitchBendRange = 2;
    p.pitchBendDeadZoneCents = 15.0f;
    e.setParams (p);

    const auto cents = [&] (float c) { return e.pitchBendValueFor (c * 0.01f); };
    const auto toCents = [] (int v) { return static_cast<double> (v - 8192) / 8192.0 * 200.0; };

    CHECK (cents (0.0f) == centre);
    CHECK (cents (10.0f) == centre);
    CHECK (cents (-14.9f) == centre);
    CHECK (std::abs (toCents (cents (20.0f)) - 10.0) < 0.1);   // soft ramp: 2 * (20 - 15)
    CHECK (std::abs (toCents (cents (-25.0f)) + 20.0) < 0.1);
    CHECK (std::abs (toCents (cents (30.0f)) - 30.0) < 0.1);   // exact from 2 * dead zone on
    CHECK (std::abs (toCents (cents (-80.0f)) + 80.0) < 0.1);
    CHECK (cents (500.0f) == 16383);                           // clamped to +range
    CHECK (cents (-500.0f) == 0);

    // Continuous across the dead-zone edges (no jumps).
    for (float c = 0.0f; c < 60.0f; c += 0.5f)
        CHECK (std::abs (toCents (cents (c + 0.5f)) - toCents (cents (c))) <= 1.05);

    p.pitchBendAmount = 0.5f;
    e.setParams (p);
    CHECK (std::abs (toCents (cents (80.0f)) - 40.0) < 0.1);

    p.pitchBendAmount = 1.0f;
    p.pitchBendDeadZoneCents = 0.0f;
    e.setParams (p);
    CHECK (std::abs (toCents (cents (3.0f)) - 3.0) < 0.1);
    CHECK (e.pitchBendValueFor (std::nanf ("")) == centre);
}

TEST_CASE ("PitchBend: off by default, nothing is sent", "[melody][bend]")
{
    CHECK_FALSE (MelodyParams {}.pitchBendEnabled);
    const auto sig = voice (1.0, 220.0, 60.0, 5.5);
    const auto ev = run (sig, MelodyParams {});
    CHECK (noteOns (ev).size() >= 1);
    CHECK (bends (ev).empty());
}

TEST_CASE ("PitchBend: Lock holds one note while the bend follows a +/-80 ct wander", "[melody][bend][lock]")
{
    // 220 Hz (A3) wandering +/-80 cents at 1.5 Hz for 2 s.
    const auto sig = voice (2.0, 220.0, 80.0, 1.5);
    const auto ev = run (sig, bendParams (PitchFollow::Lock));
    REQUIRE (noteOns (ev) == std::vector<int> { 57 });
    CHECK (monophonicInvariantsHold (ev));
    CHECK (notesStartCentred (ev));

    const auto b = bends (ev);
    REQUIRE (b.size() > 20);
    int lo = centre, hi = centre;
    for (const auto& e : b)
    {
        CHECK (e.channel == 1);
        lo = std::min (lo, e.bend);
        hi = std::max (hi, e.bend);
    }
    // +/-80 ct at range 2 = +/-3277; allow for smoothing and detector error.
    CHECK (hi > centre + 2900);
    CHECK (lo < centre - 2900);
    CHECK (hi < centre + 3700);
    CHECK (lo > centre - 3700);
    CHECK (b.back().bend == centre); // recentred at the end (flush)

    // Free mode would change notes on this wander (> 60 ct hysteresis) -
    // that is what Lock + bend is for.
}

TEST_CASE ("PitchBend: a steady tone inside the dead zone stays centred", "[melody][bend]")
{
    const auto sig = voice (1.0, 220.0 * std::exp2 (10.0 / 1200.0), 0.0, 0.0); // 10 ct sharp
    const auto ev = run (sig, bendParams());
    REQUIRE (noteOns (ev).size() == 1);
    const auto b = bends (ev);
    REQUIRE (! b.empty());
    for (const auto& e : b)
        CHECK (e.bend == centre); // only the centre before the NoteOn
    CHECK (b.size() == 1);
}

TEST_CASE ("PitchBend: a steady offset tone gives a constant bend after settling", "[melody][bend]")
{
    const auto sig = voice (1.0, 220.0 * std::exp2 (40.0 / 1200.0), 0.0, 0.0); // 40 ct sharp
    const auto ev = run (sig, bendParams());
    REQUIRE (noteOns (ev) == std::vector<int> { 57 });
    const auto b = bends (ev);
    REQUIRE (b.size() >= 2);
    const int expected = centre + static_cast<int> (std::lround (40.0 / 200.0 * 8192.0));
    CHECK (std::abs (b[b.size() - 2].bend - expected) < 50); // last value before the final recentre
    CHECK (b.size() < 15);                                    // thinned: no stream while steady
}

TEST_CASE ("PitchBend: vibrato message rate stays modest", "[melody][bend][rate]")
{
    struct Case { double cents, hz; PitchFollow follow; int range; };
    for (const auto& c : { Case { 50.0, 6.0, PitchFollow::Lock, 2 }, Case { 50.0, 6.0, PitchFollow::Free, 2 },
                           Case { 70.0, 7.0, PitchFollow::Lock, 2 }, Case { 50.0, 6.0, PitchFollow::Lock, 12 },
                           Case { 20.0, 5.0, PitchFollow::Lock, 2 } })
    {
        const double seconds = 3.0;
        const auto sig = voice (seconds, 220.0, c.cents, c.hz);
        auto p = bendParams (c.follow);
        p.pitchBendRange = c.range;
        const auto ev = run (sig, p);
        const double rate = static_cast<double> (bends (ev).size()) / seconds;
        std::printf ("[bend rate] vibrato +/-%g ct @ %g Hz, %s, range %d: %zu notes, %.0f bends/s\n",
                     c.cents, c.hz, c.follow == PitchFollow::Lock ? "lock" : "free", c.range,
                     noteOns (ev).size(), rate);
        CAPTURE (c.cents, c.hz, c.range, rate);
        CHECK (rate <= 251.0); // ceiling: one per 4 ms
        CHECK (notesStartCentred (ev));
        CHECK (monophonicInvariantsHold (ev));
    }
}

TEST_CASE ("PitchBend: in Note lock the bend follows wide vibrato around the held note", "[melody][bend][lock][vibrato]")
{
    // +-70..100 cent vibrato (and legato steps inside it): the note is held,
    // and note + bend is the sung pitch: centred on the sung note, swinging
    // by about the vibrato's extent.
    for (const char* name : { "wide_vibrato_buildup", "wide_vibrato_legato" })
    {
        const auto sc = test::makeScenario (name, sr);
        REQUIRE (sc.has_value());
        auto p = bendParams (PitchFollow::Lock);
        p.pitchBendDeadZoneCents = 0.0f;
        const auto ev = run (sc->audio, p);
        CAPTURE (name);
        CHECK (notesStartCentred (ev));
        CHECK (monophonicInvariantsHold (ev));
        const auto ons = noteOns (ev);
        REQUIRE (ons.size() == sc->notes.size());

        // Time-weighted mean and range of note + bend inside each truth note
        // (from 300 ms after its start to 50 ms before its end).
        const double range = p.pitchBendRange;
        for (const auto& truth : sc->notes)
        {
            const auto from = static_cast<std::int64_t> ((truth.onsetSec + 0.3) * sr);
            const auto to = static_cast<std::int64_t> ((truth.offsetSec - 0.05) * sr);
            int note = -1, bend = centre;
            std::int64_t last = from;
            double sum = 0.0, weight = 0.0, lo = 1e9, hi = -1e9;
            auto accumulate = [&] (std::int64_t until)
            {
                if (note >= 0 && until > last)
                {
                    const double v = note + (bend - centre) * range / 8192.0;
                    sum += v * static_cast<double> (until - last);
                    weight += static_cast<double> (until - last);
                    lo = std::min (lo, v);
                    hi = std::max (hi, v);
                }
            };
            for (const auto& e : ev)
            {
                if (e.time > to)
                    break;
                if (e.time > from)
                    accumulate (e.time);
                last = std::max (from, e.time);
                if (e.type == MidiEvent::Type::NoteOn) note = e.note;
                else if (e.type == MidiEvent::Type::NoteOff) note = -1;
                else if (e.type == MidiEvent::Type::PitchBend) bend = e.bend;
            }
            accumulate (to);
            REQUIRE (weight > 0.0);
            const double mean = sum / weight;
            CAPTURE (truth.midiNote, truth.onsetSec, mean, lo, hi);
            CHECK (std::abs (mean - truth.midiNote) < 0.15);
            CHECK (hi - lo > 1.1);  // the vibrato comes through (swing 1.4..2 st, smoothed)
            CHECK (hi - lo < 2.4);
        }
        const double seconds = static_cast<double> (sc->audio.size()) / sr;
        CHECK (static_cast<double> (bends (ev).size()) / seconds <= 251.0);
    }
}

TEST_CASE ("PitchBend: output is identical for any block size", "[melody][bend]")
{
    Synth s (sr);
    s.setHarmonics ({ 1.0, 0.5, 0.3 });
    s.silence (0.1);
    s.tone (0.5, 220.0, -12.0f, 70.0, 5.0);
    s.glide (0.15, 220.0, 262.0, -12.0f);
    s.tone (0.5, 262.0, -14.0f, 40.0, 6.0);
    s.silence (0.15);
    s.tone (0.4, 330.0, -12.0f, 90.0, 2.0);
    s.silence (0.2);
    const auto& sig = s.buffer();

    for (auto follow : { PitchFollow::Free, PitchFollow::Lock })
    {
        auto p = bendParams (follow);
        const auto reference = run (sig, p, 128);
        REQUIRE (noteOns (reference).size() >= 2);
        REQUIRE (bends (reference).size() > 10);
        CHECK (monophonicInvariantsHold (reference));
        CHECK (notesStartCentred (reference));
        for (int block : { 1, 37, 441, 4096 })
        {
            CAPTURE (block);
            CHECK (run (sig, p, block) == reference);
        }
    }
}

TEST_CASE ("PitchBend: notes are identical with bend on and off", "[melody][bend]")
{
    Synth s (sr);
    s.setHarmonics ({ 1.0, 0.5, 0.3 });
    s.silence (0.1);
    for (double hz : { 196.0, 220.0, 247.0, 262.0, 294.0 })
    {
        s.tone (0.3, hz, -12.0f, 45.0, 5.5);
        s.silence (0.08);
    }
    const auto& sig = s.buffer();
    for (auto follow : { PitchFollow::Free, PitchFollow::Lock })
    {
        auto off = bendParams (follow);
        off.pitchBendEnabled = false;
        const auto a = run (sig, off);
        auto b = run (sig, bendParams (follow));
        std::erase_if (b, [] (const AbsEvent& e) { return e.type == MidiEvent::Type::PitchBend; });
        CHECK (a == b);
    }
}

TEST_CASE ("PitchBend: recentring after flush, reset and disabling", "[melody][bend]")
{
    const auto sig = voice (1.0, 220.0, 80.0, 1.5);
    MidiEventBuffer buf;
    buf.reserve (256);

    const auto feed = [&] (MelodyEngine& e, std::size_t from, std::size_t to, std::vector<MidiEvent>& out)
    {
        for (std::size_t pos = from; pos < to; pos += 256)
        {
            buf.clear();
            e.process (sig.data() + pos, static_cast<int> (std::min<std::size_t> (256, to - pos)), buf);
            out.insert (out.end(), buf.begin(), buf.end());
        }
    };
    // Process until the bend is clearly off centre (a quarter period in).
    const std::size_t bentAt = static_cast<std::size_t> ((0.1 + 0.25 / 1.5) * sr);

    SECTION ("reset() mid-note: NoteOff then centre at the next process()")
    {
        MelodyEngine e;
        e.setParams (bendParams (PitchFollow::Lock));
        e.prepare (sr, 512);
        std::vector<MidiEvent> ev;
        feed (e, 0, bentAt, ev);
        REQUIRE (e.activeNote() == 57);
        REQUIRE (std::abs (e.lastPitchBend() - centre) > 1000);
        e.reset();
        buf.clear();
        std::vector<float> silence (256, 0.0f);
        e.process (silence.data(), 256, buf);
        REQUIRE (buf.size() >= 2);
        CHECK (buf[0].type == MidiEvent::Type::NoteOff);
        CHECK (buf[1].type == MidiEvent::Type::PitchBend);
        CHECK (buf[1].bend == centre);
        CHECK (buf[1].sampleOffset == 0);
        CHECK (e.lastPitchBend() == centre);
    }

    SECTION ("flush() mid-note: NoteOff then centre at the flush offset")
    {
        MelodyEngine e;
        e.setParams (bendParams (PitchFollow::Lock));
        e.prepare (sr, 512);
        std::vector<MidiEvent> ev;
        feed (e, 0, bentAt, ev);
        REQUIRE (std::abs (e.lastPitchBend() - centre) > 1000);
        buf.clear();
        e.flush (buf, 17);
        REQUIRE (buf.size() == 2);
        CHECK (buf[0].type == MidiEvent::Type::NoteOff);
        CHECK (buf[1] == MidiEvent::pitchBend (1, centre, 17));
        // A second flush sends nothing.
        buf.clear();
        e.flush (buf, 0);
        CHECK (buf.empty());
    }

    SECTION ("disabling bend mid-note sends one centre, then nothing")
    {
        MelodyEngine e;
        e.setParams (bendParams (PitchFollow::Lock));
        e.prepare (sr, 512);
        std::vector<MidiEvent> ev;
        feed (e, 0, bentAt, ev);
        REQUIRE (std::abs (e.lastPitchBend() - centre) > 1000);
        auto p = e.getParams();
        p.pitchBendEnabled = false;
        e.setParams (p);
        std::vector<MidiEvent> after;
        feed (e, bentAt, sig.size(), after);
        int n = 0;
        for (const auto& m : after)
            if (m.type == MidiEvent::Type::PitchBend)
            {
                ++n;
                CHECK (m.bend == centre);
            }
        CHECK (n == 1);
    }

    SECTION ("a NoteOff keeps the bend for 250 ms, then recentres")
    {
        Synth s (sr);
        s.setHarmonics ({ 1.0, 0.5, 0.3 });
        s.silence (0.1);
        s.tone (0.4, 220.0 * std::exp2 (45.0 / 1200.0), -12.0f);
        s.silence (0.6);
        const auto ev = run (s.buffer(), bendParams(), 256);
        REQUIRE (noteOns (ev).size() == 1);
        std::int64_t offAt = -1;
        for (const auto& e : ev)
            if (e.type == MidiEvent::Type::NoteOff)
                offAt = e.time;
        REQUIRE (offAt > 0);
        const auto b = bends (ev);
        REQUIRE (b.size() >= 3);
        CHECK (std::abs (b[b.size() - 2].bend - centre) > 500); // bent at the NoteOff ...
        CHECK (b[b.size() - 2].time <= offAt);
        CHECK (b.back().bend == centre);              // ... recentred 250 ms later
        CHECK (std::abs (static_cast<double> (b.back().time - offAt) / sr - 0.25) < 0.005);
    }

    SECTION ("a NoteOff keeps the bend; the next NoteOn recentres first")
    {
        Synth s (sr);
        s.setHarmonics ({ 1.0, 0.5, 0.3 });
        s.silence (0.1);
        s.tone (0.4, 220.0 * std::exp2 (45.0 / 1200.0), -12.0f); // 45 ct sharp: bent at the NoteOff
        s.silence (0.15);
        s.tone (0.4, 330.0, -12.0f);
        s.silence (0.2);
        const auto ev = run (s.buffer(), bendParams());
        REQUIRE (noteOns (ev).size() == 2);
        CHECK (notesStartCentred (ev));
        std::size_t secondOn = 0;
        for (std::size_t i = 0; i < ev.size(); ++i)
            if (ev[i].type == MidiEvent::Type::NoteOn)
                secondOn = i;
        REQUIRE (secondOn >= 2);
        CHECK (ev[secondOn - 1].type == MidiEvent::Type::PitchBend);
        CHECK (ev[secondOn - 1].bend == centre);
        CHECK (ev[secondOn - 1].time == ev[secondOn].time);
        // Between the first NoteOff and that centre: no bend (release tail keeps its pitch).
        std::size_t firstOff = 0;
        while (ev[firstOff].type != MidiEvent::Type::NoteOff)
            ++firstOff;
        CHECK (secondOn - 1 == firstOff + 1);
    }
}

TEST_CASE ("PitchBend: follows the output channel, relative to the snapped note", "[melody][bend]")
{
    auto p = bendParams (PitchFollow::Lock);
    p.channel = 5;
    p.transpose = 12;
    p.scale = Scale::Major; // A is in C major: note stays A, bend relative to it
    const auto sig = voice (1.0, 220.0 * std::exp2 (40.0 / 1200.0), 0.0, 0.0);
    const auto ev = run (sig, p);
    REQUIRE (noteOns (ev) == std::vector<int> { 69 });
    const auto b = bends (ev);
    REQUIRE (b.size() >= 2);
    for (const auto& e : b)
        CHECK (e.channel == 5);
    const int expected = centre + static_cast<int> (std::lround (40.0 / 200.0 * 8192.0));
    CHECK (std::abs (b[b.size() - 2].bend - expected) < 100); // ~2.4 ct detector tolerance
}

//==============================================================================
// Bend mode (Follow / Hold) and vibrato amount.

namespace
{
    /** A voice whose pitch follows `centsAt (t)` (cents re `hz`, t in seconds
        from the tone's start); 0.1 s silence before, 0.2 s after. */
    template <typename F>
    std::vector<float> contourVoice (double seconds, double hz, F centsAt)
    {
        const std::array<double, 4> harm { 1.0, 0.5, 0.3, 0.2 };
        const double amp = 0.25;
        const auto pre = static_cast<std::size_t> (0.1 * sr);
        const auto len = static_cast<std::size_t> (seconds * sr);
        const double ramp = 0.01 * sr;
        std::vector<float> out (pre + len + static_cast<std::size_t> (0.2 * sr), 0.0f);
        double phase = 0.0;
        for (std::size_t i = 0; i < len; ++i)
        {
            const double t = static_cast<double> (i) / sr;
            phase += 2.0 * std::numbers::pi * hz * std::exp2 (centsAt (t) / 1200.0) / sr;
            const double env = std::min ({ 1.0, static_cast<double> (i) / ramp, static_cast<double> (len - i) / ramp });
            double s = 0.0;
            for (std::size_t h = 0; h < harm.size(); ++h)
                s += harm[h] * std::sin (static_cast<double> (h + 1) * phase);
            out[pre + i] = static_cast<float> (amp * env * s / 2.0);
        }
        return out;
    }

    /** Sounding output pitch (note + bend, semitones) every millisecond in
        [fromSec, toSec); NaN where no note sounds. */
    std::vector<double> outputPitch (const std::vector<AbsEvent>& ev, int range, double fromSec, double toSec)
    {
        std::vector<double> v;
        int note = -1, bend = centre;
        std::size_t i = 0;
        for (double t = fromSec; t < toSec; t += 0.001)
        {
            const auto s = static_cast<std::int64_t> (t * sr);
            for (; i < ev.size() && ev[i].time <= s; ++i)
            {
                if (ev[i].type == MidiEvent::Type::NoteOn) note = ev[i].note;
                else if (ev[i].type == MidiEvent::Type::NoteOff) note = -1;
                else if (ev[i].type == MidiEvent::Type::PitchBend) bend = ev[i].bend;
            }
            v.push_back (note < 0 ? std::nan ("") : note + (bend - centre) * range / 8192.0);
        }
        return v;
    }

    struct Summary { double mean = 0.0, rms = 0.0, lo = 1e9, hi = -1e9; bool allSounding = true; };

    /** Mean, RMS about `ref`, min and max of a pitch trace. */
    Summary summarise (const std::vector<double>& v, double ref)
    {
        Summary s;
        double sum = 0.0, sq = 0.0;
        for (double x : v)
        {
            if (std::isnan (x)) { s.allSounding = false; continue; }
            sum += x;
            sq += (x - ref) * (x - ref);
            s.lo = std::min (s.lo, x);
            s.hi = std::max (s.hi, x);
        }
        const auto n = static_cast<double> (v.size());
        s.mean = sum / n;
        s.rms = std::sqrt (sq / n);
        return s;
    }

    /** Vibrato growing over its first 200 ms to +-`cents` (wide vibrato
        at full depth from the first frame can make Note lock choose the
        neighbour note: a known limitation, see docs/research-next.md). */
    std::vector<float> buildupVoice (double seconds, double hz, double cents, double vibHz)
    {
        return contourVoice (seconds, hz, [=] (double t)
                             { return cents * std::min (1.0, t / 0.2) * std::sin (2.0 * std::numbers::pi * vibHz * t); });
    }

    bool allBendsCentred (const std::vector<AbsEvent>& ev)
    {
        for (const auto& e : ev)
            if (e.type == MidiEvent::Type::PitchBend && e.bend != centre)
                return false;
        return true;
    }

    MelodyParams holdParams (PitchFollow follow)
    {
        auto p = bendParams (follow);
        p.pitchBendMode = PitchBendMode::Hold;
        return p;
    }

    /** Jitter: random knots +-25 ct every 20-40 ms (cosine interpolated) on a
        slow +-20 ct drift: an unsteady but held note. */
    std::vector<float> jitterVoice (double seconds, double hz, std::uint64_t seed)
    {
        Rng rng (seed);
        std::vector<double> knotT { 0.0 }, knotV { 0.0 };
        while (knotT.back() < seconds + 0.1)
        {
            knotT.push_back (knotT.back() + 0.02 + 0.02 * (0.5 * (rng.bipolar() + 1.0)));
            knotV.push_back (25.0 * rng.bipolar());
        }
        return contourVoice (seconds, hz, [&] (double t)
        {
            std::size_t k = 0;
            while (knotT[k + 1] < t)
                ++k;
            const double f = (t - knotT[k]) / (knotT[k + 1] - knotT[k]);
            const double c = 0.5 - 0.5 * std::cos (std::numbers::pi * f);
            return knotV[k] + (knotV[k + 1] - knotV[k]) * c + 20.0 * std::sin (2.0 * std::numbers::pi * 0.7 * t);
        });
    }

    /** A3 with vibrato, a glide of `semis` over 150 ms, the new pitch with
        vibrato, a glide back and the first pitch again. */
    std::vector<float> glideVoice (double semis, double vibCents, double& glideEnd, double& backEnd)
    {
        constexpr double a = 0.6, g = 0.15, b = 0.7;
        glideEnd = 0.1 + a + g;
        backEnd = glideEnd + b + g;
        return contourVoice (a + g + b + g + 0.6, 220.0, [=] (double t)
        {
            const double vib = vibCents * std::sin (2.0 * std::numbers::pi * 5.5 * t);
            const double c = 100.0 * semis;
            if (t < a) return vib;
            if (t < a + g) return vib + c * (t - a) / g;
            if (t < a + g + b) return vib + c;
            if (t < a + g + b + g) return vib + c * (1.0 - (t - a - g - b) / g);
            return vib;
        });
    }
}

TEST_CASE ("PitchBend: defaults are Follow and vibrato 100 %", "[melody][bend][hold]")
{
    // (Bit-identity of the default output with the bend before these
    // settings existed was checked on every melody scenario; the gates
    // m2m_cli_gate_melody_bend / _lock_bend run the default path.)
    const MelodyParams p;
    CHECK (p.pitchBendMode == PitchBendMode::Follow);
    CHECK (p.pitchBendVibrato == 1.0f);
}

TEST_CASE ("PitchBend: Hold keeps the bend centred through vibrato", "[melody][bend][hold]")
{
    struct Case { double cents, hz; PitchFollow follow; bool buildup; };
    for (const auto& c : { Case { 50.0, 5.5, PitchFollow::Lock, false }, Case { 50.0, 7.0, PitchFollow::Lock, false },
                           Case { 50.0, 5.5, PitchFollow::Free, false }, Case { 50.0, 7.0, PitchFollow::Free, false },
                           Case { 80.0, 6.0, PitchFollow::Lock, true }, Case { 100.0, 5.5, PitchFollow::Lock, true } })
    {
        CAPTURE (c.cents, c.hz, c.follow == PitchFollow::Lock);
        const auto sig = c.buildup ? buildupVoice (2.0, 220.0, c.cents, c.hz) : voice (2.0, 220.0, c.cents, c.hz);
        const auto ev = run (sig, holdParams (c.follow));
        CHECK (noteOns (ev) == std::vector<int> { 57 });
        CHECK (allBendsCentred (ev));
        // Follow bends the same voice (the vibrato is really there).
        CHECK (bends (run (sig, bendParams (c.follow))).size() > 100);
    }

    // Vibrato growing to +-70..100 ct (Note lock, one note per tone).
    const auto sc = test::makeScenario ("wide_vibrato_buildup", sr);
    REQUIRE (sc.has_value());
    const auto ev = run (sc->audio, holdParams (PitchFollow::Lock));
    CHECK (noteOns (ev).size() == sc->notes.size());
    CHECK (allBendsCentred (ev));
}

TEST_CASE ("PitchBend: Hold keeps the bend centred through jitter and drift", "[melody][bend][hold]")
{
    for (std::uint64_t seed : { 1u, 2u, 3u })
    {
        CAPTURE (seed);
        const auto sig = jitterVoice (2.0, 220.0, seed);
        for (auto follow : { PitchFollow::Lock, PitchFollow::Free })
        {
            const auto ev = run (sig, holdParams (follow));
            CHECK (noteOns (ev) == std::vector<int> { 57 });
            CHECK (allBendsCentred (ev));
        }
        CHECK (bends (run (sig, bendParams (PitchFollow::Lock))).size() > 50); // Follow: the jitter is bent
    }
}

TEST_CASE ("PitchBend: Hold follows a deliberate glide and recentres after the glide back", "[melody][bend][hold]")
{
    for (double semis : { 1.0, 2.0, -1.5 })
        for (double vib : { 0.0, 40.0 })
        {
            CAPTURE (semis, vib);
            double glideEnd = 0.0, backEnd = 0.0;
            const auto sig = glideVoice (semis, vib, glideEnd, backEnd);
            auto p = holdParams (PitchFollow::Lock);
            p.lockLeapSemitones = 0.0f; // keep the note through the 2-semitone glide too
            p.pitchBendRange = 12;      // room for 2 semitones plus vibrato
            const auto ev = run (sig, p);
            REQUIRE (noteOns (ev) == std::vector<int> { 57 });
            CHECK (notesStartCentred (ev));

            // Before the glide: centred.
            const auto before = summarise (outputPitch (ev, p.pitchBendRange, 0.3, glideEnd - 0.15), 57.0);
            CHECK (before.lo == 57.0);
            CHECK (before.hi == 57.0);

            // At the new pitch: there by 100 ms after the glide, then in tune
            // (and the vibrato comes through at 100 %).
            const auto soon = summarise (outputPitch (ev, p.pitchBendRange, glideEnd + 0.1, glideEnd + 0.15), 57.0 + semis);
            CHECK (soon.rms < 0.25 + vib * 0.01);
            const auto held = summarise (outputPitch (ev, p.pitchBendRange, glideEnd + 0.2, backEnd - 0.2), 57.0 + semis);
            CHECK (std::abs (held.mean - (57.0 + semis)) < 0.06);
            if (vib > 0.0)
                CHECK (held.hi - held.lo > 0.6);

            // Back on the first pitch: centred again.
            const auto after = summarise (outputPitch (ev, p.pitchBendRange, backEnd + 0.3, backEnd + 0.55), 57.0);
            CHECK (after.lo == 57.0);
            CHECK (after.hi == 57.0);
        }
}

TEST_CASE ("PitchBend: vibrato amount scales the vibrato around its centre", "[melody][bend][vibrato]")
{
    struct Case { double cents, hz; bool buildup; };
    for (const auto& c : { Case { 50.0, 5.5, false }, Case { 50.0, 7.0, false }, Case { 80.0, 6.0, true },
                           Case { 100.0, 5.5, true } })
    {
        const auto sig = c.buildup ? buildupVoice (2.0, 220.0, c.cents, c.hz) : voice (2.0, 220.0, c.cents, c.hz);
        double rms[3] {};
        const float amounts[3] { 1.0f, 0.5f, 0.0f };
        for (int i = 0; i < 3; ++i)
        {
            auto p = bendParams (PitchFollow::Lock);
            p.pitchBendDeadZoneCents = 0.0f;
            p.pitchBendVibrato = amounts[i];
            const auto ev = run (sig, p);
            REQUIRE (noteOns (ev) == std::vector<int> { 57 });
            CHECK (notesStartCentred (ev));
            // From 0.6 s into the tone (vibrato found after about a period).
            const auto s = summarise (outputPitch (ev, p.pitchBendRange, 0.7, 2.0), 57.0);
            CHECK (s.allSounding);
            CHECK (std::abs (s.mean - 57.0) < 0.05);
            rms[i] = s.rms * 100.0;
            std::printf ("[bend vibrato] +/-%g ct @ %g Hz, amount %.0f %%: RMS %.1f ct, %zu bends\n", c.cents, c.hz,
                         100.0 * amounts[i], rms[i], bends (ev).size());
        }
        CAPTURE (c.cents, c.hz, rms[0], rms[1], rms[2]);
        CHECK (std::abs (rms[0] - c.cents / std::sqrt (2.0)) < 0.15 * c.cents / std::sqrt (2.0)); // 100 %: the vibrato
        CHECK (rms[1] / rms[0] > 0.42);                                                          // 50 %: half
        CHECK (rms[1] / rms[0] < 0.58);
        CHECK (rms[2] < 10.0);                                                                   // 0 %: flat
    }
}

TEST_CASE ("PitchBend: vibrato amount 0 still passes a deliberate glide", "[melody][bend][vibrato]")
{
    for (double semis : { 2.0, -1.0 })
    {
        CAPTURE (semis);
        double glideEnd = 0.0, backEnd = 0.0;
        const auto sig = glideVoice (semis, 50.0, glideEnd, backEnd);
        auto p = bendParams (PitchFollow::Lock);
        p.lockLeapSemitones = 0.0f;
        p.pitchBendRange = 12;
        p.pitchBendVibrato = 0.0f;
        const auto ev = run (sig, p);
        REQUIRE (noteOns (ev) == std::vector<int> { 57 });
        const auto vibrato = summarise (outputPitch (ev, p.pitchBendRange, 0.5, glideEnd - 0.15), 57.0);
        CHECK (vibrato.rms < 0.1);
        const auto soon = summarise (outputPitch (ev, p.pitchBendRange, glideEnd, glideEnd + 0.05), 57.0 + semis);
        CHECK (soon.rms < 0.6); // the glide comes through as it happens (here: still partly the vibrato part)
        const auto held = summarise (outputPitch (ev, p.pitchBendRange, glideEnd + 0.3, backEnd - 0.2), 57.0 + semis);
        CHECK (std::abs (held.mean - (57.0 + semis)) < 0.06);
        CHECK (held.rms < 0.12); // its vibrato is flattened again once found
    }
}

TEST_CASE ("PitchBend: Hold and vibrato amount: notes unchanged, block-size invariant", "[melody][bend][hold]")
{
    double glideEnd = 0.0, backEnd = 0.0;
    auto sig = glideVoice (2.0, 60.0, glideEnd, backEnd);
    const auto more = jitterVoice (1.0, 262.0, 9);
    sig.insert (sig.end(), more.begin(), more.end());

    for (auto follow : { PitchFollow::Free, PitchFollow::Lock })
        for (auto mode : { PitchBendMode::Follow, PitchBendMode::Hold })
            for (float vib : { 0.0f, 0.5f })
            {
                CAPTURE (follow == PitchFollow::Lock, mode == PitchBendMode::Hold, vib);
                auto p = bendParams (follow);
                p.pitchBendMode = mode;
                p.pitchBendVibrato = vib;
                const auto reference = run (sig, p, 128);
                CHECK (monophonicInvariantsHold (reference));
                CHECK (notesStartCentred (reference));
                for (int block : { 1, 441, 4096 })
                    CHECK (run (sig, p, block) == reference);

                auto off = p;
                off.pitchBendEnabled = false;
                auto withoutBends = reference;
                std::erase_if (withoutBends, [] (const AbsEvent& e) { return e.type == MidiEvent::Type::PitchBend; });
                CHECK (run (sig, off) == withoutBends);
            }
}
