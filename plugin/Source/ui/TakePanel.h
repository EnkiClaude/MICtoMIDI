#pragma once

#include "Controls.h"

namespace m2m::ui
{

/** Small panel shown after a take was saved (or failed): "Saved take:
    <name>" with Show in Finder, Add note... (writes take.json's "notes")
    and a close button. */
class TakePanel final : public juce::Component
{
public:
    TakePanel();

    void showSaved (const juce::File& folder);
    void showError (const juce::String& message);
    void dismiss();

    /** Height for the current state (collapsed or with the note editor). */
    int getPreferredHeight() const noexcept;
    static constexpr int preferredWidth = 470;

    /** Called when the preferred height changes (the editor re-lays out). */
    std::function<void()> onLayoutChanged;

    /** Writes the note; returns an error message or "". Set by the editor. */
    std::function<juce::String (const juce::File&, const juce::String&)> writeNote;

    void paint (juce::Graphics&) override;
    void resized() override;

    juce::TextEditor& getNoteEditor() noexcept { return noteEditor; }
    juce::Button& getAddNoteButton() noexcept { return addNote; }

private:
    void setEditing (bool editing);

    juce::File folder;
    bool isError = false, editing = false;
    juce::Label title, detail;
    juce::TextButton reveal, addNote { "Add note..." }, saveNote { "Save note" }, cancelNote { "Cancel" };
    juce::TextButton close { juce::String::fromUTF8 ("\xc3\x97") };
    juce::TextEditor noteEditor;
};

} // namespace m2m::ui
