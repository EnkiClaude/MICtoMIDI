#include "m2m/params/PluginParams.h"

#include "m2m/melody/Stability.h"

#include <algorithm>
#include <cmath>

namespace m2m::params
{

namespace
{
    int toInt (float v) noexcept { return static_cast<int> (std::lround (v)); }
    bool toBool (float v) noexcept { return v >= 0.5f; }
    float fromBool (bool b) noexcept { return b ? 1.0f : 0.0f; }

    // Number of scalar fields before the per-drum arrays (the order of the
    // table in pluginParamIds() / fieldAt()).
    constexpr int numScalar = 6 + 24 + 7;
    constexpr int numParams = numScalar + 3 * numDrumSlots;

    template <typename V, typename F>
    F* fieldImpl (V& v, int index) noexcept
    {
        F* const scalar[numScalar] = {
            &v.mode, &v.inputGainDb, &v.velSensitivity, &v.velCurve, &v.velFixed, &v.velFixedValue,
            &v.melDetector, &v.melMinHz, &v.melMaxHz, &v.melConfidence, &v.melOnDb, &v.melOffDb, &v.melMinNoteMs,
            &v.melHysteresis, &v.melMinStableMs, &v.melReleaseMs, &v.melRetrigger, &v.melRetrigSens, &v.melScale,
            &v.melRoot, &v.melTranspose, &v.melChannel, &v.melFollow, &v.melStability, &v.melManual,
            &v.melBendOn, &v.melBendRange, &v.melBendDeadZone, &v.melBendMode, &v.melBendVibrato,
            &v.bbSensitivity, &v.bbMinLevelDb, &v.bbRefractoryMs, &v.bbWindowMs, &v.bbClassifier, &v.bbGateMs,
            &v.bbChannel,
        };
        if (index < 0 || index >= numParams)
            return nullptr;
        if (index < numScalar)
            return scalar[index];
        const int d = index - numScalar;
        const auto slot = static_cast<std::size_t> (d / 3);
        switch (d % 3)
        {
            case 0:  return &v.drumSens[slot];
            case 1:  return &v.drumNote[slot];
            default: return &v.drumOn[slot];
        }
    }
}

const char* modeName (Mode m) noexcept
{
    return m == Mode::Beatbox ? "beatbox" : "melody";
}

std::string drumParamIdString (int slot, const char* suffix)
{
    return std::string ("bb_") + drumSlots[static_cast<std::size_t> (slot)].key + "_" + suffix;
}

PluginParamValues::PluginParamValues() noexcept
{
    // Same defaults as the plugin's parameter layout (Parameters.cpp), which
    // also takes them from the core structs.
    const MelodyParams mp;
    const BeatboxParams bp;

    velSensitivity = mp.velocity.sensitivity;
    velCurve       = mp.velocity.curve;
    velFixed       = fromBool (mp.useFixedVelocity);
    velFixedValue  = static_cast<float> (mp.velocity.fixedVelocity);

    melDetector    = mp.detector == PitchAlgorithm::Mpm ? 1.0f : 0.0f;
    melMinHz       = mp.minHz;
    melMaxHz       = mp.maxHz;
    melConfidence  = mp.confidenceThreshold;
    melOnDb        = mp.onThresholdDb;
    melOffDb       = mp.offThresholdDb;
    melMinNoteMs   = mp.minNoteMs;
    melHysteresis  = mp.changeHysteresisCents;
    melMinStableMs = mp.minStableMs;
    melReleaseMs   = mp.releaseMs;
    melRetrigger   = fromBool (mp.retriggerEnabled);
    melRetrigSens  = mp.retriggerSensitivity;
    melScale       = static_cast<float> (static_cast<int> (mp.scale));
    melRoot        = static_cast<float> (mp.scaleRoot);
    melTranspose   = static_cast<float> (mp.transpose);
    melChannel     = static_cast<float> (mp.channel);
    melFollow      = mp.pitchFollow == PitchFollow::Lock ? 1.0f : 0.0f;
    melStability   = kStabilityDefault;
    melManual      = 0.0f;
    melBendOn      = fromBool (mp.pitchBendEnabled);
    melBendRange   = static_cast<float> (mp.pitchBendRange);
    melBendDeadZone = mp.pitchBendDeadZoneCents;
    melBendMode    = mp.pitchBendMode == PitchBendMode::Hold ? 1.0f : 0.0f;
    melBendVibrato = mp.pitchBendVibrato;

    bbSensitivity  = bp.onset.sensitivity;
    bbMinLevelDb   = bp.onset.minLevelDb;
    bbRefractoryMs = bp.onset.refractoryMs;
    bbWindowMs     = bp.analysisWindowMs;
    bbClassifier   = bp.classifierMode == ClassifierMode::Calibrated ? 1.0f : 0.0f;
    bbGateMs       = bp.gateMs;
    bbChannel      = static_cast<float> (bp.mapping.channel);

    for (std::size_t s = 0; s < drumSlots.size(); ++s)
    {
        const auto c = static_cast<std::size_t> (toIndex (drumSlots[s].cls));
        drumSens[s] = bp.classifier.sensitivity[c];
        drumNote[s] = static_cast<float> (bp.mapping.notes[c]);
        drumOn[s]   = fromBool (bp.classifier.enabled[c] && bp.mapping.enabled[c]);
    }
}

const std::vector<std::string>& pluginParamIds()
{
    static const std::vector<std::string> ids = []
    {
        std::vector<std::string> v {
            id::mode, id::inputGain, id::velSensitivity, id::velCurve, id::velFixed, id::velFixedValue,
            id::melDetector, id::melMinHz, id::melMaxHz, id::melConfidence, id::melOnDb, id::melOffDb, id::melMinNoteMs,
            id::melHysteresis, id::melMinStableMs, id::melReleaseMs, id::melRetrigger, id::melRetrigSens, id::melScale,
            id::melRoot, id::melTranspose, id::melChannel, id::melFollow, id::melStability, id::melManual,
            id::melBendOn, id::melBendRange, id::melBendDeadZone, id::melBendMode, id::melBendVibrato,
            id::bbSensitivity, id::bbMinLevelDb, id::bbRefractoryMs, id::bbWindowMs, id::bbClassifier, id::bbGateMs,
            id::bbChannel,
        };
        for (int s = 0; s < numDrumSlots; ++s)
        {
            v.push_back (drumParamIdString (s, "sens"));
            v.push_back (drumParamIdString (s, "note"));
            v.push_back (drumParamIdString (s, "on"));
        }
        return v;
    }();
    return ids;
}

float* fieldAt (PluginParamValues& v, int index) noexcept
{
    return fieldImpl<PluginParamValues, float> (v, index);
}

const float* fieldAt (const PluginParamValues& v, int index) noexcept
{
    return fieldImpl<const PluginParamValues, const float> (v, index);
}

int paramIndex (std::string_view paramId)
{
    const auto& ids = pluginParamIds();
    for (std::size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == paramId)
            return static_cast<int> (i);
    return -1;
}

bool setParam (PluginParamValues& v, std::string_view paramId, float value)
{
    if (auto* f = fieldAt (v, paramIndex (paramId)))
    {
        *f = value;
        return true;
    }
    return false;
}

//==============================================================================
Mode modeOf (const PluginParamValues& v) noexcept
{
    return toInt (v.mode) == 1 ? Mode::Beatbox : Mode::Melody;
}

MelodyParams toMelodyParams (const PluginParamValues& v) noexcept
{
    MelodyParams m; // unexposed fields keep the core defaults
    m.detector              = toInt (v.melDetector) == 1 ? PitchAlgorithm::Mpm : PitchAlgorithm::Yin;
    m.minHz                 = v.melMinHz;
    m.maxHz                 = std::max (v.melMaxHz, m.minHz * 2.0f);
    m.confidenceThreshold   = v.melConfidence;
    m.onThresholdDb         = v.melOnDb;
    m.offThresholdDb        = v.melOffDb;
    m.minNoteMs             = v.melMinNoteMs;
    m.changeHysteresisCents = v.melHysteresis;
    m.minStableMs           = v.melMinStableMs;
    m.releaseMs             = v.melReleaseMs;
    m.retriggerEnabled      = toBool (v.melRetrigger);
    m.retriggerSensitivity  = v.melRetrigSens;
    m.scale                 = static_cast<Scale> (std::clamp (toInt (v.melScale), 0, kNumScales - 1));
    m.scaleRoot             = std::clamp (toInt (v.melRoot), 0, 11);
    m.transpose             = toInt (v.melTranspose);
    m.channel               = std::clamp (toInt (v.melChannel), 1, 16);

    m.velocity.sensitivity   = v.velSensitivity;
    m.velocity.curve         = v.velCurve;
    m.velocity.fixedVelocity = std::clamp (toInt (v.velFixedValue), 1, 127);
    m.useFixedVelocity       = toBool (v.velFixed);

    m.pitchFollow = toInt (v.melFollow) == 1 ? PitchFollow::Lock : PitchFollow::Free;
    m.pitchBendEnabled       = toBool (v.melBendOn);
    m.pitchBendRange         = std::clamp (toInt (v.melBendRange), 1, 24);
    m.pitchBendDeadZoneCents = std::isfinite (v.melBendDeadZone) ? std::clamp (v.melBendDeadZone, 0.0f, 100.0f) : 15.0f;
    m.pitchBendMode          = toInt (v.melBendMode) == 1 ? PitchBendMode::Hold : PitchBendMode::Follow;
    m.pitchBendVibrato       = std::isfinite (v.melBendVibrato) ? std::clamp (v.melBendVibrato, 0.0f, 1.0f) : 1.0f;
    if (! toBool (v.melManual))
        m = applyStability (m, v.melStability); // the macro drives hysteresis, min stable, min note, ...
    return m;
}

BeatboxParams toBeatboxParams (const PluginParamValues& v) noexcept
{
    BeatboxParams b;
    b.onset.sensitivity  = v.bbSensitivity;
    b.onset.minLevelDb   = v.bbMinLevelDb;
    b.onset.refractoryMs = v.bbRefractoryMs;
    b.analysisWindowMs   = v.bbWindowMs;
    b.velocityWindowMs   = std::min (b.velocityWindowMs, b.analysisWindowMs);
    b.classifierMode     = toInt (v.bbClassifier) == 1 ? ClassifierMode::Calibrated : ClassifierMode::Rules;
    b.gateMs             = v.bbGateMs;
    b.mapping.channel    = std::clamp (toInt (v.bbChannel), 1, 16);

    for (std::size_t s = 0; s < drumSlots.size(); ++s)
    {
        const auto c = static_cast<std::size_t> (toIndex (drumSlots[s].cls));
        const bool on = toBool (v.drumOn[s]);
        b.classifier.sensitivity[c] = v.drumSens[s];
        b.classifier.enabled[c]     = on;
        b.mapping.enabled[c]        = on;
        b.mapping.notes[c]          = std::clamp (toInt (v.drumNote[s]), 0, 127);
    }

    b.velocity.sensitivity   = toBool (v.velFixed) ? 0.0f : v.velSensitivity;
    b.velocity.curve         = v.velCurve;
    b.velocity.fixedVelocity = std::clamp (toInt (v.velFixedValue), 1, 127);
    return b;
}

} // namespace m2m::params
