// Offline tests. They drive the real processor with synthetic samples, no host needed.
//
//   AncientGlitchTests                   run every check (exit code = number of failed checks > 0 ? 1 : 0)
//   AncientGlitchTests --snapshot=file.png [--skin=N]   draw the editor to a PNG instead of running the checks
//   AncientGlitchTests --dump-wavs=dir   also write a few rendered scenarios to WAV files, for listening
//
// Build: cmake --build build --target AncientGlitchTests
// Run:   build/AncientGlitchTests_artefacts/AncientGlitchTests
//
// The checks use sources whose correct output is known exactly (a DC level, a sine), so a
// failure points at a specific defect: a click shows as a step in the output, an interpolation
// error shows as noise around a pure tone, and so on.
#include <JuceHeader.h>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "../Source/PluginProcessor.h"
#include "../Source/Theme.h"

namespace
{
constexpr double hostRate = 48000.0;

struct Event
{
    int at;            // absolute sample position
    int note;
    int velocity = 127;
};

struct Audio
{
    std::vector<float> left, right;
};

//==============================================================================
// Synthetic samples.
juce::AudioBuffer<float> sineSample (double freq, double rate, double seconds, float amp = 0.5f)
{
    const int n = (int) (seconds * rate);
    juce::AudioBuffer<float> b (1, n);
    for (int i = 0; i < n; ++i)
        b.setSample (0, i, amp * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / rate));
    return b;
}

juce::AudioBuffer<float> dcSample (float left, float right, double rate, double seconds)
{
    const int n = (int) (seconds * rate);
    juce::AudioBuffer<float> b (2, n);
    for (int i = 0; i < n; ++i)
    {
        b.setSample (0, i, left);
        b.setSample (1, i, right);
    }
    return b;
}

// A synthetic kick: a falling sine with a short click, 44.1 kHz, 0.3 s.
juce::AudioBuffer<float> kickSample()
{
    const double rate = 44100.0;
    const int n = (int) (0.3 * rate);
    juce::AudioBuffer<float> b (1, n);
    double phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / rate;
        phase += 2.0 * juce::MathConstants<double>::pi * (45.0 + 110.0 * std::exp (-t * 30.0)) / rate;
        b.setSample (0, i, (float) (0.9 * std::sin (phase) * std::exp (-t * 9.0)));
    }
    return b;
}

//==============================================================================
void setParam (GlitchDrumProcessor& proc, const char* id, float value)
{
    auto* p = proc.apvts.getParameter (id);
    p->setValueNotifyingHost (p->convertTo0to1 (value));
}

void prepare (GlitchDrumProcessor& proc, int blockSize)
{
    proc.prepareToPlay (hostRate, blockSize);
}

// Renders [start, start + total) in blocks, without preparing, so a test can change a
// parameter between two calls the way a host would.
Audio process (GlitchDrumProcessor& proc, int blockSize, int start, int total,
               const std::vector<Event>& events, int numChannels = 2)
{
    Audio out;
    juce::AudioBuffer<float> buffer (numChannels, blockSize);

    for (int pos = start; pos < start + total; pos += blockSize)
    {
        const int n = std::min (blockSize, start + total - pos);
        buffer.setSize (numChannels, n, false, false, true);
        buffer.clear();

        juce::MidiBuffer midi;
        for (const auto& e : events)
            if (e.at >= pos && e.at < pos + n)
                midi.addEvent (juce::MidiMessage::noteOn (1, e.note, (juce::uint8) e.velocity), e.at - pos);

        proc.processBlock (buffer, midi);
        out.left.insert (out.left.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + n);
        out.right.insert (out.right.end(),
                          buffer.getReadPointer (numChannels > 1 ? 1 : 0),
                          buffer.getReadPointer (numChannels > 1 ? 1 : 0) + n);
    }

    return out;
}

Audio render (GlitchDrumProcessor& proc, int blockSize, int total, const std::vector<Event>& events,
              int numChannels = 2)
{
    prepare (proc, blockSize);
    return process (proc, blockSize, 0, total, events, numChannels);
}

//==============================================================================
// Metrics.
double peakOf (const std::vector<float>& x)
{
    double p = 0.0;
    for (float v : x)
        p = std::max (p, (double) std::abs (v));
    return p;
}

bool allFinite (const std::vector<float>& x)
{
    for (float v : x)
        if (! std::isfinite (v))
            return false;
    return true;
}

// The largest change between neighbouring samples in [from, to): a click is a big step.
double maxStep (const std::vector<float>& x, size_t from, size_t to)
{
    double m = 0.0;
    for (size_t i = std::max<size_t> (from, 1); i < std::min (to, x.size()); ++i)
        m = std::max (m, (double) std::abs (x[i] - x[i - 1]));
    return m;
}

// Positive-going zero crossings per second, over a range: the pitch of a sine.
double frequencyOf (const std::vector<float>& x, size_t from, size_t to)
{
    int crossings = 0;
    for (size_t i = from + 1; i < to; ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            ++crossings;
    return (double) crossings * hostRate / (double) (to - from);
}

// How clean is a tone? Divide out the known decay envelope, fit a sine of the expected
// frequency by least squares, and report fitted-amplitude over everything else, in dB.
// Interpolation error, aliasing and clicks all show up as the "everything else".
double toneToNoiseDb (const std::vector<float>& y, double freq, double decayMs, size_t from, size_t to)
{
    const double decaySamples = decayMs * 0.001 * hostRate;
    const double coef = std::pow (0.001, 1.0 / decaySamples);
    const double w = 2.0 * juce::MathConstants<double>::pi * freq / hostRate;

    double ss = 0, cc = 0, sc = 0, sz = 0, cz = 0;
    std::vector<double> z (to - from);
    for (size_t i = from; i < to; ++i)
    {
        z[i - from] = y[i] / std::pow (coef, (double) i);   // trigger is at sample 0
        const double s = std::sin (w * (double) i), c = std::cos (w * (double) i);
        ss += s * s; cc += c * c; sc += s * c;
        sz += s * z[i - from]; cz += c * z[i - from];
    }

    const double det = ss * cc - sc * sc;
    const double a = (sz * cc - cz * sc) / det;
    const double b = (cz * ss - sz * sc) / det;

    double noise = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double fit = a * std::sin (w * (double) i) + b * std::cos (w * (double) i);
        noise += (z[i - from] - fit) * (z[i - from] - fit);
    }

    const double signal = 0.5 * (a * a + b * b) * (double) (to - from);
    return 10.0 * std::log10 (signal / (noise + 1.0e-30));
}

