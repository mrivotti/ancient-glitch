#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SampleCodec.h"

namespace
{
    constexpr juce::uint32 stateMagic = 0x41475332;  // "AGS2": the project format with embedded samples
    const juce::Identifier sampleNode ("SAMPLE");
}

//==============================================================================
GlitchDrumProcessor::GlitchDrumProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMS", params::createLayout())
{
    formatManager.registerBasicFormats();
}

void GlitchDrumProcessor::prepareToPlay (double sampleRate, int)
{
    engine.prepare (sampleRate, apvts.getRawParameterValue (params::id::gain)->load());
    releaseRetiredSamples();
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

    bank.sync();

    // Keyboard-on-screen notes are merged into the incoming MIDI.
    keyboardState.processNextMidiBuffer (midi, 0, buffer.getNumSamples(), true);

    const auto settings = params::readSettings (apvts);
    engine.setGainTarget (settings.gain);
    const int numSamples = buffer.getNumSamples();
    int position = 0;

    // Render sample-accurately between MIDI events.
    for (const auto metadata : midi)
    {
        const auto message = metadata.getMessage();
        const int eventPos = juce::jlimit (position, numSamples, metadata.samplePosition);

        engine.renderRange (buffer, position, eventPos, settings);
        position = eventPos;

        if (message.isNoteOn())
            engine.trigger (settings, message.getNoteNumber() - baseNote, message.getVelocity());

        // One-shot pads: note-offs are intentionally ignored.
    }

    engine.renderRange (buffer, position, numSamples, settings);
}

//==============================================================================
bool GlitchDrumProcessor::loadSample (int slot, const juce::File& file)
{
    if (slot < 0 || slot >= numSlots)
        return false;

    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr)
        return false;

    // Samples live in memory for good, so refuse anything that isn't a drum hit or a loop.
    juce::AudioBuffer<float> audio;
    double rate = 0.0;

    if (! codec::readAll (*reader, maxSampleSeconds, audio, rate))
        return false;

    return setSample (slot, std::move (audio), rate, file.getFullPathName(), file.getFileName());
}

void GlitchDrumProcessor::loadSampleAsync (int slot, const juce::File& file, std::function<void (bool)> onFinished)
{
    loadPool.addJob ([this, slot, file, callback = std::move (onFinished),
                      self = juce::WeakReference<GlitchDrumProcessor> (this)]
    {
        const bool ok = loadSample (slot, file);

        // Back on the message thread. The weak reference makes this safe if the plugin was closed
        // in the meantime (the editor guards its own pointer in the callback).
        juce::MessageManager::callAsync ([ok, callback, self]
        {
            if (ok && self != nullptr)
                self->markProjectChanged();

            if (callback)
                callback (ok);
        });
    });
}
bool GlitchDrumProcessor::setSample (int slot, juce::AudioBuffer<float> audio, double sampleRate,
                                     const juce::String& path, const juce::String& name)
{
    if (slot < 0 || slot >= numSlots || audio.getNumSamples() <= 0
        || audio.getNumChannels() <= 0 || sampleRate <= 0.0)
        return false;

    auto built = std::make_shared<LoadedSample>();
    built->sampleRate = sampleRate;
    built->path = path;
    built->name = name.isNotEmpty() ? name : juce::File (path).getFileName();
    built->flac = codec::encodeFlac (audio, sampleRate);
    built->audio = std::move (audio);

    bank.install (slot, std::move (built));
    return true;
}

void GlitchDrumProcessor::clearSample (int slot)
{
    if (slot < 0 || slot >= numSlots)
        return;

    bank.install (slot, nullptr);
}

void GlitchDrumProcessor::removeSample (int slot)
{
    clearSample (slot);
    markProjectChanged();
}

