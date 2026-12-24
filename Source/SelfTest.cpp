#include "Engine.h"

namespace bench
{
// A tiny stereo processor with a known answer, run through the same path as a real plugin.
struct RefProcessor : juce::AudioProcessor
{
    using Fn = std::function<double (int channel, double x)>;
    explicit RefProcessor (Fn f)
        : AudioProcessor (BusesProperties().withInput ("In", juce::AudioChannelSet::stereo())
                                           .withOutput ("Out", juce::AudioChannelSet::stereo())), fn (std::move (f)) {}
    const juce::String getName() const override { return "Reference"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        for (int i = 0; i < b.getNumSamples(); ++i)
            for (int c = 0; c < b.getNumChannels(); ++c)
                b.setSample (c, i, (float) fn (c, b.getSample (c, i)));
    }
    double getTailLengthSeconds() const override { return 0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override {}
    void setStateInformation (const void*, int) override {}
    Fn fn;
};

std::vector<CheckRow> runSelfTest (double fs, const std::atomic<bool>& cancel, Progress progress)
{
    std::vector<CheckRow> rows;
    const double pi = juce::MathConstants<double>::pi;
    Settings s;
    s.sampleRate = fs;
    s.levelDb = -6.0;
    const double A = dbToGain (s.levelDb);
    int job = 0;
    constexpr int jobs = 12;
    auto step = [&] { if (progress) progress ((double) ++job / jobs); };

    auto check = [&] (const juce::String& proc, const juce::String& what, double expected, double measured, double tol, const juce::String& unit = " dB")
    {
        auto num = [&] (double v) { return unit.isEmpty() ? juce::String (juce::roundToInt (v)) : juce::String (std::abs (v) < 0.0005 ? 0.0 : v, 3) + unit; };
        rows.push_back ({ proc, what, num (expected), num (measured),
                          unit.isEmpty() ? juce::String ("exact") : juce::String::fromUTF8 ("\xc2\xb1") + num (tol), std::abs (expected - measured) <= tol });
    };
    auto fail = [&] (const juce::String& proc, const juce::String& what, const juce::String& err)
    {
        rows.push_back ({ proc, what, "a result", err, "", false });
    };
    auto response = [&] (RefProcessor::Fn f) { RefProcessor p (std::move (f)); auto r = measureResponse (p, s, cancel); step(); return r; };
    auto harmonics = [&] (RefProcessor::Fn f) { RefProcessor p (std::move (f)); auto r = measureHarmonics (p, s, cancel); step(); return r; };

    // Largest distance from the expected curve, 20 Hz to 20 kHz, both channels.
    auto worst = [] (const ResponseResult& r, std::function<double (double)> expected)
    {
        double w = 0.0;
        for (auto& ch : r.db)
            for (size_t i = 0; i < r.freq.size(); ++i)
                if (r.freq[i] >= 20.0 && r.freq[i] <= 20000.0)
                    w = juce::jmax (w, std::abs (ch[i] - expected (r.freq[i])));
        return w;
    };
    auto at = [] (const ResponseResult& r, double f)
    {
        size_t best = 0;
        for (size_t i = 0; i < r.freq.size(); ++i)
            if (std::abs (r.freq[i] - f) < std::abs (r.freq[best] - f)) best = i;
        return best;
    };

    // 1. Straight wire
    {
        const auto wire = [] (int, double x) { return x; };
        if (auto r = response (wire); r.ok())
            check ("Straight wire", "Largest error, 20 Hz-20 kHz", 0.0, worst (r, [] (double) { return 0.0; }), 0.01);
        else fail ("Straight wire", "Frequency response", r.error);

        if (auto r = harmonics (wire); r.ok())
        {
            int found = 0;
            for (auto& ch : r.harmonics) for (auto& h : ch) if (h.order > 1 && h.detected && h.dbc > -140.0) ++found;
            check ("Straight wire", "Harmonics found above -140 dB", 0, found, 0, "");
            check ("Straight wire", "Test tone level (dBFS)", s.levelDb, r.harmonics[0][0].dbfs, 0.01);
        }
        else fail ("Straight wire", "Harmonics", r.error);
    }

    // 2. Exact gain, different on each side, to prove left and right are not mixed up
    if (auto r = response ([gl = dbToGain (-6.0), gr = dbToGain (-3.0)] (int c, double x) { return x * (c == 0 ? gl : gr); }); r.ok())
    {
        check ("Gain: L -6 dB, R -3 dB", "Left at 1 kHz",  -6.0, r.db[0][at (r, 1000.0)], 0.01);
        check ("Gain: L -6 dB, R -3 dB", "Right at 1 kHz", -3.0, r.db[1][at (r, 1000.0)], 0.01);
    }
    else fail ("Gain", "Frequency response", r.error);

    // 3. Pure delay: latency must not affect the curve
    if (auto r = response ([buf = std::vector<double> (6000, 0.0), pos = std::array<size_t, 2> {}] (int c, double x) mutable
        {
            auto& q = pos[(size_t) c];
            const size_t i = (size_t) c * 3000 + q;
            const double y = buf[i]; buf[i] = x; q = (q + 1) % 3000;
            return y;
        }); r.ok())
        check ("3000-sample delay", "Largest error, 20 Hz-20 kHz", 0.0, worst (r, [] (double) { return 0.0; }), 0.01);
    else fail ("3000-sample delay", "Frequency response", r.error);

    // 4. 1 kHz Butterworth low-pass. The expected curve comes from the textbook formula, not from the filter's code.
    {
        const double fc = 1000.0;
        const double w = 2.0 * pi * fc / fs, cw = std::cos (w), al = std::sin (w) / std::sqrt (2.0);
        const double a0 = 1.0 + al, b0 = (1.0 - cw) * 0.5 / a0, b1 = (1.0 - cw) / a0, a1 = -2.0 * cw / a0, a2 = (1.0 - al) / a0;
        auto expected = [=] (double f) { return -10.0 * std::log10 (1.0 + std::pow (std::tan (pi * f / fs) / std::tan (pi * fc / fs), 4.0)); };

        if (auto r = response ([=, z = std::array<double, 4> {}] (int c, double x) mutable
            {
                double* q = z.data() + 2 * c;
                const double y = b0 * x + q[0];
                q[0] = b1 * x - a1 * y + q[1];
                q[1] = b0 * x - a2 * y;
                return y;
            }); r.ok())
            for (double f : { 100.0, 1000.0, 4000.0, 10000.0 })
            {
                const auto i = at (r, f);
                check ("1 kHz low-pass filter", "Level at " + juce::String (juce::roundToInt (r.freq[i])) + " Hz", expected (r.freq[i]), r.db[0][i], 0.02);
            }
        else fail ("1 kHz low-pass filter", "Frequency response", r.error);
    }

    // 5. Curve with known 2nd and 3rd harmonics: y = x + 0.1x^2 + 0.05x^3
    {
        const double a = 0.1, b = 0.05;
        const auto shaper = [=] (int, double x) { return x + a * x * x + b * x * x * x; };
        const double h1 = A + 0.75 * b * A * A * A, h2 = 0.5 * a * A * A, h3 = 0.25 * b * A * A * A;
        if (auto r = harmonics (shaper); r.ok())
        {
            auto& h = r.harmonics[0];
            check ("Known distortion", "2nd harmonic vs. tone", gainToDb (h2 / h1), h[1].dbc, 0.02);
            check ("Known distortion", "3rd harmonic vs. tone", gainToDb (h3 / h1), h[2].dbc, 0.02);
            int extra = 0;
            for (auto& x : h) if (x.order > 3 && x.detected && x.dbc > -140.0) ++extra;
            check ("Known distortion", "Other harmonics found (should be none)", 0, extra, 0, "");
        }
        else fail ("Known distortion", "Harmonics", r.error);

        if (auto r = response (shaper); r.ok())
        {
            check ("Known distortion", "Response at 1 kHz despite distortion", gainToDb (h1 / A), r.db[0][at (r, 1000.0)], 0.01);
            check ("Known distortion", "Largest response error, 20 Hz-20 kHz", 0.0, worst (r, [&] (double) { return gainToDb (h1 / A); }), 0.02);
        }
        else fail ("Known distortion", "Frequency response", r.error);
    }

    // 6. Hard clipper at half the tone's level, checked against its Fourier series
    {
        const double c = A * 0.5, th = std::asin (0.5);
        auto coeff = [&] (int n)
        {
            if (n == 1) return 2.0 * A / pi * (th + std::sin (th) * std::cos (th));
            const double d = n;
            return 4.0 / pi * (0.5 * A * (std::sin ((d - 1) * th) / (d - 1) - std::sin ((d + 1) * th) / (d + 1)) + c * std::cos (d * th) / d);
        };
        if (auto r = harmonics ([=] (int, double x) { return juce::jlimit (-c, c, x); }); r.ok())
        {
            auto& h = r.harmonics[0];
            for (int n : { 3, 5, 7, 9 })
                check ("Hard clipper", juce::String (n) + "th harmonic vs. tone",
                       gainToDb (std::abs (coeff (n) / coeff (1))), h[(size_t) n - 1].dbc, 0.02);
            check ("Hard clipper", "Even harmonics found (should be none)", 0,
                   (int) std::count_if (h.begin(), h.end(), [] (auto& x) { return x.order % 2 == 0 && x.detected && x.dbc > -140.0; }), 0, "");
        }
        else fail ("Hard clipper", "Harmonics", r.error);

        // Heavy clipping is the hardest case for the response curve, so its allowance is wider.
        if (auto r = response ([=] (int, double x) { return juce::jlimit (-c, c, x); }); r.ok())
            check ("Hard clipper", "Response at 1 kHz while clipping", gainToDb (coeff (1) / A), r.db[0][at (r, 1000.0)], 0.1);
        else fail ("Hard clipper", "Frequency response", r.error);
    }

    // 7. Things the engine must refuse or flag
    {
        const auto silent = [] (int, double) { return 0.0; };
        const bool refused = ! response (silent).ok() && ! harmonics (silent).ok();
        rows.push_back ({ "Silent plugin", "Must refuse to draw a graph", "refused", refused ? "refused" : "drew a graph", "", refused });

        auto r = harmonics ([ph = 0.0, d = 2.0 * pi * 0.31 / fs] (int c, double x) mutable
        {
            if (c == 0) ph += d;
            return x * (1.0 + 0.3 * std::sin (ph));
        });
        const bool flagged = r.ok() && ! r.warnings.isEmpty();
        rows.push_back ({ "Slow tremolo", "Must warn that levels are moving", "warning", flagged ? "warning" : "no warning", "", flagged });
    }

    for (auto& row : rows)
        row.quantity = row.quantity.replace ("3th", "3rd");
    if (cancel) rows.clear();
    return rows;
}
}
