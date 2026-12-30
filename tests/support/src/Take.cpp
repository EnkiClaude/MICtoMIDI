#include "m2m/test/Take.h"

#include "m2m/beatbox/BeatboxEngine.h"
#include "m2m/melody/MelodyEngine.h"
#include "m2m/test/Json.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <tuple>

namespace fs = std::filesystem;

namespace m2m::test
{

namespace
{
    std::int64_t toInt64 (const Json& j, const std::string& key, std::int64_t fallback = 0)
    {
        const auto* v = j.find (key);
        return (v != nullptr && v->isNumber()) ? static_cast<std::int64_t> (v->asNumber()) : fallback;
    }

    std::string describe (const TimedEvent& e, double sr)
    {
        char buf[96];
        if (e.event.type == MidiEvent::Type::PitchBend)
        {
            std::snprintf (buf, sizeof (buf), "%9.4f s (sample %lld) bend %5d (%+5d) ch %d",
                           sr > 0.0 ? static_cast<double> (e.samplePos) / sr : 0.0,
                           static_cast<long long> (e.samplePos), e.event.bend,
                           e.event.bend - MidiEvent::bendCentre, e.event.channel);
            return buf;
        }
        std::snprintf (buf, sizeof (buf), "%9.4f s (sample %lld) %-3s %-4s (%3d) vel %3d ch %d",
                       sr > 0.0 ? static_cast<double> (e.samplePos) / sr : 0.0,
                       static_cast<long long> (e.samplePos),
                       e.event.type == MidiEvent::Type::NoteOn ? "on" : "off", noteName (e.event.note).c_str(),
                       e.event.note, e.event.velocity, e.event.channel);
        return buf;
    }

