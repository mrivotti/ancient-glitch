#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <iterator>

namespace
{
    struct PresetData
    {
        const char* name;
        float pitch, start, sliceMs;
        int repeats;
        float chaos;
        int bits, downsample;
        float decayMs;
        bool reverse;
        float gain;
    };

    // Starting points for common glitch-drum sounds. All values are plain units.
    constexpr PresetData presets[] = {
        { "Init",          0.0f,  0.0f,  60.0f,  0, 0.0f,  16, 1,  400.0f, false, 0.8f },
        { "Stutter Kick",  0.0f,  0.0f,  40.0f,  6, 0.0f,  16, 1,  300.0f, false, 0.9f },
        { "Crushed Snare", 2.0f,  0.0f,  60.0f,  0, 0.0f,   4, 6,  250.0f, false, 0.8f },
        { "Reverse Hat",   0.0f,  0.0f,  60.0f,  0, 0.2f,   8, 2,  150.0f, true,  0.7f },
        { "Chaos Tom",    -5.0f,  0.0f, 120.0f,  3, 0.8f,  10, 1,  600.0f, false, 0.8f },
        { "Bitrot",        0.0f,  0.0f,  60.0f,  0, 0.3f,   3, 16, 900.0f, false, 0.7f },
        { "Stutter Burst", 7.0f,  0.0f,  15.0f, 16, 0.0f,  16, 1,  800.0f, false, 0.8f },
        { "Pitch Drop",  -12.0f,  0.0f, 200.0f,  2, 0.0f,  12, 1, 1500.0f, false, 0.8f },
        { "Glitch Clap",   0.0f,  0.0f,  25.0f,  4, 0.4f,   6, 3,  180.0f, false, 0.8f },
    };

    // Bit-depth reduction: quantise to 2^(bits-1) steps per polarity.
    float crush (float x, int bits)
    {
        if (bits >= 16)
            return x;

        const float steps = (float) (1 << (bits - 1));
        return std::round (x * steps) / steps;
    }

    juce::Identifier slotKey (int slot)
    {
        return juce::Identifier ("slot" + juce::String (slot));
    }
}

//==============================================================================
GlitchDrumProcessor::GlitchDrumProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", createParameterLayout())
{
    formatManager.registerBasicFormats();
}

void GlitchDrumProcessor::prepareToPlay (double sampleRate, int)
{
    hostSampleRate = sampleRate;

    for (auto& v : voices)
        v = Voice{};
}

bool GlitchDrumProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();

    if (out != juce::AudioChannelSet::stereo() && out != juce::AudioChannelSet::mono())
        return false;

    return layouts.getMainInputChannelSet().isDisabled();  // instrument: no audio input
}

//==============================================================================
void GlitchDrumProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();

    // Pick up newly loaded samples without ever blocking the audio thread.
    {
        const juce::SpinLock::ScopedTryLockType lock (sampleLock);
        if (lock.isLocked())
            currentSamples = pendingSamples;
    }

    // Keyboard-on-screen notes are merged into the incoming MIDI.
    keyboardState.processNextMidiBuffer (midi, 0, buffer.getNumSamples(), true);

    const auto settings = readSettings();
    const int numSamples = buffer.getNumSamples();
    int position = 0;

    // Render sample-accurately between MIDI events.
    for (const auto metadata : midi)
    {
        const auto message = metadata.getMessage();
        const int eventPos = juce::jlimit (position, numSamples, metadata.samplePosition);

        renderRange (buffer, position, eventPos, settings);
        position = eventPos;

        if (message.isNoteOn())
            triggerVoice (settings, message.getNoteNumber(), message.getVelocity());

        // One-shot pads: note-offs are intentionally ignored.
    }

    renderRange (buffer, position, numSamples, settings);
}

//==============================================================================
GlitchDrumProcessor::VoiceSettings GlitchDrumProcessor::readSettings()
{
    auto value = [this] (const char* id) { return apvts.getRawParameterValue (id)->load(); };

    VoiceSettings s;
    s.pitch      = value ("pitch");
    s.start      = value ("start");
    s.sliceMs    = value ("slice");
    s.repeats    = juce::roundToInt (value ("repeats"));
    s.bits       = juce::roundToInt (value ("bits"));
    s.downsample = juce::roundToInt (value ("downsample"));
    s.decayMs    = value ("decay");
    s.chaos      = value ("chaos");
    s.reverse    = value ("reverse") >= 0.5f;
    s.gain       = value ("gain");
    return s;
}

