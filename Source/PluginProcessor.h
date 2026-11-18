#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>

// A decoded sample, kept in memory (up to stereo).
struct LoadedSample
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
};

class GlitchDrumProcessor : public juce::AudioProcessor
{
public:
    static constexpr int numSlots = 16;  // one sample per pad
    static constexpr int baseNote = 36;  // slot 0 = MIDI note 36 (C1), slots run upward
    static constexpr float maxDecayMs = 4000.0f;
    static constexpr double maxSampleSeconds = 60.0;  // longest sample that will be loaded

    GlitchDrumProcessor();
    ~GlitchDrumProcessor() override = default;

    //==== AudioProcessor ==============================================
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // Longest possible ring-out: the 4 s decay reaches the envelope floor (-80 dB) at 4/3 of
    // that, plus the short glide at the end of a voice.
    double getTailLengthSeconds() const override { return maxDecayMs * 0.001 * (4.0 / 3.0) + 0.05; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==== Public API for the editor (message thread) ==================
    bool loadSample (int slot, const juce::File& file);
    // Install decoded audio in a pad (message thread). loadSample() decodes a file and calls this.
    bool setSample (int slot, juce::AudioBuffer<float> audio, double sampleRate);
    std::shared_ptr<const LoadedSample> getSample (int slot) const;
    // Destroys samples the audio thread has finished with (message thread). Called after every
    // load and from the editor's timer.
    void releaseRetiredSamples();
    juce::String getSlotPath (int slot) const { return slotPaths[(size_t) slot]; }

    static juce::StringArray getPresetNames();
    void applyPreset (int index);
    int getCurrentPreset() const { return currentPreset; }

    // Incremented on every hit of a pad, so the UI can flash it.
    uint32_t getPadHits (int slot) const { return padHits[(size_t) slot].load(); }

    juce::AudioProcessorValueTreeState apvts;
    juce::MidiKeyboardState keyboardState;

private:
    struct VoiceSettings
    {
        float pitch = 0.0f;       // semitones
        float start = 0.0f;       // 0..1 position in the sample
        float sliceMs = 60.0f;    // stutter window length
        int repeats = 0;          // how many times the window loops
        int bits = 16;            // bit depth (crush)
        int downsample = 1;       // sample-and-hold factor (crush)
        float decayMs = 400.0f;   // time to -60 dB
        float chaos = 0.0f;       // random pitch detune per hit
        bool reverse = false;
        float gain = 0.8f;
    };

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

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    VoiceSettings readSettings();
    void syncSamples();
    void retireSample (std::shared_ptr<const LoadedSample>);
    void releaseVoiceSample (Voice&);
    void triggerVoice (const VoiceSettings&, int note, int velocity);
    void renderRange (juce::AudioBuffer<float>&, int from, int to, const VoiceSettings&);
    void renderVoiceFrame (Voice&, float& left, float& right, const VoiceSettings&);

    juce::AudioFormatManager formatManager;
    std::array<juce::String, numSlots> slotPaths;   // message thread only

    // Message thread writes pendingSamples under sampleLock; the audio thread
    // try-locks it once per block and copies it into currentSamples.
    mutable juce::SpinLock sampleLock;
    std::array<std::shared_ptr<const LoadedSample>, numSlots> pendingSamples;
    std::array<std::shared_ptr<const LoadedSample>, numSlots> currentSamples;  // audio thread only

    std::atomic<uint32_t> sampleGeneration { 0 };   // bumped when pendingSamples changes
    uint32_t seenGeneration = 0;                    // audio thread only

    // Samples the audio thread has finished with, waiting for the message thread to destroy them.
    static constexpr int retiredCapacity = 128;
    juce::AbstractFifo retiredFifo { retiredCapacity };
    std::array<std::shared_ptr<const LoadedSample>, retiredCapacity> retiredSamples;

    std::array<std::atomic<uint32_t>, numSlots> padHits {};
    std::array<Voice, numVoices> voices;
    uint64_t voiceCounter = 0;
    int currentPreset = 0;
    juce::Random random;
    double hostSampleRate = 44100.0;
    float attackStep = 0.02f;
    float declickCoeff = 0.99f;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> gainSmoother;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlitchDrumProcessor)
};
