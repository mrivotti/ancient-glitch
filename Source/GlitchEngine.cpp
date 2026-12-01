#include "GlitchEngine.h"
#include "DspUtils.h"

GlitchEngine::GlitchEngine (SampleBank& b) : bank (b) {}

void GlitchEngine::prepare (double sampleRate, float initialGain, float initialMix)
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
    gainSmoother.setCurrentAndTargetValue (initialGain);
    mixSmoother.reset (sampleRate, 0.02);
    mixSmoother.setCurrentAndTargetValue (initialMix);
}

void GlitchEngine::releaseVoiceSample (Voice& v)
{
    if (v.sample == nullptr)
        return;

    // While the audio thread's own table still holds the sample, dropping this reference
    // can't be the last one. Otherwise the sample was replaced: park it for the message thread.
    if (v.sample == bank.current (v.slot))
        v.sample.reset();
    else
        bank.retire (std::move (v.sample));

    v.sample = nullptr;
}

void GlitchEngine::trigger (const VoiceSettings& s, int slot, int velocity)
{
    if (slot < 0 || slot >= SampleBank::numSlots)
        return;

    const auto sample = bank.current (slot);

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
        const float mix = mixSmoother.getCurrentValue();
        carryLeft  = target->glitchDeclick.lastLeft * mix + target->cleanDeclick.lastLeft * (1.0f - mix);
        carryRight = target->glitchDeclick.lastRight * mix + target->cleanDeclick.lastRight * (1.0f - mix);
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
    dsp::designAntiAliasKernel (v.antiAlias, v.increment);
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
    v.cleanIncrement = sourceRate / hostSampleRate;
    dsp::designAntiAliasKernel (v.cleanAntiAlias, v.cleanIncrement);
    v.cleanPlaying = length >= 1;
    v.active       = v.playing;
    v.age          = ++voiceCounter;

    if (stolen && v.active)
    {
        for (auto* declick : { &v.glitchDeclick, &v.cleanDeclick })
        {
            declick->lastLeft = carryLeft;
            declick->lastRight = carryRight;
            declick->smoothNext = true;
        }
    }
}

void GlitchEngine::renderRange (juce::AudioBuffer<float>& buffer, int from, int to,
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
        mixSmoother.skip (to - from);
        return;
    }

    auto* left  = buffer.getWritePointer (0);
    auto* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer (1) : nullptr;

    for (int i = from; i < to; ++i)
    {
        float sumLeft = 0.0f, sumRight = 0.0f;
        const float mix = mixSmoother.getNextValue();

        for (auto& v : voices)
        {
            if (! v.active)
                continue;

            float l = 0.0f, r = 0.0f;
            renderVoiceFrame (v, l, r, s, mix);
            sumLeft += l;
            sumRight += r;
        }

        const float gain = gainSmoother.getNextValue();
        sumLeft *= gain;
        sumRight *= gain;

        if (right != nullptr)
        {
            left[i]  = dsp::softClip (sumLeft);
            right[i] = dsp::softClip (sumRight);
        }
        else
        {
            left[i] = dsp::softClip (0.5f * (sumLeft + sumRight));   // mono bus: fold the pair together
        }
    }
}

void GlitchEngine::Declick::process (float& left, float& right, float coeff)
{
    left  += offsetLeft;
    right += offsetRight;

    if (smoothNext)
    {
        offsetLeft  += lastLeft - left;
        offsetRight += lastRight - right;
        left  = lastLeft;
        right = lastRight;
        smoothNext = false;
    }

    offsetLeft  *= coeff;
    offsetRight *= coeff;
    lastLeft  = left;
    lastRight = right;
}

