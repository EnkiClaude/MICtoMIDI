#pragma once

#include "m2m/params/PluginParams.h"
#include "m2m/test/Notes.h"
#include "m2m/test/Report.h"

#include <cstdint>
#include <string>
#include <vector>

namespace m2m::test
{

//==============================================================================
// Take folders, written by the plugin's "Record take" button
// (plugin/Source/take/TakeRecorder.cpp; format: docs/m2m-cli.md):
//   take.wav             mono float32, what the engine analysed
//   detected.mid         MIDI the plugin sent (120 bpm, 960 ppq)
//   detected_events.csv  the same events, exact sample positions
//   take.json            metadata, all parameter values, calibration, notes
//   truth.json           (optional) hand-corrected ground truth
//   README.txt

struct TakeParamChange
{
    std::int64_t sample = 0;
    std::string id;
    float value = 0.0f;
};

struct TakeInfo
{
    std::string folder;
    std::string mode;               // "melody" / "beatbox" at the start
    std::string modeAtStop;
    std::string appVersion, pluginFormat, created, notes;
    double sampleRate = 0.0;
    int blockSize = 0;
    int latencySamples = 0;
    std::int64_t numSamples = 0;
    std::int64_t droppedSamples = 0;
    int droppedEvents = 0;

    params::PluginParamValues values;    // at the start of the take
    std::vector<std::string> unknownParams; // IDs in take.json this build does not know
    std::vector<std::string> missingParams; // IDs this build has that take.json lacks (defaults used)
    std::string calibration;
    std::vector<TakeParamChange> paramChanges;
    std::vector<std::int64_t> flushes;   // bypass flushes (sample positions)
};

bool readTakeInfo (const std::string& folder, TakeInfo& out, std::string& error);

/** detected_events.csv -> events (sampleOffset 0, positions in samplePos). */
bool readTakeEventsCsv (const std::string& path, std::vector<TimedEvent>& out, std::string& error);

struct TakeReplay
{
    std::vector<TimedEvent> events;  // emission order, positions since the take start
    std::vector<std::string> warnings;
    int latencySamples = 0;          // engine latency at the start
};

/** Replays a take the way the plugin processed it: engines configured with
    the shared parameter mapping (params::toMelodyParams/toBeatboxParams),
    the calibration loaded, prepared and reset at sample 0; parameter changes
    (incl. mode switches, which flush and reset like the plugin) and bypass
    flushes applied at their recorded positions; no flush at the end (notes
    still held when the take stopped stay open, as in detected.mid).
    blockSize <= 0 uses the take's block size. */
TakeReplay replayTake (const TakeInfo& take, const std::vector<float>& audio, int blockSize = 0);

/** Compares two event lists. exact: sample positions must match;
    otherwise positions may differ by up to toleranceSamples. Events at the
    same position compare as a set (order inside one sample ignored).
    Returns human-readable differences (empty = identical). */
std::vector<std::string> diffEvents (const std::vector<TimedEvent>& expected, const std::vector<TimedEvent>& actual,
                                     double sampleRate, std::int64_t toleranceSamples, std::size_t maxLines = 20);

/** Ground truth pre-filled from detected events (pairNotes; drum hits get
    offset = onset in beatbox mode). */
TruthFile truthFromDetected (const TakeInfo& take, const std::vector<TimedEvent>& detected);

} // namespace m2m::test
