#include "Engine.h"
#include <complex>
#include <numeric>

namespace bench
{
using cd = std::complex<double>;
static constexpr double pi = juce::MathConstants<double>::pi;

double dbToGain (double db)   { return std::pow (10.0, db / 20.0); }
double gainToDb (double gain) { return gain > 1.0e-15 ? 20.0 * std::log10 (gain) : -300.0; }

// Double-precision radix-2 FFT, unscaled in both directions.
static void fft (std::vector<cd>& a, bool inverse)
{
    const size_t n = a.size();
    jassert (juce::isPowerOfTwo ((juce::int64) n));

    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (a[i], a[j]);
    }

    std::vector<cd> tw (n / 2);
    for (size_t i = 0; i < n / 2; ++i)
        tw[i] = std::polar (1.0, (inverse ? 2.0 : -2.0) * pi * (double) i / (double) n);

    for (size_t len = 2; len <= n; len <<= 1)
    {
        const size_t half = len / 2, step = n / len;
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < half; ++k)
            {
                const cd w = tw[k * step], b = a[i + k + half];
                const cd v (b.real() * w.real() - b.imag() * w.imag(),
                            b.real() * w.imag() + b.imag() * w.real());
                a[i + k + half] = a[i + k] - v;
                a[i + k] += v;
            }
    }
}

struct Render
{
    juce::String error;
    std::vector<std::vector<double>> out;
};

// Plays a signal through the processor, the same signal on left and right.
static Render render (juce::AudioProcessor& p, const std::vector<float>& in, const Settings& s,
                      const std::atomic<bool>& cancel, const Progress& progress, double p0, double p1)
{
    Render r;
    const int mainIn  = p.getMainBusNumInputChannels();
    const int mainOut = p.getMainBusNumOutputChannels();

    if (mainIn < 1 || mainOut < 1)
    {
        r.error = "This plugin has no audio input or no audio output, so it can't be measured as an effect.";
        return r;
    }

    const int inCh  = juce::jmin (2, mainIn);
    const int outCh = juce::jmin (2, mainOut);
    r.out.assign ((size_t) outCh, std::vector<double> (in.size(), 0.0));

    juce::AudioBuffer<float> buf (juce::jmax (p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), s.blockSize);
    juce::MidiBuffer midi;
    juce::ScopedNoDenormals noDenormals;

    for (size_t pos = 0; pos < in.size(); pos += (size_t) s.blockSize)
    {
        if (cancel) { r.error = "Cancelled."; return r; }

        const auto n = juce::jmin ((size_t) s.blockSize, in.size() - pos);
        buf.clear();                                    // side-chains and extra channels stay silent
        for (int c = 0; c < inCh; ++c)
            buf.copyFrom (c, 0, in.data() + pos, (int) n);

        midi.clear();
        {
            const juce::ScopedLock sl (p.getCallbackLock());
            p.processBlock (buf, midi);                 // always a full block
        }

        for (int c = 0; c < outCh; ++c)
        {
            const float* d = buf.getReadPointer (c);
            for (size_t i = 0; i < n; ++i)
            {
                if (! std::isfinite (d[i]))
                {
                    r.error = "The plugin sent out invalid audio (not a number). No result is shown.";
                    return r;
                }
                r.out[(size_t) c][pos + i] = d[i];
            }
        }

        if (progress && (pos / (size_t) s.blockSize) % 16 == 0)
            progress (p0 + (p1 - p0) * (double) pos / (double) in.size());
    }
    return r;
}

static double rms (const std::vector<double>& x, size_t from, size_t to)
{
    double e = 0.0;
    for (size_t i = from; i < to; ++i) e += x[i] * x[i];
    return std::sqrt (e / (double) juce::jmax ((size_t) 1, to - from));
}

static const char* silentMessage = "No audio came out of the plugin, so there is nothing to show. "
                                   "Check for bypass, mute, a closed gate or a missing licence.";

