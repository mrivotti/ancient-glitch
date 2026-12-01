#include "Parameters.h"

namespace params
{
namespace
{
    struct PresetData
    {
        const char* name;
        float pitch, start, sliceMs;
        int repeats;
        float chaos;
        int bits, downsample;
        float decayMs;
        bool reverse;
        float gain;
    };

    // Starting points for common glitch-drum sounds. All values are plain units.
    constexpr PresetData presets[] = {
        { "Init",          0.0f,  0.0f,  60.0f,  0, 0.0f,  16, 1,  400.0f, false, 0.8f },
        { "Stutter Kick",  0.0f,  0.0f,  40.0f,  6, 0.0f,  16, 1,  300.0f, false, 0.9f },
        { "Crushed Snare", 2.0f,  0.0f,  60.0f,  0, 0.0f,   4, 6,  250.0f, false, 0.8f },
        { "Reverse Hat",   0.0f,  0.0f,  60.0f,  0, 0.2f,   8, 2,  150.0f, true,  0.7f },
        { "Chaos Tom",    -5.0f,  0.0f, 120.0f,  3, 0.8f,  10, 1,  600.0f, false, 0.8f },
        { "Bitrot",        0.0f,  0.0f,  60.0f,  0, 0.3f,   3, 16, 900.0f, false, 0.7f },
        { "Stutter Burst", 7.0f,  0.0f,  15.0f, 16, 0.0f,  16, 1,  800.0f, false, 0.8f },
        { "Pitch Drop",  -12.0f,  0.0f, 200.0f,  2, 0.0f,  12, 1, 1500.0f, false, 0.8f },
        { "Glitch Clap",   0.0f,  0.0f,  25.0f,  4, 0.4f,   6, 3,  180.0f, false, 0.8f },
    };
}

juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    using namespace juce;

    std::vector<std::unique_ptr<RangedAudioParameter>> params;