// Level of a sine of the given frequency in y (decay envelope divided out), as a peak amplitude in dB.
double toneLevelDb (const std::vector<float>& y, double freq, double decayMs, size_t from, size_t to)
{
    const double decaySamples = decayMs * 0.001 * hostRate;
    const double coef = std::pow (0.001, 1.0 / decaySamples);
    const double w = 2.0 * juce::MathConstants<double>::pi * freq / hostRate;

    double sc = 0.0, cc = 0.0;
    for (size_t i = from; i < to; ++i)
    {
        const double z = y[i] / std::pow (coef, (double) i);
        sc += z * std::sin (w * (double) i);
        cc += z * std::cos (w * (double) i);
    }

    const double n = (double) (to - from);
    const double amp = 2.0 * std::sqrt (sc * sc + cc * cc) / n;
    return 20.0 * std::log10 (amp + 1.0e-12);
}

//==============================================================================
int failures = 0;

void check (bool ok, const std::string& what)
{
    std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (! ok)
        ++failures;
}

std::string fmt (const char* f, double a, double b = 0.0, double c = 0.0)
{
    char buf[256];
    std::snprintf (buf, sizeof (buf), f, a, b, c);
    return buf;
}

//==============================================================================
void testBasics()
{
    std::printf ("Basics\n");

    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0);
        const auto a = render (proc, 256, 24000, { { 100, 36 } });
        check (allFinite (a.left) && allFinite (a.right), "output is finite");
        check (peakOf (a.left) > 0.1, fmt ("a hit is audible (peak %.3f)", peakOf (a.left)));
        check (peakOf (a.left) <= 1.0, "a single hit stays within full scale");
    }

    {
        // Below the output ceiling the level must be untouched: 0.5 * gain 0.8 * velocity 1.
        GlitchDrumProcessor proc;
        proc.setSample (0, dcSample (0.5f, 0.5f, hostRate, 0.5), hostRate);
        const auto a = render (proc, 256, 12000, { { 0, 36 } });
        const double peak = peakOf (a.left);
        check (peak > 0.38 && peak < 0.4001, fmt ("level below the ceiling is transparent (peak %.4f, want 0.38-0.40)", peak));
    }

    {
        // Hits on a pad with no sample are silent.
        GlitchDrumProcessor proc;
        const auto a = render (proc, 256, 4800, { { 0, 36 } });
        check (peakOf (a.left) == 0.0, "an empty pad is silent");
    }
}

void testBlockSizeIndependence()
{
    std::printf ("Block size independence\n");

    const std::vector<Event> events { { 0, 36, 100 }, { 1237, 36, 60 }, { 5003, 37, 127 }, { 9001, 36, 90 } };
    std::vector<Audio> renders;

    for (int blockSize : { 17, 64, 480, 1024 })
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0);
        proc.setSample (1, sineSample (700.0, 44100.0, 0.2), 44100.0);
        setParam (proc, "repeats", 4);
        setParam (proc, "slice", 25.0f);
        setParam (proc, "bits", 8);
        setParam (proc, "downsample", 3);
        setParam (proc, "pitch", -3);
        renders.push_back (render (proc, blockSize, 24000, events));
    }

    bool identical = true;
    for (size_t r = 1; r < renders.size(); ++r)
        identical = identical && renders[r].left == renders[0].left && renders[r].right == renders[0].right;

    check (identical, "17, 64, 480 and 1024-sample blocks render identically");
}

void testChaosIsReproducible()
{
    std::printf ("Chaos\n");

    std::vector<Audio> renders;
    for (int run = 0; run < 2; ++run)
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0);
        setParam (proc, "chaos", 0.8f);
        renders.push_back (render (proc, 256, 48000, { { 0, 36 }, { 12000, 36 }, { 24000, 36 }, { 36000, 36 } }));
    }

    check (renders[0].left == renders[1].left, "two renders of the same project are identical (bounces are repeatable)");

    // And it must still be random from hit to hit.
    GlitchDrumProcessor proc;
    proc.setSample (0, sineSample (500.0, 44100.0, 0.4), 44100.0);
    setParam (proc, "chaos", 1.0f);
    setParam (proc, "decay", 4000.0f);
    const auto a = render (proc, 256, 48000, { { 0, 36 }, { 24000, 36 } });
    const double f1 = frequencyOf (a.left, 2000, 12000);
    const double f2 = frequencyOf (a.left, 26000, 36000);
    check (std::abs (f1 - f2) > 5.0, fmt ("successive hits differ in pitch (%.0f Hz vs %.0f Hz)", f1, f2));
}

void testPitchAndInterpolation()
{
    std::printf ("Pitch and interpolation\n");

    {
        GlitchDrumProcessor proc;
        proc.setSample (0, sineSample (440.0, 44100.0, 1.0), 44100.0);
        setParam (proc, "pitch", 12);
        setParam (proc, "decay", 4000.0f);
        const auto a = render (proc, 256, 24000, { { 0, 36 } });
        const double f = frequencyOf (a.left, 2400, 14400);
        check (std::abs (f - 880.0) < 6.0, fmt ("+12 semitones turns 440 Hz into %.1f Hz (want 880)", f));
    }

    struct Case { const char* name; double srcFreq, srcRate, pitch, minDb; };
    const Case cases[] = {
        { "1 kHz tone, 44.1 kHz sample in a 48 kHz host", 1000.0, 44100.0,  0.0, 70.0 },
        { "1 kHz tone, 48 kHz sample, +7 semitones",      1000.0, 48000.0,  7.0, 70.0 },
        { "3 kHz tone, 44.1 kHz sample in a 48 kHz host", 3000.0, 44100.0,  0.0, 50.0 },
        { "500 Hz tone, 44.1 kHz sample, -9 semitones",    500.0, 44100.0, -9.0, 70.0 },
    };

    for (const auto& c : cases)
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, sineSample (c.srcFreq, c.srcRate, 1.0), c.srcRate);
        setParam (proc, "pitch", (float) c.pitch);
        setParam (proc, "decay", 1000.0f);
        const auto a = render (proc, 256, 24000, { { 0, 36 } });

        const double outFreq = c.srcFreq * std::pow (2.0, c.pitch / 12.0);
        const double db = toneToNoiseDb (a.left, outFreq, 1000.0, 480, 19200);
        check (db >= c.minDb, fmt ("%.1f dB tone-to-noise (want >= %.0f): ", db, c.minDb) + c.name);
    }
}

