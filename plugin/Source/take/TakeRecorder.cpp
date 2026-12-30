#include "TakeRecorder.h"

#include <algorithm>
#include <cmath>

namespace m2m
{

namespace
{
    constexpr int midiPpq = 960;      // detected.mid: 120 bpm, 960 ppq (like m2m-cli's --out)
    constexpr double midiBpm = 120.0;

    juce::var number (double v) { return juce::var (v); }

    juce::String readmeText()
    {
        return "MICtoMIDI take\n"
               "==============\n"
               "\n"
               "Describe what you sang and what went wrong in take.json -> notes,\n"
               "then zip this folder and send it.\n"
               "\n"
               "(Or use \"Add note...\" in MICtoMIDI right after recording.)\n"
               "\n"
               "Files:\n"
               "  take.wav             what MICtoMIDI heard (after input gain), mono\n"
               "  detected.mid         the MIDI notes MICtoMIDI sent during the take\n"
               "  detected_events.csv  the same events with exact sample positions\n"
               "  take.json            settings, sample rate, latency and your notes\n";
    }
}

TakeRecorder::TakeRecorder() : juce::Thread ("MICtoMIDI take writer")
{
    takesRoot = defaultTakesRoot();
}

TakeRecorder::~TakeRecorder()
{
    release();
}

juce::File TakeRecorder::defaultTakesRoot()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("MICtoMIDI Takes");
}

void TakeRecorder::setTakesRoot (const juce::File& dir) { takesRoot = dir; }
juce::File TakeRecorder::getTakesRoot() const           { return takesRoot; }

//==============================================================================
void TakeRecorder::prepare (double sr, int block)
{
    endFromNonAudioThread();

    sampleRate = sr > 0.0 ? sr : 48000.0;
    blockSize = juce::jmax (1, block);

    // ~4 s of audio (at least 16 blocks): the writer thread may stall that
    // long before anything is dropped.
    const int wanted = juce::jmax ((int) (4.0 * sampleRate), 16 * blockSize);
    const int capacity = juce::nextPowerOfTwo (wanted) + 1; // AbstractFifo holds capacity - 1
    if ((int) audioRing.size() != capacity)
    {
        audioRing.assign ((size_t) capacity, 0.0f);
        audioFifo.setTotalSize (capacity);
    }
    audioFifo.reset();
    writeScratch.assign (4096, 0.0f);
}

void TakeRecorder::release()
{
    endFromNonAudioThread();
}

void TakeRecorder::endFromNonAudioThread()
{
    // The audio callback is not running here, so this thread may act as the
    // producer.
    if (audioCapturing)
    {
        end();
    }
    else
    {
        int s = startRequested;
        if (state.compare_exchange_strong (s, finishing))
            pushEvent ({ Event::Type::stop, 0 });
    }

    if (isThreadRunning())
    {
        waitForThreadToExit (20000);
        stopThread (2000);
    }
}

