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

    // Resets all voices and the chaos generator. The gain and mix are those at the start of playback.
    void prepare (double sampleRate, float initialGain, float initialMix);

    void setGainTarget (float gain) { gainSmoother.setTargetValue (gain); }
    void setMixTarget (float mix) { mixSmoother.setTargetValue (mix); }

    // Starts a hit on a pad. A free voice is used, or the oldest is stolen.
    void trigger (const VoiceSettings&, int slot, int velocity);

    // Adds the voices to `buffer` between the two sample positions (mono or stereo).
    void renderRange (juce::AudioBuffer<float>&, int from, int to, const VoiceSettings&);

    // Incremented on every hit of a pad, so the UI can flash it.
    uint32_t getPadHits (int slot) const { return padHits[(size_t) slot].load(); }

private:
    // Any jump in a signal (loop point, voice steal, sample end) is replaced by a short exponential glide,
    // so it cannot click. The clean and the glitched signal jump at different times, so each has its own.
    struct Declick
    {
        bool smoothNext = false;    // the next output frame follows a jump and must be eased
        float lastLeft = 0.0f, lastRight = 0.0f;       // previous output frame
        float offsetLeft = 0.0f, offsetRight = 0.0f;   // jump still being eased away

        void process (float& left, float& right, float coeff);
        bool settled() const { return std::abs (offsetLeft) < 1.0e-6f && std::abs (offsetRight) < 1.0e-6f; }
    };

    struct Voice
    {
        std::shared_ptr<const LoadedSample> sample;
        bool active = false;        // the slot is in use: playing, or still gliding to silence
        bool playing = false;       // the source is still producing sound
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
        Declick glitchDeclick, cleanDeclick;
        // The clean signal for the Mix control: the whole sample, forward, at its own pitch.
        bool cleanPlaying = false;
        double cleanPos = 0.0;      // in source samples
        double cleanIncrement = 1.0;
        dsp::AntiAliasKernel cleanAntiAlias;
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
    void renderVoiceFrame (Voice&, float& left, float& right, const VoiceSettings&, float mix);

    SampleBank& bank;
    std::array<std::atomic<uint32_t>, SampleBank::numSlots> padHits {};
    std::array<Voice, numVoices> voices;
    uint64_t voiceCounter = 0;
    juce::Random random;
    double hostSampleRate = 44100.0;
    float attackStep = 0.02f;
    float declickCoeff = 0.99f;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gainSmoother, mixSmoother;
};
