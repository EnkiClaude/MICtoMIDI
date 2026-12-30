// Record take: end-to-end test of the plugin's take recorder.
//
// Compiles the plugin sources (like m2m_ui_snapshot): the recorder is driven
// through the processor's own startTake()/stopTake() C++ API (what the
// "Record take" button calls); the shipping plugin has no test-only hook.
//
//   m2m_take_test <output-dir>
//
// Writes take folders under <output-dir> (synthetic audio, nothing is
// committed) and checks, for each:
//   - take.wav has exactly the samples fed during the take, equal to the
//     mono analysis input (after input gain)
//   - detected_events.csv / detected.mid hold exactly the MIDI the host got
//     during the take (positions relative to the take start)
//   - take.json fields (sample rate, block size, latency, plugin format, every
//     parameter with its value, calibration, parameter changes, notes)
//   - processBlock does not allocate while recording (counting operator new,
//     audio-calling thread only; the writer thread may allocate)
//   - "Add note" writes take.json's notes; auto-stop at the maximum length;
//     a take started without audio is discarded
// It also checks that every plugin parameter is known to the shared
// parameter mapping (core m2m/params/PluginParams.h) with the same default.
// tools/plugin-smoke-test/TakeTest.cmake then runs `m2m-cli take
// --expect-identical` on the melody, beatbox and mode-switch takes.

#include "PluginProcessor.h"
#include "Parameters.h"
#include "Signals.h"

#include <m2m/melody/Stability.h>
#include <m2m/params/PluginParams.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>

//==============================================================================
// Allocation counting on the thread that calls processBlock.
namespace
{
    thread_local bool countingHere = false;
    std::atomic<long> audioThreadAllocations { 0 };

    void* countedAlloc (std::size_t n)
    {
        if (countingHere)
            audioThreadAllocations.fetch_add (1, std::memory_order_relaxed);
        if (void* p = std::malloc (n == 0 ? 1 : n))
            return p;
        throw std::bad_alloc();
    }
}

void* operator new (std::size_t n) { return countedAlloc (n); }
void* operator new[] (std::size_t n) { return countedAlloc (n); }
void* operator new (std::size_t n, const std::nothrow_t&) noexcept
{
    try { return countedAlloc (n); } catch (...) { return nullptr; }
}
void* operator new[] (std::size_t n, const std::nothrow_t&) noexcept
{
    try { return countedAlloc (n); } catch (...) { return nullptr; }
}
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

namespace
{
constexpr double sr = 48000.0;
constexpr int preparedBlock = 480;
// Hosts may send varying block sizes up to the prepared size.
constexpr int blockPattern[] = { 480, 128, 333, 480, 64, 257 };

int failures = 0;

void check (bool ok, const juce::String& what)
{
    std::cout << (ok ? "  PASS  " : "  FAIL  ") << what << "\n";
    if (! ok)
        ++failures;
}

struct HostEvent
{
    juce::int64 pos;
    bool on;
    int channel, note, velocity; // pitch bend: note 0, velocity = the 14-bit value
    bool bend = false;
};

struct Host
{
    MicToMidiProcessor& p;
    juce::AudioBuffer<float> buffer { 4, preparedBlock };
    juce::MidiBuffer midi;
    juce::int64 pos = 0;
    size_t patternIndex = 0;
    std::vector<HostEvent> events;
    std::vector<float> fedMono; // expected analysis input of every block fed while recording
    float inputScale = 1.0f;

    explicit Host (MicToMidiProcessor& proc) : p (proc) { midi.ensureSize (32768); }

