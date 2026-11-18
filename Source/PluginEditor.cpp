#include "PluginEditor.h"

using namespace ui;

namespace
{
    const juce::String audioWildcards  = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg";
    const juce::String audioExtensions = "wav;aif;aiff;flac;mp3;ogg";
    constexpr float padClickVelocity = 0.8f;

    juce::String noteNameFor (int note)
    {
        return juce::MidiMessage::getMidiNoteName (note, true, true, 3);
    }

    // Box background, thin outline and corner brackets in an accent colour.
    void drawFrame (juce::Graphics& g, juce::Rectangle<float> b, juce::Colour accent, float strength)
    {
        g.setColour (boxColour);
        g.fillRect (b);
        g.setColour (boxOutline.interpolatedWith (accent, 0.15f + 0.6f * strength));
        g.drawRect (b, 1.0f);

        g.setColour (accent.withAlpha (0.45f + 0.55f * strength));
        const auto r = b.reduced (3.0f);
        const float len = 9.0f, thick = 2.0f;

        g.drawLine (r.getX(), r.getY(), r.getX() + len, r.getY(), thick);
        g.drawLine (r.getX(), r.getY(), r.getX(), r.getY() + len, thick);
        g.drawLine (r.getRight(), r.getY(), r.getRight() - len, r.getY(), thick);
        g.drawLine (r.getRight(), r.getY(), r.getRight(), r.getY() + len, thick);
        g.drawLine (r.getX(), r.getBottom(), r.getX() + len, r.getBottom(), thick);
        g.drawLine (r.getX(), r.getBottom(), r.getX(), r.getBottom() - len, thick);
        g.drawLine (r.getRight(), r.getBottom(), r.getRight() - len, r.getBottom(), thick);
        g.drawLine (r.getRight(), r.getBottom(), r.getRight(), r.getBottom() - len, thick);
    }
}

//==============================================================================
SamplePad::SamplePad (int slotIndex) : slot (slotIndex)
{
}

void SamplePad::setInfo (const juce::String& noteName, const juce::String& fileName, bool selected, bool missing)
{
    note = noteName;
    file = fileName;
    isSelected = selected;
    isMissing = missing;
    repaint();
}

void SamplePad::setFlash (float amount)
{
    if (std::abs (amount - flash) > 0.01f)
    {
        flash = amount;
        repaint();
    }
}

void SamplePad::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds().toFloat().reduced (1.0f);

    // Selected pads glow phosphor; a hit flashes red.
    auto fill = boxColour.interpolatedWith (phosphorColour, isSelected ? 0.14f : 0.0f);
    fill = fill.interpolatedWith (glitchColour, 0.55f * flash);
    g.setColour (fill);
    g.fillRect (b);

    const auto accent = flash > 0.05f ? glitchColour : phosphorColour;
    drawFrame (g, b, accent, juce::jmax (isSelected ? 0.4f : 0.0f, flash));

    // Two lines: the MIDI note on top, the sample's file name below.
    auto text = getLocalBounds().reduced (10, 6);
    auto top = text.removeFromTop (text.getHeight() / 2);

    g.setFont (mono (13.0f));
    g.setColour (isSelected ? phosphorColour : textColour);
    g.drawText (note, top, juce::Justification::centredLeft, false);

    g.setFont (mono (11.0f, false));
    if (isMissing)
    {
        g.setColour (glitchColour);
        g.drawText ("MISSING " + file, text, juce::Justification::centredLeft, true);
        return;
    }

    g.setColour (file.isEmpty() ? boxOutline.brighter (0.6f) : textColour.withAlpha (0.85f));
    g.drawText (file.isEmpty() ? "empty" : file, text, juce::Justification::centredLeft, true);
}

void SamplePad::mouseDown (const juce::MouseEvent& e)
{
    if (onClicked)
        onClicked (slot);

    if (e.mods.isPopupMenu())
    {
        if (onContextMenu)
            onContextMenu (slot);

        return;
    }

    pressed = true;

    if (onPressed)
        onPressed (slot);
}