void testAliasing()
{
    std::printf ("Aliasing when pitching up\n");

    auto level = [] (double srcFreq, double srcRate, double pitch, double measureFreq)
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, sineSample (srcFreq, srcRate, 1.0), srcRate);
        setParam (proc, "pitch", (float) pitch);
        setParam (proc, "decay", 1000.0f);
        const auto a = render (proc, 256, 24000, { { 0, 36 } });
        return toneLevelDb (a.left, measureFreq, 1000.0, 480, 19200);
    };

    // The reference: a clean tone well inside the band.
    const double reference = level (3000.0, hostRate, 0.0, 3000.0);

    // 15 kHz up an octave is 30 kHz: above Nyquist (24 kHz), so it must vanish. Unfiltered it
    // folds back to 48 - 30 = 18 kHz at nearly full level.
    const double folded = level (15000.0, hostRate, 12.0, hostRate - 30000.0);
    check (folded < reference - 40.0, fmt ("15 kHz up an octave: alias at %.1f dB, tone at %.1f dB", folded, reference));

    // Two octaves up: 9 kHz becomes 36 kHz, which folds to 12 kHz.
    const double folded2 = level (9000.0, hostRate, 24.0, hostRate - 36000.0);
    check (folded2 < reference - 40.0, fmt ("9 kHz up two octaves: alias at %.1f dB, tone at %.1f dB", folded2, reference));

    // A 96 kHz sample plays at a ratio of 2 even with no pitch shift: its 30 kHz tone has no
    // business in a 48 kHz output (it would fold to 18 kHz).
    const double folded3 = level (30000.0, 2.0 * hostRate, 0.0, hostRate - 30000.0);
    check (folded3 < reference - 40.0, fmt ("30 kHz tone in a 96 kHz sample: alias at %.1f dB, tone at %.1f dB", folded3, reference));

    // The filter must leave what can be heard alone.
    const double kept = level (3000.0, hostRate, 12.0, 6000.0);
    check (std::abs (kept - reference) < 0.5, fmt ("3 kHz up an octave keeps its level: %.2f dB vs %.2f dB", kept, reference));

    const double kept2 = level (6000.0, hostRate, 12.0, 12000.0);
    check (std::abs (kept2 - reference) < 1.0, fmt ("6 kHz up an octave (12 kHz out) keeps its level: %.2f dB vs %.2f dB", kept2, reference));

    const double kept3 = level (8000.0, hostRate, 12.0, 16000.0);
    check (std::abs (kept3 - reference) < 3.0, fmt ("8 kHz up an octave (16 kHz out) stays within 3 dB: %.2f dB vs %.2f dB", kept3, reference));
    // Cost of the filter in the worst realistic case: every voice pitched two octaves up, on
    // stereo material. A loose guard (it must stay well under real time), not a benchmark.
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, sineSample (500.0, 44100.0, 4.0), 44100.0);   // long enough to play throughout
        setParam (proc, "pitch", 24.0f);
        setParam (proc, "decay", 4000.0f);
        std::vector<Event> events;
        for (int i = 0; i < 16; ++i)
            events.push_back ({ i * 64, 36, 100 });

        const int frames = (int) hostRate * 2;
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const auto a = render (proc, 256, frames, events);
        const double ms = juce::Time::getMillisecondCounterHiRes() - start;
        const double load = ms / (2000.0);
        check (allFinite (a.left) && load < 0.25,
               fmt ("16 voices at +24 st use %.1f%% of one core (limit 25%%)", load * 100.0));
    }
}

void testClicks()
{
    std::printf ("Clicks\n");

    // A quiet DC sample: any step in the output is a click, with nothing else to confuse it.
    // One voice is 0.5 * velocity 40/127 * gain 0.1 = 0.0157, so a hard edge is a 0.0157 step.
    const double limit = 0.004;

    auto setup = [] (GlitchDrumProcessor& proc, double seconds)
    {
        proc.setSample (0, dcSample (0.5f, 0.5f, hostRate, seconds), hostRate);
        setParam (proc, "gain", 0.1f);
        setParam (proc, "decay", 4000.0f);
    };

    {
        GlitchDrumProcessor proc;
        setup (proc, 1.0);
        const auto a = render (proc, 256, 9600, { { 480, 36, 40 } });
        check (maxStep (a.left, 0, a.left.size()) < limit,
               fmt ("note onset is ramped (largest step %.4f, limit %.3f)", maxStep (a.left, 0, a.left.size()), limit));
    }

    {
        GlitchDrumProcessor proc;
        setup (proc, 0.05);   // the sample ends at frame 2880
        const auto a = render (proc, 256, 9600, { { 480, 36, 40 } });
        const double step = maxStep (a.left, 2000, 4000);
        check (step < limit, fmt ("end of the sample is faded (largest step %.4f, limit %.3f)", step, limit));
    }

    {
        // Seventeen hits on a sixteen-voice engine: the seventeenth, much quieter than the
        // sixteen before it, steals the oldest voice, so the sum drops by about 0.023.
        GlitchDrumProcessor proc;
        setup (proc, 2.0);
        setParam (proc, "gain", 0.05f);
        std::vector<Event> events;
        for (int i = 0; i < 16; ++i)
            events.push_back ({ 480 + i * 240, 36, 127 });
        events.push_back ({ 480 + 16 * 240, 36, 10 });

        const auto a = render (proc, 256, 9600, events);
        const size_t steal = (size_t) (480 + 16 * 240);
        const double step = maxStep (a.left, steal - 4, steal + 300);
        check (step < limit, fmt ("voice stealing is faded (largest step %.4f, limit %.3f)", step, limit));
    }

    {
        // Stutter loop points: a 190 Hz sine looped over 40 ms (7.6 cycles) joins mid-cycle.
        GlitchDrumProcessor proc;
        proc.setSample (0, sineSample (190.0, hostRate, 1.0), hostRate);
        setParam (proc, "slice", 40.0f);
        setParam (proc, "repeats", 6);
        setParam (proc, "decay", 4000.0f);
        const auto a = render (proc, 256, 24000, { { 0, 36 } });

        const double natural = 0.4 * 2.0 * juce::MathConstants<double>::pi * 190.0 / hostRate;
        const double step = maxStep (a.left, 0, 24000);
        check (step < 3.0 * natural,
               fmt ("stutter loop points are smoothed (largest step is %.1fx a clean 190 Hz sine, limit 3x)", step / natural));
    }

    {
        // Gain automation, in blocks of 512: 0.2 up to 1.0 is a 0.4 jump if applied unsmoothed.
        GlitchDrumProcessor proc;
        proc.setSample (0, dcSample (0.5f, 0.5f, hostRate, 2.0), hostRate);
        setParam (proc, "gain", 0.2f);
        setParam (proc, "decay", 4000.0f);
        prepare (proc, 512);
        auto a = process (proc, 512, 0, 4608, { { 0, 36, 127 } });
        setParam (proc, "gain", 1.0f);
        const auto b = process (proc, 512, 4608, 9216, {});
        a.left.insert (a.left.end(), b.left.begin(), b.left.end());

        const double step = maxStep (a.left, 3000, a.left.size());
        check (step < limit, fmt ("gain changes are smoothed (largest step %.4f, limit %.3f)", step, limit));
        check (a.left.back() > 0.25, "and the new gain is reached");
    }
}

void testHeadroom()
{
    std::printf ("Headroom\n");

    GlitchDrumProcessor proc;
    proc.setSample (0, dcSample (0.9f, 0.9f, hostRate, 0.5), hostRate);
    setParam (proc, "gain", 2.0f);

    std::vector<Event> events;
    for (int i = 0; i < 16; ++i)
        events.push_back ({ 0, 36, 127 });

    const auto a = render (proc, 256, 12000, events);
    check (allFinite (a.left), "output is finite");
    check (peakOf (a.left) <= 1.0, fmt ("sixteen full-velocity hits at +6 dB stay within full scale (peak %.4f)", peakOf (a.left)));
    check (peakOf (a.left) > 0.95, "and are still loud");
}

