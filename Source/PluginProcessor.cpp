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

    // Output ceiling: untouched below 0.8, then a smooth knee that approaches (and never
    // passes) full scale, so a pile-up of voices can't clip the host's bus.
    float softClip (float x)
    {
        constexpr float knee = 0.8f;
        const float a = std::abs (x);

        if (a <= knee)
            return x;

        return std::copysign (knee + (1.0f - knee) * std::tanh ((a - knee) / (1.0f - knee)), x);
    }

    // 4-point Catmull-Rom interpolation between y0 and y1, frac in [0, 1).
    float hermite (float ym1, float y0, float y1, float y2, float frac)
    {
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * frac + c2) * frac + c1) * frac + y0;
    }

    // Reads channel `ch` at a fractional source position.
    float readInterpolated (const juce::AudioBuffer<float>& audio, int ch, double pos)
    {
        const int last = audio.getNumSamples() - 1;
        const double clamped = juce::jlimit (0.0, (double) last, pos);
        const int i = (int) clamped;
        const float frac = (float) (clamped - (double) i);
        const float* d = audio.getReadPointer (ch);

        if (frac == 0.0f)
            return d[i];

        return hermite (d[juce::jmax (0, i - 1)], d[i], d[juce::jmin (last, i + 1)],
                        d[juce::jmin (last, i + 2)], frac);
    }

    constexpr juce::uint32 stateMagic = 0x41475332;  // "AGS2": the project format with embedded samples
    const juce::Identifier sampleNode ("SAMPLE");

    // Lossless copy of a sample for storing in the project (24-bit FLAC).
    juce::MemoryBlock encodeFlac (const juce::AudioBuffer<float>& audio, double sampleRate)
    {
        juce::MemoryBlock block;
        {
            juce::FlacAudioFormat flac;
            std::unique_ptr<juce::AudioFormatWriter> writer (
                flac.createWriterFor (new juce::MemoryOutputStream (block, false), sampleRate,
                                      (unsigned int) audio.getNumChannels(), 24, {}, 5));

            if (writer == nullptr || ! writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples()))
                return {};
        }   // the writer is destroyed here, which finishes the file

        return block;
    }

    // Decodes audio from a reader into at most two channels. Rejects anything over the length cap.
    bool readAll (juce::AudioFormatReader& reader, double maxSeconds,
                  juce::AudioBuffer<float>& out, double& sampleRate)
    {
        if (reader.lengthInSamples <= 0 || reader.numChannels == 0 || reader.sampleRate <= 0.0
            || (double) reader.lengthInSamples > maxSeconds * reader.sampleRate)
            return false;

        const int numChannels = (int) juce::jmin ((juce::uint32) 2, reader.numChannels);
        const int length = (int) reader.lengthInSamples;

        out.setSize (numChannels, length);

        if (! reader.read (out.getArrayOfWritePointers(), numChannels, 0, length))
            return false;

        sampleRate = reader.sampleRate;
        return true;
    }

    bool decodeFlac (const juce::MemoryBlock& block, double maxSeconds,
                     juce::AudioBuffer<float>& out, double& sampleRate)
    {
        juce::FlacAudioFormat flac;
        std::unique_ptr<juce::AudioFormatReader> reader (
            flac.createReaderFor (new juce::MemoryInputStream (block, false), true));

        return reader != nullptr && readAll (*reader, maxSeconds, out, sampleRate);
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
    attackStep   = (float) (1.0 / (attackSeconds * sampleRate));
    declickCoeff = (float) std::exp (-1.0 / (declickSeconds * sampleRate));

    for (auto& v : voices)
        v = Voice{};

    // Same seed every time, so bouncing a project twice gives the same chaos.
    random.setSeed (0x6c1f);
    voiceCounter = 0;

    gainSmoother.reset (sampleRate, 0.02);
    gainSmoother.setCurrentAndTargetValue (apvts.getRawParameterValue ("gain")->load());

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

    syncSamples();

    // Keyboard-on-screen notes are merged into the incoming MIDI.
    keyboardState.processNextMidiBuffer (midi, 0, buffer.getNumSamples(), true);

    const auto settings = readSettings();
    gainSmoother.setTargetValue (settings.gain);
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

void GlitchDrumProcessor::syncSamples()
{
    // The message thread bumps the generation when it installs a sample. Take the lock only then,
    // and only try it: if the message thread holds it we simply pick the change up next block.
    const auto generation = sampleGeneration.load (std::memory_order_acquire);

    if (generation == seenGeneration)
        return;

    const juce::SpinLock::ScopedTryLockType lock (sampleLock);

    if (! lock.isLocked())
        return;

    for (size_t i = 0; i < (size_t) numSlots; ++i)
    {
        if (currentSamples[i] == pendingSamples[i])
            continue;

        auto old = std::move (currentSamples[i]);
        currentSamples[i] = pendingSamples[i];
        retireSample (std::move (old));   // never destroyed here: see retireSample()
    }

    seenGeneration = generation;
}

// The audio thread must not free memory. Samples it has stopped using are parked in a
// fixed-size queue, and the message thread destroys them (releaseRetiredSamples()).
void GlitchDrumProcessor::retireSample (std::shared_ptr<const LoadedSample> sample)
{
    if (sample == nullptr)
        return;

    const auto write = retiredFifo.write (1);

    if (write.blockSize1 > 0)
        retiredSamples[(size_t) write.startIndex1] = std::move (sample);

    // If the queue were full the sample is destroyed here instead. It holds 128 entries and the
    // message thread empties it on every load and every UI tick, so that can't happen in practice.
}

void GlitchDrumProcessor::releaseVoiceSample (Voice& v)
{
    if (v.sample == nullptr)
        return;

    // While the audio thread's own table still holds the sample, dropping this reference
    // can't be the last one. Otherwise the sample was replaced: park it for the message thread.
    if (v.sample == currentSamples[(size_t) v.slot])
        v.sample.reset();
    else
        retireSample (std::move (v.sample));

    v.sample = nullptr;
}

void GlitchDrumProcessor::releaseRetiredSamples()
{
    std::vector<std::shared_ptr<const LoadedSample>> doomed;
    const juce::ScopedLock lock (retireLock);
    const auto read = retiredFifo.read (retiredFifo.getNumReady());

    for (int i = 0; i < read.blockSize1; ++i)
        doomed.push_back (std::move (retiredSamples[(size_t) (read.startIndex1 + i)]));

    for (int i = 0; i < read.blockSize2; ++i)
        doomed.push_back (std::move (retiredSamples[(size_t) (read.startIndex2 + i)]));
}   // `doomed` is destroyed here, on the calling (message) thread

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

    bool stolen = false;
    float carryLeft = 0.0f, carryRight = 0.0f;

    if (target == nullptr)
    {
        target = &voices[0];

        for (auto& v : voices)
            if (v.age < target->age)
                target = &v;

        // The new voice takes over from where the old one's output was, then eases to its own.
        stolen = true;
        carryLeft = target->lastLeft;
        carryRight = target->lastRight;
    }

    Voice& v = *target;
    releaseVoiceSample (v);

    const int length = sample->audio.getNumSamples();
    const double sourceRate = sample->sampleRate;

    // Chaos: random pitch detune per hit, up to +/- one octave at full amount.
    const double jitter = (random.nextDouble() * 2.0 - 1.0) * s.chaos * 12.0;
    const double ratio = std::pow (2.0, (s.pitch + jitter) / 12.0);

    v = Voice{};
    v.sample       = sample;
    v.slot         = slot;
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
    v.playing      = v.regionLength >= 1.0;
    v.active       = v.playing;
    v.age          = ++voiceCounter;

    if (stolen && v.active)
    {
        v.lastLeft = carryLeft;
        v.lastRight = carryRight;
        v.smoothNext = true;
    }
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
    {
        gainSmoother.skip (to - from);
        return;
    }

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

        const float gain = gainSmoother.getNextValue();
        sumLeft *= gain;
        sumRight *= gain;

        if (right != nullptr)
        {
            left[i]  = softClip (sumLeft);
            right[i] = softClip (sumRight);
        }
        else
        {
            left[i] = softClip (0.5f * (sumLeft + sumRight));   // mono bus: fold the pair together
        }
    }
}