    // Each parameter formats and parses its own text, with the unit in it. The editor's knobs show
    // exactly this (the slider attachment takes over their text), and so does the host.
    auto floatParam = [&params] (const char* id, const char* name, NormalisableRange<float> range, float def,
                                 std::function<String (float)> toText, std::function<float (const String&)> fromText)
    {
        params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id, 1 }, name, range, def,
            AudioParameterFloatAttributes()
                .withStringFromValueFunction ([toText] (float v, int) { return toText (v); })
                .withValueFromStringFunction ([fromText] (const String& t) { return fromText (t); })));
    };

    auto intParam = [&params] (const char* id, const char* name, int lo, int hi, int def,
                               std::function<String (int)> toText, std::function<int (const String&)> fromText)
    {
        params.push_back (std::make_unique<AudioParameterInt> (ParameterID { id, 1 }, name, lo, hi, def,
            AudioParameterIntAttributes()
                .withStringFromValueFunction ([toText] (int v, int) { return toText (v); })
                .withValueFromStringFunction ([fromText] (const String& t) { return fromText (t); })));
    };

    floatParam (id::pitch, "Pitch", NormalisableRange<float> (-24.0f, 24.0f, 1.0f), 0.0f,
                [] (float v) { const int st = roundToInt (v); return String (st > 0 ? "+" : "") + String (st) + " st"; },
                [] (const String& t) { return t.getFloatValue(); });

    floatParam (id::start, "Start", NormalisableRange<float> (0.0f, 0.99f, 0.001f), 0.0f,
                [] (float v) { return String (roundToInt (v * 100.0f)) + "%"; },
                [] (const String& t) { return t.getFloatValue() / 100.0f; });

    floatParam (id::slice, "Slice", NormalisableRange<float> (5.0f, 500.0f, 0.1f, 0.4f), 60.0f,
                [] (float v) { return (v < 100.0f ? String (v, 1) : String (roundToInt (v))) + " ms"; },
                [] (const String& t) { return t.getFloatValue(); });

    intParam (id::repeats, "Repeats", 0, 32, 0,
              [] (int v) { return v == 0 ? String ("Off") : String (v) + "x"; },
              [] (const String& t) { return t.containsIgnoreCase ("off") ? 0 : t.getIntValue(); });

    floatParam (id::chaos, "Chaos", NormalisableRange<float> (0.0f, 1.0f), 0.0f,
                [] (float v) { return String (roundToInt (v * 100.0f)) + "%"; },
                [] (const String& t) { return t.getFloatValue() / 100.0f; });

    intParam (id::bits, "Bits", 1, 16, 16,
              [] (int v) { return String (v) + " bit"; },
              [] (const String& t) { return t.getIntValue(); });

    intParam (id::downsample, "Rate Div", 1, 32, 1,
              [] (int v) { return String (v) + "x"; },
              [] (const String& t) { return t.getIntValue(); });

    // Decay: milliseconds up to a second, then seconds. A bare number is milliseconds.
    floatParam (id::decay, "Decay", NormalisableRange<float> (10.0f, maxDecayMs, 1.0f, 0.4f), 400.0f,
                [] (float v) { return v >= 1000.0f ? String (v / 1000.0f, 2) + " s" : String (roundToInt (v)) + " ms"; },
                [] (const String& t)
                {
                    const float n = t.getFloatValue();
                    return (t.trim().endsWithIgnoreCase ("s") && ! t.trim().endsWithIgnoreCase ("ms")) ? n * 1000.0f : n;
                });

    params.push_back (std::make_unique<AudioParameterBool> (ParameterID { id::reverse, 1 }, "Reverse", false));

    // Gain is a linear amplitude (0 to 2), shown in decibels. A bare number typed in is dB.
    floatParam (id::gain, "Gain", NormalisableRange<float> (0.0f, 2.0f), 0.8f,
                [] (float v)
                {
                    if (v < 1.0e-4f)
                        return String ("-inf dB");

                    const float db = Decibels::gainToDecibels (v);
                    return std::abs (db) < 0.05f ? String ("0.0 dB") : String::formatted ("%+.1f dB", db);
                },
                [] (const String& t) { return t.containsIgnoreCase ("inf") ? 0.0f : Decibels::decibelsToGain (t.getFloatValue()); });

    // Blend of the clean sample (0) and the glitched one (1). Added after the first release, hence version hint 2:
    // Audio Units list newer parameters after the older ones. The default leaves older projects as they were.
    params.push_back (std::make_unique<AudioParameterFloat> (ParameterID { id::mix, 2 }, "Mix",
        NormalisableRange<float> (0.0f, 1.0f), 1.0f,
        AudioParameterFloatAttributes()
            .withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100.0f)) + "%"; })
            .withValueFromStringFunction ([] (const String& t) { return t.getFloatValue() / 100.0f; })));

    return { params.begin(), params.end() };
}

VoiceSettings readSettings (juce::AudioProcessorValueTreeState& apvts)
{
    auto value = [&apvts] (const char* name) { return apvts.getRawParameterValue (name)->load(); };

    VoiceSettings s;
    s.pitch      = value (id::pitch);
    s.start      = value (id::start);
    s.sliceMs    = value (id::slice);
    s.repeats    = juce::roundToInt (value (id::repeats));
    s.bits       = juce::roundToInt (value (id::bits));
    s.downsample = juce::roundToInt (value (id::downsample));
    s.decayMs    = value (id::decay);
    s.chaos      = value (id::chaos);
    s.reverse    = value (id::reverse) >= 0.5f;
    s.gain       = value (id::gain);
    s.mix        = value (id::mix);
    return s;
}

juce::StringArray presetNames()
{
    juce::StringArray names;

    for (const auto& p : presets)
        names.add (p.name);

    return names;
}

int numPresets() { return (int) std::size (presets); }

void applyPreset (juce::AudioProcessorValueTreeState& apvts, int index)
{
    if (! juce::isPositiveAndBelow (index, numPresets()))
        return;

    const auto& p = presets[index];

    auto set = [&apvts] (const char* name, float value)
    {
        if (auto* param = apvts.getParameter (name))
            param->setValueNotifyingHost (param->convertTo0to1 (value));
    };

    set (id::pitch, p.pitch);
    set (id::start, p.start);
    set (id::slice, p.sliceMs);
    set (id::repeats, (float) p.repeats);
    set (id::chaos, p.chaos);
    set (id::bits, (float) p.bits);
    set (id::downsample, (float) p.downsample);
    set (id::decay, p.decayMs);
    set (id::reverse, p.reverse ? 1.0f : 0.0f);
    set (id::gain, p.gain);
    set (id::mix, 1.0f);   // a preset is heard in full
}
}
