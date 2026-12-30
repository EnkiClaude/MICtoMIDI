// The plugin <-> engine parameter mapping shared by the plugin and m2m-cli
// (core m2m/params/PluginParams.h). The plugin side (every APVTS parameter
// is in the table, same defaults) is checked by m2m_take_test.

#include "m2m/melody/Stability.h"
#include "m2m/params/PluginParams.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <set>

using namespace m2m;
using namespace m2m::params;

TEST_CASE ("PluginParams: IDs are unique and every one has a field", "[params]")
{
    const auto& ids = pluginParamIds();
    REQUIRE (ids.size() == 37 + 3 * drumSlots.size());
    REQUIRE (std::set<std::string> (ids.begin(), ids.end()).size() == ids.size());

    PluginParamValues v;
    std::set<const float*> fields;
    for (int i = 0; i < static_cast<int> (ids.size()); ++i)
    {
        REQUIRE (fieldAt (v, i) != nullptr);
        fields.insert (fieldAt (v, i));
        REQUIRE (paramIndex (ids[static_cast<std::size_t> (i)]) == i);
    }
    REQUIRE (fields.size() == ids.size());
    REQUIRE (fieldAt (v, -1) == nullptr);
    REQUIRE (fieldAt (v, static_cast<int> (ids.size())) == nullptr);
    REQUIRE (paramIndex ("no_such_param") == -1);
    REQUIRE (drumParamIdString (0, "sens") == "bb_kick_sens");
}

TEST_CASE ("PluginParams: defaults map to the engine defaults", "[params]")
{
    const PluginParamValues v;
    REQUIRE (modeOf (v) == Mode::Melody);

    const auto m = toMelodyParams (v);
    const MelodyParams md = applyStability (MelodyParams {}, kStabilityDefault);
    REQUIRE (m.detector == md.detector);
    REQUIRE (m.minHz == md.minHz);
    REQUIRE (m.maxHz == md.maxHz);
    REQUIRE (m.changeHysteresisCents == md.changeHysteresisCents);
    REQUIRE (m.minStableMs == md.minStableMs);
    REQUIRE (m.medianFrames == md.medianFrames);
    REQUIRE (m.channel == md.channel);
    REQUIRE (m.pitchFollow == md.pitchFollow);
    REQUIRE (m.pitchBendEnabled == md.pitchBendEnabled);
    REQUIRE (! m.pitchBendEnabled);
    REQUIRE (m.pitchBendRange == md.pitchBendRange);
    REQUIRE (m.pitchBendDeadZoneCents == md.pitchBendDeadZoneCents);
    REQUIRE (m.pitchBendMode == PitchBendMode::Follow);
    REQUIRE (m.pitchBendMode == md.pitchBendMode);
    REQUIRE (m.pitchBendVibrato == 1.0f);
    REQUIRE (m.pitchBendVibrato == md.pitchBendVibrato);

    const auto b = toBeatboxParams (v);
    const BeatboxParams bd;
    REQUIRE (b.analysisWindowMs == bd.analysisWindowMs);
    REQUIRE (b.mapping.channel == bd.mapping.channel);
    REQUIRE (b.mapping.notes == bd.mapping.notes);
    REQUIRE (b.classifierMode == bd.classifierMode);
}