void SamplePad::mouseUp (const juce::MouseEvent&)
{
    if (! pressed)
        return;

    pressed = false;

    if (onReleased)
        onReleased (slot);
}

bool SamplePad::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File (f).hasFileExtension (audioExtensions))
            return true;

    return false;
}

void SamplePad::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.isEmpty() || ! onFileDropped)
        return;

    onFileDropped (slot, juce::File (files[0]));
}

//==============================================================================
GlitchDrumEditor::GlitchDrumEditor (GlitchDrumProcessor& p)
    : AudioProcessorEditor (p),
      glitchProcessor (p),
      titleBox ("ANCIENT GLITCH"),
      mainPage (p.apvts,
                "MAIN",
                phosphorColour,
                { { "gain",  "Gain",    phosphorColour },
                  { "pitch", "Pitch",   phosphorColour, false, false, {}, "st" },
                  { "decay", "Decay",   phosphorColour, false, false, {}, "ms" },
                  { "reverse", "Reverse", accentColour, true } },
                2),
      stutterPage (p.apvts,
                   "STUTTER",
                   glitchColour,
                   { { "slice",   "Slice",   glitchColour, false, false, {}, "ms" },
                     { "repeats", "Repeats", glitchColour, false, false, {}, "x" },
                     { "start",   "Start",   glitchColour } },
                   3),
      crushPage (p.apvts,
                 "CRUSH",
                 stereoColour,
                 { { "bits",       "Bits",     stereoColour, false, false, {}, "bit" },
                   { "downsample", "Rate Div", stereoColour, false, false, {}, "x" } },
                 2),
      chaosPage (p.apvts,
                 "CHAOS",
                 accentColour,
                 { { "chaos", "Chaos", accentColour } },
                 1)
{
    setLookAndFeel (&lookAndFeel);

    // The thumbnail reads audio files through this manager, so it needs the basic formats.
    formatManager.registerBasicFormats();
    thumbnail.addChangeListener (this);

    // Presets: the dropdown applies a preset's values to the glitch knobs.
    presetBox.addItemList (GlitchDrumProcessor::getPresetNames(), 1);
    presetBox.setSelectedItemIndex (glitchProcessor.getCurrentPreset(), juce::dontSendNotification);
    presetBox.onChange = [this] { glitchProcessor.applyPreset (presetBox.getSelectedItemIndex()); };

    presetLabel.setText ("PRESET", juce::dontSendNotification);
    presetLabel.setJustificationType (juce::Justification::centredRight);
    presetLabel.setFont (mono (14.0f));
    presetLabel.setColour (juce::Label::textColourId, phosphorColour);

    sampleLabel.setFont (mono (14.0f));
    sampleLabel.setColour (juce::Label::textColourId, textColour);

    loadButton.setColour (juce::TextButton::buttonColourId, boxColour.brighter (0.05f));
    loadButton.setColour (juce::TextButton::buttonOnColourId, phosphorColour.withAlpha (0.25f));
    loadButton.setColour (juce::TextButton::textColourOffId, phosphorColour);
    loadButton.setColour (juce::TextButton::textColourOnId, textColour);
    loadButton.onClick = [this] { chooseSample(); };

    clearButton.setColour (juce::TextButton::buttonColourId, boxColour.brighter (0.05f));
    clearButton.setColour (juce::TextButton::buttonOnColourId, glitchColour.withAlpha (0.25f));
    clearButton.setColour (juce::TextButton::textColourOffId, glitchColour);
    clearButton.setColour (juce::TextButton::textColourOnId, textColour);
    clearButton.onClick = [this] { removeSlot (selectedSlot); };

    // Themed keyboard, showing only the pad range.
    keyboard.setAvailableRange (GlitchDrumProcessor::baseNote,
                                GlitchDrumProcessor::baseNote + GlitchDrumProcessor::numSlots - 1);
    keyboard.setColour (juce::MidiKeyboardComponent::whiteNoteColourId, boxColour.brighter (0.25f));
    keyboard.setColour (juce::MidiKeyboardComponent::blackNoteColourId, backgroundColour);
    keyboard.setColour (juce::MidiKeyboardComponent::keySeparatorLineColourId, boxOutline);
    keyboard.setColour (juce::MidiKeyboardComponent::keyDownOverlayColourId, glitchColour);
    keyboard.setColour (juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, phosphorColour.withAlpha (0.25f));
    keyboard.setColour (juce::MidiKeyboardComponent::textLabelColourId, textColour);

    for (int i = 0; i < GlitchDrumProcessor::numSlots; ++i)
    {
        auto pad = std::make_unique<SamplePad> (i);
        pad->onClicked = [this] (int slot) { selectSlot (slot); };
        pad->onContextMenu = [this] (int slot) { showPadMenu (slot); };

        // Pads play through the same keyboard state as the on-screen keys, so a click is an
        // ordinary note-on as far as the engine is concerned.
        pad->onPressed  = [this] (int slot) { glitchProcessor.keyboardState.noteOn (1, GlitchDrumProcessor::baseNote + slot, padClickVelocity); };
        pad->onReleased = [this] (int slot) { glitchProcessor.keyboardState.noteOff (1, GlitchDrumProcessor::baseNote + slot, 0.0f); };
        pad->onFileDropped = [this] (int slot, const juce::File& file) { loadFileIntoSlot (slot, file); };
        addAndMakeVisible (*pad);
        pads.push_back (std::move (pad));
    }

    for (auto* c : { static_cast<juce::Component*> (&titleBox), static_cast<juce::Component*> (&presetLabel),
                     static_cast<juce::Component*> (&presetBox), static_cast<juce::Component*> (&sampleLabel),
                     static_cast<juce::Component*> (&loadButton), static_cast<juce::Component*> (&clearButton),
                     static_cast<juce::Component*> (&mainPage),
                     static_cast<juce::Component*> (&stutterPage), static_cast<juce::Component*> (&crushPage),
                     static_cast<juce::Component*> (&chaosPage), static_cast<juce::Component*> (&keyboard),
                     static_cast<juce::Component*> (&scanlines) })
        addAndMakeVisible (c);

    // Pick up hit counts from the audio thread so pads flash on play.
    for (int i = 0; i < GlitchDrumProcessor::numSlots; ++i)
        lastHitCounts[(size_t) i] = glitchProcessor.getPadHits (i);

    startTimerHz (30);

    refreshFromProcessor();

    // Set the size last: this triggers resized(), which needs all controls created.
    setSize (1040, 760);
}