void GlitchDrumProcessor::triggerVoice (const VoiceSettings& s, int note, int velocity)
{
    const int slot = note - baseNote;

    if (slot < 0 || slot >= numSlots)
        return;

    const auto sample = currentSamples[(size_t) slot];

    if (sample == nullptr)
        return;

    padHits[(size_t) slot].fetch_add (1, std::memory_order_relaxed);

    // Use a free voice; if none is free, steal the oldest one.
    Voice* target = nullptr;

    for (auto& v : voices)
        if (! v.active)
        {
            target = &v;
            break;
        }

    if (target == nullptr)
    {
        target = &voices[0];

        for (auto& v : voices)
            if (v.age < target->age)
                target = &v;
    }

    Voice& v = *target;
    const int length = sample->audio.getNumSamples();
    const double sourceRate = sample->sampleRate;

    // Chaos: random pitch detune per hit, up to +/- one octave at full amount.
    const double jitter = (random.nextDouble() * 2.0 - 1.0) * s.chaos * 12.0;
    const double ratio = std::pow (2.0, (s.pitch + jitter) / 12.0);

    v = Voice{};
    v.sample       = sample;
    v.reverse      = s.reverse;
    v.increment    = ratio * sourceRate / hostSampleRate;
    v.regionStart  = std::floor (s.start * length);
    v.regionLength = length - v.regionStart;
    v.windowLength = juce::jmin (s.sliceMs * 0.001 * sourceRate, v.regionLength);
    v.repeatsLeft  = s.repeats;
    v.stuttering   = s.repeats > 0 && v.windowLength >= 1.0;
    v.envelope     = 1.0;

    const double decaySamples = juce::jmax (1.0, s.decayMs * 0.001 * hostSampleRate);
    v.envelopeDecay = std::pow (0.001, 1.0 / decaySamples);  // -60 dB at decay time

    v.velocityGain = (float) velocity / 127.0f;
    v.active       = v.regionLength >= 1.0;
    v.age          = ++voiceCounter;
}

void GlitchDrumProcessor::renderRange (juce::AudioBuffer<float>& buffer, int from, int to,
                                       const VoiceSettings& s)
{
    if (from >= to || buffer.getNumChannels() == 0)
        return;

    bool anyActive = false;
    for (const auto& v : voices)
        anyActive = anyActive || v.active;

    if (! anyActive)
        return;

    auto* left  = buffer.getWritePointer (0);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int i = from; i < to; ++i)
    {
        float sumLeft = 0.0f, sumRight = 0.0f;

        for (auto& v : voices)
        {
            if (! v.active)
                continue;

            float l = 0.0f, r = 0.0f;
            renderVoiceFrame (v, l, r, s);
            sumLeft += l;
            sumRight += r;
        }

        left[i] += sumLeft;

        if (right != nullptr)
            right[i] += sumRight;
    }
}

void GlitchDrumProcessor::renderVoiceFrame (Voice& v, float& left, float& right, const VoiceSettings& s)
{
    const auto& audio = v.sample->audio;
    const int length = audio.getNumSamples();
    const int numChannels = audio.getNumChannels();

    // Stutter: loop the window `repeatsLeft` times, then carry on normally.
    if (v.stuttering && v.playPos >= v.windowLength)
    {
        if (v.repeatsLeft > 0)
        {
            --v.repeatsLeft;
            v.playPos -= v.windowLength;
        }
        else
        {
            v.stuttering = false;
        }
    }

    if (v.playPos >= v.regionLength)
    {
        v.active = false;
        return;
    }

    // Map the playhead to a source index (reverse plays the file backwards).
    const auto absolute = v.regionStart + v.playPos;
    const int index = juce::jlimit (0, length - 1,
                                    v.reverse ? (length - 1 - (int) absolute) : (int) absolute);

    // Downsample (sample & hold), then bit-crush.
    if (v.holdCounter == 0)
    {
        v.heldLeft  = crush (audio.getSample (0, index), s.bits);
        v.heldRight = crush (audio.getSample (juce::jmin (1, numChannels - 1), index), s.bits);
    }
    v.holdCounter = (v.holdCounter + 1) % juce::jmax (1, s.downsample);

    const float amp = (float) v.envelope * v.velocityGain * s.gain;
    left  = v.heldLeft * amp;
    right = v.heldRight * amp;

    v.envelope *= v.envelopeDecay;
    v.playPos  += v.increment;

    if (v.envelope < 1.0e-4)
        v.active = false;
}

