#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "SampleCodec.h"

namespace
{
    constexpr juce::uint32 stateMagic = 0x41475332;  // "AGS2": the project format with embedded samples
    const juce::Identifier sampleNode ("SAMPLE");
    constexpr juce::uint32 bankMagic = 0x41474231;   // "AGB1": a bank file
    const juce::Identifier bankNode ("BANK");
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
    engine.prepare (sampleRate, apvts.getRawParameterValue (params::id::gain)->load(),
                    apvts.getRawParameterValue (params::id::mix)->load());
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
    engine.setMixTarget (settings.mix);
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
namespace
{
    std::shared_ptr<const LoadedSample> makeSample (juce::AudioBuffer<float> audio, double sampleRate,
                                                    const juce::String& path, const juce::String& name)
    {
        if (audio.getNumSamples() <= 0 || audio.getNumChannels() <= 0 || sampleRate <= 0.0)
            return nullptr;

        auto built = std::make_shared<LoadedSample>();
        built->sampleRate = sampleRate;
        built->path = path;
        built->name = name.isNotEmpty() ? name : juce::File (path).getFileName();
        built->flac = codec::encodeFlac (audio, sampleRate);
        built->audio = std::move (audio);
        return built;
    }
}

std::shared_ptr<const LoadedSample> GlitchDrumProcessor::readSampleFile (const juce::File& file)
{
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

    if (reader == nullptr)
        return nullptr;

    // Samples live in memory for good, so refuse anything that isn't a drum hit or a loop.
    juce::AudioBuffer<float> audio;
    double rate = 0.0;

    if (! codec::readAll (*reader, maxSampleSeconds, audio, rate))
        return nullptr;

    return makeSample (std::move (audio), rate, file.getFullPathName(), file.getFileName());
}

bool GlitchDrumProcessor::loadSample (int slot, const juce::File& file)
{
    if (slot < 0 || slot >= numSlots)
        return false;

    auto sample = readSampleFile (file);

    if (sample == nullptr)
        return false;

    bank.install (slot, std::move (sample));
    return true;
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
    if (slot < 0 || slot >= numSlots)
        return false;

    auto sample = makeSample (std::move (audio), sampleRate, path, name);

    if (sample == nullptr)
        return false;

    bank.install (slot, std::move (sample));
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

//==============================================================================
void GlitchDrumProcessor::appendSampleNodes (juce::ValueTree& tree) const
{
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

        tree.appendChild (node, nullptr);
    }
}

GlitchDrumProcessor::PadContents GlitchDrumProcessor::readSampleNodes (const std::vector<juce::ValueTree>& nodes)
{
    PadContents pads;

    for (const auto& node : nodes)
    {
        const int slot = node.getProperty ("slot", -1);

        if (slot < 0 || slot >= numSlots)
            continue;

        auto& pad = pads[(size_t) slot];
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

            pad.sample = std::move (sample);
        }
        else if (path.isNotEmpty())   // no usable embedded audio: try the original file
        {
            pad.sample = readSampleFile (juce::File (path));

            if (pad.sample == nullptr)
                pad.missingPath = path;
        }
    }

    return pads;
}

void GlitchDrumProcessor::install (const PadContents& pads)
{
    for (int i = 0; i < numSlots; ++i)
    {
        const auto& pad = pads[(size_t) i];
        bank.install (i, pad.sample);

        if (pad.missingPath.isNotEmpty())
            bank.markMissing (i, pad.missingPath);
    }
}

//==============================================================================
// A bank file: a magic number, the length of what follows, then a ValueTree holding one SAMPLE node per filled pad,
// the same nodes a project stores. The length shows up a file that has been cut short.
juce::File GlitchDrumProcessor::banksDirectory()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
               .getChildFile ("Ancient Glitch").getChildFile ("Banks");
}

bool GlitchDrumProcessor::saveBank (const juce::File& file)
{
    const auto revision = bank.getRevision();

    juce::ValueTree tree (bankNode);
    tree.setProperty ("version", 1, nullptr);
    appendSampleNodes (tree);

    juce::MemoryOutputStream data;
    tree.writeToStream (data);

    if (file.getParentDirectory().createDirectory().failed())
        return false;

    // Written beside the target and moved over it, so a failed save leaves an existing bank as it was.
    juce::TemporaryFile temporary (file);
    {
        juce::FileOutputStream out (temporary.getFile());

        if (! out.openedOk())
            return false;

        out.writeInt ((int) bankMagic);
        out.writeInt64 ((juce::int64) data.getDataSize());
        out.write (data.getData(), data.getDataSize());
        out.flush();

        if (out.getStatus().failed())
            return false;
    }

    if (! temporary.overwriteTargetFileWithTemporary())
        return false;

    {
        const juce::ScopedLock lock (bankLock);
        currentBank = browsedBank = file;
    }

    cleanRevision = revision;
    markProjectChanged();
    return true;
}

