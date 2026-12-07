#include "TakePanel.h"

namespace m2m::ui
{

namespace
{
#if JUCE_MAC
    constexpr const char* revealText = "Show in Finder";
#elif JUCE_WINDOWS
    constexpr const char* revealText = "Show in Explorer";
#else
    constexpr const char* revealText = "Show folder";
#endif
    constexpr int rowHeight = 26;
    constexpr int noteHeight = 70;
}

TakePanel::TakePanel()
{
    styleLabel (title, 13.0f, colours::text);
    title.setFont (fonts::bold (13.0f));
    styleLabel (detail, 11.5f, colours::textFaint);
    addAndMakeVisible (title);
    addAndMakeVisible (detail);

    reveal.setButtonText (revealText);
    reveal.setTooltip ("Open the take folder. Zip it and send it to us.");
    reveal.onClick = [this] { folder.revealToUser(); }; // selects the folder: right-click > Compress
    addNote.setTooltip ("Describe what you sang and what went wrong (saved in take.json)");
    addNote.onClick = [this] { setEditing (true); };
    saveNote.onClick = [this]
    {
        if (writeNote)
        {
            const auto err = writeNote (folder, noteEditor.getText());
            detail.setText (err.isEmpty() ? juce::String ("Note saved in take.json. Zip the folder and send it.") : err,
                            juce::dontSendNotification);
            detail.setColour (juce::Label::textColourId, err.isEmpty() ? colours::good : colours::bad);
        }
        setEditing (false);
    };
    cancelNote.onClick = [this] { setEditing (false); };
    close.setTooltip ("Close");
    close.onClick = [this] { dismiss(); };
    for (auto* b : { &reveal, &addNote, &saveNote, &cancelNote, &close })
        addAndMakeVisible (*b);

    noteEditor.setMultiLine (true, true);
    noteEditor.setReturnKeyStartsNewLine (true);
    noteEditor.setTextToShowWhenEmpty ("What did you sing or beatbox, and what went wrong?", colours::textFaint);
    noteEditor.setColour (juce::TextEditor::backgroundColourId, colours::background);
    noteEditor.setColour (juce::TextEditor::outlineColourId, colours::outline);
    noteEditor.setColour (juce::TextEditor::focusedOutlineColourId, colours::melody);
    noteEditor.setColour (juce::TextEditor::textColourId, colours::text);
    noteEditor.setFont (fonts::regular (13.0f));
    addChildComponent (noteEditor);

    setVisible (false);
    setEditing (false);
}

void TakePanel::showSaved (const juce::File& f)
{
    folder = f;
    isError = false;
    noteEditor.clear();
    title.setText ("Saved take: " + f.getFileName(), juce::dontSendNotification);
    title.setTooltip (f.getFullPathName());
    detail.setText ("Add a note, then zip the folder and send it.", juce::dontSendNotification);
    detail.setColour (juce::Label::textColourId, colours::textFaint);
    setEditing (false);
    setVisible (true);
}

void TakePanel::showError (const juce::String& message)
{
    folder = juce::File();
    isError = true;
    title.setText ("Could not record the take", juce::dontSendNotification);
    title.setTooltip ({});
    detail.setText (message, juce::dontSendNotification);
    detail.setColour (juce::Label::textColourId, colours::bad);
    setEditing (false);
    setVisible (true);
}

void TakePanel::dismiss()
{
    setEditing (false);
    setVisible (false);
}

void TakePanel::setEditing (bool e)
{
    editing = e && ! isError;
    noteEditor.setVisible (editing);
    saveNote.setVisible (editing);
    cancelNote.setVisible (editing);
    reveal.setVisible (! isError);
    addNote.setVisible (! isError && ! editing);
    if (editing)
        noteEditor.grabKeyboardFocus();
    resized();
    if (onLayoutChanged)
        onLayoutChanged();
}

int TakePanel::getPreferredHeight() const noexcept
{
    return 10 + 22 + 6 + rowHeight + (editing ? 6 + noteHeight + 6 + rowHeight : 0) + 10;
}

void TakePanel::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (colours::panelHi);
    g.fillRoundedRectangle (b, 6.0f);
    g.setColour (isError ? colours::bad : colours::good.withAlpha (0.7f));
    g.drawRoundedRectangle (b, 6.0f, 1.0f);
}

void TakePanel::resized()
{
    // Row 1: title + close. Row 2: hint, Show folder, Add note...
    // (editing: note field, then Cancel / Save note).
    auto r = getLocalBounds().reduced (12, 10);
    auto top = r.removeFromTop (22);
    close.setBounds (top.removeFromRight (22));
    top.removeFromRight (6);
    title.setBounds (top);

    r.removeFromTop (6);
    auto second = r.removeFromTop (rowHeight);
    if (! isError)
    {
        if (addNote.isVisible())
        {
            addNote.setBounds (second.removeFromRight (96));
            second.removeFromRight (6);
        }
        reveal.setBounds (second.removeFromRight (116));
        second.removeFromRight (8);
    }
    detail.setBounds (second);

    if (editing)
    {
        r.removeFromTop (6);
        noteEditor.setBounds (r.removeFromTop (noteHeight));
        r.removeFromTop (6);
        auto buttons = r.removeFromTop (rowHeight);
        saveNote.setBounds (buttons.removeFromRight (96));
        buttons.removeFromRight (6);
        cancelNote.setBounds (buttons.removeFromRight (80));
    }
}

} // namespace m2m::ui