    /** Feeds the signal (sidechain left); records the host's MIDI. */
    void feed (const std::vector<float>& signal, bool bypassed = false)
    {
        for (size_t start = 0; start < signal.size();)
        {
            const int n = (int) std::min ((size_t) blockPattern[patternIndex++ % std::size (blockPattern)],
                                          signal.size() - start);
            buffer.setSize (4, n, false, false, true);
            buffer.clear();
            for (int i = 0; i < n; ++i)
                buffer.setSample (2, i, signal[start + (size_t) i]);

            midi.clear();
            countingHere = p.getTakeRecorder().isActive();
            if (bypassed)
                p.processBlockBypassed (buffer, midi);
            else
                p.processBlock (buffer, midi);
            countingHere = false;
            if (p.getTakeRecorder().isCapturing() && ! bypassed)
                for (int i = 0; i < n; ++i)
                    fedMono.push_back (signal[start + (size_t) i] * inputScale);

            for (const auto meta : midi)
            {
                const auto m = meta.getMessage();
                if (m.isNoteOnOrOff())
                    events.push_back ({ pos + meta.samplePosition, m.isNoteOn(), m.getChannel(), m.getNoteNumber(),
                                        (int) m.getVelocity() });
                else if (m.isPitchWheel())
                    events.push_back ({ pos + meta.samplePosition, false, m.getChannel(), 0, m.getPitchWheelValue(), true });
            }
            if (! bypassed)
                pos += n;
            start += (size_t) n;
        }
    }

    void silence (double seconds)
    {
        std::vector<float> s;
        m2m::smoke::silence (s, sr, seconds);
        feed (s);
    }
};

void setParam (MicToMidiProcessor& p, const char* paramId, float value)
{
    auto* param = p.getState().getParameter (paramId);
    param->setValueNotifyingHost (param->convertTo0to1 (value));
}

float rawParam (MicToMidiProcessor& p, const juce::String& paramId)
{
    return p.getState().getRawParameterValue (paramId)->load();
}

bool waitForFinished (MicToMidiProcessor& p, m2m::TakeRecorder::Result& r)
{
    for (int i = 0; i < 1000; ++i)
    {
        if (p.getTakeRecorder().popFinished (r))
            return true;
        juce::Thread::sleep (10);
    }
    return false;
}

juce::String readSamples (const juce::File& wav, std::vector<float>& out, double& rate)
{
    juce::WavAudioFormat format;
    std::unique_ptr<juce::AudioFormatReader> reader (format.createReaderFor (new juce::FileInputStream (wav), true));
    if (reader == nullptr)
        return "cannot read " + wav.getFullPathName();
    rate = reader->sampleRate;
    if (reader->numChannels != 1 || reader->bitsPerSample != 32 || ! reader->usesFloatingPointData)
        return "take.wav is not mono float32";
    juce::AudioBuffer<float> b (1, (int) reader->lengthInSamples);
    reader->read (&b, 0, (int) reader->lengthInSamples, 0, true, false);
    out.assign (b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples());
    return {};
}

/** Records one take: `before` runs ahead of the take (not recorded), then
    `during` is called with the host while recording. Checks the folder. */
juce::File recordTake (MicToMidiProcessor& p, Host& host, const juce::String& label,
                       const std::function<void (Host&)>& during, bool expectCalibration)
{
    std::cout << label << "\n";
    const auto paramsAtStart = [&p]
    {
        std::map<juce::String, float> m;
        for (auto* param : p.getParameters())
            if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (param))
                m[withId->getParameterID()] = rawParam (p, withId->getParameterID());
        return m;
    }();

    juce::String error;
    check (p.startTake (error), "startTake() " + error);
    host.fedMono.clear();
    const auto eventsBefore = host.events.size();
    const auto takeStart = host.pos;
    audioThreadAllocations.store (0);

    during (host);

    p.stopTake();
    host.silence (0.01); // the audio thread ends the take at its next block
    const auto takeEnd = takeStart + (juce::int64) host.fedMono.size();
    check (audioThreadAllocations.load() == 0,
           "no allocation in processBlock while recording (" + juce::String (audioThreadAllocations.load()) + ")");

    m2m::TakeRecorder::Result r;
    const bool finished = waitForFinished (p, r);
    check (finished && r.ok, "take written: " + r.folder.getFullPathName() + " " + r.error);
    const auto folder = r.folder;
    for (auto name : { "take.wav", "detected.mid", "detected_events.csv", "take.json", "README.txt" })
        check (folder.getChildFile (name).existsAsFile(), juce::String ("folder has ") + name);