void GlitchDrumProcessor::renderVoiceFrame (Voice& v, float& left, float& right, const VoiceSettings& s)
{
    float outLeft = 0.0f, outRight = 0.0f;

    if (v.playing)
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
                v.smoothNext = true;   // the loop point is a jump: ease over it
            }
            else
            {
                v.stuttering = false;
            }
        }

        if (v.playPos >= v.regionLength)
        {
            v.playing = false;
            v.smoothNext = true;       // the sample ended: ease out from where it was
        }
        else
        {
            // Map the playhead to a source position (reverse plays the file backwards).
            const double absolute = v.regionStart + v.playPos;
            const double position = v.reverse ? (double) (length - 1) - absolute : absolute;

            // Downsample (sample & hold), then bit-crush. Interpolating first keeps the
            // untouched path clean: with the crush controls at rest it is transparent.
            if (v.holdCounter == 0)
            {
                v.heldLeft  = crush (readInterpolated (audio, 0, position), s.bits);
                v.heldRight = crush (readInterpolated (audio, juce::jmin (1, numChannels - 1), position), s.bits);
            }
            v.holdCounter = (v.holdCounter + 1) % juce::jmax (1, s.downsample);

            const float amp = (float) v.envelope * v.attack * v.velocityGain;
            outLeft  = v.heldLeft * amp;
            outRight = v.heldRight * amp;

            v.envelope *= v.envelopeDecay;
            v.attack    = juce::jmin (1.0f, v.attack + attackStep);
            v.playPos  += v.increment;

            if (v.envelope < envelopeFloor)
            {
                v.playing = false;
                v.smoothNext = true;
            }
        }
    }

    // Any jump in the output (loop point, voice steal, sample end) is replaced by a short
    // exponential glide, so it cannot click. `declick` is the offset still to decay away.
    outLeft  += v.declickLeft;
    outRight += v.declickRight;

    if (v.smoothNext)
    {
        v.declickLeft  += v.lastLeft - outLeft;
        v.declickRight += v.lastRight - outRight;
        outLeft  = v.lastLeft;
        outRight = v.lastRight;
        v.smoothNext = false;
    }

    v.declickLeft  *= declickCoeff;
    v.declickRight *= declickCoeff;
    v.lastLeft  = outLeft;
    v.lastRight = outRight;

    if (! v.playing && std::abs (v.declickLeft) < 1.0e-6f && std::abs (v.declickRight) < 1.0e-6f)
    {
        v.active = false;
        releaseVoiceSample (v);
    }

    left = outLeft;
    right = outRight;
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

    if (! readAll (*reader, maxSampleSeconds, audio, rate))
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
    built->flac = encodeFlac (audio, sampleRate);
    built->audio = std::move (audio);

    install (slot, std::move (built));
    return true;
}

