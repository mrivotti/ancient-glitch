#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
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

    // Anti-aliasing for playback faster than the output rate (pitching up, or a sample recorded at a
    // higher rate than the host). Plain interpolation would let everything above the output's
    // Nyquist fold back down as inharmonic tones; this removes it first. The filter is a
    // Kaiser-windowed sinc with its cutoff at the output's Nyquist, evaluated at integer source
    // offsets from the playhead, so the playhead's fractional part is shared by every tap.
    constexpr int maxFilterTaps = 65;   // odd; steps beyond about 4x get a gentler filter

    struct AntiAliasKernel
    {
        int taps = 0;   // 0: no filtering needed (not reading faster than the output rate)
        std::array<float, maxFilterTaps> h {};
    };

    inline double besselI0 (double x)
    {
        double sum = 1.0, term = 1.0;

        for (int k = 1; k < 40; ++k)
        {
            term *= (x / (2.0 * k)) * (x / (2.0 * k));
            sum += term;

            if (term < 1.0e-12 * sum)
                break;
        }

        return sum;
    }

    // `step` is source samples advanced per output sample. Not real-time critical: once per hit.
    inline void designAntiAliasKernel (AntiAliasKernel& k, double step)
    {
        k.taps = 0;

        if (step <= 1.0 + 1.0e-6)
            return;

        constexpr double attenuationDb = 55.0;
        constexpr double transition = 0.2;        // as a fraction of the output rate
        const double beta = 0.1102 * (attenuationDb - 8.7);
        const double length = (attenuationDb - 8.0) / (2.285 * 2.0 * juce::MathConstants<double>::pi * transition / step);

        int taps = (int) std::ceil (length) | 1;   // odd, so the centre falls on a sample
        taps = std::min (taps, maxFilterTaps);

        const double cutoff = 0.5 / step;         // cycles per source sample: the output's Nyquist
        const int half = taps / 2;
        const double i0Beta = besselI0 (beta);
        double sum = 0.0;

        for (int i = 0; i < taps; ++i)
        {
            const double t = (double) (i - half);
            const double x = juce::MathConstants<double>::pi * 2.0 * cutoff * t;
            const double sinc = t == 0.0 ? 1.0 : std::sin (x) / x;
            const double r = t / (double) (half + 1);
            const double window = besselI0 (beta * std::sqrt (std::max (0.0, 1.0 - r * r))) / i0Beta;

            k.h[(size_t) i] = (float) (sinc * window);
            sum += k.h[(size_t) i];
        }

        for (int i = 0; i < taps; ++i)       // unity gain at DC
            k.h[(size_t) i] = (float) (k.h[(size_t) i] / sum);

        k.taps = taps;
    }

    // Band-limited read of one frame at a fractional source position (Catmull-Rom between the
    // source samples, filtered by the kernel). `right` is a copy of `left` for a mono sample.
    inline void readFiltered (const juce::AudioBuffer<float>& audio, double pos, const AntiAliasKernel& k,
                              float& left, float& right)
    {
        const int last = audio.getNumSamples() - 1;
        const double clamped = std::max (0.0, std::min ((double) last, pos));
        const int i = (int) clamped;
        const float f = (float) (clamped - (double) i);

        // Catmull-Rom weights on the four source samples around each tap. They depend only on f.
        const float f2 = f * f, f3 = f2 * f;
        const float wm1 = -0.5f * f + f2 - 0.5f * f3;
        const float w0  = 1.0f - 2.5f * f2 + 1.5f * f3;
        const float w1  = 0.5f * f + 2.0f * f2 - 1.5f * f3;
        const float w2  = -0.5f * f2 + 0.5f * f3;

        // Fold kernel and interpolation into one weight per source sample.
        constexpr int maxWeights = maxFilterTaps + 3;
        float g[maxWeights] = {};

        for (int t = 0; t < k.taps; ++t)
        {
            const float h = k.h[(size_t) t];
            g[t]     += h * wm1;
            g[t + 1] += h * w0;
            g[t + 2] += h * w1;
            g[t + 3] += h * w2;
        }

        const int count = k.taps + 3;
        const int first = i - k.taps / 2 - 1;   // source index of g[0]
        const bool inside = first >= 0 && first + count - 1 <= last;

        auto dot = [&] (const float* d)
        {
            float acc = 0.0f;

            if (inside)
            {
                const float* p = d + first;
                for (int j = 0; j < count; ++j)
                    acc += g[j] * p[j];
            }
            else
            {
                for (int j = 0; j < count; ++j)
                    acc += g[j] * d[std::max (0, std::min (last, first + j))];
            }

            return acc;
        };

        left = dot (audio.getReadPointer (0));
        right = audio.getNumChannels() > 1 ? dot (audio.getReadPointer (1)) : left;
    }
}