TEST_CASE ("PluginParams: setParam by ID drives the mapping", "[params]")
{
    PluginParamValues v;
    REQUIRE (setParam (v, id::mode, 1.0f));
    REQUIRE (setParam (v, id::melTranspose, -12.0f));
    REQUIRE (setParam (v, id::melManual, 1.0f));
    REQUIRE (setParam (v, id::melHysteresis, 123.0f));
    REQUIRE (setParam (v, id::melFollow, 1.0f));
    REQUIRE (setParam (v, "bb_snare_note", 40.0f));
    REQUIRE (setParam (v, "bb_clap_on", 0.0f));
    REQUIRE (setParam (v, id::velFixed, 1.0f));
    REQUIRE (! setParam (v, "threshold", 1.0f)); // retired Phase 1 parameter

    REQUIRE (modeOf (v) == Mode::Beatbox);
    const auto m = toMelodyParams (v);
    REQUIRE (m.transpose == -12);
    REQUIRE (m.changeHysteresisCents == 123.0f); // manual: the macro does not override
    REQUIRE (m.pitchFollow == PitchFollow::Lock);
    REQUIRE (m.useFixedVelocity);

    const auto b = toBeatboxParams (v);
    REQUIRE (b.mapping.notes[static_cast<std::size_t> (toIndex (DrumClass::Snare))] == 40);
    REQUIRE (! b.mapping.enabled[static_cast<std::size_t> (toIndex (DrumClass::Clap))]);
    REQUIRE (! b.classifier.enabled[static_cast<std::size_t> (toIndex (DrumClass::Clap))]);
    REQUIRE (b.velocity.sensitivity == 0.0f); // fixed velocity

    // The Stability macro applies unless manual.
    REQUIRE (setParam (v, id::melManual, 0.0f));
    REQUIRE (setParam (v, id::melStability, 1.0f));
    REQUIRE (toMelodyParams (v).changeHysteresisCents == applyStability (MelodyParams {}, 1.0f).changeHysteresisCents);

    // Clamping as in the plugin.
    REQUIRE (setParam (v, id::melChannel, 40.0f));
    REQUIRE (setParam (v, id::melMaxHz, 100.0f));
    REQUIRE (setParam (v, id::melMinHz, 80.0f));
    REQUIRE (toMelodyParams (v).channel == 16);
    REQUIRE (toMelodyParams (v).maxHz == 160.0f);
}

TEST_CASE ("PluginParams: pitch-bend parameters map and clamp", "[params][bend]")
{
    PluginParamValues v;
    REQUIRE (setParam (v, id::melBendOn, 1.0f));
    REQUIRE (setParam (v, id::melBendRange, 12.0f));
    REQUIRE (setParam (v, id::melBendDeadZone, 25.0f));
    auto m = toMelodyParams (v);
    CHECK (m.pitchBendEnabled);
    CHECK (m.pitchBendRange == 12);
    CHECK (m.pitchBendDeadZoneCents == 25.0f);

    setParam (v, id::melBendRange, 99.0f);
    setParam (v, id::melBendDeadZone, -5.0f);
    m = toMelodyParams (v);
    CHECK (m.pitchBendRange == 24);
    CHECK (m.pitchBendDeadZoneCents == 0.0f);
    setParam (v, id::melBendRange, 0.0f);
    CHECK (toMelodyParams (v).pitchBendRange == 1);
}

TEST_CASE ("PluginParams: bend mode and vibrato amount map and clamp", "[params][bend]")
{
    PluginParamValues v;
    CHECK (v.melBendMode == 0.0f);
    CHECK (v.melBendVibrato == 1.0f);
    REQUIRE (setParam (v, id::melBendMode, 1.0f));
    REQUIRE (setParam (v, id::melBendVibrato, 0.25f));
    auto m = toMelodyParams (v);
    CHECK (m.pitchBendMode == PitchBendMode::Hold);
    CHECK (m.pitchBendVibrato == 0.25f);

    setParam (v, id::melBendMode, 0.0f);
    setParam (v, id::melBendVibrato, 7.0f);
    m = toMelodyParams (v);
    CHECK (m.pitchBendMode == PitchBendMode::Follow);
    CHECK (m.pitchBendVibrato == 1.0f);
    setParam (v, id::melBendVibrato, -1.0f);
    CHECK (toMelodyParams (v).pitchBendVibrato == 0.0f);
    setParam (v, id::melBendVibrato, std::nanf (""));
    CHECK (toMelodyParams (v).pitchBendVibrato == 1.0f);
}
