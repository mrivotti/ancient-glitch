#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include "Theme.h"

// The interface is drawn in the current skin (see Theme.h). These names stay as short aliases for its colours,
// and always read the skin that is applied now.
namespace ui
{
    inline const juce::Colour& backgroundColour = ancient::theme::background;
    inline const juce::Colour& boxColour        = ancient::theme::box;
    inline const juce::Colour& boxOutline       = ancient::theme::boxOutline;
    inline const juce::Colour& textColour       = ancient::theme::text;
    inline const juce::Colour& phosphorColour   = ancient::theme::phosphor; // Main section, title
    inline const juce::Colour& accentColour     = ancient::theme::amber;    // Intensity section
    inline const juce::Colour& glitchColour     = ancient::theme::glitch;   // Glitch section
    inline const juce::Colour& stereoColour     = ancient::theme::cyan;     // Stereo section
    inline const juce::Colour& tempoColour      = ancient::theme::purple;   // Sync section
    inline const juce::Colour& mixColour        = ancient::theme::phosphor; // Mix knob

    using AncientLookAndFeel = ancient::theme::LookAndFeel;
    using Box                = ancient::theme::Box;
    using GlitchTitle        = ancient::theme::GlitchTitle;

    inline juce::Font mono (float size, bool bold = true) { return ancient::theme::mono (size, bold); }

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
