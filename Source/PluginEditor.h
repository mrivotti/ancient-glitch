#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include "AncientUI.h"
#include "Header.h"
#include "PluginProcessor.h"

// One pad: shows its MIDI note and sample name, flashes when hit,
// and accepts clicks and file drops.
class SamplePad : public juce::Component,
                  public juce::FileDragAndDropTarget
{
public:
    explicit SamplePad (int slotIndex);

    void setInfo (const juce::String& noteName, const juce::String& fileName, bool selected, bool missing);
    void setFlash (float amount);

    std::function<void (int)> onClicked;       // left or right press: select this pad
    std::function<void (int)> onPressed;       // left press: play the pad
    std::function<void (int)> onReleased;
    std::function<void (int)> onContextMenu;   // right press
    std::function<void (int, const juce::File&)> onFileDropped;

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    int slot;
    juce::String note, file;
    bool isSelected = false;
    bool pressed = false;     // a left press is down, so a release must send a note-off
    bool isMissing = false;   // the project refers to a file that could not be loaded
    float flash = 0.0f;
};

// The whole interface in the current skin. Colours are read when the controls are built, so a skin change
// builds a new panel (the editor below owns one).
class GlitchDrumPanel : public juce::Component,
                        public juce::FileDragAndDropTarget,
                        private juce::ChangeListener,
                        private juce::Timer
{
public:
    explicit GlitchDrumPanel (GlitchDrumProcessor&);
    ~GlitchDrumPanel() override;

    static constexpr int designWidth = 1200, designHeight = 840;

    std::function<void (int skin)> onSkinChosen;   // the skin picker was used
    std::function<void (int size)> onFontSizeChosen;   // the font size was changed

    void paint (juce::Graphics&) override;
    void resized() override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;

    void chooseSample();
    void removeSlot (int slot);
    void showPadMenu (int slot);
    void selectSlot (int slot);
    void loadFileIntoSlot (int slot, const juce::File& file);
    void refreshFromProcessor();
    void showSelectedSlot();
    void refreshPads();

    void startNewBank();
    void saveBankAs();
    void saveBankTo (const juce::File&);
    void chooseBank();
    void stepBank (int direction);
    void loadBankFile (const juce::File&);
    void confirmReplacingPads (const juce::String& consequence, std::function<void()> proceed);
    void ask (const juce::String& title, const juce::String& message, const juce::String& yes, std::function<void()> proceed);
    void showBankName();

    GlitchDrumProcessor& glitchProcessor;

    // Declared early so it outlives every component that uses it.
    ui::AncientLookAndFeel lookAndFeel;

    juce::AudioFormatManager formatManager;
    juce::AudioThumbnailCache thumbnailCache { 4 };
    juce::AudioThumbnail thumbnail { 512, formatManager, thumbnailCache };

    ancient::theme::HeaderBar header;
    juce::Label sampleLabel;
    juce::TextButton loadButton { "LOAD" };
    juce::TextButton clearButton { "CLEAR" };

    juce::Label bankLabel;
    juce::TextButton prevBankButton { "<" }, nextBankButton { ">" };
    juce::TextButton newBankButton { "NEW BANK" }, saveBankButton { "SAVE BANK" }, loadBankButton { "LOAD BANK" };
    juce::String bankMessage;   // an error or progress note, shown in place of the bank's name
    bool bankShownChanged = false;
    juce::ScopedMessageBox messageBox;   // closes with the panel

    std::vector<std::unique_ptr<SamplePad>> pads;
    std::array<uint32_t, GlitchDrumProcessor::numSlots> lastHitCounts {};
    std::array<float, GlitchDrumProcessor::numSlots> padFlash {};

    ui::KnobPage mainPage, stutterPage, crushPage, chaosPage, mixPage;
    juce::MidiKeyboardComponent keyboard { glitchProcessor.keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard };
    ui::ScanlineOverlay scanlines;   // on top of everything

    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> padsBounds, waveformBounds;
    int selectedSlot = 0;
    uint32_t lastRevision = 0;   // GlitchDrumProcessor::getSampleRevision() at the last refresh

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlitchDrumPanel)
};

class GlitchDrumEditor : public juce::AudioProcessorEditor
{
public:
    explicit GlitchDrumEditor (GlitchDrumProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void buildPanel();

    GlitchDrumProcessor& processor;
    std::unique_ptr<GlitchDrumPanel> panel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlitchDrumEditor)
};
