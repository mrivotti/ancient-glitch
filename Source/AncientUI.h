#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

// Visual theme: an old, bugged, glitching CRT terminal.
namespace ui
{
    inline const juce::Colour backgroundColour { 0xff070a06 };
    inline const juce::Colour boxColour        { 0xff0f1810 };
    inline const juce::Colour boxOutline       { 0xff2d4d36 };
    inline const juce::Colour textColour       { 0xffc8ffd4 };
    inline const juce::Colour phosphorColour   { 0xff7dff9a }; // Main section, title
    inline const juce::Colour accentColour     { 0xffffb13b }; // Intensity section (amber)
    inline const juce::Colour glitchColour     { 0xffff3d6b }; // Glitch section (red)
    inline const juce::Colour stereoColour     { 0xff38f0ff }; // Stereo section (cyan)
    inline const juce::Colour tempoColour      { 0xffb47aff }; // Sync section (purple)
    inline const juce::Colour mixColour        { 0xff7dff9a }; // Mix knob (phosphor)

    juce::Font mono (float size, bool bold = true);

    // Look and feel: tick-mark knobs with block pointers and monospace text.
    class AncientLookAndFeel : public juce::LookAndFeel_V4
    {
    public:
        AncientLookAndFeel();

        juce::Font getComboBoxFont (juce::ComboBox&) override;
        juce::Font getPopupMenuFont() override;

        void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height,
                               float sliderPos, float startAngle, float endAngle,
                               juce::Slider&) override;
    };

    // A square box with a double border and optional centred text. Also used as a background for controls.
    class Box : public juce::Component
    {
    public:
        Box (const juce::String& text, juce::Colour accent, float fontSize = 15.0f);

        void paint (juce::Graphics&) override;

    private:
        juce::String boxText;
        juce::Colour accentColour;
        float textSize;
    };

    // The main title, with occasional glitch frames: colour split and sliced bands.
    class GlitchTitle : public juce::Component, private juce::Timer
    {
    public:
        explicit GlitchTitle (const juce::String& text);

        void paint (juce::Graphics&) override;

    private:
        void timerCallback() override;

        juce::String titleText;
        int glitchFrames = 0;
        juce::Random random;
    };

    // Scanlines and a vignette, drawn over everything, plus an occasional rolling bar. Ignores the mouse.
    // The vignette and scanlines never change, so they are rendered once into an image per size.
    // Only the thin strip the rolling bar crosses is ever repainted, never the whole window.
    class ScanlineOverlay : public juce::Component, private juce::Timer
    {
    public:
        ScanlineOverlay();

        void resized() override;
        void paint (juce::Graphics&) override;

    private:
        static constexpr int barHeight = 8;

        void renderCache (juce::Rectangle<int> bounds);
        void timerCallback() override;

        juce::Image cache;
        int barY = -1;
        juce::Random random;
    };

    // One control: a parameter ID, a label, a colour and whether it's a toggle.
    struct KnobSpec
    {
        const char* paramId;
        const char* label;
        juce::Colour colour;
        bool isToggle = false;
        bool isHero = false;   // special styling for a key control, like Mix
    };

    // A square cell with corner brackets, holding a labelled knob (or toggle).
    class KnobCell : public juce::Component, private juce::Timer
    {
    public:
        KnobCell (juce::AudioProcessorValueTreeState&, const KnobSpec&);

        void paint (juce::Graphics&) override;
        void resized() override;

    private:
        float normalised() const;   // 0..1 position of the control, whether a knob or a toggle
        void timerCallback() override;

        juce::Colour accent;
        bool hero;
        float lastValue = -1.0f;
        juce::Label label;
        std::unique_ptr<juce::Slider> slider;
        std::unique_ptr<juce::ToggleButton> toggle;
        // Attachments are declared after the controls they point to, so they are destroyed first.
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sliderAttachment;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> buttonAttachment;
    };

    // A section: a titled box above a grid of KnobCells.
    class KnobPage : public juce::Component
    {
    public:
        KnobPage (juce::AudioProcessorValueTreeState&,
                  const juce::String& title,
                  juce::Colour titleColour,
                  const std::vector<KnobSpec>& specs,
                  int columnCount,
                  bool isHighlighted = false);

        void paint (juce::Graphics&) override;
        void resized() override;

    private:
        Box titleBox;
        juce::Colour sectionColour;
        std::vector<std::unique_ptr<KnobCell>> cells;
        int columns;
        bool highlighted;
    };
}