    // --- audio -------------------------------------------------------------
    std::vector<float> wav;
    double rate = 0.0;
    const auto werr = readSamples (folder.getChildFile ("take.wav"), wav, rate);
    check (werr.isEmpty(), "take.wav readable " + werr);
    check (juce::exactlyEqual (rate, sr), "take.wav sample rate " + juce::String (rate));
    check (wav.size() == host.fedMono.size(),
           "take.wav length " + juce::String ((int) wav.size()) + " == samples fed " + juce::String ((int) host.fedMono.size()));
    bool same = wav.size() == host.fedMono.size();
    for (size_t i = 0; same && i < wav.size(); ++i)
        same = std::abs (wav[i] - host.fedMono[i]) <= 1.0e-7f;
    check (same, "take.wav samples == mono analysis input after input gain");

    // --- MIDI ----------------------------------------------------------------
    // Expected: what the host received from the first block of the take on,
    // minus the note-offs that released notes held at the take start (sent
    // before the take began; they are not part of it).
    std::set<int> heldAtStart;
    for (size_t i = 0; i < eventsBefore; ++i)
    {
        const auto& e = host.events[i];
        if (e.bend)
            continue;
        if (e.on)
            heldAtStart.insert (e.note);
        else
            heldAtStart.erase (e.note);
    }
    juce::String expected ("sample,type,channel,note,velocity\n");
    int expectedCount = 0;
    for (size_t i = eventsBefore; i < host.events.size(); ++i)
    {
        const auto& e = host.events[i];
        if (e.pos == takeStart && ! e.on && ! e.bend && heldAtStart.erase (e.note) > 0)
            continue;
        if (e.pos >= takeEnd)
            continue;
        expected << juce::String (e.pos - takeStart) << (e.bend ? ",bend," : e.on ? ",on," : ",off,") << e.channel << "," << e.note << ","
                 << e.velocity << "\n";
        ++expectedCount;
    }
    const auto csv = folder.getChildFile ("detected_events.csv").loadFileAsString();
    check (csv == expected, "detected_events.csv == the host's MIDI during the take (" + juce::String (expectedCount)
                                + " events)");
    if (csv != expected)
        std::cout << "--- expected\n" << expected << "--- got\n" << csv;

    juce::MidiFile mf;
    juce::FileInputStream midIn (folder.getChildFile ("detected.mid"));
    const bool midOk = mf.readFrom (midIn);
    int midNotes = 0;
    if (midOk)
        for (int t = 0; t < mf.getNumTracks(); ++t)
            for (const auto* ev : *mf.getTrack (t))
                midNotes += ev->message.isNoteOnOrOff() || ev->message.isPitchWheel() ? 1 : 0;
    check (midOk && midNotes == expectedCount, "detected.mid has the same " + juce::String (expectedCount)
                                                   + " note / pitch-bend events");

    // --- take.json -----------------------------------------------------------
    const auto json = juce::JSON::parse (folder.getChildFile ("take.json"));
    check (json["format"].toString() == "mictomidi-take" && (int) json["version"] == 1, "take.json format/version");
    check (juce::exactlyEqual ((double) json["sampleRate"], sr), "take.json sampleRate");
    check ((int) json["blockSize"] == preparedBlock, "take.json blockSize");
    check ((int) json["latencySamples"] > 0, "take.json latencySamples " + json["latencySamples"].toString());
    check ((juce::int64) json["numSamples"] == (juce::int64) host.fedMono.size(), "take.json numSamples");
    check ((int) json["droppedSamples"] == 0 && (int) json["droppedEvents"] == 0, "nothing dropped");
    check (json["app"]["pluginFormat"].toString().isNotEmpty() && json["app"]["version"].toString().isNotEmpty(),
           "take.json app version + plugin format (" + json["app"]["pluginFormat"].toString() + ")");
    check (json.hasProperty ("notes") && json["notes"].toString().isEmpty(), "take.json notes is empty");
    if (expectCalibration)
        check (json["calibration"].toString().isNotEmpty(), "take.json calibration");
    const auto* paramsObj = json["parameters"].getDynamicObject();
    bool allParams = paramsObj != nullptr && paramsObj->getProperties().size() == (int) paramsAtStart.size();
    for (const auto& [paramId, value] : paramsAtStart)
        allParams = allParams && paramsObj->hasProperty (paramId)
                    && juce::exactlyEqual ((float) (double) paramsObj->getProperty (paramId), value);
    check (allParams, "take.json has all " + juce::String ((int) paramsAtStart.size()) + " parameters, exact values");
    return folder;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::cerr << "usage: m2m_take_test <output-dir>\n";
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI juceInit;
    const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
    dir.deleteRecursively();
    dir.createDirectory();

