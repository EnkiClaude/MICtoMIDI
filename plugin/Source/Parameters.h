#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <m2m/beatbox/BeatboxEngine.h>
#include <m2m/melody/MelodyEngine.h>
#include <m2m/params/PluginParams.h>

#include <array>
#include <atomic>
#include <vector>

namespace m2m::params
{
    // Parameter IDs, Mode, drum slots and the parameter -> engine mapping
    // live in the JUCE-free core (m2m/params/PluginParams.h), shared with
    // m2m-cli's take replay.

    // Bump when the saved state changes in a way that needs migration.
    // 1: Phase 1 level trigger. 2: Melody/Beatbox modes + calibration.
    // 3: mel_follow, mel_stability, mel_manual. A version-2 session whose
    //    macro-controlled values (hysteresis, min stable, min note) differ
    //    from the defaults loads with mel_manual on, so it sounds the same.
    // (mel_bend_* were added later without a bump: an older session simply
    //  has no value for them and loads with pitch bend off, as it sounded.)
    inline constexpr int stateVersion = 3;

    /** "bb_kick_sens", "bb_kick_note", "bb_kick_on". */
    juce::String drumParamId (int slot, const char* suffix);

    /** Scale names in m2m::Scale order. */
    juce::StringArray scaleNames();
    juce::StringArray rootNames();

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

    /** Reads every parameter's raw atomic into a PluginParamValues and turns
        it into engine params with the shared core mapping. Built once on the
        message thread; update()/fill() are real-time safe. */
    class ParamCache
    {
    public:
        explicit ParamCache (juce::AudioProcessorValueTreeState& state);

        /** Re-reads all values; returns true if anything changed since the
            last call (always true the first time). */
        bool update() noexcept { return update ([] (int, float) noexcept {}); }

        /** As above; calls onChange (index into pluginParamIds(), new value)
            for every value that changed (not on the first call). */
        template <typename OnChange>
        bool update (OnChange&& onChange) noexcept
        {
            bool changed = first;
            for (const auto& b : bindings)
            {
                const float v = b.source->load (std::memory_order_relaxed);
                if (! juce::exactlyEqual (v, *b.field))
                {
                    *b.field = v;
                    changed = true;
                    if (! first)
                        onChange (b.index, v);
                }
            }
            first = false;
            return changed;
        }

        Mode mode() const noexcept { return modeOf (vals); }
        float inputGainLinear() const noexcept;
        const PluginParamValues& values() const noexcept { return vals; }

        void fill (MelodyParams& m) const noexcept  { m = toMelodyParams (vals); }
        void fill (BeatboxParams& b) const noexcept { b = toBeatboxParams (vals); }

    private:
        struct Binding
        {
            std::atomic<float>* source;
            float* field;
            int index;
        };

        PluginParamValues vals;
        std::vector<Binding> bindings;
        bool first = true;

        JUCE_DECLARE_NON_COPYABLE (ParamCache)
    };
}