//==============================================================================
bool GlitchDrumProcessor::loadSample (int slot, const juce::File& file)
{
    if (slot < 0 || slot >= numSlots)
        return false;

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->numChannels <= 0)
        return false;

    const int numChannels = (int) juce::jmin ((juce::uint32) 2, reader->numChannels);
    const int length = (int) reader->lengthInSamples;

    auto newSample = std::make_shared<LoadedSample>();
    newSample->sampleRate = reader->sampleRate;
    newSample->audio.setSize (numChannels, length);
    reader->read (newSample->audio.getArrayOfWritePointers(), numChannels, 0, length);

    {
        const juce::SpinLock::ScopedLockType lock (sampleLock);
        pendingSamples[(size_t) slot] = newSample;
    }

    slotPaths[(size_t) slot] = file.getFullPathName();
    return true;
}

//==============================================================================
juce::StringArray GlitchDrumProcessor::getPresetNames()
{
    juce::StringArray names;

    for (const auto& p : presets)
        names.add (p.name);

    return names;
}

void GlitchDrumProcessor::applyPreset (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) std::size (presets)))
        return;

    const auto& p = presets[index];

    auto set = [this] (const char* id, float value)
    {
        if (auto* param = apvts.getParameter (id))
            param->setValueNotifyingHost (param->convertTo0to1 (value));
    };

    set ("pitch", p.pitch);
    set ("start", p.start);
    set ("slice", p.sliceMs);
    set ("repeats", (float) p.repeats);
    set ("chaos", p.chaos);
    set ("bits", (float) p.bits);
    set ("downsample", (float) p.downsample);
    set ("decay", p.decayMs);
    set ("reverse", p.reverse ? 1.0f : 0.0f);
    set ("gain", p.gain);

    currentPreset = index;
}

void GlitchDrumProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty (juce::Identifier ("preset"), currentPreset, nullptr);

    for (int i = 0; i < numSlots; ++i)
        state.setProperty (slotKey (i), slotPaths[(size_t) i], nullptr);

    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

void GlitchDrumProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));

    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return;

    const auto state = juce::ValueTree::fromXml (*xml);
    apvts.replaceState (state);

    currentPreset = juce::jlimit (0, (int) std::size (presets) - 1,
                                  (int) state.getProperty (juce::Identifier ("preset"), 0));

    for (int i = 0; i < numSlots; ++i)
    {
        const auto path = state.getProperty (slotKey (i)).toString();

        if (path.isNotEmpty())
            loadSample (i, juce::File (path));
    }
}

//==============================================================================
juce::AudioProcessorEditor* GlitchDrumProcessor::createEditor()
{
    return new GlitchDrumEditor (*this);
}

juce::AudioProcessorValueTreeState::ParameterLayout GlitchDrumProcessor::createParameterLayout()
{
    using namespace juce;

    std::vector<std::unique_ptr<RangedAudioParameter>> params;

    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "pitch", 1 }, "Pitch",
        NormalisableRange<float> (-24.0f, 24.0f, 1.0f), 0.0f));

    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "start", 1 }, "Start",
        NormalisableRange<float> (0.0f, 0.99f, 0.001f), 0.0f));

    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "slice", 1 }, "Slice",
        NormalisableRange<float> (5.0f, 500.0f, 0.1f, 0.4f), 60.0f));

    params.push_back (std::make_unique<AudioParameterInt> (ParameterID { "repeats", 1 }, "Repeats",
        0, 32, 0));

    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "chaos", 1 }, "Chaos",
        NormalisableRange<float> (0.0f, 1.0f), 0.0f));

    params.push_back (std::make_unique<AudioParameterInt> (ParameterID { "bits", 1 }, "Bits",
        1, 16, 16));

    params.push_back (std::make_unique<AudioParameterInt> (ParameterID { "downsample", 1 }, "Rate Div",
        1, 32, 1));

    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "decay", 1 }, "Decay",
        NormalisableRange<float> (10.0f, 4000.0f, 1.0f, 0.4f), 400.0f));

    params.push_back (std::make_unique<AudioParameterBool> (ParameterID { "reverse", 1 }, "Reverse", false));

    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { "gain", 1 }, "Gain",
        NormalisableRange<float> (0.0f, 2.0f), 0.8f));

    return { params.begin(), params.end() };
}

//==============================================================================
// This creates new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new GlitchDrumProcessor();
}
