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
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    //==== Public API for the editor (message thread) ==================
    bool loadSample (int slot, const juce::File& file);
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
        bool active = false;
        bool reverse = false;
        bool stuttering = false;
        double playPos = 0.0;       // in source samples, relative to regionStart
        double increment = 1.0;     // source samples advanced per output sample
        double regionStart = 0.0;
        double regionLength = 0.0;
        double windowLength = 0.0;
        int repeatsLeft = 0;
        double envelope = 0.0;
        double envelopeDecay = 0.999;
        float velocityGain = 1.0f;
        int holdCounter = 0;
        float heldLeft = 0.0f;
        float heldRight = 0.0f;
        uint64_t age = 0;           // for voice stealing
    };

    static constexpr int numVoices = 16;

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    VoiceSettings readSettings();
    void triggerVoice (const VoiceSettings&, int note, int velocity);
    void renderRange (juce::AudioBuffer<float>&, int from, int to, const VoiceSettings&);
    void renderVoiceFrame (Voice&, float& left, float& right, const VoiceSettings&);

    juce::AudioFormatManager formatManager;
    std::array<juce::String, numSlots> slotPaths;   // message thread only

    // Message thread writes pendingSamples under sampleLock; the audio thread
    // try-locks it once per block and copies it into currentSamples.
    juce::SpinLock sampleLock;
    std::array<std::shared_ptr<const LoadedSample>, numSlots> pendingSamples;
    std::array<std::shared_ptr<const LoadedSample>, numSlots> currentSamples;  // audio thread only

    std::array<std::atomic<uint32_t>, numSlots> padHits {};
    std::array<Voice, numVoices> voices;
    uint64_t voiceCounter = 0;
    int currentPreset = 0;
    juce::Random random;
    double hostSampleRate = 44100.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlitchDrumProcessor)
};
