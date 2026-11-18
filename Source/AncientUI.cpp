#include "AncientUI.h"

namespace ui
{

ScanlineOverlay::ScanlineOverlay()
{
    setInterceptsMouseClicks (false, false);
    setOpaque (false);
    startTimerHz (12);
}

void ScanlineOverlay::resized() { cache = {}; }

void ScanlineOverlay::paint (juce::Graphics& g)
{
    const auto b = getLocalBounds();

    if (b.isEmpty() || ancient::theme::overlayStrength <= 0.0f)
        return;

    if (! cache.isValid() || cache.getWidth() != b.getWidth() || cache.getHeight() != b.getHeight())
        renderCache (b);

    g.drawImageAt (cache, 0, 0);

    if (barY >= 0)
    {
        g.setColour (phosphorColour.withAlpha (0.05f * ancient::theme::overlayStrength));
        g.fillRect (0, barY, b.getWidth(), barHeight);
    }
}

void ScanlineOverlay::renderCache (juce::Rectangle<int> b)
{
    cache = juce::Image (juce::Image::ARGB, b.getWidth(), b.getHeight(), true);
    juce::Graphics g (cache);

    // Vignette: darker towards the corners.
    juce::ColourGradient vignette (juce::Colours::transparentBlack, b.getCentre().toFloat(),
                                   juce::Colours::black.withAlpha (0.55f * ancient::theme::overlayStrength), b.getBottomRight().toFloat(),
                                   true);
    g.setGradientFill (vignette);
    g.fillRect (b);

    g.setColour (juce::Colours::black.withAlpha (0.14f * ancient::theme::overlayStrength));
    for (int y = 0; y < b.getHeight(); y += 3)
        g.fillRect (0, y, b.getWidth(), 1);
}

void ScanlineOverlay::timerCallback()
{
    const int h = getHeight();

    if (barY >= 0)
    {
        const int old = barY;
        barY = -1;
        repaint (0, old, getWidth(), barHeight);
    }
    else if (h > 0 && random.nextFloat() < 0.04f)
    {
        barY = random.nextInt (h);
        repaint (0, barY, getWidth(), barHeight);
    }
}

KnobCell::KnobCell (juce::AudioProcessorValueTreeState& apvts, const KnobSpec& spec)
    : accent (spec.colour),
      hero (spec.isHero)
{
    startTimerHz (20); // keeps the value highlight in step with the knob, including host automation
    label.setText (juce::String (spec.label).toUpperCase(), juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    label.setFont (mono (12.0f));
    label.setColour (juce::Label::textColourId, hero ? phosphorColour : textColour);
    addAndMakeVisible (label);

    if (spec.isToggle)
    {
        toggle = std::make_unique<juce::ToggleButton> ("ON");
        toggle->setColour (juce::ToggleButton::textColourId, textColour);
        toggle->setColour (juce::ToggleButton::tickColourId, spec.colour);
        buttonAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (apvts, spec.paramId, *toggle);
        addAndMakeVisible (*toggle);
    }
    else
    {
        slider = std::make_unique<juce::Slider> (juce::Slider::RotaryVerticalDrag, juce::Slider::TextBoxBelow);
        slider->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 80, 18);
        slider->setColour (juce::Slider::rotarySliderFillColourId, spec.colour);
        slider->setColour (juce::Slider::rotarySliderOutlineColourId, boxOutline);
        slider->setColour (juce::Slider::thumbColourId, textColour);
        slider->setColour (juce::Slider::textBoxTextColourId, textColour);
        slider->setColour (juce::Slider::textBoxBackgroundColourId, backgroundColour);
        slider->setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        // The text under the knob comes from the parameter (see createParameterLayout), because
        // the attachment below installs the parameter's own text functions.
        sliderAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (apvts, spec.paramId, *slider);
        addAndMakeVisible (*slider);
    }
}

void KnobCell::paint (juce::Graphics& g)
{
    const float v = normalised();
    auto b = getLocalBounds().toFloat().reduced (1.0f);

    // Background glows in the section colour as the value rises.
    ancient::theme::fillSurface (g, b, boxColour.interpolatedWith (accent, 0.04f + 0.30f * v));
    g.setColour (boxOutline.interpolatedWith (accent, 0.15f + 0.6f * v));
    ancient::theme::outlineSurface (g, b, 1.0f);

    if (ancient::theme::skin().radius <= 0.0f)   // brackets suit square corners only
    {
        // Corner brackets in the section colour, brighter at high values.
        g.setColour (accent.withAlpha (0.45f + 0.55f * v));
        const float len = 9.0f;
        const float thick = 2.0f;
        const auto r = b.reduced (3.0f);
    
        g.drawLine (r.getX(), r.getY(), r.getX() + len, r.getY(), thick);
        g.drawLine (r.getX(), r.getY(), r.getX(), r.getY() + len, thick);
        g.drawLine (r.getRight(), r.getY(), r.getRight() - len, r.getY(), thick);
        g.drawLine (r.getRight(), r.getY(), r.getRight(), r.getY() + len, thick);
        g.drawLine (r.getX(), r.getBottom(), r.getX() + len, r.getBottom(), thick);
        g.drawLine (r.getX(), r.getBottom(), r.getX(), r.getBottom() - len, thick);
        g.drawLine (r.getRight(), r.getBottom(), r.getRight() - len, r.getBottom(), thick);
        g.drawLine (r.getRight(), r.getBottom(), r.getRight(), r.getBottom() - len, thick);
    }

    // Hero controls get an extra phosphor frame and tint, so they stand out.
    if (hero)
    {
        g.setColour (phosphorColour.withAlpha (0.10f));
        g.fillRect (b.reduced (5.0f));
        g.setColour (phosphorColour.withAlpha (0.8f));
        g.drawRect (b.reduced (4.0f), 1.5f);
    }

    // Value bar along the bottom edge.
    auto bar = b.reduced (6.0f, 0.0f).withY (b.getBottom() - 6.0f).withHeight (3.0f);
    g.setColour (boxOutline);
    g.fillRect (bar);
    g.setColour (accent);
    g.fillRect (bar.withWidth (bar.getWidth() * v));
}

void KnobCell::resized()
{
    auto area = getLocalBounds().reduced (10, 8);
    label.setBounds (area.removeFromTop (22));
    area.removeFromTop (2);

    if (slider != nullptr)
        slider->setBounds (area);

    if (toggle != nullptr)
        toggle->setBounds (area.withSizeKeepingCentre (110, 30));
}

float KnobCell::normalised() const
{
    if (slider != nullptr)
        return (float) slider->valueToProportionOfLength (slider->getValue());

    if (toggle != nullptr)
        return toggle->getToggleState() ? 1.0f : 0.0f;

    return 0.0f;
}

void KnobCell::timerCallback()
{
    const float v = normalised();

    if (std::abs (v - lastValue) > 0.0005f)
    {
        lastValue = v;
        repaint();
    }
}

KnobPage::KnobPage (juce::AudioProcessorValueTreeState& apvts,
                    const juce::String& title,
                    juce::Colour titleColour,
                    const std::vector<KnobSpec>& specs,
                    int columnCount,
                    bool isHighlighted)
    : titleBox (title, titleColour, 14.0f),
      sectionColour (titleColour),
      columns (columnCount),
      highlighted (isHighlighted)
{
    addAndMakeVisible (titleBox);

    for (const auto& spec : specs)
    {
        cells.push_back (std::make_unique<KnobCell> (apvts, spec));
        addAndMakeVisible (*cells.back());
    }
}

void KnobPage::paint (juce::Graphics& g)
{
    // Dim background tinted with the section colour. The highlighted section is a little brighter.
    const auto b = getLocalBounds().toFloat().reduced (1.0f);
    ancient::theme::fillSurface (g, b, boxColour.interpolatedWith (sectionColour, highlighted ? 0.14f : 0.07f));
    g.setColour (highlighted ? phosphorColour.withAlpha (0.7f) : boxOutline);
    ancient::theme::outlineSurface (g, b, highlighted ? 2.0f : 1.0f);
}

void KnobPage::resized()
{
    const int gap = 8;
    auto area = getLocalBounds();

    titleBox.setBounds (area.removeFromTop (34));
    area.removeFromTop (gap);

    const int rows = (int) std::ceil ((double) cells.size() / (double) columns);
    const int cellWidth  = (area.getWidth() + gap) / columns;
    const int cellHeight = (area.getHeight() + gap) / juce::jmax (1, rows);

    for (size_t i = 0; i < cells.size(); ++i)
    {
        const int row = (int) i / columns;
        const int col = (int) i % columns;

        cells[i]->setBounds (area.getX() + col * cellWidth,
                             area.getY() + row * cellHeight,
                             cellWidth - gap,
                             cellHeight - gap);
    }
}

}