//==============================================================================
bool TakeRecorder::start (const Metadata& m, juce::String& error)
{
    if (state.load() != idle)
    {
        error = "A take is already being recorded or saved.";
        return false;
    }
    if (audioRing.empty())
    {
        error = "Audio is not running.";
        return false;
    }
    if (isThreadRunning())
        stopThread (5000); // previous writer is just exiting

    meta = m;
    maxSamples = (std::int64_t) std::llround (maxSecondsSetting * sampleRate);
    created = juce::Time::getCurrentTime();
    const auto base = created.formatted ("%Y-%m-%d_%H-%M-%S") + "_" + (m.modeAtStart.isEmpty() ? "take" : m.modeAtStart);

    if (! takesRoot.createDirectory())
    {
        error = "Cannot create " + takesRoot.getFullPathName();
        return false;
    }
    folder = takesRoot.getChildFile (base);
    for (int i = 2; folder.exists(); ++i)
        folder = takesRoot.getChildFile (base + "-" + juce::String (i));
    if (! folder.createDirectory())
    {
        error = "Cannot create " + folder.getFullPathName();
        return false;
    }

    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (folder.getChildFile ("take.wav"));
    if (! static_cast<juce::FileOutputStream*> (stream.get())->openedOk())
    {
        error = "Cannot write " + folder.getChildFile ("take.wav").getFullPathName();
        folder.deleteRecursively();
        return false;
    }
    juce::WavAudioFormat wav;
    wavWriter = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                 .withSampleRate (sampleRate)
                                                 .withNumChannels (1)
                                                 .withBitsPerSample (32)
                                                 .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (wavWriter == nullptr)
    {
        error = "Cannot create a WAV writer";
        folder.deleteRecursively();
        return false;
    }

    // Writer-thread state (the thread is not running yet).
    midi.clear();
    paramChanges.clear();
    flushes.clear();
    gaps.clear();
    midi.reserve (4096);
    written = 0;
    wavWriteFailed = false;
    stopPos = -1;
    droppedSamples.store (0);
    droppedEvents.store (0);
    elapsedAtomic.store (0);
    audioFifo.reset();
    Event dummy;
    while (events.pop (dummy)) {}

    state.store (startRequested);
    startThread (juce::Thread::Priority::normal);
    return true;
}

void TakeRecorder::stop()
{
    int s = recording;
    if (state.compare_exchange_strong (s, stopRequested))
        return;

    // Audio never picked the take up (no audio running): end it here.
    s = startRequested;
    if (state.compare_exchange_strong (s, finishing))
        pushEvent ({ Event::Type::stop, 0 });
}

double TakeRecorder::elapsedSeconds() const noexcept
{
    return (double) elapsedAtomic.load (std::memory_order_relaxed) / sampleRate;
}

bool TakeRecorder::popFinished (Result& r)
{
    const juce::ScopedLock sl (resultLock);
    if (! hasFinished)
        return false;
    r = finished;
    hasFinished = false;
    return true;
}

//==============================================================================
TakeRecorder::Control TakeRecorder::pollControl() noexcept
{
    if (! audioCapturing)
    {
        int s = startRequested;
        return state.compare_exchange_strong (s, recording) ? Control::start : Control::none;
    }
    if (state.load (std::memory_order_acquire) == stopRequested || takePos >= maxSamples)
        return Control::stop;
    return Control::none;
}

void TakeRecorder::begin (const params::PluginParamValues& values, int latencySamples) noexcept
{
    startInfo.values = values;
    startInfo.latencySamples = latencySamples;
    takePos = 0;
    blockStart = 0;
    lastFlushPos = -1;
    audioCapturing = true;
    capturingAtomic.store (true, std::memory_order_relaxed);
    pushEvent ({ Event::Type::start, 0 }); // publishes startInfo (release)
}

void TakeRecorder::end() noexcept
{
    if (! audioCapturing)
        return;
    audioCapturing = false;
    capturingAtomic.store (false, std::memory_order_relaxed);
    pushEvent ({ Event::Type::stop, takePos });
    state.store (finishing);
}

void TakeRecorder::pushEvent (const Event& e) noexcept
{
    if (! events.push (e))
        droppedEvents.fetch_add (1, std::memory_order_relaxed);
}

void TakeRecorder::pushAudio (const float* mono, int numSamples) noexcept
{
    if (! audioCapturing || numSamples <= 0)
        return;

    int start1, size1, start2, size2;
    audioFifo.prepareToWrite (numSamples, start1, size1, start2, size2);
    if (size1 > 0)
        std::copy (mono, mono + size1, audioRing.data() + start1);
    if (size2 > 0)
        std::copy (mono + size1, mono + size1 + size2, audioRing.data() + start2);
    const int stored = size1 + size2;
    audioFifo.finishedWrite (stored);

    if (stored < numSamples)
    {
        // Writer too slow: drop the rest, keep the timeline (silence in the WAV).
        Event g { Event::Type::gap, takePos + stored };
        g.count = numSamples - stored;
        pushEvent (g);
        droppedSamples.fetch_add (numSamples - stored, std::memory_order_relaxed);
    }
    takePos += numSamples;
    elapsedAtomic.store (takePos, std::memory_order_relaxed);
}

