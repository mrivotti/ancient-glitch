#pragma once

#include <JuceHeader.h>
#include "GlitchEngine.h"
#include "Parameters.h"
#include "SampleBank.h"
#include <functional>

class GlitchDrumProcessor : public juce::AudioProcessor
{
public:
    static constexpr int numSlots = SampleBank::numSlots;  // one sample per pad
    static constexpr int baseNote = 36;  // slot 0 = MIDI note 36 (C1), slots run upward
    static constexpr float maxDecayMs = params::maxDecayMs;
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

    // Decodes a file on the calling thread and installs it in a pad. Returns false (and leaves
    // the pad alone) if the file can't be read or is longer than maxSampleSeconds.
    bool loadSample (int slot, const juce::File& file);

    // Same, but decodes on a background thread. onFinished runs on the message thread.
    void loadSampleAsync (int slot, const juce::File& file, std::function<void (bool)> onFinished);

    // Installs decoded audio in a pad. Safe from any non-audio thread.
    bool setSample (int slot, juce::AudioBuffer<float> audio, double sampleRate,
                    const juce::String& path = {}, const juce::String& name = {});
    void clearSample (int slot);

    // User actions from the UI: like clearSample() and loadSampleAsync(), but they also tell the
    // host the project changed, so it knows to offer saving. (Restoring a project must not.)
    void removeSample (int slot);
    std::shared_ptr<const LoadedSample> getSample (int slot) const { return bank.getPending (slot); }

    // A project that refers to a file that could not be loaded: the pad stays empty, the path
    // is remembered (and saved again) so the UI can say what is missing.
    juce::String getMissingPath (int slot) const { return bank.getMissingPath (slot); }

    // Changes whenever any pad's sample or missing state changes, so the UI knows to redraw.
    uint32_t getSampleRevision() const { return bank.getRevision(); }
    // Destroys samples the audio thread has finished with (message thread). Called after every
    // load and from the editor's timer.
    void releaseRetiredSamples() { bank.releaseRetired(); }

    static juce::StringArray getPresetNames() { return params::presetNames(); }
    void applyPreset (int index);
    int getCurrentPreset() const { return currentPreset; }

    //==== Banks: the samples on all the pads, saved to one file =======
    static constexpr const char* bankExtension = ".agbank";
    static juce::File banksDirectory();   // where SAVE BANK starts out

    // Writes the pads to a file, audio included. Message thread.
    bool saveBank (const juce::File&);

    // Replaces all the pads with a bank's. Returns false, leaving the pads alone, if the file is not a readable bank.
    bool loadBank (const juce::File&);

    // The same for the UI: reads on a background thread, and tells the host the project changed. onFinished runs on
    // the message thread. A later request (or opening a project) cancels this one, and then it is not called.
    void loadBankAsync (const juce::File&, std::function<void (bool)> onFinished);

    // Starts a new bank: empties all the pads. Previous and next then start from the first or last bank in the folder
    // last used. Cancels a bank still loading.
    void newBank();

    juce::File getCurrentBank() const;   // the bank last loaded or saved, if any

    // The bank before (-1) or after (+1) the last one asked for, by name, in its folder, wrapping round. With none
    // yet, the first or last in banksDirectory(). Returns an empty File if the folder holds no banks.
    juce::File getNeighbourBank (int direction) const;

    // True if the pads hold something that has changed since a bank was last loaded or saved.
    bool hasUnsavedBankChanges() const;

    // Incremented on every hit of a pad, so the UI can flash it.
    uint32_t getPadHits (int slot) const { return engine.getPadHits (slot); }

    juce::AudioProcessorValueTreeState apvts;
    juce::MidiKeyboardState keyboardState;

private:
    // What one pad is to hold: a sample, or the path of one that could not be read, or nothing.
    struct PadContent
    {
        std::shared_ptr<const LoadedSample> sample;
        juce::String missingPath;
    };
    using PadContents = std::array<PadContent, (size_t) numSlots>;

    void markProjectChanged();
    std::shared_ptr<const LoadedSample> readSampleFile (const juce::File&);
    void appendSampleNodes (juce::ValueTree&) const;
    PadContents readSampleNodes (const std::vector<juce::ValueTree>&);
    bool readBank (const juce::File&, PadContents&);
    void applyBank (const juce::File&, const PadContents&);
    void install (const PadContents&);

    juce::AudioFormatManager formatManager;
    SampleBank bank;
    GlitchEngine engine { bank };
    int currentPreset = 0;

    juce::CriticalSection bankLock;   // guards the two files (never taken by the audio thread)
    juce::File currentBank, browsedBank;   // browsedBank: where previous and next step from
    std::atomic<uint32_t> cleanRevision { 0 };   // the sample revision that matches a saved bank
    std::atomic<uint32_t> bankRequest { 0 };     // only the latest bank asked for is applied

    // Last member: destroyed first, so background loads finish before anything they touch goes away.
    juce::ThreadPool loadPool { 1 };

    JUCE_DECLARE_WEAK_REFERENCEABLE (GlitchDrumProcessor)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlitchDrumProcessor)
};
