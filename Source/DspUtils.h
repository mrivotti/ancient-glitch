#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <cmath>

// Small stateless DSP helpers used by the engine.
namespace dsp
{
    // Bit-depth reduction: quantise to 2^(bits-1) steps per polarity.
    inline float crush (float x, int bits)
    {
        if (bits >= 16)
            return x;

        const float steps = (float) (1 << (bits - 1));
        return std::round (x * steps) / steps;
    }

    // Output ceiling: untouched below 0.8, then a smooth knee that approaches (and never
    // passes) full scale, so a pile-up of voices can't clip the host's bus.
    inline float softClip (float x)
    {
        constexpr float knee = 0.8f;
        const float a = std::abs (x);

        if (a <= knee)
            return x;

        return std::copysign (knee + (1.0f - knee) * std::tanh ((a - knee) / (1.0f - knee)), x);
    }

    // 4-point Catmull-Rom interpolation between y0 and y1, frac in [0, 1).
    inline float hermite (float ym1, float y0, float y1, float y2, float frac)
    {
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * frac + c2) * frac + c1) * frac + y0;
    }

    // Reads channel `ch` at a fractional source position.
    inline float readInterpolated (const juce::AudioBuffer<float>& audio, int ch, double pos)
    {
        const int last = audio.getNumSamples() - 1;
        const double clamped = juce::jlimit (0.0, (double) last, pos);
        const int i = (int) clamped;
        const float frac = (float) (clamped - (double) i);
        const float* d = audio.getReadPointer (ch);

        if (frac == 0.0f)
            return d[i];

        return hermite (d[juce::jmax (0, i - 1)], d[i], d[juce::jmin (last, i + 1)],
                        d[juce::jmin (last, i + 2)], frac);
    }
}