void testPresets()
{
    std::printf ("Presets\n");

    const auto names = GlitchDrumProcessor::getPresetNames();
    int bad = 0;

    for (int p = 0; p < names.size(); ++p)
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0);
        proc.setSample (1, sineSample (900.0, 44100.0, 0.3), 44100.0);
        proc.applyPreset (p);

        const auto a = render (proc, 256, 48000, { { 0, 36 }, { 2000, 37 }, { 5000, 36, 40 }, { 5000, 37 }, { 5100, 36 } });
        const bool ok = allFinite (a.left) && allFinite (a.right) && peakOf (a.left) > 0.01 && peakOf (a.left) <= 1.0
                        && peakOf (a.right) <= 1.0;

        if (! ok)
        {
            ++bad;
            std::printf ("        preset '%s': peak %.3f, finite %d\n", names[p].toRawUTF8(), peakOf (a.left), (int) allFinite (a.left));
        }
    }

    check (bad == 0, "every preset renders finite, audible, and within full scale");
}

void testMix()
{
    std::printf ("Mix\n");

    const std::vector<Event> events { { 0, 36 }, { 9000, 36, 70 } };
    auto glitched = [] (GlitchDrumProcessor& p)
    {
        setParam (p, "pitch", -7.0f);
        setParam (p, "slice", 30.0f);
        setParam (p, "repeats", 4);
        setParam (p, "bits", 4);
        setParam (p, "downsample", 5);
        setParam (p, "start", 0.2f);
        setParam (p, "reverse", 1.0f);
        setParam (p, "chaos", 0.5f);
    };
    auto run = [&events] (float mix, auto&& configure)
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0);
        configure (proc);
        setParam (proc, "mix", mix);
        return render (proc, 256, 36000, events);
    };
    auto largestDifference = [] (const std::vector<float>& a, const std::vector<float>& b)
    {
        double d = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
            d = std::max (d, (double) std::abs (a[i] - b[i]));
        return d;
    };

    const auto clean = run (1.0f, [] (GlitchDrumProcessor&) {});
    const auto dry = run (0.0f, glitched);
    const auto half = run (0.5f, glitched);
    const auto wet = run (1.0f, glitched);

    check (largestDifference (dry.left, clean.left) < 1.0e-6,
           fmt ("at 0%% the glitch controls are not heard (largest difference %.8f)", largestDifference (dry.left, clean.left)));
    check (largestDifference (wet.left, clean.left) > 0.05, "at 100% they are");

    std::vector<float> average (dry.left.size());
    for (size_t i = 0; i < average.size(); ++i)
        average[i] = 0.5f * (dry.left[i] + wet.left[i]);
    check (largestDifference (half.left, average) < 1.0e-5,
           fmt ("at 50%% the two are blended equally (largest difference %.8f)", largestDifference (half.left, average)));

    GlitchDrumProcessor proc;
    setParam (proc, "mix", 0.3f);
    proc.applyPreset (1);
    check (proc.apvts.getRawParameterValue ("mix")->load() == 1.0f, "a preset sets Mix to 100%");

    // A project saved before Mix existed has no value for it.
    juce::MemoryBlock saved;
    {
        auto tree = GlitchDrumProcessor().apvts.copyState();
        for (int i = tree.getNumChildren(); --i >= 0;)
            if (tree.getChild (i).getProperty ("id").toString() == "mix")
                tree.removeChild (i, nullptr);
        std::unique_ptr<juce::XmlElement> xml (tree.createXml());
        juce::AudioProcessor::copyXmlToBinary (*xml, saved);
    }
    setParam (proc, "mix", 0.3f);
    proc.setStateInformation (saved.getData(), (int) saved.getSize());
    check (proc.apvts.getRawParameterValue ("mix")->load() == 1.0f, "a project without Mix opens at 100%");
}

void testTailAndLayouts()
{
    std::printf ("Tail and channel layouts\n");

    {
        // The longest hit: decay 4 s on a long sample. The host must be told how long it rings.
        GlitchDrumProcessor proc;
        proc.setSample (0, dcSample (0.5f, 0.5f, hostRate, 8.0), hostRate);
        setParam (proc, "decay", 4000.0f);
        const auto a = render (proc, 512, (int) (8.0 * hostRate), { { 0, 36 } });

        size_t last = 0;
        for (size_t i = 0; i < a.left.size(); ++i)
            if (std::abs (a.left[i]) > 1.0e-5f)
                last = i;

        const double ringing = (double) last / hostRate;
        check (ringing <= proc.getTailLengthSeconds(),
               fmt ("the host is told the tail (rings %.2f s, reports %.2f s)", ringing, proc.getTailLengthSeconds()));
    }

    {
        // A mono output gets both channels of a stereo sample, not just the left.
        GlitchDrumProcessor stereo, mono;
        stereo.setSample (0, dcSample (0.6f, 0.2f, hostRate, 0.2), hostRate);
        mono.setSample (0, dcSample (0.6f, 0.2f, hostRate, 0.2), hostRate);
        const auto s = render (stereo, 256, 4800, { { 0, 36 } }, 2);
        const auto m = render (mono, 256, 4800, { { 0, 36 } }, 1);

        double worst = 0.0;
        for (size_t i = 0; i < m.left.size(); ++i)
            worst = std::max (worst, (double) std::abs (m.left[i] - 0.5f * (s.left[i] + s.right[i])));

        check (worst < 1.0e-5, fmt ("mono output is the sum of the stereo channels (worst error %.6f)", worst));
    }
}

void testSampleLifetime()
{
    std::printf ("Real-time safety\n");

    // Replacing a sample must never free the old one on the audio thread. Here the "audio
    // thread" is this one, so we watch whether the old buffer is still alive after processing,
    // and only goes away when the message thread releases it.
    GlitchDrumProcessor proc;
    proc.setSample (0, dcSample (0.5f, 0.5f, hostRate, 0.02), hostRate);
    std::weak_ptr<const LoadedSample> old = proc.getSample (0);

    prepare (proc, 256);
    process (proc, 256, 0, 256, { { 0, 36 } });     // the audio thread picks up the sample and plays it

    proc.setSample (0, dcSample (0.25f, 0.25f, hostRate, 0.02), hostRate);
    process (proc, 256, 256, 4096, {});             // the old voice ends; the audio thread switches over
    process (proc, 256, 4352, 1024, { { 4352, 36 } });  // a new hit reuses that finished voice

    check (! old.expired(), "the audio thread does not free a replaced sample");

    proc.releaseRetiredSamples();
    check (old.expired(), "the message thread frees it afterwards");
}

