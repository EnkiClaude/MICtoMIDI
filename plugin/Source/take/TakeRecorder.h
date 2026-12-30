#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>

#include <m2m/midi/MidiEvent.h>
#include <m2m/params/PluginParams.h>

#include "../Telemetry.h"

#include <atomic>
#include <memory>
#include <vector>

namespace m2m
{

/** "Record take": captures the mono analysis input (after input gain, before
    the engine) and every MIDI event the plugin sends, and writes a take
    folder (take.wav, detected.mid, detected_events.csv, take.json,
    README.txt) that `m2m-cli take` can replay. Format: docs/m2m-cli.md.

    Threads
      Audio thread: pollControl(), begin(), end(), beginBlock(), pushAudio(),
        pushMidi(), pushParam(), pushFlush(). No allocation, locks or I/O:
        audio goes into a preallocated lock-free SPSC ring (juce::AbstractFifo),
        events into a fixed SpscFifo. If either is full the data is dropped
        and counted (a dropped stretch of audio becomes silence in take.wav,
        so the timeline stays intact), never waited for.
      Writer thread (juce::Thread, only while a take is active): drains both
        FIFOs, streams audio to disk with a juce::AudioFormatWriter (WAV,
        32-bit float, mono, session rate) and writes the other files when
        the take ends.
      Message thread: start(), stop(), popFinished(), status getters.
      prepare()/release(): when the audio callback is not running (JUCE's
        prepareToPlay/releaseResources contract); they end an active take. */
class TakeRecorder final : private juce::Thread
{
public:
    static constexpr double defaultMaxSeconds = 300.0; // auto-stop after 5 minutes

    TakeRecorder();
    ~TakeRecorder() override;

    /** ~/Music/MICtoMIDI Takes (userMusicDirectory). */
    static juce::File defaultTakesRoot();
    void setTakesRoot (const juce::File& dir);
    juce::File getTakesRoot() const;

    /** Auto-stop length (message thread, applies from the next start()). */
    void setMaxSeconds (double seconds) { maxSecondsSetting = juce::jmax (0.1, seconds); }
    double getMaxSeconds() const noexcept { return maxSecondsSetting; }

    //==========================================================================
    // Not while audio is running.
    void prepare (double sampleRate, int blockSize);
    void release();

    //==========================================================================
    // Message thread.
    struct Metadata
    {
        juce::String appName, appVersion, pluginFormat;
        juce::String modeAtStart;   // "melody" / "beatbox" (folder name)
        juce::String calibration;   // beatbox calibration string ("" = none)
    };

    /** Creates the take folder and the WAV file and asks the audio thread to
        start at its next block. Returns false (with a reason) if a take is
        already active, the processor is not prepared or the folder cannot
        be written. */
    bool start (const Metadata& meta, juce::String& error);

    /** Asks the audio thread to end the take; the files are written in the
        background and reported by popFinished(). */
    void stop();

    /** True from start() until the files are written. */
    bool isActive() const noexcept { return state.load() != idle; }
    /** Stop requested or files being written. */
    bool isSaving() const noexcept { const int s = state.load(); return s == stopRequested || s == finishing; }
    /** True while the audio thread captures. */
    bool isCapturing() const noexcept { return capturingAtomic.load (std::memory_order_relaxed); }
    double elapsedSeconds() const noexcept;

    struct Result
    {
        bool ok = false;
        juce::File folder;
        juce::String error;
    };

    /** A finished take (once per take). */
    bool popFinished (Result& r);

    /** Writes `note` into take.json's "notes" field. */
    static bool writeNote (const juce::File& takeFolder, const juce::String& note, juce::String& error);

    //==========================================================================
    // Audio thread.
    enum class Control { none, start, stop };

    /** What the audio thread must do at the start of this block (a start
        request, or a stop request / the maximum length reached). */
    Control pollControl() noexcept;

    /** Starts capturing; params/mode/latency are the values in effect. The
        caller has just flushed and reset the engines. */
    void begin (const params::PluginParamValues& values, int latencySamples) noexcept;
    void end() noexcept;

    bool capturing() const noexcept { return audioCapturing; }

    /** Call once per host block (before pushing that block's audio). */
    void beginBlock() noexcept { blockStart = takePos; }
    void pushAudio (const float* mono, int numSamples) noexcept;
    /** offsetInBlock: the event's sample offset in the current host block. */
    void pushMidi (const MidiEvent& e, int offsetInBlock) noexcept;
    void pushParam (int paramIndex, float value) noexcept;
    /** The active engine was flushed (bypass) at the current position. */
    void pushFlush() noexcept;

private:
    enum State : int { idle, startRequested, recording, stopRequested, finishing };

    struct Event
    {
        enum class Type : std::uint8_t { start, stop, midi, param, flush, gap };
        Type type = Type::midi;
        std::int64_t pos = 0;        // samples since the take started
        MidiEvent midi {};
        int paramIndex = 0;
        float value = 0.0f;
        std::int64_t count = 0;      // gap length
    };

    struct StartInfo
    {
        params::PluginParamValues values;
        int latencySamples = 0;
    };

    struct ParamChange { std::int64_t pos; int index; float value; };
    struct TimedMidi { std::int64_t pos; MidiEvent e; };

    void run() override;
    void endFromNonAudioThread();
    void writeAudioUpTo (int available);
    void writeToWav (const float* samples, int n);
    void finalise (bool sawStart);
    bool writeFiles (juce::String& error);
    void pushEvent (const Event& e) noexcept;

    // configuration (message thread / prepare)
    juce::File takesRoot;
    double sampleRate = 48000.0;
    int blockSize = 512;
    std::int64_t maxSamples = 0;
    double maxSecondsSetting = defaultMaxSeconds;

    // audio ring
    juce::AbstractFifo audioFifo { 1 };
    std::vector<float> audioRing;
    SpscFifo<Event, 8192> events;

    // audio-thread state
    bool audioCapturing = false;
    std::int64_t takePos = 0, blockStart = 0, lastFlushPos = -1;
    StartInfo startInfo; // written by the audio thread before the start event

    std::atomic<int> state { idle };
    std::atomic<bool> capturingAtomic { false };
    std::atomic<std::int64_t> elapsedAtomic { 0 };
    std::atomic<std::int64_t> droppedSamples { 0 };
    std::atomic<int> droppedEvents { 0 };

    // message thread -> writer (set before the thread starts)
    Metadata meta;
    juce::File folder;
    juce::Time created;
    std::unique_ptr<juce::AudioFormatWriter> wavWriter;

    // writer-thread state
    std::vector<float> writeScratch;
    std::vector<TimedMidi> midi;
    std::vector<ParamChange> paramChanges;
    std::vector<std::int64_t> flushes;
    std::vector<std::pair<std::int64_t, std::int64_t>> gaps; // pos, count (pending)
    std::int64_t written = 0;
    bool wavWriteFailed = false;
    std::int64_t stopPos = -1;
    StartInfo writerStart;

    // writer -> message thread
    juce::CriticalSection resultLock;
    Result finished;
    bool hasFinished = false;

    JUCE_DECLARE_NON_COPYABLE (TakeRecorder)
};

} // namespace m2m