GlitchDrumEditor::~GlitchDrumEditor()
{
    thumbnail.removeChangeListener (this);
    setLookAndFeel (nullptr);
}

//==============================================================================
void GlitchDrumEditor::paint (juce::Graphics& g)
{
    g.fillAll (backgroundColour);

    // Pads frame.
    drawFrame (g, padsBounds.toFloat(), phosphorColour, 0.25f);

    // Waveform display.
    drawFrame (g, waveformBounds.toFloat(), phosphorColour, 0.5f);

    if (thumbnail.getNumChannels() == 0)
    {
        g.setFont (mono (14.0f));
        g.setColour (boxOutline.brighter (0.6f));
        g.drawText ("NO SIGNAL - select a pad and load a sample, or drop a file on it",
                    waveformBounds.reduced (14, 0), juce::Justification::centred, true);
    }
    else
    {
        g.setColour (phosphorColour);
        thumbnail.drawChannels (g, waveformBounds.reduced (16), 0.0, thumbnail.getTotalLength(), 1.0f);
    }
}

void GlitchDrumEditor::resized()
{
    if (pads.size() < (size_t) GlitchDrumProcessor::numSlots)  // controls not created yet
        return;

    const int margin = 16;
    const int gap = 12;
    auto area = getLocalBounds().reduced (margin);

    // Top row: title on the left, preset dropdown on the right.
    auto top = area.removeFromTop (50);
    titleBox.setBounds (top.removeFromLeft (420));
    presetBox.setBounds (top.removeFromRight (300).reduced (0, 9));
    top.removeFromRight (10);
    presetLabel.setBounds (top.removeFromRight (90));

    area.removeFromTop (gap - 4);

    // Sample name and load button.
    auto sampleRow = area.removeFromTop (34);
    loadButton.setBounds (sampleRow.removeFromRight (130).reduced (0, 2));
    sampleRow.removeFromRight (8);
    clearButton.setBounds (sampleRow.removeFromRight (110).reduced (0, 2));
    sampleLabel.setBounds (sampleRow.reduced (8, 0));

    area.removeFromTop (gap - 4);

    // Body: 4x4 pads on the left, waveform on the right.
    auto body = area.removeFromTop (300);
    padsBounds = body.removeFromLeft (480);
    body.removeFromLeft (gap);
    waveformBounds = body;

    auto gridArea = padsBounds.reduced (12);
    for (int row = 0; row < 4; ++row)
    {
        auto rowArea = gridArea.removeFromTop (gridArea.getHeight() / (4 - row));

        for (int col = 0; col < 4; ++col)
        {
            auto cell = rowArea.removeFromLeft (rowArea.getWidth() / (4 - col));
            const int slot = (3 - row) * 4 + col;   // lowest notes at the bottom-left
            pads[(size_t) slot]->setBounds (cell.reduced (4));
        }
    }

    area.removeFromTop (gap - 4);

    // Four knob panels side by side.
    auto pages = area.removeFromTop (230);
    const int pageWidth = (pages.getWidth() - 3 * gap) / 4;
    mainPage.setBounds (pages.removeFromLeft (pageWidth));
    pages.removeFromLeft (gap);
    stutterPage.setBounds (pages.removeFromLeft (pageWidth));
    pages.removeFromLeft (gap);
    crushPage.setBounds (pages.removeFromLeft (pageWidth));
    pages.removeFromLeft (gap);
    chaosPage.setBounds (pages);

    area.removeFromTop (gap - 4);
    keyboard.setBounds (area);

    scanlines.setBounds (getLocalBounds());
}