//==============================================================================
// Frequency response: a sine sweep goes through the plugin and output divided by input
// gives the response. Harmonics made by distortion land ahead of the main impulse, where
// a window removes them. Harmonics that fold back at the top of the spectrum land behind
// it instead, so the sweep is repeated at five start phases: the wanted response is the
// same each time, while the folded harmonics rotate and cancel in the average. A sixth
// pass repeats the first one to see whether the plugin gives the same answer twice.
ResponseResult measureResponse (juce::AudioProcessor& p, const Settings& s, const std::atomic<bool>& cancel, Progress progress)
{
    ResponseResult res;
    const double fs = s.sampleRate;
    const size_t n = fs > 100000.0 ? (1u << 20) : fs > 50000.0 ? (1u << 19) : (1u << 18);
    const size_t m = 2 * n;
    const size_t lead = (size_t) (0.5 * fs);
    const double f1 = 1.0, f2 = fs * 0.5;
    const double T = (double) n / fs, L = T / std::log (f2 / f1);

    constexpr int phases = 5;
    const size_t tail = juce::jmin (n, (size_t) (3.0 * fs));
    std::vector<float> stim (lead + n + tail, 0.0f);
    std::vector<cd> X (m);
    double eps = 0.0;
    const double amp = dbToGain (s.levelDb);
    const double fadeIn = L * std::log (8.0) * fs,   // fully up by 8 Hz
                  fadeOut = 0.002 * fs;
    auto makeSweep = [&] (double phase)
    {
        for (size_t i = 0; i < n; ++i)
        {
            double g = amp;
            if ((double) i < fadeIn)            g *= 0.5 - 0.5 * std::cos (pi * (double) i / fadeIn);
            if ((double) (n - 1 - i) < fadeOut) g *= 0.5 - 0.5 * std::cos (pi * (double) (n - 1 - i) / fadeOut);
            stim[lead + i] = (float) (g * std::sin (phase + 2.0 * pi * f1 * L * (std::exp ((double) i / fs / L) - 1.0)));
        }
        for (size_t i = 0; i < m; ++i) X[i] = lead + i < stim.size() ? (double) stim[lead + i] : 0.0;
        fft (X, false);
        double maxX = 0.0;
        for (auto& v : X) maxX = juce::jmax (maxX, std::norm (v));
        eps = maxX * 1.0e-9;
    };

    auto analyse = [&] (const std::vector<double>& y)
    {
        std::vector<cd> Y (m);
        for (size_t i = 0; i < m; ++i) Y[i] = lead + i < y.size() ? y[lead + i] : 0.0;
        fft (Y, false);
        for (size_t i = 0; i < m; ++i) Y[i] *= std::conj (X[i]) / (std::norm (X[i]) + eps);
        fft (Y, true);

        size_t peak = 0; double pk = 0.0;
        for (size_t i = 0; i < n / 2; ++i)
            if (const double v = std::abs (Y[i].real()); v > pk) { pk = v; peak = i; }

        // Second harmonic arrives at least 0.4 s before the main impulse.
        const double h2 = L * std::log (2.0);
        const double pre1 = 0.65 * h2 * fs, pre0 = 0.9 * h2 * fs;
        const double post0 = 0.60 * T * fs, post1 = 0.80 * T * fs;
        for (size_t i = 0; i < m; ++i)
        {
            double t = (double) i - (double) peak;
            if (t > (double) m * 0.5) t -= (double) m;
            double w = 1.0;
            if (t < 0.0 && -t > pre1)   w = -t >= pre0  ? 0.0 : 0.5 + 0.5 * std::cos (pi * (-t - pre1) / (pre0 - pre1));
            if (t > post0)              w =  t >= post1 ? 0.0 : 0.5 + 0.5 * std::cos (pi * (t - post0) / (post1 - post0));
            Y[i] = Y[i].real() * w / (double) m;
        }
        fft (Y, false);
        return Y;
    };

    std::vector<size_t> bins;
    const double top = juce::jmin (fs * 0.5 * 0.98, 40000.0);
    constexpr int points = 1500;
    for (int i = 0; i < points; ++i)
    {
        const double f = 10.0 * std::pow (top / 10.0, i / (double) (points - 1));
        const auto b = (size_t) std::llround (f * (double) m / fs);
        if (bins.empty() || b > bins.back()) bins.push_back (b);
    }

    std::vector<std::vector<cd>> sum;
    std::vector<std::vector<double>> pass[2];   // first and last pass, for the repeat check
    for (int run = 0; run <= phases; ++run)
    {
        makeSweep (2.0 * pi * (run % phases) / phases);
        auto r = render (p, stim, s, cancel, progress, run / (phases + 1.0), (run + 0.8) / (phases + 1.0));
        if (r.error.isNotEmpty()) { res.error = r.error; return res; }

        double loudest = 0.0;
        for (auto& y : r.out) loudest = juce::jmax (loudest, rms (y, lead, lead + n));
        if (gainToDb (loudest) < -120.0) { res.error = silentMessage; return res; }

        sum.resize (r.out.size(), std::vector<cd> (bins.size()));
        for (size_t c = 0; c < r.out.size(); ++c)
        {
            if (cancel) { res.error = "Cancelled."; return res; }
            const auto H = analyse (r.out[c]);
            if (run < phases)
                for (size_t i = 0; i < bins.size(); ++i) sum[c][i] += H[bins[i]] / (double) phases;
            if (run == 0 || run == phases)
            {
                std::vector<double> d;
                for (auto b : bins) d.push_back (gainToDb (std::abs (H[b])));
                pass[run == 0 ? 0 : 1].push_back (std::move (d));
            }
        }
    }

    for (auto b : bins) res.freq.push_back ((double) b * fs / (double) m);
    for (auto& ch : sum)
    {
        std::vector<double> d;
        for (auto& v : ch) d.push_back (gainToDb (std::abs (v)));
        res.db.push_back (std::move (d));
    }

    for (size_t c = 0; c < pass[0].size(); ++c)
    {
        const double peakDb = *std::max_element (pass[0][c].begin(), pass[0][c].end());
        for (size_t i = 0; i < bins.size(); ++i)
            if (res.freq[i] >= 20.0 && res.freq[i] <= 20000.0 && pass[0][c][i] > peakDb - 50.0)
                res.repeatDiffDb = juce::jmax (res.repeatDiffDb, std::abs (pass[0][c][i] - pass[1][c][i]));
    }
    if (res.repeatDiffDb > 0.1)
        res.warnings.add ("Two identical passes differed by up to " + juce::String (res.repeatDiffDb, 2)
                          + " dB. The plugin changes over time (modulation, noise or randomness), so this curve is one snapshot.");
    if (progress) progress (1.0);
    return res;
}

