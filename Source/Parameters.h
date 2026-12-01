#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// The plugin's parameters: their IDs, how they are laid out, the values the engine reads from
// them each block, and the factory presets.
namespace params
{
    namespace id
    {
        inline constexpr const char* pitch      = "pitch";
        inline constexpr const char* start      = "start";
        inline constexpr const char* slice      = "slice";
        inline constexpr const char* repeats    = "repeats";
        inline constexpr const char* chaos      = "chaos";
        inline constexpr const char* bits       = "bits";
        inline constexpr const char* downsample = "downsample";
        inline constexpr const char* decay      = "decay";
        inline constexpr const char* reverse    = "reverse";
        inline constexpr const char* gain       = "gain";
        inline constexpr const char* mix        = "mix";
    }

    inline constexpr float maxDecayMs = 4000.0f;

    // One snapshot of every parameter, as plain units, read once per block.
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
        float mix = 1.0f;         // 0 = the clean sample, 1 = fully glitched
    };

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
    VoiceSettings readSettings (juce::AudioProcessorValueTreeState&);   // audio thread safe

    juce::StringArray presetNames();
    int numPresets();
    void applyPreset (juce::AudioProcessorValueTreeState&, int index);
}