//==============================================================================
bool GlitchDrumEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File (f).hasFileExtension (audioExtensions))
            return true;

    return false;
}

void GlitchDrumEditor::filesDropped (const juce::StringArray& files, int, int)
{
    if (files.isEmpty())
        return;

    loadFileIntoSlot (selectedSlot, juce::File (files[0]));
}

void GlitchDrumEditor::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &thumbnail)
        repaint();
}

void GlitchDrumEditor::timerCallback()
{
    glitchProcessor.releaseRetiredSamples();

    // A project was loaded, or a background load finished: bring the pads and waveform up to date.
    if (glitchProcessor.getSampleRevision() != lastRevision)
        refreshFromProcessor();

    for (int i = 0; i < GlitchDrumProcessor::numSlots; ++i)
    {
        const auto index = (size_t) i;
        const auto hits = glitchProcessor.getPadHits (i);

        if (hits != lastHitCounts[index])
        {
            lastHitCounts[index] = hits;
            padFlash[index] = 1.0f;
        }
        else
        {
            padFlash[index] *= 0.82f;
        }

        pads[index]->setFlash (padFlash[index] < 0.02f ? 0.0f : padFlash[index]);
    }
}

//==============================================================================
void GlitchDrumEditor::chooseSample()
{
    const int slot = selectedSlot;   // the pad that was selected when LOAD was pressed
    chooser = std::make_unique<juce::FileChooser> ("Choose a sample", juce::File(), audioWildcards);

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this, slot] (const juce::FileChooser& fc)
                          {
                              const auto file = fc.getResult();

                              if (file.existsAsFile())
                                  loadFileIntoSlot (slot, file);
                          });
}