//==============================================================================
// Harmonics: a steady sine placed exactly on an odd FFT bin, so each harmonic falls on
// its own bin and folded-back (aliased) harmonics land somewhere else.
HarmonicsResult measureHarmonics (juce::AudioProcessor& p, const Settings& s, const std::atomic<bool>& cancel, Progress progress)
{
    HarmonicsResult res;
    const double fs = s.sampleRate;
    const size_t n = fs > 100000.0 ? (1u << 18) : fs > 50000.0 ? (1u << 17) : (1u << 16);
    const size_t half = n / 2;
    const size_t k = ((size_t) (s.toneHz * (double) n / fs) / 2) * 2 + 1;
    if (k < 3 || k * 2 >= half) { res.error = "The test tone is too high or too low for this sample rate."; return res; }
    res.toneHz = (double) k * fs / (double) n;

    const auto settle = (size_t) (2.0 * fs) + (size_t) juce::jmax (0, p.getLatencySamples());
    std::vector<float> stim (settle + 2 * n);
    const double amp = dbToGain (s.levelDb), fade = 0.05 * fs;
    for (size_t i = 0; i < stim.size(); ++i)
    {
        const double g = (double) i < fade ? 0.5 - 0.5 * std::cos (pi * (double) i / fade) : 1.0;
        stim[i] = (float) (g * amp * std::sin (2.0 * pi * (double) ((i * k) % n) / (double) n));
    }

    auto r = render (p, stim, s, cancel, progress, 0.0, 0.95);
    if (r.error.isNotEmpty()) { res.error = r.error; return res; }

    double loudest = 0.0;
    for (auto& y : r.out) loudest = juce::jmax (loudest, rms (y, settle + n, settle + 2 * n));
    if (gainToDb (loudest) < -120.0) { res.error = silentMessage; return res; }

    for (size_t i = 0; i <= half; ++i) res.freq.push_back ((double) i * fs / (double) n);

    double worstDrift = 0.0;
    for (auto& y : r.out)
    {
        std::vector<double> frame[2];
        for (size_t f = 0; f < 2; ++f)
        {
            std::vector<cd> Y (n);
            for (size_t i = 0; i < n; ++i) Y[i] = y[settle + f * n + i];
            fft (Y, false);
            for (size_t i = 0; i <= half; ++i)
                frame[f].push_back (gainToDb (std::abs (Y[i]) * (i == 0 || i == half ? 1.0 : 2.0) / (double) n));
        }
        const auto& spec = frame[1];

        std::vector<Harmonic> hs;
        for (int order = 1; order <= 10; ++order)
        {
            const size_t b = k * (size_t) order;
            if ((double) b > (double) half * 0.98) break;

            std::vector<double> near;
            for (size_t d = 5; d <= 60; ++d)
            {
                if (b > d + 1)      near.push_back (spec[b - d]);
                if (b + d <= half)  near.push_back (spec[b + d]);
            }
            std::nth_element (near.begin(), near.begin() + (long) near.size() / 2, near.end());

            Harmonic h;
            h.order = order;
            h.freq = (double) b * fs / (double) n;
            h.dbfs = spec[b];
            h.dbc = spec[b] - spec[k];
            h.floorDbfs = juce::jmax (near[near.size() / 2], -160.0);
            h.detected = h.dbfs > h.floorDbfs + 12.0;
            hs.push_back (h);

            if (h.detected && h.dbc > -80.0)
                worstDrift = juce::jmax (worstDrift, std::abs (frame[0][b] - frame[1][b]));
        }
        if (! hs[0].detected)
        {
            res = {};
            res.error = "The test tone could not be found in the plugin's output, so its harmonics can't be measured.";
            return res;
        }
        res.harmonics.push_back (std::move (hs));
        res.spectrumDb.push_back (spec);
    }

    if (worstDrift > 0.1)
        res.warnings.add ("The levels were still moving by " + juce::String (worstDrift, 2)
                          + " dB during the test (slow release, modulation or noise). Treat them as approximate.");
    if (progress) progress (1.0);
    return res;
}
}