//==============================================================================
juce::File writeWavFile (const juce::String& name, const juce::AudioBuffer<float>& audio, double rate)
{
    auto file = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ancient-glitch-tests").getChildFile (name);
    file.getParentDirectory().createDirectory();
    file.deleteFile();

    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (
        wav.createWriterFor (new juce::FileOutputStream (file), rate, (unsigned int) audio.getNumChannels(), 24, {}, 0));
    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    return file;
}

juce::MemoryBlock stateOf (GlitchDrumProcessor& proc)
{
    juce::MemoryBlock block;
    proc.getStateInformation (block);
    return block;
}

void testPersistence()
{
    std::printf ("Saving and loading projects\n");

    const std::vector<Event> events { { 0, 36 }, { 6000, 39, 90 }, { 20000, 36, 50 } };

    // 1. A project carries its samples: the original files need not exist.
    juce::MemoryBlock saved;
    Audio original;
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0, "/nonexistent/folder/kick.wav", "kick.wav");
        proc.setSample (3, sineSample (700.0, 44100.0, 0.2), 44100.0, "/nonexistent/folder/tone.wav", "tone.wav");
        proc.applyPreset (4);
        setParam (proc, "pitch", 3.0f);
        setParam (proc, "slice", 33.0f);
        setParam (proc, "bits", 16.0f);   // at low bit depths the crusher turns a 1e-7 rounding difference into a whole step
        saved = stateOf (proc);
        original = render (proc, 256, 36000, events);
    }

    GlitchDrumProcessor restored;
    restored.setStateInformation (saved.getData(), (int) saved.getSize());

    check (restored.getSample (0) != nullptr && restored.getSample (3) != nullptr, "samples come back from the project alone");
    check (restored.getSample (0) != nullptr && restored.getSample (0)->name == "kick.wav"
               && restored.getSample (0)->path == "/nonexistent/folder/kick.wav",
           "with their names and original paths");
    check (restored.getMissingPath (0).isEmpty(), "and are not reported missing");
    check (restored.getSample (1) == nullptr, "empty pads stay empty");
    check (std::abs (restored.apvts.getRawParameterValue ("pitch")->load() - 3.0f) < 1.0e-4f
               && std::abs (restored.apvts.getRawParameterValue ("slice")->load() - 33.0f) < 0.05f
               && restored.getCurrentPreset() == 4,
           "parameters and preset come back");

    const auto again = render (restored, 256, 36000, events);
    double worst = 0.0;
    for (size_t i = 0; i < original.left.size(); ++i)
        worst = std::max (worst, (double) std::abs (original.left[i] - again.left[i]));
    check (worst < 1.0e-4, fmt ("a restored project sounds the same (worst difference %.7f)", worst));

    const size_t raw = (size_t) (kickSample().getNumSamples() + sineSample (700.0, 44100.0, 0.2).getNumSamples()) * 4;
    check (saved.getSize() < raw, fmt ("the embedded audio is compressed (%.0f bytes saved, %.0f raw)", (double) saved.getSize(), (double) raw));

    // Saving what was just loaded must not grow or change the project.
    auto second = stateOf (restored);
    GlitchDrumProcessor third;
    third.setStateInformation (second.getData(), (int) second.getSize());
    auto fourth = stateOf (third);
    check (second.getSize() == saved.getSize() && fourth.getSize() == saved.getSize(),
           fmt ("save, load, save again: same size (%.0f bytes)", (double) fourth.getSize()));

    // 2. Loading a project into a processor that already has samples replaces them.
    {
        GlitchDrumProcessor empty;
        const auto emptyState = stateOf (empty);
        restored.setStateInformation (emptyState.getData(), (int) emptyState.getSize());
        check (restored.getSample (0) == nullptr && restored.getSample (3) == nullptr, "loading a project replaces the current samples");
    }

    // 3. Projects from older builds: an XML tree with file paths.
    {
        const auto tone = sineSample (900.0, 44100.0, 0.2);
        const auto file = writeWavFile ("legacy-tone.wav", tone, 44100.0);

        GlitchDrumProcessor maker;
        auto tree = maker.apvts.copyState();
        tree.setProperty ("slot0", file.getFullPathName(), nullptr);
        tree.setProperty ("slot1", "/nonexistent/old/snare.wav", nullptr);
        tree.setProperty ("preset", 2, nullptr);
        std::unique_ptr<juce::XmlElement> xml (tree.createXml());
        juce::MemoryBlock legacy;
        juce::AudioProcessor::copyXmlToBinary (*xml, legacy);

        GlitchDrumProcessor proc;
        proc.setStateInformation (legacy.getData(), (int) legacy.getSize());

        check (proc.getSample (0) != nullptr && proc.getSample (0)->name == "legacy-tone.wav", "an older project's sample loads from its path");
        check (proc.getSample (1) == nullptr && proc.getMissingPath (1) == "/nonexistent/old/snare.wav",
               "a file that has gone is reported missing, with its path");
        check (proc.getCurrentPreset() == 2, "and its preset is kept");

        const auto a = render (proc, 256, 4800, { { 0, 37 } });
        check (peakOf (a.left) == 0.0, "a missing pad plays nothing");

        // The reference to the missing file survives another save, so it can be relinked later.
        const auto resaved = stateOf (proc);
        GlitchDrumProcessor next;
        next.setStateInformation (resaved.getData(), (int) resaved.getSize());
        check (next.getMissingPath (1) == "/nonexistent/old/snare.wav" && next.getSample (0) != nullptr,
               "the missing path is kept when the project is saved again");

        // Relinking replaces the marker.
        next.setSample (1, kickSample(), 44100.0, "/new/snare.wav", "snare.wav");
        check (next.getMissingPath (1).isEmpty(), "loading a sample clears the missing marker");
    }

    // 4. Damaged state must not crash or leave the plugin unusable.
    {
        GlitchDrumProcessor proc;
        proc.setStateInformation (saved.getData(), (int) saved.getSize());

        juce::Random rng (7);
        for (int i = 0; i < 200; ++i)
        {
            juce::MemoryBlock junk;
            junk.setSize ((size_t) rng.nextInt (200));
            for (size_t b = 0; b < junk.getSize(); ++b)
                junk[b] = (char) rng.nextInt (256);
            proc.setStateInformation (junk.getData(), (int) junk.getSize());
        }
        check (proc.getSample (0) != nullptr, "random bytes are ignored and leave the project alone");

        for (size_t cut = 0; cut < saved.getSize(); cut += saved.getSize() / 40 + 1)
            proc.setStateInformation (saved.getData(), (int) cut);

        for (int i = 0; i < 200; ++i)    // a few corrupted bytes anywhere in a good project
        {
            auto damaged = saved;
            for (int k = 0; k < 4; ++k)
                damaged[(size_t) rng.nextInt ((int) damaged.getSize())] = (char) rng.nextInt (256);
            proc.setStateInformation (damaged.getData(), (int) damaged.getSize());
        }

        proc.setStateInformation (nullptr, 0);
        const auto a = render (proc, 256, 4800, { { 0, 36 } });
        check (allFinite (a.left), "truncated and corrupted projects load without crashing");
    }

    // 5. The length cap.
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0, "kick.wav", "kick.wav");

        const auto tooLong = writeWavFile ("too-long.wav", sineSample (200.0, 8000.0, 61.0), 8000.0);
        const auto fine = writeWavFile ("ten-seconds.wav", sineSample (200.0, 8000.0, 10.0), 8000.0);

        check (! proc.loadSample (0, tooLong) && proc.getSample (0)->name == "kick.wav", "a 61 s file is refused and the pad keeps its sample");
        check (proc.loadSample (1, fine), "a 10 s file loads");
        check (! proc.loadSample (2, juce::File ("/nonexistent/nothing.wav")), "a missing file is refused");
    }

    // 6. Background loading: the pad fills in, and the callback arrives on this (message) thread.
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0, "kick.wav", "kick.wav");
        const auto good = writeWavFile ("async-tone.wav", sineSample (300.0, 44100.0, 0.5), 44100.0);

        const auto revisionBefore = proc.getSampleRevision();
        int result = -1;
        proc.loadSampleAsync (1, good, [&result] (bool ok) { result = ok ? 1 : 0; });
        proc.loadSampleAsync (0, juce::File ("/nonexistent/nothing.wav"), [&result] (bool ok) { result = ok ? 11 : 10; });

        for (int waited = 0; waited < 5000 && result != 10; waited += 20)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

        check (result == 10, "the callbacks arrive, the second one reporting failure");
        check (proc.getSample (1) != nullptr && proc.getSample (1)->name == "async-tone.wav", "the pad fills in from the background load");
        check (proc.getSample (0)->name == "kick.wav", "a failed load leaves the pad alone");
        check (proc.getSampleRevision() != revisionBefore, "the UI is told something changed");
    }
}