bool GlitchDrumProcessor::readBank (const juce::File& file, PadContents& pads)
{
    juce::FileInputStream in (file);

    constexpr juce::int64 headerSize = 12;   // the magic number and the length

    if (! in.openedOk() || in.getTotalLength() < headerSize || (juce::uint32) in.readInt() != bankMagic
        || in.readInt64() != in.getTotalLength() - headerSize)
        return false;

    const auto tree = juce::ValueTree::readFromStream (in);

    if (! tree.hasType (bankNode))
        return false;

    std::vector<juce::ValueTree> nodes;
    for (const auto& child : tree)
        if (child.hasType (sampleNode))
            nodes.push_back (child);

    pads = readSampleNodes (nodes);
    return true;
}

void GlitchDrumProcessor::applyBank (const juce::File& file, const PadContents& pads)
{
    install (pads);

    {
        const juce::ScopedLock lock (bankLock);
        currentBank = browsedBank = file;
    }

    cleanRevision = bank.getRevision();
}

bool GlitchDrumProcessor::loadBank (const juce::File& file)
{
    PadContents pads;

    if (! readBank (file, pads))
        return false;

    applyBank (file, pads);
    return true;
}

void GlitchDrumProcessor::loadBankAsync (const juce::File& file, std::function<void (bool)> onFinished)
{
    const auto request = ++bankRequest;

    {
        const juce::ScopedLock lock (bankLock);
        browsedBank = file;   // so that "next" moves on even before this has loaded, or if it can't be
    }

    loadPool.addJob ([this, file, request, callback = std::move (onFinished),
                      self = juce::WeakReference<GlitchDrumProcessor> (this)]
    {
        if (request != bankRequest.load())
            return;

        auto pads = std::make_shared<PadContents>();
        const bool ok = readBank (file, *pads);

        // The pads are replaced on the message thread, where it is certain no newer request has been made.
        juce::MessageManager::callAsync ([ok, pads, file, request, callback, self]
        {
            if (self == nullptr || request != self->bankRequest.load())
                return;

            if (ok)
            {
                self->applyBank (file, *pads);
                self->markProjectChanged();
            }

            if (callback)
                callback (ok);
        });
    });
}

void GlitchDrumProcessor::newBank()
{
    ++bankRequest;
    install ({});

    {
        const juce::ScopedLock lock (bankLock);
        currentBank = juce::File();

        // Keep only the folder: no bank in it matches, so stepping starts from one end.
        if (browsedBank != juce::File() && ! browsedBank.isDirectory())
            browsedBank = browsedBank.getParentDirectory();
    }

    cleanRevision = bank.getRevision();
    markProjectChanged();
}

juce::File GlitchDrumProcessor::getCurrentBank() const
{
    const juce::ScopedLock lock (bankLock);
    return currentBank;
}

juce::File GlitchDrumProcessor::getNeighbourBank (int direction) const
{
    juce::File from;
    {
        const juce::ScopedLock lock (bankLock);
        from = browsedBank;
    }

    // After a new bank, `from` is the folder itself.
    auto folder = from.isDirectory() ? from : from.getParentDirectory();

    if (from == juce::File() || ! folder.isDirectory())
        folder = banksDirectory();

    auto banks = folder.findChildFiles (juce::File::findFiles, false, juce::String ("*") + bankExtension);

    if (banks.isEmpty())
        return {};

    std::sort (banks.begin(), banks.end(), [] (const juce::File& a, const juce::File& b)
    {
        return a.getFileName().compareNatural (b.getFileName()) < 0;
    });

    const int count = banks.size();
    const int index = banks.indexOf (from);

    if (index < 0)
        return banks[direction > 0 ? 0 : count - 1];

    return banks[(index + direction + count) % count];
}

bool GlitchDrumProcessor::hasUnsavedBankChanges() const
{
    if (bank.getRevision() == cleanRevision.load())
        return false;

    for (int i = 0; i < numSlots; ++i)
        if (getSample (i) != nullptr || getMissingPath (i).isNotEmpty())
            return true;

    return false;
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

    state.setProperty ("bank", getCurrentBank().getFullPathName(), nullptr);
    state.setProperty ("bankChanged", hasUnsavedBankChanges(), nullptr);
    appendSampleNodes (state);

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

    ++bankRequest;   // a bank still loading must not replace the project's samples

    {
        const auto path = state.getProperty ("bank").toString();
        const juce::ScopedLock lock (bankLock);
        currentBank = browsedBank = juce::File::isAbsolutePath (path) ? juce::File (path) : juce::File();
    }

    PadContents pads;

    if (legacy)
    {
        std::vector<juce::ValueTree> nodes;
        for (int i = 0; i < numSlots; ++i)
        {
            juce::ValueTree node (sampleNode);
            node.setProperty ("slot", i, nullptr);
            node.setProperty ("path", state.getProperty (juce::Identifier ("slot" + juce::String (i))).toString(), nullptr);
            nodes.push_back (node);
        }

        pads = readSampleNodes (nodes);
    }
    else
    {
        pads = readSampleNodes (sampleNodes);
    }

    install (pads);

    // Projects from before banks don't say, and their samples are in no bank: treat them as unsaved.
    const bool changed = state.getProperty ("bankChanged", true);
    cleanRevision = changed ? bank.getRevision() - 1 : bank.getRevision();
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