void GlitchDrumProcessor::install (int slot, std::shared_ptr<const LoadedSample> sample)
{
    {
        const juce::SpinLock::ScopedLockType lock (sampleLock);
        pendingSamples[(size_t) slot].swap (sample);
        sampleGeneration.fetch_add (1, std::memory_order_release);
    }

    // `sample` now holds the previous pending one; it is released here, outside the lock. If the
    // audio thread is still using it, it goes to the retire queue instead of being freed there.
    {
        const juce::ScopedLock lock (stateLock);
        missingPaths[(size_t) slot] = {};
    }

    sampleRevision.fetch_add (1);
}

void GlitchDrumProcessor::clearSample (int slot)
{
    if (slot < 0 || slot >= numSlots)
        return;

    install (slot, nullptr);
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

void GlitchDrumProcessor::markMissing (int slot, const juce::String& path)
{
    {
        const juce::ScopedLock lock (stateLock);
        missingPaths[(size_t) slot] = path;
    }

    sampleRevision.fetch_add (1);
}

juce::String GlitchDrumProcessor::getMissingPath (int slot) const
{
    if (slot < 0 || slot >= numSlots)
        return {};

    const juce::ScopedLock lock (stateLock);
    return missingPaths[(size_t) slot];
}

std::shared_ptr<const LoadedSample> GlitchDrumProcessor::getSample (int slot) const
{
    if (slot < 0 || slot >= numSlots)
        return nullptr;

    const juce::SpinLock::ScopedLockType lock (sampleLock);
    return pendingSamples[(size_t) slot];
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

    currentPreset = juce::jlimit (0, (int) std::size (presets) - 1,
                                  (int) state.getProperty ("preset", 0));

    for (int i = 0; i < numSlots; ++i)
        clearSample (i);

    auto restoreFromPath = [this] (int slot, const juce::String& path)
    {
        if (path.isNotEmpty() && ! loadSample (slot, juce::File (path)))
            markMissing (slot, path);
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

        if (blob != nullptr && blob->getSize() > 0 && decodeFlac (*blob, maxSampleSeconds, audio, rate))
        {
            auto sample = std::make_shared<LoadedSample>();
            sample->sampleRate = rate;
            sample->path = path;
            sample->name = node.getProperty ("name").toString();
            sample->flac = *blob;     // already encoded: no need to do it again
            sample->audio = std::move (audio);

            if (sample->name.isEmpty())
                sample->name = juce::File (path).getFileName();

            install (slot, std::move (sample));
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

juce::AudioProcessorValueTreeState::ParameterLayout GlitchDrumProcessor::createParameterLayout()
{
    using namespace juce;

    std::vector<std::unique_ptr<RangedAudioParameter>> params;

    // Each parameter formats and parses its own text, with the unit in it. The editor's knobs show
    // exactly this (the slider attachment takes over their text), and so does the host.
    auto floatParam = [&params] (const char* id, const char* name, NormalisableRange<float> range, float def,
                                 std::function<String (float)> toText, std::function<float (const String&)> fromText)
    {
        params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, range, def,
            AudioParameterFloatAttributes()
                .withStringFromValueFunction ([toText] (float v, int) { return toText (v); })
                .withValueFromStringFunction ([fromText] (const String& t) { return fromText (t); })));
    };

    auto intParam = [&params] (const char* id, const char* name, int lo, int hi, int def,
                               std::function<String (int)> toText, std::function<int (const String&)> fromText)
    {
        params.push_back (std::make_unique<AudioParameterInt> (ParameterID { id, 1 }, name, lo, hi, def,
            AudioParameterIntAttributes()
                .withStringFromValueFunction ([toText] (int v, int) { return toText (v); })
                .withValueFromStringFunction ([fromText] (const String& t) { return fromText (t); })));
    };

    floatParam ("pitch", "Pitch", NormalisableRange<float> (-24.0f, 24.0f, 1.0f), 0.0f,
                [] (float v) { const int st = roundToInt (v); return String (st > 0 ? "+" : "") + String (st) + " st"; },
                [] (const String& t) { return t.getFloatValue(); });

    floatParam ("start", "Start", NormalisableRange<float> (0.0f, 0.99f, 0.001f), 0.0f,
                [] (float v) { return String (roundToInt (v * 100.0f)) + "%"; },
                [] (const String& t) { return t.getFloatValue() / 100.0f; });

    floatParam ("slice", "Slice", NormalisableRange<float> (5.0f, 500.0f, 0.1f, 0.4f), 60.0f,
                [] (float v) { return (v < 100.0f ? String (v, 1) : String (roundToInt (v))) + " ms"; },
                [] (const String& t) { return t.getFloatValue(); });

    intParam ("repeats", "Repeats", 0, 32, 0,
              [] (int v) { return v == 0 ? String ("Off") : String (v) + "x"; },
              [] (const String& t) { return t.containsIgnoreCase ("off") ? 0 : t.getIntValue(); });

    floatParam ("chaos", "Chaos", NormalisableRange<float> (0.0f, 1.0f), 0.0f,
                [] (float v) { return String (roundToInt (v * 100.0f)) + "%"; },
                [] (const String& t) { return t.getFloatValue() / 100.0f; });

    intParam ("bits", "Bits", 1, 16, 16,
              [] (int v) { return String (v) + " bit"; },
              [] (const String& t) { return t.getIntValue(); });

    intParam ("downsample", "Rate Div", 1, 32, 1,
              [] (int v) { return String (v) + "x"; },
              [] (const String& t) { return t.getIntValue(); });

    // Decay: milliseconds up to a second, then seconds. A bare number is milliseconds.
    floatParam ("decay", "Decay", NormalisableRange<float> (10.0f, maxDecayMs, 1.0f, 0.4f), 400.0f,
                [] (float v) { return v >= 1000.0f ? String (v / 1000.0f, 2) + " s" : String (roundToInt (v)) + " ms"; },
                [] (const String& t)
                {
                    const float n = t.getFloatValue();
                    return (t.trim().endsWithIgnoreCase ("s") && ! t.trim().endsWithIgnoreCase ("ms")) ? n * 1000.0f : n;
                });

    params.push_back (std::make_unique<AudioParameterBool> (ParameterID { "reverse", 1 }, "Reverse", false));

    // Gain is a linear amplitude (0 to 2), shown in decibels. A bare number typed in is dB.
    floatParam ("gain", "Gain", NormalisableRange<float> (0.0f, 2.0f), 0.8f,
                [] (float v)
                {
                    if (v < 1.0e-4f)
                        return String ("-inf dB");

                    const float db = Decibels::gainToDecibels (v);
                    return std::abs (db) < 0.05f ? String ("0.0 dB") : String::formatted ("%+.1f dB", db);
                },
                [] (const String& t) { return t.containsIgnoreCase ("inf") ? 0.0f : Decibels::decibelsToGain (t.getFloatValue()); });

    return { params.begin(), params.end() };
}

//==============================================================================
// This creates new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new GlitchDrumProcessor();
}