struct ChangeCounter : juce::AudioProcessorListener
{
    int stateChanges = 0;
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
    {
        if (d.nonParameterStateChanged)
            ++stateChanges;
    }
};

void testBanks()
{
    std::printf ("Banks\n");

    auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("ancient-glitch-bank-tests");
    folder.deleteRecursively();
    folder.createDirectory();
    auto bankFile = [&folder] (const char* name) { return folder.getChildFile (juce::String (name) + ".agbank"); };
    const std::vector<Event> events { { 0, 36 }, { 6000, 39, 90 } };
    auto fill = [] (GlitchDrumProcessor& p)
    {
        p.setSample (0, kickSample(), 44100.0, "/nonexistent/kick.wav", "kick.wav");
        p.setSample (3, sineSample (500.0, 44100.0, 0.3), 44100.0, "/nonexistent/tone.wav", "tone.wav");
    };

    GlitchDrumProcessor maker;
    check (! maker.hasUnsavedBankChanges(), "empty pads have nothing to save");
    fill (maker);
    check (maker.hasUnsavedBankChanges(), "loading samples is an unsaved change");
    const auto original = render (maker, 256, 20000, events);
    check (maker.saveBank (bankFile ("Bank 2")), "a bank can be saved");
    check (! maker.hasUnsavedBankChanges() && maker.getCurrentBank() == bankFile ("Bank 2"), "and is then the current, saved bank");

    GlitchDrumProcessor proc;
    proc.setSample (7, sineSample (200.0, 44100.0, 0.2), 44100.0);
    setParam (proc, "pitch", 5.0f);
    check (proc.loadBank (bankFile ("Bank 2")), "and loaded");
    check (proc.getSample (7) == nullptr && proc.getSample (0) != nullptr && proc.getSample (3) != nullptr
               && proc.getSample (3)->name == "tone.wav",
           "it replaces all the pads, empty ones included, without the original files");
    check (proc.apvts.getRawParameterValue ("pitch")->load() == 5.0f, "the knobs are left alone");
    setParam (proc, "pitch", 0.0f);
    const auto loaded = render (proc, 256, 20000, events);
    double difference = 0.0;
    for (size_t i = 0; i < loaded.left.size(); ++i)
        difference = std::max (difference, (double) std::abs (loaded.left[i] - original.left[i]));
    check (difference < 1.0e-5, fmt ("it sounds the same (largest difference %.7f)", difference));

    // Broken files leave the pads as they were.
    bankFile ("junk").replaceWithText ("this is not a bank");
    juce::MemoryBlock whole;
    bankFile ("Bank 2").loadFileAsData (whole);
    bankFile ("short").replaceWithData (whole.getData(), whole.getSize() / 2);
    check (! proc.loadBank (bankFile ("junk")) && ! proc.loadBank (bankFile ("short")) && ! proc.loadBank (bankFile ("absent")),
           "a file that is not a whole bank is refused");
    check (proc.getSample (0) != nullptr && proc.getCurrentBank() == bankFile ("Bank 2"), "and changes nothing");
    bankFile ("junk").deleteFile();
    bankFile ("short").deleteFile();

    // Previous and next go by name, with numbers in order, and wrap round.
    maker.saveBank (bankFile ("Bank 10"));
    maker.saveBank (bankFile ("Bank 1"));
    proc.loadBank (bankFile ("Bank 2"));
    check (proc.getNeighbourBank (1) == bankFile ("Bank 10") && proc.getNeighbourBank (-1) == bankFile ("Bank 1"),
           "next and previous follow the names");
    proc.loadBank (bankFile ("Bank 10"));
    check (proc.getNeighbourBank (1) == bankFile ("Bank 1"), "and wrap round");

    // The project remembers its bank, and whether the pads have changed since.
    {
        GlitchDrumProcessor restored;
        const auto state = stateOf (proc);
        restored.setStateInformation (state.getData(), (int) state.getSize());
        check (restored.getCurrentBank() == bankFile ("Bank 10") && ! restored.hasUnsavedBankChanges(),
               "a project reopens with its bank");
        restored.clearSample (0);
        const auto edited = stateOf (restored);
        GlitchDrumProcessor again;
        again.setStateInformation (edited.getData(), (int) edited.getSize());
        check (again.hasUnsavedBankChanges() && again.getSample (0) == nullptr, "and with its unsaved changes");
    }

    // In the background: only the last bank asked for is applied.
    GlitchDrumProcessor async;
    int first = 0, second = 0;
    async.loadBankAsync (bankFile ("Bank 1"), [&first] (bool) { ++first; });
    async.loadBankAsync (bankFile ("Bank 2"), [&second] (bool ok) { second += ok ? 1 : 100; });
    check (async.getNeighbourBank (1) == bankFile ("Bank 10"), "stepping moves on from a bank still loading");
    for (int i = 0; i < 200 && second == 0; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    check (first == 0 && second == 1 && async.getCurrentBank() == bankFile ("Bank 2") && ! async.hasUnsavedBankChanges(),
           "a newer request replaces an older one");

    // A new bank empties the pads, and previous and next then start from the ends of the same folder.
    setParam (async, "pitch", 3.0f);
    async.newBank();
    bool empty = true;
    for (int i = 0; i < GlitchDrumProcessor::numSlots; ++i)
        empty = empty && async.getSample (i) == nullptr && async.getMissingPath (i).isEmpty();
    check (empty && async.getCurrentBank() == juce::File() && ! async.hasUnsavedBankChanges(),
           "a new bank is empty, unnamed and has nothing to save");
    check (async.apvts.getRawParameterValue ("pitch")->load() == 3.0f, "and leaves the knobs alone");
    async.newBank();   // twice must not move on to the folder above
    check (async.getNeighbourBank (1) == bankFile ("Bank 1") && async.getNeighbourBank (-1) == bankFile ("Bank 10"),
           "next and previous start from the first and last bank");
    int cancelled = 0;
    async.loadBankAsync (bankFile ("Bank 2"), [&cancelled] (bool) { ++cancelled; });
    async.newBank();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (500);
    check (cancelled == 0 && async.getSample (0) == nullptr, "and a bank still loading does not fill it");

    folder.deleteRecursively();
}

void testPadsAndRemoval()
{
    std::printf ("Playing and removing pads\n");

    {
        // Clicking a pad in the editor presses a note on the shared keyboard state.
        GlitchDrumProcessor viaKeyboard, viaMidi;
        viaKeyboard.setSample (0, kickSample(), 44100.0);
        viaMidi.setSample (0, kickSample(), 44100.0);

        viaKeyboard.keyboardState.noteOn (1, 36, 0.8f);
        const auto a = render (viaKeyboard, 256, 12000, {});
        const auto b = render (viaMidi, 256, 12000, { { 0, 36, 102 } });
        check (peakOf (a.left) > 0.1 && a.left == b.left, "a pad click plays the same as a MIDI note-on at velocity 0.8");

        viaKeyboard.keyboardState.noteOff (1, 36, 0.0f);   // what releasing the mouse does
        const auto c = process (viaKeyboard, 256, 12000, 4800, {});
        check (peakOf (c.left) < 1.0, "and releasing it is harmless (one-shot pads ignore note-offs)");
    }

    GlitchDrumProcessor proc;
    ChangeCounter changes;
    proc.addListener (&changes);

    proc.setSample (0, kickSample(), 44100.0, "kick.wav", "kick.wav");
    proc.setSample (1, sineSample (700.0, 44100.0, 0.2), 44100.0, "tone.wav", "tone.wav");
    check (changes.stateChanges == 0, "installing a sample from code does not touch the host's dirty flag");

    const auto revision = proc.getSampleRevision();
    proc.removeSample (0);
    check (proc.getSample (0) == nullptr && proc.getSample (1) != nullptr, "removing a sample empties only that pad");
    check (proc.getSampleRevision() != revision, "and tells the UI");
    check (changes.stateChanges == 1, "and marks the project changed in the host");

    const auto a = render (proc, 256, 12000, { { 0, 36 } });
    const auto b = render (proc, 256, 12000, { { 0, 37 } });
    check (peakOf (a.left) == 0.0 && peakOf (b.left) > 0.05, "the removed pad is silent, the other still plays");

    const auto saved = stateOf (proc);
    GlitchDrumProcessor restored;
    restored.setStateInformation (saved.getData(), (int) saved.getSize());
    check (restored.getSample (0) == nullptr && restored.getSample (1) != nullptr, "a project saved after removing comes back without it");

    // A pad marked missing can be removed too, and then the reference is gone from the project.
    {
        GlitchDrumProcessor maker;
        auto tree = maker.apvts.copyState();
        tree.setProperty ("slot2", "/nonexistent/gone.wav", nullptr);
        std::unique_ptr<juce::XmlElement> xml (tree.createXml());
        juce::MemoryBlock legacy;
        juce::AudioProcessor::copyXmlToBinary (*xml, legacy);

        GlitchDrumProcessor p;
        ChangeCounter c;
        p.addListener (&c);
        p.setStateInformation (legacy.getData(), (int) legacy.getSize());
        check (p.getMissingPath (2).isNotEmpty() && c.stateChanges == 0, "restoring a project does not mark it changed");

        p.removeSample (2);
        const auto after = stateOf (p);
        GlitchDrumProcessor q;
        q.setStateInformation (after.getData(), (int) after.getSize());
        check (p.getMissingPath (2).isEmpty() && q.getMissingPath (2).isEmpty(), "removing a missing pad clears the reference for good");
    }

    // Loading from the UI marks the project changed, but only when it worked.
    {
        const auto good = writeWavFile ("dirty-tone.wav", sineSample (300.0, 44100.0, 0.3), 44100.0);
        const int before = changes.stateChanges;
        int done = 0;
        proc.loadSampleAsync (4, good, [&done] (bool) { ++done; });
        proc.loadSampleAsync (5, juce::File ("/nonexistent/nothing.wav"), [&done] (bool) { ++done; });

        for (int waited = 0; waited < 5000 && done < 2; waited += 20)
            juce::MessageManager::getInstance()->runDispatchLoopUntil (20);

        check (changes.stateChanges == before + 1, "a successful load marks the project changed, a failed one does not");
    }

    proc.removeListener (&changes);
}

// What the knob shows is the parameter's own text (the editor's slider attachment uses it), and the
// same text is what a host shows. Typing a value into a knob goes through the same parser.
void testParameterText()
{
    std::printf ("Parameter text\n");

    GlitchDrumProcessor proc;

    auto textOf = [&proc] (const char* id, float value)
    {
        auto* p = proc.apvts.getParameter (id);
        return p->getText (p->convertTo0to1 (value), 0).toStdString();
    };

    auto valueOf = [&proc] (const char* id, const char* text)
    {
        auto* p = proc.apvts.getParameter (id);
        return (double) p->convertFrom0to1 (p->getValueForText (text));
    };

    struct Show { const char* id; float value; const char* text; };
    const Show shows[] = {
        { "pitch", 3, "+3 st" },      { "pitch", -12, "-12 st" },  { "pitch", 0, "0 st" },
        { "gain", 0.8f, "-1.9 dB" },  { "gain", 1.0f, "0.0 dB" }, { "gain", 2.0f, "+6.0 dB" }, { "gain", 0.0f, "-inf dB" },
        { "decay", 400, "400 ms" },   { "decay", 1500, "1.50 s" }, { "decay", 4000, "4.00 s" },
        { "slice", 60, "60.0 ms" },   { "slice", 250, "250 ms" },
        { "start", 0.5f, "50%" },     { "chaos", 0.25f, "25%" },
        { "repeats", 0, "Off" },      { "repeats", 4, "4x" },
        { "mix", 0.4f, "40%" },
        { "bits", 8, "8 bit" },       { "downsample", 3, "3x" },
    };

    int wrong = 0;
    for (const auto& c : shows)
    {
        const auto got = textOf (c.id, c.value);
        if (got != c.text)
        {
            ++wrong;
            std::printf ("        %s %.2f shows '%s', want '%s'\n", c.id, c.value, got.c_str(), c.text);
        }
    }
    check (wrong == 0, "knobs show values with units (st, dB, ms, s, %, bit, x)");

    struct Type { const char* id; const char* text; double value; double tolerance; };
    const Type types[] = {
        { "pitch", "+5", 5, 0 },         { "pitch", "-7 st", -7, 0 },
        { "gain", "-6 dB", 0.501, 0.001 }, { "gain", "-inf", 0.0, 0 },       { "gain", "3", 1.413, 0.001 },
        { "decay", "1.5 s", 1500, 0 },   { "decay", "250", 250, 0 },         { "decay", "250 ms", 250, 0 },
        { "start", "25%", 0.25, 0.001 }, { "start", "25", 0.25, 0.001 },     { "chaos", "80%", 0.8, 0.001 },
        { "repeats", "off", 0, 0 },      { "repeats", "7x", 7, 0 },          { "bits", "12 bit", 12, 0 },
        { "downsample", "4x", 4, 0 },    { "slice", "120 ms", 120, 0.05 },
    };

    wrong = 0;
    for (const auto& c : types)
    {
        const double got = valueOf (c.id, c.text);
        if (std::abs (got - c.value) > c.tolerance + 1.0e-9)
        {
            ++wrong;
            std::printf ("        typing '%s' into %s gives %.4f, want %.4f\n", c.text, c.id, got, c.value);
        }
    }
    check (wrong == 0, "typed values are understood, with or without the unit");

    // For every parameter and many positions: text -> value -> text must give the same text.
    wrong = 0;
    for (auto* base : proc.getParameters())
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (base);
        for (int i = 0; i <= 40; ++i)
        {
            const float norm = (float) i / 40.0f;
            const auto text = p->getText (norm, 0);
            const auto again = p->getText (p->getValueForText (text), 0);
            if (text != again)
            {
                ++wrong;
                std::printf ("        %s: '%s' is read back as '%s'\n", p->getParameterID().toRawUTF8(), text.toRawUTF8(), again.toRawUTF8());
            }
        }
    }
    check (wrong == 0, "every parameter's text reads back to itself across its range");
}