    std::unique_ptr<juce::AudioProcessor> plugin (createPluginFilter());
    auto& p = dynamic_cast<MicToMidiProcessor&> (*plugin);
    auto layout = p.getBusesLayout();
    for (auto& in : layout.inputBuses)
        in = juce::AudioChannelSet::stereo();
    p.setBusesLayout (layout);
    p.prepareToPlay (sr, preparedBlock);
    p.getTakeRecorder().setTakesRoot (dir);
    check (m2m::TakeRecorder::defaultTakesRoot().getFileName() == "MICtoMIDI Takes", "default take folder name");

    // --- the shared parameter mapping knows every plugin parameter ----------
    {
        const m2m::params::PluginParamValues defaults;
        int known = 0;
        bool sameDefaults = true;
        for (auto* param : p.getParameters())
        {
            auto* withId = dynamic_cast<juce::RangedAudioParameter*> (param);
            const auto idx = m2m::params::paramIndex (withId->getParameterID().toStdString());
            if (idx < 0)
            {
                check (false, "core knows parameter " + withId->getParameterID());
                continue;
            }
            ++known;
            const float def = withId->convertFrom0to1 (withId->getDefaultValue());
            if (std::abs (def - *m2m::params::fieldAt (defaults, idx)) > 1.0e-5f)
            {
                sameDefaults = false;
                std::cout << "  default differs: " << withId->getParameterID() << " " << def << " vs "
                          << *m2m::params::fieldAt (defaults, idx) << "\n";
            }
        }
        check (known == (int) m2m::params::pluginParamIds().size() && known == p.getParameters().size(),
               "plugin parameters == core pluginParamIds() (" + juce::String (known) + ")");
        check (sameDefaults, "core PluginParamValues defaults == plugin parameter defaults");
    }

    Host host (p);
    host.inputScale = juce::Decibels::decibelsToGain (6.0f) / 4.0f; // +6 dB, 4 input channels summed
    setParam (p, m2m::params::id::inputGain, 6.0f);

    // --- melody take: a note is held when the take starts, a parameter
    //     change mid-take, and a bypassed stretch --------------------------
    {
        using namespace m2m::smoke;
        std::vector<float> pre;
        silence (pre, sr, 0.1);
        harmonicTone (pre, sr, 196.0, 0.5, 0.2f);
        host.feed (pre); // G3 still sounding when the take starts

        const auto folder = recordTake (p, host, "Melody take", [&p] (Host& h)
        {
            std::vector<float> a, b;
            harmonicTone (a, sr, 196.0, 0.3, 0.2f);
            silence (a, sr, 0.2);
            harmonicTone (a, sr, 220.0, 0.6, 0.30f);
            silence (a, sr, 0.15);
            harmonicTone (a, sr, 261.63, 0.45, 0.22f);
            harmonicTone (a, sr, 293.66, 0.4, 0.25f);
            silence (a, sr, 0.1);
            h.feed (a);
            setParam (p, m2m::params::id::melTranspose, 2.0f); // mid-take change
            setParam (p, m2m::params::id::melStability, 0.7f);
            harmonicTone (b, sr, 329.63, 0.8, 0.30f, 35.0);
            h.feed (b);
            h.feed (std::vector<float> (2048, 0.0f), true); // bypassed: flushes the held note
            std::vector<float> c;
            harmonicTone (c, sr, 246.94, 0.6, 0.2f, 15.0);
            silence (c, sr, 0.3);
            h.feed (c);
        }, false);
        const auto json = juce::JSON::parse (folder.getChildFile ("take.json"));
        check (json["mode"].toString() == "melody" && json["modeAtStop"].toString() == "melody", "melody take mode");
        bool sawTranspose = false;
        if (auto* changes = json["paramChanges"].getArray())
            for (const auto& c : *changes)
                sawTranspose |= c["id"].toString() == m2m::params::id::melTranspose && juce::exactlyEqual ((double) c["value"], 2.0);
        check (sawTranspose, "paramChanges records mel_transpose -> 2");
        check (json["flushes"].size() == 1, "bypass flush recorded");
        folder.moveFileTo (dir.getChildFile ("melody"));
        setParam (p, m2m::params::id::melTranspose, 0.0f);
        setParam (p, m2m::params::id::melStability, m2m::kStabilityDefault);
    }

