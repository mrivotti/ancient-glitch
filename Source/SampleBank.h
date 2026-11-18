#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <atomic>
#include <memory>

// A decoded sample, kept in memory (up to stereo). Immutable once installed in a pad.
struct LoadedSample
{
    juce::AudioBuffer<float> audio;
    double sampleRate = 44100.0;
    juce::String path;        // where it was loaded from (the file may have moved since)
    juce::String name;        // file name shown in the UI
    juce::MemoryBlock flac;   // lossless copy that is saved inside the project
};

// The sample in each pad, shared between the message thread (which loads and replaces samples)
// and the audio thread (which plays them) without the audio thread ever waiting or freeing memory.
//
// The message thread writes `pending` under a spin lock; the audio thread try-locks once per block
// and copies the change into its own table (`current`). Samples the audio thread lets go of are
// parked in a fixed-size queue, and the message thread destroys them.
class SampleBank
{
public:
    static constexpr int numSlots = 16;  // one sample per pad

    //==== Message thread ==============================================
    // Puts a sample in a pad (nullptr empties it) and clears any missing-file marker.
    void install (int slot, std::shared_ptr<const LoadedSample>);

    // A project that refers to a file that could not be loaded: the pad stays empty, the path
    // is remembered so the UI can say what is missing.
    void markMissing (int slot, const juce::String& path);
    juce::String getMissingPath (int slot) const;

    std::shared_ptr<const LoadedSample> getPending (int slot) const;

    // Changes whenever any pad's sample or missing state changes, so the UI knows to redraw.
    uint32_t getRevision() const { return revision.load(); }

    // Destroys samples the audio thread has finished with.
    void releaseRetired();

    //==== Audio thread ================================================
    // Picks up changes made by the message thread. Never blocks.
    void sync();

    // What the audio thread is playing from. Audio thread only.
    const std::shared_ptr<const LoadedSample>& current (int slot) const { return currentSamples[(size_t) slot]; }

    // The audio thread must not free memory: a sample it has stopped using goes through here.
    void retire (std::shared_ptr<const LoadedSample>);

private:
    juce::CriticalSection stateLock;                       // guards missingPaths (never taken by the audio thread)
    std::array<juce::String, numSlots> missingPaths;
    std::atomic<uint32_t> revision { 0 };
    juce::CriticalSection retireLock;                      // serialises the consumers of retiredFifo

    mutable juce::SpinLock sampleLock;
    std::array<std::shared_ptr<const LoadedSample>, numSlots> pendingSamples;
    std::array<std::shared_ptr<const LoadedSample>, numSlots> currentSamples;  // audio thread only

    std::atomic<uint32_t> generation { 0 };   // bumped when pendingSamples changes
    uint32_t seenGeneration = 0;              // audio thread only

    static constexpr int retiredCapacity = 128;
    juce::AbstractFifo retiredFifo { retiredCapacity };
    std::array<std::shared_ptr<const LoadedSample>, retiredCapacity> retiredSamples;
};