//==============================================================================
void writeWav (const juce::File& file, const Audio& a)
{
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> writer (
        wav.createWriterFor (new juce::FileOutputStream (file), hostRate, 2, 24, {}, 0));

    if (writer == nullptr)
        return;

    juce::AudioBuffer<float> b (2, (int) a.left.size());
    b.copyFrom (0, 0, a.left.data(), (int) a.left.size());
    b.copyFrom (1, 0, a.right.data(), (int) a.right.size());
    writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

void dumpWavs (const juce::File& dir)
{
    dir.createDirectory();

    auto scenario = [&] (const char* name, auto&& configure, const std::vector<Event>& events, int total)
    {
        GlitchDrumProcessor proc;
        proc.setSample (0, kickSample(), 44100.0);
        proc.setSample (1, sineSample (1000.0, 44100.0, 1.0), 44100.0);
        configure (proc);
        writeWav (dir.getChildFile (juce::String (name) + ".wav"), render (proc, 256, total, events));
        std::printf ("wrote %s.wav\n", name);
    };

    scenario ("kick-clean", [] (auto&) {}, { { 0, 36 }, { 24000, 36, 70 } }, 48000);
    scenario ("kick-pitched", [] (auto& p) { setParam (p, "pitch", -7.0f); }, { { 0, 36 }, { 24000, 36 } }, 48000);
    scenario ("kick-stutter", [] (auto& p) { setParam (p, "slice", 40.0f); setParam (p, "repeats", 6); }, { { 0, 36 } }, 48000);
    scenario ("tone-1k-clean", [] (auto&) {}, { { 0, 37 } }, 48000);
    scenario ("tone-1k-up-7", [] (auto& p) { setParam (p, "pitch", 7.0f); }, { { 0, 37 } }, 48000);
}

// Draws the editor to a PNG, to check the layout without a host. Pads C1 and F1 hold samples
// and one pad is marked missing, the way an older project would leave it.
int runSnapshot (const juce::File& file, int skin)
{
    ancient::theme::applySkin (skin);
    GlitchDrumProcessor proc;

    GlitchDrumProcessor maker;
    auto tree = maker.apvts.copyState();
    tree.setProperty ("slot9", "/music/gone/old-snare.wav", nullptr);
    std::unique_ptr<juce::XmlElement> xml (tree.createXml());
    juce::MemoryBlock legacy;
    juce::AudioProcessor::copyXmlToBinary (*xml, legacy);
    proc.setStateInformation (legacy.getData(), (int) legacy.getSize());

    proc.setSample (0, kickSample(), 44100.0, "/music/kicks/deep-kick-01.wav", "deep-kick-01.wav");
    proc.setSample (5, sineSample (300.0, 44100.0, 0.5), 44100.0, "/music/tones/sine.wav", "sine.wav");

    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
    juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

    const auto image = editor->createComponentSnapshot (editor->getLocalBounds());
    file.deleteFile();
    juce::PNGImageFormat png;
    std::unique_ptr<juce::FileOutputStream> out (file.createOutputStream());
    return out != nullptr && png.writeImageToStream (image, *out) ? 0 : 1;
}
} // namespace