    // --- pitch-bend take: Note lock + bend, a range change mid-take and a
    //     bypassed stretch (flush recentres) ---------------------------------
    {
        using namespace m2m::smoke;
        setParam (p, m2m::params::id::melFollow, 1.0f);
        setParam (p, m2m::params::id::melBendOn, 1.0f);
        const auto folder = recordTake (p, host, "Pitch-bend take", [&p] (Host& h)
        {
            std::vector<float> a, b, c;
            silence (a, sr, 0.1);
            wanderingTone (a, sr, 220.0, 0.8, 80.0);
            silence (a, sr, 0.1);
            harmonicTone (a, sr, 293.66, 0.5, 0.25f, 40.0);
            h.feed (a);
            setParam (p, m2m::params::id::melBendRange, 12.0f); // mid-take change
            harmonicTone (b, sr, 293.66, 0.3, 0.25f, 40.0);
            h.feed (b);
            h.feed (std::vector<float> (2048, 0.0f), true); // bypassed: NoteOff + centre
            wanderingTone (c, sr, 246.94, 0.6, 60.0);
            silence (c, sr, 0.4);
            h.feed (c);
        }, false);
        const auto csv = folder.getChildFile ("detected_events.csv").loadFileAsString();
        int bendRows = 0;
        for (const auto& line : juce::StringArray::fromLines (csv))
            bendRows += line.contains (",bend,") ? 1 : 0;
        check (bendRows > 20, "pitch-bend take: detected_events.csv has bend rows (" + juce::String (bendRows) + ")");
        folder.moveFileTo (dir.getChildFile ("bend"));
        setParam (p, m2m::params::id::melBendRange, 2.0f);
        setParam (p, m2m::params::id::melBendOn, 0.0f);
        setParam (p, m2m::params::id::melFollow, 0.0f);
    }

    // --- beatbox take with a calibration ----------------------------------
    {
        using namespace m2m::smoke;
        setParam (p, m2m::params::id::mode, 1.0f);
        host.silence (0.05);
        p.beginCalibration (m2m::DrumClass::Kick);
        std::vector<float> cal;
        for (int i = 0; i < 5; ++i)
        {
            silence (cal, sr, 0.2);
            kick (cal, sr, 0.5f);
        }
        host.feed (cal);
        p.endCalibration();
        host.silence (0.05);

        const auto folder = recordTake (p, host, "Beatbox take", [] (Host& h)
        {
            std::vector<float> s;
            for (int bar = 0; bar < 3; ++bar)
            {
                silence (s, sr, 0.1); kick (s, sr, 0.6f);
                silence (s, sr, 0.05); hat (s, sr);
                silence (s, sr, 0.15); snare (s, sr, 0.5f);
                silence (s, sr, 0.1); hat (s, sr, 0.05, 0.008, 0.3f);
                silence (s, sr, 0.1); hat (s, sr, 0.35, 0.065, 0.4f);
            }
            silence (s, sr, 0.2);
            h.feed (s);
        }, true);
        const auto json = juce::JSON::parse (folder.getChildFile ("take.json"));
        check (json["mode"].toString() == "beatbox", "beatbox take mode");
        folder.moveFileTo (dir.getChildFile ("beatbox"));
    }

    // --- a restored calibration is saved unchanged, before and after the
    //     audio thread has applied it (hosts often save right after loading)
    {
        const auto calibrationInState = [&p]
        {
            juce::MemoryBlock block;
            p.getStateInformation (block);
            const auto xml = juce::AudioProcessor::getXmlFromBinary (block.getData(), (int) block.getSize());
            const auto* calib = xml != nullptr ? xml->getChildByName ("Calibration") : nullptr;
            return calib != nullptr ? calib->getStringAttribute ("data") : juce::String();
        };
        const auto calibrated = p.getCalibrationString();
        juce::MemoryBlock saved;
        p.getStateInformation (saved);
        p.clearAllCalibration();
        host.silence (0.05);
        const auto cleared = p.getCalibrationString();

        p.setStateInformation (saved.getData(), (int) saved.getSize());
        const auto beforeAudio = calibrationInState();
        host.silence (0.05);
        const auto afterAudio = calibrationInState();
        check (calibrated.contains ("kick") && ! cleared.contains ("kick") && beforeAudio == calibrated
                   && afterAudio == calibrated && p.calibrationExampleCount (m2m::DrumClass::Kick) > 0,
               "restored calibration is saved unchanged before and after the audio thread applies it");
    }

