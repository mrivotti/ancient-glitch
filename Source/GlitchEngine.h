#pragma once

#include "DspUtils.h"
#include "Parameters.h"
#include "SampleBank.h"
#include <array>

// The sound engine: sixteen voices that play the pads' samples with the glitch controls applied.
// Everything here runs on the audio thread. Samples come from the SampleBank.
class GlitchEngine
{
public:
    using VoiceSettings = params::VoiceSettings;

    explicit GlitchEngine (SampleBank&);

    // Resets all voices and the chaos generator. `initialGain` is the gain at the start of playback.
    void prepare (double sampleRate, float initialGain);

    void setGainTarget (float gain) { gainSmoother.setTargetValue (gain); }

    // Starts a hit on a pad. A free voice is used, or the oldest is stolen.
    void trigger (const VoiceSettings&, int slot, int velocity);

    // Adds the voices to `buffer` between the two sample positions (mono or stereo).
    void renderRange (juce::AudioBuffer<float>&, int from, int to, const VoiceSettings&);

    // Incremented on every hit of a pad, so the UI can flash it.
    uint32_t getPadHits (int slot) const { return padHits[(size_t) slot].load(); }

private:
    struct Voice
    {
        std::shared_ptr<const LoadedSample> sample;
        bool active = false;        // the slot is in use: playing, or still gliding to silence
        bool playing = false;       // the source is still producing sound
        bool smoothNext = false;    // the next output frame follows a jump and must be eased
        int slot = 0;               // which pad's sample this is (to tell if it was replaced)
        bool reverse = false;
        bool stuttering = false;
        double playPos = 0.0;       // in source samples, relative to regionStart
        double increment = 1.0;     // source samples advanced per output sample
        dsp::AntiAliasKernel antiAlias;   // low-pass for increment > 1, else untouched
        double regionStart = 0.0;
        double regionLength = 0.0;
        double windowLength = 0.0;
        int repeatsLeft = 0;
        double envelope = 0.0;
        float attack = 0.0f;        // 0..1 onset ramp
        float lastLeft = 0.0f, lastRight = 0.0f;       // previous output frame
        float declickLeft = 0.0f, declickRight = 0.0f; // jump still being eased away
        double envelopeDecay = 0.999;
        float velocityGain = 1.0f;
        int holdCounter = 0;
        float heldLeft = 0.0f;
        float heldRight = 0.0f;
        uint64_t age = 0;           // for voice stealing
    };

    static constexpr int numVoices = 16;
    static constexpr float envelopeFloor = 1.0e-4f;       // -80 dB: the voice ends here
    static constexpr double attackSeconds = 0.001;        // onset ramp
    static constexpr double declickSeconds = 0.0015;      // time constant of the jump glide

    void releaseVoiceSample (Voice&);
    void renderVoiceFrame (Voice&, float& left, float& right, const VoiceSettings&);

    SampleBank& bank;
    std::array<std::atomic<uint32_t>, SampleBank::numSlots> padHits {};
    std::array<Voice, numVoices> voices;
    uint64_t voiceCounter = 0;
    juce::Random random;
    double hostSampleRate = 44100.0;
    float attackStep = 0.02f;
    float declickCoeff = 0.99f;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gainSmoother;
};
