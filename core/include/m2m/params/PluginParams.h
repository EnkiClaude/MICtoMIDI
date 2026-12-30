#pragma once

// The plugin's parameter set, JUCE-free: parameter IDs, the raw values as the
// plugin stores them, and THE mapping from those values to the engine
// parameter structs. The plugin (ParamCache) and m2m-cli (`m2m-cli take`,
// which replays recorded takes) both use toMelodyParams()/toBeatboxParams(),
// so an offline replay configures the engines exactly as the plugin did.

#include "m2m/beatbox/BeatboxEngine.h"
#include "m2m/beatbox/DrumClass.h"
#include "m2m/melody/MelodyEngine.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace m2m::params
{
    // Parameter IDs are part of the saved state and of host automation:
    // never rename them. (Phase 1's "threshold", "note", "channel" and
    // "velocity" were retired in state version 2.)
    namespace id
    {
        // Common
        inline constexpr const char* mode           = "mode";
        inline constexpr const char* inputGain      = "input_gain";
        inline constexpr const char* velSensitivity = "vel_sensitivity";
        inline constexpr const char* velCurve       = "vel_curve";
        inline constexpr const char* velFixed       = "vel_fixed";
        inline constexpr const char* velFixedValue  = "vel_fixed_value";

        // Melody
        inline constexpr const char* melDetector    = "mel_detector";
        inline constexpr const char* melMinHz       = "mel_min_hz";
        inline constexpr const char* melMaxHz       = "mel_max_hz";
        inline constexpr const char* melConfidence  = "mel_confidence";
        inline constexpr const char* melOnDb        = "mel_on_db";
        inline constexpr const char* melOffDb       = "mel_off_db";
        inline constexpr const char* melMinNoteMs   = "mel_min_note_ms";
        inline constexpr const char* melHysteresis  = "mel_hysteresis_cents";
        inline constexpr const char* melMinStableMs = "mel_min_stable_ms";
        inline constexpr const char* melReleaseMs   = "mel_release_ms";
        inline constexpr const char* melRetrigger   = "mel_retrigger";
        inline constexpr const char* melRetrigSens  = "mel_retrigger_sens";
        inline constexpr const char* melScale       = "mel_scale";
        inline constexpr const char* melRoot        = "mel_root";
        inline constexpr const char* melTranspose   = "mel_transpose";
        inline constexpr const char* melChannel     = "mel_channel";
        // State version 3: note lock + Stability macro.
        inline constexpr const char* melFollow      = "mel_follow";     // Follow pitch / Note lock
        inline constexpr const char* melStability   = "mel_stability";  // 0..1, Loose .. Tight
        inline constexpr const char* melManual      = "mel_manual";     // Advanced sliders instead of the macro
        // Pitch-bend output (added after state version 3; no migration needed:
        // a missing value loads as its default, bend off).
        inline constexpr const char* melBendOn       = "mel_bend_on";
        inline constexpr const char* melBendRange    = "mel_bend_range";     // semitones, 1..24
        inline constexpr const char* melBendDeadZone = "mel_bend_deadzone";  // cents, 0..100
        // Bend mode and vibrato amount (added later; missing values load as
        // their defaults: Follow, 100 %, the bend before they existed).
        inline constexpr const char* melBendMode     = "mel_bend_mode";      // Follow / Hold
        inline constexpr const char* melBendVibrato  = "mel_bend_vibrato";   // 0..1

        // Beatbox (per-class IDs: see drumParamId())
        inline constexpr const char* bbSensitivity  = "bb_sensitivity";
        inline constexpr const char* bbMinLevelDb   = "bb_min_level_db";
        inline constexpr const char* bbRefractoryMs = "bb_refractory_ms";
        inline constexpr const char* bbWindowMs     = "bb_window_ms";
        inline constexpr const char* bbClassifier   = "bb_classifier";
        inline constexpr const char* bbGateMs       = "bb_gate_ms";
        inline constexpr const char* bbChannel      = "bb_channel";
    }

    /** IDs of the parameters the Stability macro overrides unless mel_manual is on. */
    inline constexpr std::array<const char*, 3> stabilityControlledIds { id::melHysteresis, id::melMinStableMs,
                                                                           id::melMinNoteMs };

    enum class Mode : int { Melody = 0, Beatbox = 1 };

    /** "melody" / "beatbox". */
    const char* modeName (Mode m) noexcept;

    /** The drum classes shown in the UI / exposed as parameters. */
    struct DrumSlot
    {
        DrumClass cls;
        const char* key;    // used in parameter IDs: "bb_<key>_sens"
        const char* name;   // display name
    };

    inline constexpr std::array<DrumSlot, 5> drumSlots { {
        { DrumClass::Kick,      "kick",  "Kick" },
        { DrumClass::Snare,     "snare", "Snare" },
        { DrumClass::Clap,      "clap",  "Clap" },
        { DrumClass::ClosedHat, "chat",  "Closed Hat" },
        { DrumClass::OpenHat,   "ohat",  "Open Hat" },
    } };

    inline constexpr int numDrumSlots = (int) drumSlots.size();

    /** "bb_kick_sens", "bb_kick_note", "bb_kick_on". Allocates. */
    std::string drumParamIdString (int slot, const char* suffix);

    /** Every plugin parameter's value in its real unit (what the plugin's
        AudioProcessorValueTreeState returns from getRawParameterValue():
        dB, Hz, ms, 0..1, choice index, 0/1 for bools). Defaults equal the
        plugin's parameter defaults. Plain data: copying is real-time safe. */
    struct PluginParamValues
    {
        PluginParamValues() noexcept;

        // Common
        float mode = 0.0f;
        float inputGainDb = 0.0f;
        float velSensitivity, velCurve, velFixed, velFixedValue;

        // Melody
        float melDetector, melMinHz, melMaxHz, melConfidence, melOnDb, melOffDb, melMinNoteMs,
              melHysteresis, melMinStableMs, melReleaseMs, melRetrigger, melRetrigSens, melScale,
              melRoot, melTranspose, melChannel, melFollow, melStability, melManual,
              melBendOn, melBendRange, melBendDeadZone, melBendMode, melBendVibrato;

        // Beatbox
        float bbSensitivity, bbMinLevelDb, bbRefractoryMs, bbWindowMs, bbClassifier, bbGateMs, bbChannel;
        std::array<float, numDrumSlots> drumSens {}, drumNote {}, drumOn {};
    };

    /** IDs of every parameter, in a fixed order (the index used by
        fieldAt()). Built once; allocates on first use. */
    const std::vector<std::string>& pluginParamIds();

    /** Field of parameter `index` (see pluginParamIds()); nullptr if out of range. */
    float* fieldAt (PluginParamValues& v, int index) noexcept;
    const float* fieldAt (const PluginParamValues& v, int index) noexcept;

    /** Index of a parameter ID, -1 if unknown. */
    int paramIndex (std::string_view paramId);

    /** Sets one value by ID; false if the ID is unknown. */
    bool setParam (PluginParamValues& v, std::string_view paramId, float value);

    // --- THE mapping (real-time safe, no allocation) ------------------------
    Mode modeOf (const PluginParamValues& v) noexcept;
    MelodyParams toMelodyParams (const PluginParamValues& v) noexcept;
    BeatboxParams toBeatboxParams (const PluginParamValues& v) noexcept;
}