    // --- mode switch during a take (beatbox -> melody) -----------------------
    {
        using namespace m2m::smoke;
        const auto folder = recordTake (p, host, "Mode-switch take", [&p] (Host& h)
        {
            std::vector<float> a, b;
            silence (a, sr, 0.1); kick (a, sr, 0.6f);
            silence (a, sr, 0.1); snare (a, sr, 0.5f);
            silence (a, sr, 0.03);
            h.feed (a); // snare note still held (gate) at the switch
            setParam (p, m2m::params::id::mode, 0.0f);
            harmonicTone (b, sr, 220.0, 0.5, 0.3f);
            silence (b, sr, 0.2);
            h.feed (b);
        }, true);
        const auto json = juce::JSON::parse (folder.getChildFile ("take.json"));
        check (json["mode"].toString() == "beatbox" && json["modeAtStop"].toString() == "melody",
               "mode-switch take: beatbox -> melody");
        folder.moveFileTo (dir.getChildFile ("modeswitch"));
    }

    // --- Add note ---------------------------------------------------------------
    {
        juce::String err;
        const auto folder = dir.getChildFile ("melody");
        const juce::String note = juce::String::fromUTF8 ("Sang C-D-E, \"D\" came out as D\xe2\x99\xaf; second line\n");
        check (m2m::TakeRecorder::writeNote (folder, note, err), "writeNote " + err);
        const auto json = juce::JSON::parse (folder.getChildFile ("take.json"));
        check (json["notes"].toString() == note, "take.json notes updated");
        check (json["parameters"].getDynamicObject() != nullptr && json["parameters"].getDynamicObject()->getProperties().size() > 40,
               "writeNote keeps the other fields");
    }

    // --- auto-stop ---------------------------------------------------------------
    {
        std::cout << "Auto-stop\n";
        p.getTakeRecorder().setMaxSeconds (0.5);
        juce::String err;
        check (p.startTake (err), "startTake " + err);
        host.silence (1.0);
        check (! p.getTakeRecorder().isCapturing(), "stopped by itself at the maximum length");
        m2m::TakeRecorder::Result r;
        check (waitForFinished (p, r) && r.ok, "auto-stopped take written");
        const auto json = juce::JSON::parse (r.folder.getChildFile ("take.json"));
        const auto n = (juce::int64) json["numSamples"];
        check (n >= (juce::int64) (0.5 * sr) && n < (juce::int64) (0.5 * sr) + preparedBlock,
               "auto-stop length " + juce::String (n) + " samples");
        r.folder.deleteRecursively();
        p.getTakeRecorder().setMaxSeconds (m2m::TakeRecorder::defaultMaxSeconds);
    }

    // --- start without audio: nothing to keep --------------------------------
    {
        std::cout << "Start/stop without audio\n";
        juce::String err;
        check (p.startTake (err), "startTake " + err);
        juce::String err2;
        check (! p.startTake (err2), "second startTake refused while active: " + err2);
        p.stopTake();
        m2m::TakeRecorder::Result r;
        const bool finished = waitForFinished (p, r);
        check (finished && ! r.ok && ! r.folder.exists(), "empty take discarded: " + r.error);
    }

    // --- prepareToPlay during a take ends and saves it -----------------------
    {
        std::cout << "prepareToPlay during a take\n";
        juce::String err;
        check (p.startTake (err), "startTake " + err);
        host.silence (0.2);
        p.prepareToPlay (sr, preparedBlock);
        m2m::TakeRecorder::Result r;
        check (waitForFinished (p, r) && r.ok, "take saved when prepareToPlay ended it");
        const auto json = juce::JSON::parse (r.folder.getChildFile ("take.json"));
        check ((juce::int64) json["numSamples"] > 0, "it has the audio");
        r.folder.deleteRecursively();
    }