void GlitchDrumEditor::removeSlot (int slot)
{
    glitchProcessor.removeSample (slot);
    refreshFromProcessor();
}

void GlitchDrumEditor::showPadMenu (int slot)
{
    const bool hasSomething = glitchProcessor.getSample (slot) != nullptr
                              || glitchProcessor.getMissingPath (slot).isNotEmpty();

    juce::PopupMenu menu;
    menu.addItem (1, "Load sample...");
    menu.addItem (2, "Remove sample", hasSomething);

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (pads[(size_t) slot].get()),
                        [safe = juce::Component::SafePointer<GlitchDrumEditor> (this), slot] (int choice)
                        {
                            if (safe == nullptr)
                                return;

                            if (choice == 1)
                                safe->chooseSample();
                            else if (choice == 2)
                                safe->removeSlot (slot);
                        });
}

void GlitchDrumEditor::selectSlot (int slot)
{
    // Pads are played by clicking, so this runs on every hit: don't redo the waveform for the same pad.
    if (slot == selectedSlot)
        return;

    selectedSlot = slot;
    refreshFromProcessor();
}

void GlitchDrumEditor::loadFileIntoSlot (int slot, const juce::File& file)
{
    sampleLabel.setText ("Loading " + file.getFileName() + "...", juce::dontSendNotification);

    // Decoding happens off the message thread, so a long mp3 can't freeze the window.
    glitchProcessor.loadSampleAsync (slot, file,
        [safe = juce::Component::SafePointer<GlitchDrumEditor> (this), slot, file] (bool ok)
        {
            if (safe == nullptr)
                return;

            if (! ok)
            {
                safe->showSelectedSlot();
                safe->sampleLabel.setText ("Could not read " + file.getFileName()
                                               + " (unsupported, or longer than "
                                               + juce::String ((int) GlitchDrumProcessor::maxSampleSeconds) + " s)",
                                           juce::dontSendNotification);
                return;
            }

            safe->selectedSlot = slot;
            safe->refreshFromProcessor();
        });
}

void GlitchDrumEditor::refreshFromProcessor()
{
    lastRevision = glitchProcessor.getSampleRevision();
    showSelectedSlot();
    refreshPads();
}

void GlitchDrumEditor::showSelectedSlot()
{
    const auto note = noteNameFor (GlitchDrumProcessor::baseNote + selectedSlot);
    const auto sample = glitchProcessor.getSample (selectedSlot);
    const auto missing = glitchProcessor.getMissingPath (selectedSlot);

    thumbnail.clear();
    clearButton.setEnabled (sample != nullptr || missing.isNotEmpty());

    if (sample != nullptr)
    {
        sampleLabel.setText (note + ": " + sample->name, juce::dontSendNotification);

        // The waveform comes from the audio in memory, so it is right even if the file has moved.
        thumbnail.reset (sample->audio.getNumChannels(), sample->sampleRate, sample->audio.getNumSamples());
        thumbnail.addBlock (0, sample->audio, 0, sample->audio.getNumSamples());
    }
    else if (missing.isNotEmpty())
    {
        sampleLabel.setText (note + ": MISSING " + juce::File (missing).getFileName()
                                 + " - press LOAD to choose it again",
                             juce::dontSendNotification);
    }
    else
    {
        sampleLabel.setText (note + ": empty", juce::dontSendNotification);
    }

    repaint();
}

void GlitchDrumEditor::refreshPads()
{
    for (int i = 0; i < GlitchDrumProcessor::numSlots; ++i)
    {
        const auto sample = glitchProcessor.getSample (i);
        const auto missing = glitchProcessor.getMissingPath (i);

        const auto name = sample != nullptr ? sample->name
                                            : (missing.isNotEmpty() ? juce::File (missing).getFileName() : juce::String());

        pads[(size_t) i]->setInfo (noteNameFor (GlitchDrumProcessor::baseNote + i), name,
                                   i == selectedSlot, sample == nullptr && missing.isNotEmpty());
    }
}