void TakeRecorder::pushMidi (const MidiEvent& e, int offsetInBlock) noexcept
{
    if (! audioCapturing)
        return;
    Event ev { Event::Type::midi, blockStart + offsetInBlock };
    ev.midi = e;
    ev.midi.sampleOffset = 0;
    pushEvent (ev);
}

void TakeRecorder::pushParam (int paramIndex, float value) noexcept
{
    if (! audioCapturing)
        return;
    Event ev { Event::Type::param, takePos };
    ev.paramIndex = paramIndex;
    ev.value = value;
    pushEvent (ev);
}

void TakeRecorder::pushFlush() noexcept
{
    // Consecutive bypassed blocks: one flush (the rest release nothing).
    if (audioCapturing && takePos != lastFlushPos)
    {
        lastFlushPos = takePos;
        pushEvent ({ Event::Type::flush, takePos });
    }
}

//==============================================================================
void TakeRecorder::writeToWav (const float* samples, int n)
{
    // After a failed write (disk full, drive removed) the rest is drained
    // but not written; finalise() reports the take as failed.
    if (wavWriteFailed)
        return;
    const float* ch[] = { samples };
    if (! wavWriter->writeFromFloatArrays (ch, 1, n))
        wavWriteFailed = true;
}

void TakeRecorder::writeAudioUpTo (int available)
{
    int remaining = available;
    for (;;)
    {
        while (! gaps.empty() && gaps.front().first <= written)
        {
            auto count = gaps.front().second;
            std::fill (writeScratch.begin(), writeScratch.end(), 0.0f);
            while (count > 0)
            {
                const int n = (int) std::min<std::int64_t> (count, (std::int64_t) writeScratch.size());
                const float* ch[] = { writeScratch.data() };
                writeToWav (ch[0], n);
                count -= n;
                written += n;
            }
            gaps.erase (gaps.begin());
        }
        if (remaining <= 0)
            return;

        int n = remaining;
        if (! gaps.empty())
            n = (int) std::min<std::int64_t> (n, gaps.front().first - written);

        int start1, size1, start2, size2;
        audioFifo.prepareToRead (n, start1, size1, start2, size2);
        if (size1 > 0)
            writeToWav (audioRing.data() + start1, size1);
        if (size2 > 0)
            writeToWav (audioRing.data() + start2, size2);
        audioFifo.finishedRead (size1 + size2);
        written += size1 + size2;
        remaining -= size1 + size2;
        if (size1 + size2 == 0)
            return;
    }
}

void TakeRecorder::run()
{
    bool sawStart = false;
    for (;;)
    {
        // Audio first, then events: any gap before the audio read here was
        // pushed (as an event) before that audio, so it is seen in time.
        const int available = audioFifo.getNumReady();

        Event e;
        while (events.pop (e))
        {
            switch (e.type)
            {
                case Event::Type::start: sawStart = true; writerStart = startInfo; break;
                case Event::Type::stop:  stopPos = e.pos; break;
                case Event::Type::midi:  midi.push_back ({ e.pos, e.midi }); break;
                case Event::Type::param: paramChanges.push_back ({ e.pos, e.paramIndex, e.value }); break;
                case Event::Type::flush: flushes.push_back (e.pos); break;
                case Event::Type::gap:   gaps.emplace_back (e.pos, e.count); break;
            }
        }

        if (wavWriter != nullptr)
            writeAudioUpTo (available);

        if (stopPos >= 0 && (written >= stopPos || ! sawStart))
            break;
        if (threadShouldExit())
            break;
        wait (20);
    }
    finalise (sawStart);
}