    // --- the host changes the sample rate during a take: the take keeps the
    //     rate it was recorded at, the next take uses the new one ----------
    {
        std::cout << "Sample rate change during a take\n";
        juce::String err;
        check (p.startTake (err), "startTake " + err);
        host.silence (0.3);
        p.prepareToPlay (44100.0, preparedBlock);
        m2m::TakeRecorder::Result r;
        check (waitForFinished (p, r) && r.ok, "take saved when the sample rate changed");
        auto json = juce::JSON::parse (r.folder.getChildFile ("take.json"));
        const auto n = (juce::int64) json["numSamples"];
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatReader> reader (
                wav.createReaderFor (r.folder.getChildFile ("take.wav").createInputStream().release(), true));
            check (reader != nullptr && std::abs (reader->sampleRate - sr) < 0.5
                       && std::abs ((double) json["sampleRate"] - sr) < 0.5 && reader->lengthInSamples == n,
                   "it keeps the old rate (" + juce::String (sr) + " Hz) and its length");
        }
        r.folder.deleteRecursively();

        check (p.startTake (err), "startTake at 44.1 kHz " + err);
        host.silence (0.2);
        p.stopTake();
        host.silence (0.05);
        check (waitForFinished (p, r) && r.ok, "take at the new rate saved");
        json = juce::JSON::parse (r.folder.getChildFile ("take.json"));
        check (std::abs ((double) json["sampleRate"] - 44100.0) < 0.5, "it is marked 44100 Hz");
        r.folder.deleteRecursively();
        p.prepareToPlay (sr, preparedBlock);
    }

    // --- the take folder cannot be created: an error, no crash, nothing left
    {
        std::cout << "Unwritable take folder\n";
        auto& rec = p.getTakeRecorder();
        const auto blocker = dir.getChildFile ("not-a-folder");
        blocker.replaceWithText ("a file where the Music folder should be");
        const juce::File roots[] = {
            blocker.getChildFile ("MICtoMIDI Takes"),                           // parent is a file
            dir.getChildFile (juce::String::repeatedString ("very-long-name-", 400)), // path too long
        };
        for (const auto& root : roots)
        {
            rec.setTakesRoot (root);
            juce::String err;
            const bool started = p.startTake (err);
            check (! started && err.isNotEmpty() && ! rec.isActive(),
                   "startTake refused with a message: " + err.substring (0, 60));
            host.silence (0.05);
        }
        rec.setTakesRoot (dir);
        juce::String err;
        check (p.startTake (err), "a take works again afterwards " + err);
        host.silence (0.1);
        p.stopTake();
        host.silence (0.05);
        m2m::TakeRecorder::Result r;
        check (waitForFinished (p, r) && r.ok, "and is saved");
        r.folder.deleteRecursively();
        blocker.deleteFile();
    }

    // --- disk full while recording (optional: needs a small file system,
    //     e.g. a 256 KB tmpfs; path in M2M_TAKE_TEST_SMALL_DIR) -------------
    if (const auto small = juce::SystemStats::getEnvironmentVariable ("M2M_TAKE_TEST_SMALL_DIR", {}); small.isNotEmpty())
    {
        std::cout << "Disk full during a take (" << small << ")\n";
        auto& rec = p.getTakeRecorder();
        rec.setTakesRoot (juce::File (small).getChildFile ("MICtoMIDI Takes"));
        juce::String err;
        check (p.startTake (err), "startTake " + err);
        host.silence (3.0); // 3 s of float audio: 576 KB
        p.stopTake();
        host.silence (0.05);
        m2m::TakeRecorder::Result r;
        const bool finished = waitForFinished (p, r);
        check (finished && ! r.ok && r.error.contains ("disk") && ! r.folder.exists(),
               "reported as an error, incomplete take removed: " + r.error);
        rec.setTakesRoot (dir);
    }

    p.releaseResources();
    plugin.reset();
    std::cout << (failures == 0 ? "ALL PASSED" : juce::String (failures) + " FAILED") << "\n";
    return failures == 0 ? 0 : 1;
}