void GlitchEngine::renderVoiceFrame (Voice& v, float& left, float& right, const VoiceSettings& s, float mix)
{
    float outLeft = 0.0f, outRight = 0.0f;
    float cleanLeft = 0.0f, cleanRight = 0.0f;

    // Reads one source frame, band-limited when it is read faster than the output rate.
    auto read = [&v] (double position, const dsp::AntiAliasKernel& antiAlias, float& l, float& r)
    {
        const auto& audio = v.sample->audio;

        if (antiAlias.taps > 0)
        {
            dsp::readFiltered (audio, position, antiAlias, l, r);
        }
        else
        {
            l = dsp::readInterpolated (audio, 0, position);
            r = dsp::readInterpolated (audio, juce::jmin (1, audio.getNumChannels() - 1), position);
        }
    };

    if (v.playing)
    {
        // Stutter: loop the window `repeatsLeft` times, then carry on normally.
        if (v.stuttering && v.playPos >= v.windowLength)
        {
            if (v.repeatsLeft > 0)
            {
                --v.repeatsLeft;
                v.playPos -= v.windowLength;
                v.glitchDeclick.smoothNext = true;   // the loop point is a jump: ease over it
            }
            else
            {
                v.stuttering = false;
            }
        }

        if (v.playPos >= v.regionLength)
        {
            v.playing = false;
            v.glitchDeclick.smoothNext = true;       // the sample ended: ease out from where it was
        }
    }

    if (v.cleanPlaying && v.cleanPos >= v.sample->audio.getNumSamples())
    {
        v.cleanPlaying = false;
        v.cleanDeclick.smoothNext = true;
    }

    if (v.playing || v.cleanPlaying)
    {
        const float amp = (float) v.envelope * v.attack * v.velocityGain;

        if (v.playing)
        {
            // Map the playhead to a source position (reverse plays the file backwards).
            const double absolute = v.regionStart + v.playPos;
            const double position = v.reverse ? (double) (v.sample->audio.getNumSamples() - 1) - absolute : absolute;

            // Downsample (sample & hold), then bit-crush. Interpolating first keeps the
            // untouched path clean: with the crush controls at rest it is transparent.
            if (v.holdCounter == 0)
            {
                float l, r;
                read (position, v.antiAlias, l, r);
                v.heldLeft  = dsp::crush (l, s.bits);
                v.heldRight = dsp::crush (r, s.bits);
            }
            v.holdCounter = (v.holdCounter + 1) % juce::jmax (1, s.downsample);

            outLeft  = v.heldLeft * amp;
            outRight = v.heldRight * amp;
            v.playPos += v.increment;
        }

        if (v.cleanPlaying)
        {
            read (v.cleanPos, v.cleanAntiAlias, cleanLeft, cleanRight);
            cleanLeft  *= amp;
            cleanRight *= amp;
            v.cleanPos += v.cleanIncrement;
        }

        v.envelope *= v.envelopeDecay;
        v.attack    = juce::jmin (1.0f, v.attack + attackStep);

        if (v.envelope < envelopeFloor)
        {
            if (v.playing)
                v.glitchDeclick.smoothNext = true;
            if (v.cleanPlaying)
                v.cleanDeclick.smoothNext = true;
            v.playing = v.cleanPlaying = false;
        }
    }

    v.glitchDeclick.process (outLeft, outRight, declickCoeff);
    v.cleanDeclick.process (cleanLeft, cleanRight, declickCoeff);

    left  = outLeft * mix + cleanLeft * (1.0f - mix);
    right = outRight * mix + cleanRight * (1.0f - mix);

    // The voice is free once everything that can still be heard has ended. With the mix fully glitched and
    // staying there, the clean signal cannot be heard, so it doesn't hold the voice.
    const bool cleanAudible = mix < 1.0f || mixSmoother.isSmoothing();
    const bool glitchDone = ! v.playing && v.glitchDeclick.settled();
    const bool cleanDone  = ! v.cleanPlaying && v.cleanDeclick.settled();

    if (glitchDone && (cleanDone || ! cleanAudible))
    {
        v.active = false;
        releaseVoiceSample (v);
    }
}