    auto sortKey (const TimedEvent& e)
    {
        return std::make_tuple (e.samplePos, static_cast<int> (e.event.type), e.event.channel, e.event.note,
                                e.event.velocity, e.event.bend);
    }
}

bool readTakeInfo (const std::string& folder, TakeInfo& out, std::string& error)
{
    out = {};
    out.folder = folder;
    Json j;
    const auto path = (fs::path (folder) / "take.json").string();
    if (! readJsonFile (path, j, error))
        return false;
    if (! j.isObject() || j.getString ("format") != "mictomidi-take")
    {
        error = path + ": not a MICtoMIDI take.json (\"format\" must be \"mictomidi-take\")";
        return false;
    }

    out.mode = j.getString ("mode", "melody");
    out.modeAtStop = j.getString ("modeAtStop", out.mode);
    out.created = j.getString ("created");
    out.notes = j.getString ("notes");
    if (const auto* app = j.find ("app"); app != nullptr && app->isObject())
    {
        out.appVersion = app->getString ("version");
        out.pluginFormat = app->getString ("pluginFormat");
    }
    out.sampleRate = j.getNumber ("sampleRate");
    out.blockSize = static_cast<int> (j.getNumber ("blockSize", 256));
    out.latencySamples = static_cast<int> (j.getNumber ("latencySamples"));
    out.numSamples = toInt64 (j, "numSamples");
    out.droppedSamples = toInt64 (j, "droppedSamples");
    out.droppedEvents = static_cast<int> (j.getNumber ("droppedEvents"));
    out.calibration = j.getString ("calibration");
    if (out.sampleRate <= 0.0)
    {
        error = path + ": missing \"sampleRate\"";
        return false;
    }
    if (out.blockSize <= 0)
        out.blockSize = 256;

    const auto* p = j.find ("parameters");
    if (p == nullptr || ! p->isObject())
    {
        error = path + ": missing \"parameters\"";
        return false;
    }
    for (const auto& key : p->keys())
    {
        const auto* v = p->find (key);
        if (v == nullptr || ! v->isNumber() || ! params::setParam (out.values, key, static_cast<float> (v->asNumber())))
            out.unknownParams.push_back (key);
    }
    for (const auto& id : params::pluginParamIds())
        if (p->find (id) == nullptr)
            out.missingParams.push_back (id);

    if (const auto* changes = j.find ("paramChanges"); changes != nullptr && changes->isArray())
        for (const auto& c : changes->items())
            out.paramChanges.push_back ({ toInt64 (c, "sample"), c.getString ("id"),
                                          static_cast<float> (c.getNumber ("value")) });
    std::stable_sort (out.paramChanges.begin(), out.paramChanges.end(),
                      [] (const TakeParamChange& a, const TakeParamChange& b) { return a.sample < b.sample; });

    if (const auto* fl = j.find ("flushes"); fl != nullptr && fl->isArray())
        for (const auto& f : fl->items())
            out.flushes.push_back (static_cast<std::int64_t> (f.asNumber()));
    std::sort (out.flushes.begin(), out.flushes.end());
    return true;
}

bool readTakeEventsCsv (const std::string& path, std::vector<TimedEvent>& out, std::string& error)
{
    out.clear();
    std::string text;
    if (! readTextFile (path, text, error))
        return false;
    std::istringstream in (text);
    std::string line;
    int lineNo = 0;
    while (std::getline (in, line))
    {
        ++lineNo;
        if (! line.empty() && line.back() == '\r')
            line.pop_back();
        if (lineNo == 1 || line.empty())
            continue; // header
        long long pos = 0;
        char type[8] = {};
        int ch = 0, note = 0, vel = 0;
        if (std::sscanf (line.c_str(), "%lld,%7[a-z],%d,%d,%d", &pos, type, &ch, &note, &vel) != 5)
        {
            error = path + ":" + std::to_string (lineNo) + ": bad line '" + line + "'";
            return false;
        }
        TimedEvent e;
        e.samplePos = pos;
        const std::string t (type);
        if (t == "bend")
        {
            // Pitch bend rows: note 0, the 14-bit value in the last column.
            e.event = MidiEvent::pitchBend (ch, vel, 0);
        }
        else if (t == "on" || t == "off")
        {
            e.event.type = t == "on" ? MidiEvent::Type::NoteOn : MidiEvent::Type::NoteOff;
            e.event.channel = static_cast<std::uint8_t> (ch);
            e.event.note = static_cast<std::uint8_t> (note);
            e.event.velocity = static_cast<std::uint8_t> (vel);
        }
        else
        {
            error = path + ":" + std::to_string (lineNo) + ": unknown event type '" + t + "'";
            return false;
        }
        out.push_back (e);
    }
    return true;
}

//==============================================================================
TakeReplay replayTake (const TakeInfo& take, const std::vector<float>& audio, int blockSize)
{
    TakeReplay r;
    const int block = blockSize > 0 ? blockSize : take.blockSize;
    const double sr = take.sampleRate;

    auto values = take.values;
    MelodyEngine melody;
    BeatboxEngine beatbox;
    melody.setParams (params::toMelodyParams (values));
    beatbox.setParams (params::toBeatboxParams (values));
    if (! take.calibration.empty() && ! beatbox.setCalibrationString (take.calibration))
        r.warnings.push_back ("the take's beatbox calibration does not parse; replaying without it");
    melody.prepare (sr, block);
    beatbox.prepare (sr, block);
    melody.reset();
    beatbox.reset();

    auto mode = params::modeOf (values);
    const auto engineFor = [&] (params::Mode m) -> IEngine&
    {
        if (m == params::Mode::Beatbox)
            return beatbox;
        return melody;
    };
    r.latencySamples = engineFor (mode).latencySamples();

    MidiEventBuffer buf;
    buf.reserve (1024);
    const auto collect = [&] (std::int64_t base)
    {
        for (const auto& e : buf)
        {
            TimedEvent te;
            te.samplePos = base + e.sampleOffset;
            te.event = e;
            te.event.sampleOffset = 0;
            r.events.push_back (te);
        }
        buf.clear();
    };

    std::size_t ci = 0, fi = 0;
    const auto applyAt = [&] (std::int64_t pos)
    {
        // Bypass flushes come before the parameter changes of the next
        // processed block at the same position (the plugin's order).
        while (fi < take.flushes.size() && take.flushes[fi] <= pos)
        {
            engineFor (mode).flush (buf, 0);
            collect (pos);
            ++fi;
        }
        bool changed = false;
        while (ci < take.paramChanges.size() && take.paramChanges[ci].sample <= pos)
        {
            const auto& c = take.paramChanges[ci++];
            if (params::setParam (values, c.id, c.value))
                changed = true;
            else
                r.warnings.push_back ("unknown parameter '" + c.id + "' in paramChanges ignored");
        }
        if (! changed)
            return;
        melody.setParams (params::toMelodyParams (values));
        beatbox.setParams (params::toBeatboxParams (values));
        const auto wanted = params::modeOf (values);
        if (wanted != mode)
        {
            auto& old = engineFor (mode);
            old.flush (buf, 0);
            old.reset();
            collect (pos);
            mode = wanted;
            engineFor (mode).reset();
        }
    };

    const auto n = static_cast<std::int64_t> (audio.size());
    std::int64_t pos = 0;
    while (pos < n)
    {
        applyAt (pos);
        std::int64_t next = std::min (n, pos + block);
        if (ci < take.paramChanges.size())
            next = std::min (next, std::max (pos + 1, take.paramChanges[ci].sample));
        if (fi < take.flushes.size())
            next = std::min (next, std::max (pos + 1, take.flushes[fi]));

        const int len = static_cast<int> (next - pos);
        engineFor (mode).process (audio.data() + pos, len, buf);
        collect (pos);
        if (mode == params::Mode::Melody)
        {
            beatbox.process (audio.data() + pos, 0, buf); // as the plugin does (calibration hand-over)
            collect (pos);
        }
        pos = next;
    }
    applyAt (n); // changes in the block that stopped the take

    if (take.droppedSamples > 0)
        r.warnings.push_back (std::to_string (take.droppedSamples)
                              + " samples were dropped while recording (silence in take.wav): "
                                "the replay is not expected to match");
    if (take.droppedEvents > 0)
        r.warnings.push_back (std::to_string (take.droppedEvents)
                              + " take events were dropped while recording: detected MIDI / parameter changes are incomplete");
    return r;
}

std::vector<std::string> diffEvents (const std::vector<TimedEvent>& expected, const std::vector<TimedEvent>& actual,
                                     double sampleRate, std::int64_t toleranceSamples, std::size_t maxLines)
{
    auto a = expected, b = actual;
    const auto cmp = [] (const TimedEvent& x, const TimedEvent& y) { return sortKey (x) < sortKey (y); };
    std::stable_sort (a.begin(), a.end(), cmp);
    std::stable_sort (b.begin(), b.end(), cmp);

    // Greedy matching in time order: same type/channel/note/velocity and
    // |position difference| <= tolerance.
    std::vector<bool> usedB (b.size(), false);
    std::vector<std::string> out;
    std::size_t missing = 0, extra = 0, total = 0;
    std::size_t start = 0;
    for (const auto& e : a)
    {
        while (start < b.size() && usedB[start])
            ++start;
        bool found = false;
        for (std::size_t k = start; k < b.size() && b[k].samplePos <= e.samplePos + toleranceSamples; ++k)
        {
            if (usedB[k] || b[k].samplePos < e.samplePos - toleranceSamples)
                continue;
            if (b[k].event.type == e.event.type && b[k].event.channel == e.event.channel
                && b[k].event.note == e.event.note && b[k].event.velocity == e.event.velocity
                && (e.event.type != MidiEvent::Type::PitchBend || b[k].event.bend == e.event.bend))
            {
                usedB[k] = true;
                found = true;
                break;
            }
        }
        if (! found)
        {
            ++missing;
            if (total++ < maxLines)
                out.push_back ("- detected only: " + describe (e, sampleRate));
        }
    }
    for (std::size_t k = 0; k < b.size(); ++k)
        if (! usedB[k])
        {
            ++extra;
            if (total++ < maxLines)
                out.push_back ("+ replay only:   " + describe (b[k], sampleRate));
        }
    if (total > maxLines)
        out.push_back ("... " + std::to_string (total - maxLines) + " more differences");
    if (missing + extra > 0)
        out.insert (out.begin(), std::to_string (missing) + " event(s) only in the detected MIDI, "
                                     + std::to_string (extra) + " only in the replay");
    return out;
}

TruthFile truthFromDetected (const TakeInfo& take, const std::vector<TimedEvent>& detected)
{
    TruthFile t;
    t.name = fs::path (take.folder).filename().string();
    if (t.name.empty())
        t.name = fs::path (take.folder).parent_path().filename().string();
    t.sampleRate = take.sampleRate;
    t.durationSec = static_cast<double> (take.numSamples) / take.sampleRate;
    const auto notes = pairNotes (detected, take.sampleRate, take.numSamples);
    const bool drums = take.mode == "beatbox" && take.modeAtStop == "beatbox";
    for (const auto& n : notes)
        t.notes.push_back ({ n.onsetSec, drums ? n.onsetSec : n.offsetSec, n.midiNote });
    return t;
}

} // namespace m2m::test
