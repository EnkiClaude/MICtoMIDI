// Renders the plugin editor to PNG files for UI review, after feeding the
// processor deterministic synthetic audio so the monitors show real data.
//
// Usage: m2m_ui_snapshot <output-dir> [width height]
// Writes melody.png and beatbox.png (and *-min.png at the minimum size).

#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "Parameters.h"
#include "Signals.h"
#include "ui/Controls.h"

#include <m2m/melody/Stability.h>

#include <algorithm>
#include <cmath>
#include <iostream>

namespace
{
constexpr double sr = 48000.0;
constexpr int blockSize = 256;

void feed (MicToMidiProcessor& p, const std::vector<float>& signal)
{
    juce::AudioBuffer<float> buffer (4, blockSize);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < signal.size(); pos += blockSize)
    {
        buffer.clear();
        const int n = (int) std::min ((size_t) blockSize, signal.size() - pos);
        for (int i = 0; i < n; ++i)
            buffer.setSample (2, i, signal[pos + (size_t) i]); // sidechain, left
        p.processBlock (buffer, midi);
    }
}

void setParam (MicToMidiProcessor& p, const char* id, float value)
{
    auto* param = p.getState().getParameter (id);
    param->setValueNotifyingHost (param->convertTo0to1 (value));
}

/** Opens an editor, feeds the signal (the editor drains the telemetry) and
    renders it. */
template <typename T>
T* findChild (juce::Component& c)
{
    if (auto* t = dynamic_cast<T*> (&c); t != nullptr && t->isVisible())
        return t;
    for (auto* child : c.getChildren())
        if (auto* found = findChild<T> (*child))
            return found;
    return nullptr;
}

juce::Button* findButton (juce::Component& c, const juce::String& text)
{
    if (auto* b = dynamic_cast<juce::Button*> (&c); b != nullptr && b->getButtonText() == text && b->isVisible())
        return b;
    for (auto* child : c.getChildren())
        if (auto* found = findButton (*child, text))
            return found;
    return nullptr;
}

/** A visible label whose text contains `text`. */
juce::Label* findLabelContaining (juce::Component& c, const juce::String& text)
{
    if (auto* l = dynamic_cast<juce::Label*> (&c); l != nullptr && l->isVisible() && l->getText().contains (text))
        return l;
    for (auto* child : c.getChildren())
        if (auto* found = findLabelContaining (*child, text))
            return found;
    return nullptr;
}

/** The value slider of the visible ParamSlider row labelled `labelText`. */
juce::Slider* findParamSlider (juce::Component& c, const juce::String& labelText)
{
    if (auto* row = dynamic_cast<m2m::ui::ParamSlider*> (&c))
    {
        for (auto* child : row->getChildren())
            if (auto* l = dynamic_cast<juce::Label*> (child); l != nullptr && l->getText() == labelText)
                return &row->getSlider();
        return nullptr;
    }
    for (auto* child : c.getChildren())
        if (auto* found = findParamSlider (*child, labelText))
            return found;
    return nullptr;
}

