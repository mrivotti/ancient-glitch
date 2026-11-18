#include "SampleCodec.h"

namespace codec
{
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