void GlitchDrumProcessor::markProjectChanged()
{
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

//==============================================================================
void GlitchDrumProcessor::applyPreset (int index)
{
    if (! juce::isPositiveAndBelow (index, params::numPresets()))
        return;

    params::applyPreset (apvts, index);
    currentPreset = index;
}

// Project format: a magic number, then a ValueTree in JUCE's binary form. Besides the parameters
// it holds one SAMPLE node per pad with the audio itself (FLAC), so a project carries its
// samples and still opens if the original files move. Projects saved by older builds (an XML
// tree with the file paths) are still read.
void GlitchDrumProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("version", 2, nullptr);
    state.setProperty ("preset", currentPreset, nullptr);

    for (int i = 0; i < numSlots; ++i)
    {
        juce::ValueTree node (sampleNode);
        node.setProperty ("slot", i, nullptr);

        if (const auto sample = getSample (i))
        {
            node.setProperty ("path", sample->path, nullptr);
            node.setProperty ("name", sample->name, nullptr);
            node.setProperty ("flac", sample->flac, nullptr);
        }
        else if (const auto missing = getMissingPath (i); missing.isNotEmpty())
        {
            node.setProperty ("path", missing, nullptr);   // keep the reference so it can be relinked
        }
        else
        {
            continue;
        }

        state.appendChild (node, nullptr);
    }

    juce::MemoryOutputStream out (destData, false);
    out.writeInt ((int) stateMagic);
    state.writeToStream (out);
}

void GlitchDrumProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    juce::ValueTree state;
    bool legacy = false;

    if (auto xml = getXmlFromBinary (data, sizeInBytes))
    {
        if (! xml->hasTagName (apvts.state.getType()))
            return;

        state = juce::ValueTree::fromXml (*xml);
        legacy = true;
    }
    else
    {
        juce::MemoryInputStream in (data, (size_t) juce::jmax (0, sizeInBytes), false);

        if (in.getDataSize() < 4 || (juce::uint32) in.readInt() != stateMagic)
            return;

        state = juce::ValueTree::readFromStream (in);
    }

    if (! state.isValid() || state.getType() != apvts.state.getType())
        return;

    // The sample nodes are ours, not the parameters': take them out before the tree goes in.
    std::vector<juce::ValueTree> sampleNodes;
    for (int i = state.getNumChildren(); --i >= 0;)
        if (state.getChild (i).hasType (sampleNode))
        {
            sampleNodes.push_back (state.getChild (i));
            state.removeChild (i, nullptr);
        }

    apvts.replaceState (state);

    currentPreset = juce::jlimit (0, params::numPresets() - 1,
                                  (int) state.getProperty ("preset", 0));

    for (int i = 0; i < numSlots; ++i)
        clearSample (i);

    auto restoreFromPath = [this] (int slot, const juce::String& path)
    {
        if (path.isNotEmpty() && ! loadSample (slot, juce::File (path)))
            bank.markMissing (slot, path);
    };

    if (legacy)
    {
        for (int i = 0; i < numSlots; ++i)
            restoreFromPath (i, state.getProperty (juce::Identifier ("slot" + juce::String (i))).toString());

        return;
    }

    for (const auto& node : sampleNodes)
    {
        const int slot = node.getProperty ("slot", -1);

        if (slot < 0 || slot >= numSlots)
            continue;

        const auto path = node.getProperty ("path").toString();
        const auto* blob = node.getProperty ("flac").getBinaryData();

        juce::AudioBuffer<float> audio;
        double rate = 0.0;

        if (blob != nullptr && blob->getSize() > 0 && codec::decodeFlac (*blob, maxSampleSeconds, audio, rate))
        {
            auto sample = std::make_shared<LoadedSample>();
            sample->sampleRate = rate;
            sample->path = path;
            sample->name = node.getProperty ("name").toString();
            sample->flac = *blob;     // already encoded: no need to do it again
            sample->audio = std::move (audio);

            if (sample->name.isEmpty())
                sample->name = juce::File (path).getFileName();

            bank.install (slot, std::move (sample));
        }
        else
        {
            restoreFromPath (slot, path);   // no usable embedded audio: try the original file
        }
    }
}

//==============================================================================
juce::AudioProcessorEditor* GlitchDrumProcessor::createEditor()
{
    return new GlitchDrumEditor (*this);
}

//==============================================================================
// This creates new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new GlitchDrumProcessor();
}