//==============================================================================
int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    for (int i = 1; i < argc; ++i)
    {
        const juce::String arg (argv[i]);
        if (arg.startsWith ("--dump-wavs="))
        {
            dumpWavs (juce::File::getCurrentWorkingDirectory().getChildFile (arg.fromFirstOccurrenceOf ("=", false, false)));
            return 0;
        }
    }

    int skin = 0;
    for (int i = 1; i < argc; ++i)
        if (juce::String (argv[i]).startsWith ("--skin="))
            skin = juce::String (argv[i]).fromFirstOccurrenceOf ("=", false, false).getIntValue();

    for (int i = 1; i < argc; ++i)
    {
        const juce::String arg (argv[i]);
        if (arg.startsWith ("--snapshot="))
            return runSnapshot (juce::File::getCurrentWorkingDirectory().getChildFile (arg.fromFirstOccurrenceOf ("=", false, false)), skin);
    }

    testBasics();
    testBlockSizeIndependence();
    testChaosIsReproducible();
    testPitchAndInterpolation();
    testAliasing();
    testClicks();
    testHeadroom();
    testPresets();
    testMix();
    testTailAndLayouts();
    testSampleLifetime();
    testPersistence();
    testBanks();
    testPadsAndRemoval();
    testParameterText();

    std::printf ("\n%d check%s failed\n", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