bool snapshot (MicToMidiProcessor& p, const std::vector<float>& signal, const juce::File& file, int w, int h,
               const juce::String& clickButton = {},
               const std::function<void (juce::Component&)>& beforeRender = {})
{
    std::unique_ptr<juce::AudioProcessorEditor> editor (p.createEditor());
    editor->setSize (w, h);
    feed (p, signal);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
    if (clickButton.isNotEmpty())
        if (auto* b = findButton (*editor, clickButton))
            b->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (600); // timers drain telemetry
    if (beforeRender)
    {
        beforeRender (*editor);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
    }
    const auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat png;
    const bool ok = out.openedOk() && png.writeImageToStream (image, out);
    std::cout << (ok ? "wrote " : "FAILED ") << file.getFullPathName() << "\n";
    return ok;
}
} // namespace

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::cerr << "usage: m2m_ui_snapshot <output-dir> [width height]\n";
        return 2;
    }
    juce::ScopedJuceInitialiser_GUI juceInit;
    const auto dir = juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]);
    dir.createDirectory();
    const int w = argc >= 4 ? std::atoi (argv[2]) : MicToMidiEditor::defaultWidth;
    const int h = argc >= 4 ? std::atoi (argv[3]) : MicToMidiEditor::defaultHeight;

    std::unique_ptr<juce::AudioProcessor> plugin (createPluginFilter());
    auto& p = dynamic_cast<MicToMidiProcessor&> (*plugin);
    auto layout = p.getBusesLayout();
    for (auto& in : layout.inputBuses)
        in = juce::AudioChannelSet::stereo();
    p.setBusesLayout (layout);
    p.prepareToPlay (sr, blockSize);

    bool ok = true;

    // A Phase 1 (state version 1) session must load without trouble: retired
    // parameters are dropped, new ones keep their defaults.
    {
        juce::XmlElement old ("MICtoMIDI");
        old.setAttribute ("stateVersion", 1);
        for (auto [id, v] : { std::pair { "threshold", -20.0 }, { "note", 48.0 }, { "channel", 3.0 }, { "velocity", 90.0 } })
        {
            auto* e = old.createNewChildElement ("PARAM");
            e->setAttribute ("id", id);
            e->setAttribute ("value", v);
        }
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (old, block);
        p.setStateInformation (block.getData(), (int) block.getSize());
        juce::MemoryBlock now;
        p.getStateInformation (now);
        const auto xml = juce::AudioProcessor::getXmlFromBinary (now.getData(), (int) now.getSize());
        const bool migrated = xml != nullptr && xml->getIntAttribute ("stateVersion") == m2m::params::stateVersion
                              && xml->getChildByAttribute ("id", "threshold") == nullptr
                              && p.getModeParam() == m2m::params::Mode::Melody;
        std::cout << (migrated ? "PASS" : "FAIL") << " Phase 1 state loads and is migrated\n";
        ok &= migrated;
    }

    // A version-2 session (before the Stability macro): customised tracking
    // values load in manual mode so they keep working; untouched ones load
    // with the macro on.
    for (const bool customised : { true, false })
    {
        juce::XmlElement old ("MICtoMIDI");
        old.setAttribute ("stateVersion", 2);
        auto* e = old.createNewChildElement ("PARAM");
        e->setAttribute ("id", m2m::params::id::melHysteresis);
        e->setAttribute ("value", customised ? 110.0 : 60.0);
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (old, block);
        p.setStateInformation (block.getData(), (int) block.getSize());
        const bool manual = p.getState().getRawParameterValue (m2m::params::id::melManual)->load() >= 0.5f;
        const float hyst = p.getState().getRawParameterValue (m2m::params::id::melHysteresis)->load();
        const float stab = p.getState().getRawParameterValue (m2m::params::id::melStability)->load();
        const bool okMigration = manual == customised && std::abs (hyst - (customised ? 110.0f : 60.0f)) < 0.01f
                                 && std::abs (stab - m2m::kStabilityDefault) < 1.0e-4f;
        std::cout << (okMigration ? "PASS" : "FAIL") << " version-2 state ("
                  << (customised ? "customised" : "default") << " hysteresis) loads with manual "
                  << (manual ? "on" : "off") << "\n";
        ok &= okMigration;
    }
    // A session saved before the bend mode / vibrato amount existed (bend on,
    // mode and vibrato set elsewhere first): they load as Follow / 100 %.
    {
        setParam (p, m2m::params::id::melBendMode, 1.0f);
        setParam (p, m2m::params::id::melBendVibrato, 0.2f);
        juce::XmlElement old ("MICtoMIDI");
        old.setAttribute ("stateVersion", 3);
        for (auto [id, v] : { std::pair { m2m::params::id::melBendOn, 1.0 }, { m2m::params::id::melBendRange, 12.0 } })
        {
            auto* e = old.createNewChildElement ("PARAM");
            e->setAttribute ("id", id);
            e->setAttribute ("value", v);
        }
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (old, block);
        p.setStateInformation (block.getData(), (int) block.getSize());
        const auto raw = [&] (const char* id) { return p.getState().getRawParameterValue (id)->load(); };
        const bool okDefaults = raw (m2m::params::id::melBendOn) >= 0.5f && std::abs (raw (m2m::params::id::melBendRange) - 12.0f) < 0.01f
                                && raw (m2m::params::id::melBendMode) < 0.5f
                                && std::abs (raw (m2m::params::id::melBendVibrato) - 1.0f) < 1.0e-4f;
        std::cout << (okDefaults ? "PASS" : "FAIL") << " state without bend mode / vibrato loads Follow / 100 %\n";
        ok &= okDefaults;
    }
    {
        juce::XmlElement fresh ("MICtoMIDI");
        fresh.setAttribute ("stateVersion", m2m::params::stateVersion);
        juce::MemoryBlock block;
        juce::AudioProcessor::copyXmlToBinary (fresh, block);
        p.setStateInformation (block.getData(), (int) block.getSize()); // back to defaults
    }

    // --- Melody: a short sung phrase ------------------------------------------
    {
        using namespace m2m::smoke;
        std::vector<float> s;
        silence (s, sr, 0.3);
        harmonicTone (s, sr, 220.00, 0.6, 0.30f);
        silence (s, sr, 0.15);
        harmonicTone (s, sr, 261.63, 0.45, 0.22f);
        harmonicTone (s, sr, 293.66, 0.4, 0.25f);
        silence (s, sr, 0.1);
        harmonicTone (s, sr, 329.63, 1.1, 0.30f, 35.0);
        silence (s, sr, 0.25);
        harmonicTone (s, sr, 246.94, 0.8, 0.2f, 15.0);
        setParam (p, m2m::params::id::mode, 0.0f);
        ok &= snapshot (p, s, dir.getChildFile ("melody.png"), w, h);
        ok &= snapshot (p, s, dir.getChildFile ("melody-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);
        ok &= snapshot (p, s, dir.getChildFile ("melody-advanced.png"), w, h, "Advanced");
        ok &= snapshot (p, s, dir.getChildFile ("melody-advanced-min.png"), MicToMidiEditor::minWidth,
                        MicToMidiEditor::minHeight, "Advanced");

        // Note lock with a tight Stability; then manual mode.
        setParam (p, m2m::params::id::melFollow, 1.0f);
        setParam (p, m2m::params::id::melStability, 0.8f);
        ok &= snapshot (p, s, dir.getChildFile ("melody-lock.png"), w, h);
        ok &= snapshot (p, s, dir.getChildFile ("melody-lock-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);
        setParam (p, m2m::params::id::melBendOn, 1.0f);
        setParam (p, m2m::params::id::melBendRange, 12.0f);
        ok &= snapshot (p, s, dir.getChildFile ("melody-bend.png"), w, h);
        ok &= snapshot (p, s, dir.getChildFile ("melody-bend-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);
        ok &= snapshot (p, s, dir.getChildFile ("melody-bend-advanced-min.png"), MicToMidiEditor::minWidth,
                        MicToMidiEditor::minHeight, "Advanced");
        setParam (p, m2m::params::id::melBendMode, 1.0f);
        setParam (p, m2m::params::id::melBendVibrato, 0.4f);
        ok &= snapshot (p, s, dir.getChildFile ("melody-bend-hold-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);
        setParam (p, m2m::params::id::melBendMode, 0.0f);
        setParam (p, m2m::params::id::melBendVibrato, 1.0f);
        setParam (p, m2m::params::id::melBendOn, 0.0f);
        setParam (p, m2m::params::id::melBendRange, 2.0f);
        setParam (p, m2m::params::id::melManual, 1.0f);
        ok &= snapshot (p, s, dir.getChildFile ("melody-manual-advanced.png"), w, h, "Advanced");
        setParam (p, m2m::params::id::melManual, 0.0f);
        setParam (p, m2m::params::id::melFollow, 0.0f);

        // Greyed (macro-driven) sliders show the value the macro applies,
        // without writing the stored parameters; Manual shows the stored ones.
        // Stored values are set away from every macro value on purpose.
        using namespace m2m::params;
        const std::array<std::pair<const char*, float>, 3> stored { { { id::melHysteresis, 120.0f },
                                                                      { id::melMinStableMs, 50.0f },
                                                                      { id::melMinNoteMs, 100.0f } } };
        for (auto [pid, v] : stored)
            setParam (p, pid, v);
        for (const float amount : { 0.0f, 0.4f, 0.8f })
        {
            setParam (p, id::melStability, amount);
            const auto m = m2m::applyStability ({}, amount);
            for (const bool manual : { false, true })
            {
                setParam (p, id::melManual, manual ? 1.0f : 0.0f);
                const auto name = juce::String ("melody-stability-") + juce::String (juce::roundToInt (amount * 100.0f))
                                  + (manual ? "-manual.png" : "-macro.png");
                bool shown = true;
                ok &= snapshot (p, s, dir.getChildFile (name), w, h, "Advanced", [&] (juce::Component& ed)
                {
                    const std::array<std::pair<const char*, double>, 3> expected { {
                        { "Hysteresis", manual ? 120.0 : (double) m.changeHysteresisCents },
                        { "Min stable", manual ? 50.0 : (double) m.minStableMs },
                        { "Min note", manual ? 100.0 : (double) m.minNoteMs } } };
                    for (auto [label, want] : expected)
                    {
                        auto* sl = findParamSlider (ed, label);
                        const bool match = sl != nullptr && std::abs (sl->getValue() - want) <= 0.5
                                           && sl->isEnabled() == manual;
                        if (! match)
                            std::cout << "  " << label << ": shows " << (sl ? sl->getValue() : -1.0) << ", expected "
                                      << want << "\n";
                        shown &= match;
                    }
                });
                bool untouched = true;
                for (auto [pid, v] : stored)
                    untouched &= std::abs (p.getState().getRawParameterValue (pid)->load() - v) < 1.0e-3f;
                std::cout << (shown && untouched ? "PASS" : "FAIL") << " stability "
                          << juce::roundToInt (amount * 100.0f) << " %, manual " << (manual ? "on" : "off")
                          << ": sliders show the " << (manual ? "stored" : "macro") << " values"
                          << (untouched ? "" : " (stored values CHANGED)") << "\n";
                ok &= shown && untouched;
            }
        }
        setParam (p, id::melManual, 0.0f);
        for (auto pid : { id::melHysteresis, id::melMinStableMs, id::melMinNoteMs })
        {
            auto* param = p.getState().getParameter (pid);
            param->setValueNotifyingHost (param->getDefaultValue());
        }
        setParam (p, m2m::params::id::melStability, m2m::kStabilityDefault);
    }

    // --- Listen for key: sing an A minor tune, see the suggestion, Apply -------
    {
        using namespace m2m::smoke;
        using namespace m2m::params;
        setParam (p, id::mode, 0.0f);
        setParam (p, id::melScale, 5.0f); // Minor Pentatonic, root C: Apply keeps the type, moves the root
        setParam (p, id::melRoot, 0.0f);
        std::vector<float> tune;
        for (int rep = 0; rep < 2; ++rep)
            for (auto [midi, sec] : { std::pair { 57, 0.6 }, { 60, 0.3 }, { 64, 0.5 }, { 62, 0.25 }, { 60, 0.25 },
                                      { 59, 0.25 }, { 57, 0.5 }, { 64, 0.4 }, { 65, 0.25 }, { 67, 0.25 }, { 69, 0.6 } })
            {
                harmonicTone (tune, sr, 440.0 * std::exp2 ((midi - 69) / 12.0), sec, 0.28f, 15.0);
                silence (tune, sr, 0.05);
            }
        const auto sing = [&p, &tune] (juce::Component&)
        {
            // In ~0.2 s pieces (whole blocks: feed() pads a short last block
            // with silence), with the editor's timer running in between.
            const size_t piece = (size_t) blockSize * 37;
            for (size_t pos = 0; pos < tune.size(); pos += piece)
            {
                feed (p, std::vector<float> (tune.begin() + (std::ptrdiff_t) pos,
                                             tune.begin() + (std::ptrdiff_t) std::min (tune.size(), pos + piece)));
                juce::MessageManager::getInstance()->runDispatchLoopUntil (40);
            }
        };
        const auto notesBefore = p.getNotesSent();
        p.startKeyListening();
        ok &= snapshot (p, {}, dir.getChildFile ("melody-key-listening.png"), w, h);
        bool suggested = false, applied = false;
        ok &= snapshot (p, {}, dir.getChildFile ("melody-key.png"), w, h, {}, [&] (juce::Component& ed)
        {
            sing (ed);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            auto* apply = findButton (ed, "Apply");
            suggested = apply != nullptr && apply->isEnabled() && findLabelContaining (ed, "A minor") != nullptr;
        });
        p.startKeyListening();
        ok &= snapshot (p, {}, dir.getChildFile ("melody-key-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight,
                        {}, [&] (juce::Component& ed) { sing (ed); });
        setParam (p, id::melBendOn, 1.0f);
        p.startKeyListening();
        ok &= snapshot (p, {}, dir.getChildFile ("melody-key-bend-min.png"), MicToMidiEditor::minWidth,
                        MicToMidiEditor::minHeight, {}, [&] (juce::Component& ed)
        {
            sing (ed);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            if (auto* apply = findButton (ed, "Apply"))
                apply->triggerClick();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            const auto raw = [&p] (const char* pid) { return p.getState().getRawParameterValue (pid)->load(); };
            applied = juce::roundToInt (raw (id::melScale)) == 5 && juce::roundToInt (raw (id::melRoot)) == 9
                      && ! p.isKeyListening();
        });
        std::cout << (suggested ? "PASS" : "FAIL") << " Listen for key suggests A minor\n";
        std::cout << (applied ? "PASS" : "FAIL") << " Apply sets A (Minor Pentatonic kept) and stops listening\n";
        std::cout << (p.getNotesSent() > notesBefore ? "PASS" : "FAIL") << " notes were sent while listening\n";
        ok &= suggested && applied && p.getNotesSent() > notesBefore;
        p.stopKeyListening();
        setParam (p, id::melBendOn, 0.0f);
        setParam (p, id::melScale, 0.0f);
        setParam (p, id::melRoot, 0.0f);
    }

    // --- Beatbox: calibrate a few kicks, then a groove ------------------------
    {
        using namespace m2m::smoke;
        setParam (p, m2m::params::id::mode, 1.0f);
        feed (p, std::vector<float> (blockSize, 0.0f));

        p.beginCalibration (m2m::DrumClass::Kick);
        std::vector<float> cal;
        for (int i = 0; i < 4; ++i)
        {
            silence (cal, sr, 0.2);
            kick (cal, sr, 0.5f);
        }
        feed (p, cal);
        p.endCalibration();

        std::vector<float> s;
        for (int bar = 0; bar < 2; ++bar)
        {
            silence (s, sr, 0.1); kick (s, sr, 0.6f);
            silence (s, sr, 0.05); hat (s, sr);
            silence (s, sr, 0.15); snare (s, sr, 0.5f);
            silence (s, sr, 0.1); hat (s, sr, 0.05, 0.008, 0.3f);
            silence (s, sr, 0.1); hat (s, sr, 0.35, 0.065, 0.4f);
        }
        silence (s, sr, 0.2);
        ok &= snapshot (p, s, dir.getChildFile ("beatbox.png"), w, h);
        ok &= snapshot (p, s, dir.getChildFile ("beatbox-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);

        // Mid-calibration view.
        p.beginCalibration (m2m::DrumClass::Snare);
        std::vector<float> c2;
        for (int i = 0; i < 3; ++i)
        {
            silence (c2, sr, 0.2);
            snare (c2, sr, 0.5f);
        }
        ok &= snapshot (p, c2, dir.getChildFile ("beatbox-calibrating.png"), w, h);
        p.cancelCalibration();
        feed (p, std::vector<float> (blockSize, 0.0f));
    }

    // --- Record take: recording, saved panel, note editor, error ----------------
    {
        using namespace m2m::smoke;
        setParam (p, m2m::params::id::mode, 0.0f);
        p.getTakeRecorder().setTakesRoot (dir.getChildFile ("takes"));
        std::vector<float> s;
        silence (s, sr, 0.2);
        harmonicTone (s, sr, 220.00, 0.8, 0.30f);
        silence (s, sr, 0.2);
        harmonicTone (s, sr, 293.66, 0.6, 0.25f);

        juce::String err;
        ok &= p.startTake (err);
        feed (p, std::vector<float> ((size_t) (sr * 71), 0.0f)); // 1:11 elapsed
        ok &= snapshot (p, s, dir.getChildFile ("take-recording.png"), w, h);
        ok &= snapshot (p, s, dir.getChildFile ("take-recording-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);
        p.stopTake();
        feed (p, std::vector<float> (blockSize, 0.0f));
        for (int i = 0; i < 500 && p.getTakeRecorder().isActive(); ++i)
            juce::Thread::sleep (10);

        // The editor shows the saved-take panel when it picks up the result;
        // re-post it for each snapshot by recording short takes.
        const auto savedTake = [&p] (std::vector<float> audio)
        {
            juce::String e;
            p.startTake (e);
            feed (p, audio);
            p.stopTake();
            feed (p, std::vector<float> (blockSize, 0.0f));
            for (int i = 0; i < 500 && p.getTakeRecorder().isActive(); ++i)
                juce::Thread::sleep (10);
        };
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
        savedTake (s);
        ok &= snapshot (p, {}, dir.getChildFile ("take-saved.png"), w, h);
        savedTake (s);
        ok &= snapshot (p, {}, dir.getChildFile ("take-saved-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight);
        savedTake (s);
        ok &= snapshot (p, {}, dir.getChildFile ("take-note.png"), w, h, "Add note...", [] (juce::Component& ed)
        {
            if (auto* te = findChild<juce::TextEditor> (ed))
                te->setText ("Sang a slow C major scale; the E came out as F and two notes doubled.");
        });
        savedTake (s);
        ok &= snapshot (p, {}, dir.getChildFile ("take-note-min.png"), MicToMidiEditor::minWidth, MicToMidiEditor::minHeight,
                        "Add note...");
        setParam (p, m2m::params::id::mode, 1.0f);
        feed (p, std::vector<float> (blockSize, 0.0f));
        ok &= p.startTake (err);
        feed (p, std::vector<float> ((size_t) (sr * 3), 0.0f));
        ok &= snapshot (p, {}, dir.getChildFile ("take-recording-beatbox.png"), w, h);
        p.stopTake();
        feed (p, std::vector<float> (blockSize, 0.0f));
        for (int i = 0; i < 500 && p.getTakeRecorder().isActive(); ++i)
            juce::Thread::sleep (10);
        ok &= snapshot (p, {}, dir.getChildFile ("take-saved-beatbox-min.png"), MicToMidiEditor::minWidth,
                        MicToMidiEditor::minHeight);
        setParam (p, m2m::params::id::mode, 0.0f);

        // The take folder cannot be created (a file is in the way): error panel.
        const auto blocker = dir.getChildFile ("takes-blocker");
        blocker.replaceWithText ("x");
        p.getTakeRecorder().setTakesRoot (blocker.getChildFile ("MICtoMIDI Takes"));
        ok &= snapshot (p, s, dir.getChildFile ("take-error.png"), w, h, "Record take");
        ok &= snapshot (p, s, dir.getChildFile ("take-error-min.png"), MicToMidiEditor::minWidth,
                        MicToMidiEditor::minHeight, "Record take");
        ok &= ! p.getTakeRecorder().isActive();
        blocker.deleteFile();
        p.getTakeRecorder().setTakesRoot (dir.getChildFile ("takes"));
    }

    p.releaseResources();
    plugin.reset();
    return ok ? 0 : 1;
}
