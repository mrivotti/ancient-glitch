#pragma once

#include <juce_audio_formats/juce_audio_formats.h>

// Reading and writing the audio that is stored in a project and loaded from files.
namespace codec
{
    // Lossless copy of a sample for storing in the project (24-bit FLAC). Empty on failure.
    juce::MemoryBlock encodeFlac (const juce::AudioBuffer<float>& audio, double sampleRate);

    // Decodes audio from a reader into at most two channels. Rejects anything over the length cap.
    bool readAll (juce::AudioFormatReader& reader, double maxSeconds,
                  juce::AudioBuffer<float>& out, double& sampleRate);

    bool decodeFlac (const juce::MemoryBlock& block, double maxSeconds,
                     juce::AudioBuffer<float>& out, double& sampleRate);
}
