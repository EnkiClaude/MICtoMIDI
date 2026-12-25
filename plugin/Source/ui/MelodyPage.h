#pragma once

#include "Controls.h"
#include "../Telemetry.h"

#include <m2m/melody/KeyDetector.h>

#include <array>

namespace m2m::ui
{

/** Big readout: note name, Hz, cents deviation, confidence, last velocity. */
class NoteDisplay final : public juce::Component
{
public:
    struct State
    {
        float hz = 0.0f;
        float pitch = 0.0f;      // fractional MIDI, 0 = unvoiced
        float confidence = 0.0f;
        int activeNote = -1;
        int lastVelocity = 0;
        float confidenceThreshold = 0.6f;
    };

    void setState (const State& s);
    void paint (juce::Graphics&) override;

private:
    State st;
    int shownNote = -1;
    float shownPitch = 0.0f;
    int holdTicks = 0;
};

/** Scrolling pitch trace (last ~5 s) with the emitted notes as bars. */
class PitchTrace final : public juce::Component
{
public:
    PitchTrace();

    void push (const TelemetryFrame& f);
    void setSampleRate (double sr) { sampleRate = sr > 0.0 ? sr : 48000.0; }
    void tick();  // updates the auto range; call at the UI rate
    void paint (juce::Graphics&) override;

    static constexpr double windowSeconds = 5.0;

private:
    float xFor (std::int64_t pos, juce::Rectangle<float> area) const;
    float yFor (float midi, juce::Rectangle<float> area) const;

    std::vector<TelemetryFrame> ring;
    size_t head = 0, count = 0;
    std::int64_t now = 0;
    double sampleRate = 48000.0;
    float lo = 50.0f, hi = 74.0f;
};

/** "Steady notes": the Follow switch (Follow pitch / Note lock) and the
    Stability macro (Loose .. Tight) with its latency. */
class SteadinessPanel final : public juce::Component
{
public:
    explicit SteadinessPanel (APVTS& state);

    /** manual: mel_manual is on (the macro is not used). */
    void update (bool manual, float stabilityAmount, double latencyMs);

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int preferredHeight = 70;

private:
    void showFollow (int index);

    juce::Label followLabel, stabilityLabel, looseLabel, tightLabel, info;
    juce::TextButton followButton { "Follow pitch" };
    juce::TextButton lockButton;
    std::unique_ptr<juce::ParameterAttachment> followAttachment;
    juce::Slider stability { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    std::unique_ptr<APVTS::SliderAttachment> stabilityAttachment;
};

/** "Listen for key" row in the Scale group: a Listen button, an Apply
    button and, while listening or once there is a suggestion, a hint line
    with the suggested key, its confidence and the runner-up. Apply sets
    mel_scale / mel_root as normal parameter changes (with a gesture, so
    hosts record them); nothing changes until the user presses it. */
class KeyFinderRow final : public ControlRow
{
public:
    explicit KeyFinderRow (APVTS& state);

    /** Called with true / false when the user starts / stops listening. */
    std::function<void (bool)> onListenChanged;

    /** From the editor's timer: the processor's listening state and the
        latest histogram of the current session (nullptr: none yet). */
    void update (bool listening, const KeySnapshot* latest);

    int getPreferredHeight() const override;
    void resized() override;

private:
    void apply();
    void refresh();

    APVTS& state;
    juce::TextButton listenButton { "Listen for key" };
    juce::TextButton applyButton { "Apply" };
    juce::Label hint;
    bool listening = false;
    bool haveSnapshot = false;
    KeyEstimate estimate;
};

/** Melody mode: readout + trace on top, grouped controls below. */
class MelodyPage final : public juce::Component
{
public:
    explicit MelodyPage (APVTS& state);

    void update (const NoteDisplay::State& s, double latencyMs, double sampleRate);
    void pushFrame (const TelemetryFrame& f) { trace.push (f); }
    KeyFinderRow& getKeyFinder() noexcept { return *keyFinder; }

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    APVTS& state;
    NoteDisplay display;
    PitchTrace trace;
    SteadinessPanel steadiness;

    ControlGroup detection { "Detection", colours::melody };
    ControlGroup notes { "Notes", colours::melody };
    ControlGroup scale { "Scale & bend", colours::melody }; // + pitch bend on/range/mode (dead zone, vibrato: Advanced)
    ControlGroup velocity { "Velocity & MIDI", colours::melody };
    ControlGroup advanced { "Advanced", colours::melody };
    ParamSlider* minHz = nullptr;
    ParamSlider* minNote = nullptr;
    ParamSlider* hysteresis = nullptr;
    ParamSlider* minStable = nullptr;
    ParamSlider* bendRange = nullptr;
    ParamCombo* bendMode = nullptr;
    KeyFinderRow* keyFinder = nullptr;

    juce::TextButton advancedButton { "Advanced" };
    std::array<int, 5> lastLayoutKey {};
};

} // namespace m2m::ui
