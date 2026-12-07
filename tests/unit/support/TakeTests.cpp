// JUCE-free parts of the take replay (tests/support Take.h). The full path
// (plugin recorder -> take folder -> m2m-cli take) is the ctest
// m2m_take_record_and_replay.

#include "m2m/test/Take.h"

#include <catch2/catch_test_macros.hpp>

using namespace m2m;
using namespace m2m::test;

namespace
{
    TimedEvent ev (std::int64_t pos, bool on, int note, int vel = 100, int ch = 1)
    {
        TimedEvent e;
        e.samplePos = pos;
        e.event.type = on ? MidiEvent::Type::NoteOn : MidiEvent::Type::NoteOff;
        e.event.note = static_cast<std::uint8_t> (note);
        e.event.velocity = static_cast<std::uint8_t> (on ? vel : 0);
        e.event.channel = static_cast<std::uint8_t> (ch);
        e.event.sampleOffset = 0;
        return e;
    }
}

TEST_CASE ("diffEvents: identical, order within a sample, tolerance", "[take]")
{
    const std::vector<TimedEvent> a { ev (100, true, 60), ev (500, false, 60), ev (500, true, 62), ev (900, false, 62) };
    REQUIRE (diffEvents (a, a, 48000.0, 0).empty());

    auto swapped = a;
    std::swap (swapped[1], swapped[2]); // same sample, other order
    REQUIRE (diffEvents (a, swapped, 48000.0, 0).empty());

    auto shifted = a;
    shifted[0].samplePos += 3;
    REQUIRE_FALSE (diffEvents (a, shifted, 48000.0, 0).empty());
    REQUIRE (diffEvents (a, shifted, 48000.0, 3).empty());

    auto other = a;
    other[2].event.note = 63;
    const auto d = diffEvents (a, other, 48000.0, 0);
    REQUIRE (d.size() == 3); // summary + one missing + one extra
}

TEST_CASE ("replayTake: a silent take gives no events; truth from detected", "[take]")
{
    TakeInfo t;
    t.folder = "/tmp/x/2026-01-01_00-00-00_beatbox";
    t.mode = t.modeAtStop = "beatbox";
    t.sampleRate = 48000.0;
    t.blockSize = 128;
    t.numSamples = 48000;
    t.values.mode = 1.0f;
    const std::vector<float> silence (48000, 0.0f);
    const auto r = replayTake (t, silence);
    REQUIRE (r.events.empty());
    REQUIRE (r.warnings.empty());
    REQUIRE (r.latencySamples > 0);

    const auto truth = truthFromDetected (t, { ev (4800, true, 36, 100, 10), ev (7680, false, 36, 0, 10) });
    REQUIRE (truth.name == "2026-01-01_00-00-00_beatbox");
    REQUIRE (truth.notes.size() == 1);
    REQUIRE (truth.notes[0].midiNote == 36);
    REQUIRE (truth.notes[0].offsetSec == truth.notes[0].onsetSec); // drum hit
}