void TakeRecorder::finalise (bool sawStart)
{
    Result r;
    r.folder = folder;

    if (! sawStart)
    {
        wavWriter.reset();
        folder.deleteRecursively();
        r.ok = false;
        r.error = "Nothing was recorded (audio is not running).";
    }
    else
    {
        if (stopPos < 0) // forced end: keep what arrived
            stopPos = written;
        wavWriter.reset(); // closes take.wav (writes the header)
        juce::String err;
        if (wavWriteFailed)
        {
            // An incomplete take cannot be replayed; free the space it uses.
            folder.deleteRecursively();
            r.ok = false;
            r.error = "Could not save the take: the disk is full or cannot be written ("
                      + folder.getParentDirectory().getFullPathName() + ").";
        }
        else
        {
            r.ok = writeFiles (err);
            r.error = err;
        }
    }

    {
        const juce::ScopedLock sl (resultLock);
        finished = r;
        hasFinished = true;
    }
    capturingAtomic.store (false);
    state.store (idle);
}

bool TakeRecorder::writeFiles (juce::String& error)
{
    const auto& ids = params::pluginParamIds();

    // --- detected.mid --------------------------------------------------------
    {
        juce::MidiMessageSequence seq;
        auto tempo = juce::MidiMessage::tempoMetaEvent ((int) std::lround (60.0e6 / midiBpm));
        tempo.setTimeStamp (0.0);
        seq.addEvent (tempo);
        const double ticksPerSample = midiPpq * midiBpm / 60.0 / sampleRate;
        for (const auto& m : midi)
        {
            auto msg = m.e.type == MidiEvent::Type::NoteOn  ? juce::MidiMessage::noteOn (m.e.channel, m.e.note, (juce::uint8) m.e.velocity)
                     : m.e.type == MidiEvent::Type::NoteOff ? juce::MidiMessage::noteOff (m.e.channel, m.e.note, (juce::uint8) m.e.velocity)
                                                            : juce::MidiMessage::pitchWheel (m.e.channel, m.e.bend);
            msg.setTimeStamp ((double) std::llround ((double) m.pos * ticksPerSample));
            seq.addEvent (msg);
        }
        seq.sort(); // stable: simultaneous events keep their order
        juce::MidiFile file;
        file.setTicksPerQuarterNote (midiPpq);
        file.addTrack (seq);
        juce::FileOutputStream out (folder.getChildFile ("detected.mid"));
        if (! out.openedOk() || ! (out.truncate().wasOk() && file.writeTo (out)))
        {
            error = "Cannot write detected.mid";
            return false;
        }
    }

    // --- detected_events.csv (exact sample positions) ------------------------
    {
        // Pitch bend rows: type "bend", note 0, the 14-bit value (8192 =
        // centre) in the last column.
        juce::String csv ("sample,type,channel,note,velocity\n");
        for (const auto& m : midi)
        {
            const bool bend = m.e.type == MidiEvent::Type::PitchBend;
            csv << juce::String (m.pos) << (bend ? ",bend," : m.e.type == MidiEvent::Type::NoteOn ? ",on," : ",off,")
                << (int) m.e.channel << "," << (int) m.e.note << "," << (bend ? (int) m.e.bend : (int) m.e.velocity) << "\n";
        }
        if (! folder.getChildFile ("detected_events.csv").replaceWithText (csv, false, false, "\n"))
        {
            error = "Cannot write detected_events.csv";
            return false;
        }
    }

    // --- take.json -----------------------------------------------------------
    {
        auto values = writerStart.values;
        auto* root = new juce::DynamicObject();
        juce::var rootVar (root);
        root->setProperty ("format", "mictomidi-take");
        root->setProperty ("version", 1);
        root->setProperty ("notes", "");

        auto* app = new juce::DynamicObject();
        app->setProperty ("name", meta.appName);
        app->setProperty ("version", meta.appVersion);
        app->setProperty ("pluginFormat", meta.pluginFormat);
        root->setProperty ("app", juce::var (app));

        root->setProperty ("created", created.toISO8601 (true));
        root->setProperty ("mode", params::modeName (params::modeOf (values)));
        root->setProperty ("sampleRate", number (sampleRate));
        root->setProperty ("blockSize", blockSize);
        root->setProperty ("latencySamples", writerStart.latencySamples);
        root->setProperty ("numSamples", (juce::int64) stopPos);
        root->setProperty ("durationSec", number ((double) stopPos / sampleRate));
        root->setProperty ("droppedSamples", (juce::int64) droppedSamples.load());
        root->setProperty ("droppedEvents", droppedEvents.load());
        root->setProperty ("midiEvents", (int) midi.size());

        auto* audio = new juce::DynamicObject();
        audio->setProperty ("file", "take.wav");
        audio->setProperty ("format", "wav float32 mono");
        audio->setProperty ("source", "mono analysis input after input gain (what the engine analysed)");
        root->setProperty ("audio", juce::var (audio));

        auto* midiInfo = new juce::DynamicObject();
        midiInfo->setProperty ("file", "detected.mid");
        midiInfo->setProperty ("events", "detected_events.csv");
        midiInfo->setProperty ("ppq", midiPpq);
        midiInfo->setProperty ("bpm", number (midiBpm));
        root->setProperty ("midi", juce::var (midiInfo));

        auto* paramsObj = new juce::DynamicObject();
        for (int i = 0; i < (int) ids.size(); ++i)
            paramsObj->setProperty (juce::Identifier (juce::String (ids[(size_t) i])),
                                    number ((double) *params::fieldAt (values, i)));
        root->setProperty ("parameters", juce::var (paramsObj));
        root->setProperty ("calibration", meta.calibration);

        juce::Array<juce::var> changes;
        for (const auto& c : paramChanges)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("sample", (juce::int64) c.pos);
            o->setProperty ("timeSec", number ((double) c.pos / sampleRate));
            o->setProperty ("id", juce::String (ids[(size_t) c.index]));
            o->setProperty ("value", number ((double) c.value));
            changes.add (juce::var (o));
            *params::fieldAt (values, c.index) = c.value;
        }
        root->setProperty ("paramChanges", changes);

        juce::Array<juce::var> flushList;
        for (auto f : flushes)
            flushList.add ((juce::int64) f);
        root->setProperty ("flushes", flushList);
        root->setProperty ("modeAtStop", params::modeName (params::modeOf (values)));

        const auto text = juce::JSON::toString (rootVar, juce::JSON::FormatOptions{}.withSpacing (juce::JSON::Spacing::multiLine)
                                                                                    .withMaxDecimalPlaces (12));
        if (! folder.getChildFile ("take.json").replaceWithText (text + "\n", false, false, "\n"))
        {
            error = "Cannot write take.json";
            return false;
        }
    }

    if (! folder.getChildFile ("README.txt").replaceWithText (readmeText(), false, false, "\n"))
    {
        error = "Cannot write README.txt";
        return false;
    }
    return true;
}

bool TakeRecorder::writeNote (const juce::File& takeFolder, const juce::String& note, juce::String& error)
{
    const auto file = takeFolder.getChildFile ("take.json");
    auto json = juce::JSON::parse (file);
    auto* obj = json.getDynamicObject();
    if (obj == nullptr)
    {
        error = "Cannot read " + file.getFullPathName();
        return false;
    }
    obj->setProperty ("notes", note);
    const auto text = juce::JSON::toString (json, juce::JSON::FormatOptions{}.withSpacing (juce::JSON::Spacing::multiLine)
                                                                             .withMaxDecimalPlaces (12));
    if (! file.replaceWithText (text + "\n", false, false, "\n"))
    {
        error = "Cannot write " + file.getFullPathName();
        return false;
    }
    return true;
}

} // namespace m2m
