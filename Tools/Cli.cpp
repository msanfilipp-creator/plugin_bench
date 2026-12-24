// Text-only access to the same engine, for testing.
//   bench-cli selftest [rate]
//   bench-cli list
//   bench-cli measure "<name>" <AU|VST3> [level dB] [tone Hz] [rate] [Param=0..1 ...]
//   bench-cli alias "<name>" <AU|VST3> <level dB> <tone,tone,...> <rate> "<label>:Param=0..1;Param=0..1" ...
//     One line per setting and tone: distortion, then everything that is not a harmonic (folded harmonics, noise).
#include "Engine.h"
#include "Host.h"
#include <iostream>
#include <thread>
using namespace bench;

static void pumpUntil (const std::atomic<bool>& done)
{
    while (! done) juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::StringArray a; for (int i = 1; i < argc; ++i) a.add (juce::String::fromUTF8 (argv[i]));
    std::atomic<bool> cancel { false };

    if (a[0] == "selftest")
    {
        bool all = true;
        for (double fs : a.size() > 1 ? std::vector<double> { a[1].getDoubleValue() } : std::vector<double> { 44100, 48000, 96000 })
        {
            std::cout << "\n== " << fs << " Hz\n";
            for (auto& r : runSelfTest (fs, cancel))
            {
                all = all && r.pass;
                std::cout << (r.pass ? "PASS  " : "FAIL  ") << r.processor.paddedRight (' ', 24) << r.quantity.paddedRight (' ', 42)
                          << "expected " << r.expected.paddedRight (' ', 14) << "measured " << r.measured.paddedRight (' ', 14) << r.allowed << "\n";
            }
        }
        std::cout << (all ? "\nALL PASS\n" : "\nFAILURES\n");
        return all ? 0 : 1;
    }

    Host host;
    auto list = host.listInstalled();
    if (a[1].endsWith (".vst3")) list.add ({ a[1], {}, "VST3", a[1] });   // a plugin file that isn't installed
    if (a[0] == "list")
    {
        for (auto& e : list) std::cout << e.format << " | " << e.name << " | " << e.maker << " | " << e.identifier << "\n";
        return 0;
    }
    if (a[0] != "measure" && a[0] != "alias") { std::cout << "selftest | list | measure\n"; return 2; }

    for (auto& e : list)
    {
        if (e.name != a[1] || e.format != a[2]) continue;
        auto types = host.describe (e);
        if (types.isEmpty()) { std::cout << "ERROR could not read plugin\n"; return 1; }
        std::cout << "types " << types.size() << ", using " << types[0]->name << (types[0]->isInstrument ? " [instrument]" : "") << "\n";

        Settings s;
        if (a.size() > 3) s.levelDb = a[3].getDoubleValue();
        if (a.size() > 4) s.toneHz = a[4].getDoubleValue();
        if (a.size() > 5) s.sampleRate = a[5].getDoubleValue();

        std::unique_ptr<juce::AudioPluginInstance> plug; juce::String err; std::atomic<bool> done { false };
        host.open (*types[0], s.sampleRate, s.blockSize, [&] (auto p, auto er) { plug = std::move (p); err = er; done = true; });
        pumpUntil (done);
        if (! plug) { std::cout << "ERROR " << err << "\n"; return 1; }
        std::cout << "in " << plug->getMainBusNumInputChannels() << " out " << plug->getMainBusNumOutputChannels()
                  << " total " << plug->getTotalNumInputChannels() << "/" << plug->getTotalNumOutputChannels() << " latency " << plug->getLatencySamples() << "\n";

        if (a[0] == "alias")
        {
            const auto fresh = plug->getParameters();
            std::vector<float> defaults; for (auto* p : fresh) defaults.push_back (p->getValue());
            for (int i = 6; i < a.size(); ++i)
            {
                for (int j = 0; j < fresh.size(); ++j)
                    if (std::abs (fresh[j]->getValue() - defaults[(size_t) j]) > 1.0e-6f) fresh[j]->setValueNotifyingHost (defaults[(size_t) j]);
                for (auto& set : juce::StringArray::fromTokens (a[i].fromFirstOccurrenceOf (":", false, false), ";", ""))
                {
                    bool hit = false;
                    for (auto* p : fresh)
                        if (p->getName (100) == set.upToLastOccurrenceOf ("=", false, false))
                            { p->setValueNotifyingHost (set.fromLastOccurrenceOf ("=", false, false).getFloatValue()); hit = true; }
                    if (! hit && set.isNotEmpty()) { std::cout << "NO PARAM " << set << "\n"; return 1; }
                }
                juce::MessageManager::getInstance()->runDispatchLoopUntil (120);
                for (auto& tone : juce::StringArray::fromTokens (a[4], ",", ""))
                {
                    s.toneHz = tone.getDoubleValue();
                    Host::prepare (*plug, s.sampleRate, s.blockSize);
                    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
                    HarmonicsResult r; done = false;
                    std::thread th ([&] { r = measureHarmonics (*plug, s, cancel); done = true; });
                    pumpUntil (done); th.join();
                    std::cout << a[i].upToFirstOccurrenceOf (":", false, false).paddedRight (' ', 26) << tone.paddedLeft (' ', 6) << " Hz ";
                    if (! r.ok()) { std::cout << "ERROR " << r.error << "\n"; continue; }

                    // The tone sits on an odd bin k of an n-point FFT, so every harmonic, folded or not,
                    // lands exactly on a bin, and each bin belongs to one harmonic only.
                    const auto& spec = r.spectrumDb[0];
                    const size_t half = spec.size() - 1, n = half * 2;
                    const auto k = (size_t) juce::roundToInt (r.toneHz / r.freq[1]);
                    std::vector<int> order (half + 1, 0);
                    for (size_t m = n / 2; m >= 1; --m) { const size_t b = (m * k) % n; order[b > half ? n - b : b] = (int) m; }
                    double harm = 0.0, other = 0.0, audible = 0.0; std::vector<std::pair<double, size_t>> worst;
                    for (size_t b = 1; b < half; ++b)
                    {
                        const double pw = std::pow (10.0, spec[b] / 10.0);
                        if (b % k == 0) { if (b != k) harm += pw; }
                        else { other += pw; if (r.freq[b] < 18000.0) audible += pw; worst.push_back ({ spec[b], b }); }
                    }
                    std::partial_sort (worst.begin(), worst.begin() + 4, worst.end(), std::greater<>());
                    auto rel = [&] (double pw) { return juce::String (10.0 * std::log10 (pw + 1.0e-30) - spec[k], 1).paddedLeft (' ', 7); };
                    std::cout << " harmonics" << rel (harm) << "  aliasing" << rel (other) << "  below18k" << rel (audible) << " dBc | ";
                    for (int w = 0; w < 4; ++w) std::cout << juce::String (r.freq[worst[(size_t) w].second] / 1000.0, 2) << "k " << juce::String (worst[(size_t) w].first - spec[k], 1) << " (H" << order[worst[(size_t) w].second] << ")  ";
                    std::cout << std::endl;
                }
            }
            plug->releaseResources(); plug.reset();
            juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
            return 0;
        }

        for (int i = 6; i < a.size(); ++i)
        {
            if (a[i] == "params") { for (auto* p : plug->getParameters()) std::cout << "  " << p->getName (60) << " = " << p->getCurrentValueAsText() << " (" << p->getValue() << ")\n"; continue; }
            bool hit = false;
            for (auto* p : plug->getParameters())
                if (p->getName (100) == a[i].upToLastOccurrenceOf ("=", false, false))
                {
                    p->setValueNotifyingHost (a[i].fromLastOccurrenceOf ("=", false, false).getFloatValue());
                    std::cout << "set " << p->getName (100) << " -> " << p->getValue() << " " << p->getText (p->getValue(), 40) << "\n"; hit = true;
                }
            if (! hit) std::cout << "NO PARAM " << a[i] << "\n";
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (300);

        ResponseResult fr; HarmonicsResult hr;
        for (int job = 0; job < 2; ++job)
        {
            Host::prepare (*plug, s.sampleRate, s.blockSize);
            juce::MessageManager::getInstance()->runDispatchLoopUntil (200);
            const auto t = juce::Time::getMillisecondCounter();
            done = false;
            std::thread th ([&] { if (job == 0) fr = measureResponse (*plug, s, cancel); else hr = measureHarmonics (*plug, s, cancel); done = true; });
            pumpUntil (done); th.join();
            std::cout << (job == 0 ? "response" : "harmonics") << " took " << (juce::Time::getMillisecondCounter() - t) << " ms\n";
        }

        if (! fr.ok()) std::cout << "RESPONSE ERROR " << fr.error << "\n";
        else for (double f : { 20., 50., 100., 1000., 5000., 10000., 15000., 20000. })
        {
            size_t b = 0; for (size_t i = 0; i < fr.freq.size(); ++i) if (std::abs (fr.freq[i] - f) < std::abs (fr.freq[b] - f)) b = i;
            std::cout << "  " << f << " Hz:"; for (auto& c : fr.db) std::cout << "  " << juce::String (c[b], 3); std::cout << "\n";
        }
        for (auto& w : fr.warnings) std::cout << "  WARNING " << w << "\n";
        if (! hr.ok()) std::cout << "HARMONICS ERROR " << hr.error << "\n";
        else for (auto& h : hr.harmonics[0])
            std::cout << "  H" << h.order << " " << juce::String (h.dbfs, 2) << " dBFS  " << juce::String (h.dbc, 2) << " dBc  floor " << juce::String (h.floorDbfs, 1) << (h.detected ? "" : "  not detected") << "\n";
        if (const char* path = std::getenv ("BENCH_DUMP"); path != nullptr && hr.ok())
        {
            juce::String csv;
            for (size_t i = 0; i < hr.freq.size(); ++i) csv << hr.freq[i] << "," << hr.spectrumDb[0][i] << "\n";
            juce::File (juce::String (path)).replaceWithText (csv);
        }
        if (hr.ok())
        {
            // Strongest peaks that are not harmonics of the tone: folded harmonics (aliasing) or noise.
            auto spec = hr.spectrumDb[0];
            for (auto& h : hr.harmonics[0])
                for (size_t i = 0; i < spec.size(); ++i) if (std::abs (hr.freq[i] - h.freq) < 100.0) spec[i] = -300.0;
            for (int n = 0; n < 10; ++n)
            {
                const auto b = (size_t) (std::max_element (spec.begin() + 30, spec.end()) - spec.begin());
                std::cout << "  other peak " << juce::String (hr.freq[b], 0) << " Hz  " << juce::String (spec[b], 1) << " dBFS\n";
                for (size_t i = 0; i < spec.size(); ++i) if (std::abs (hr.freq[i] - hr.freq[b]) < 200.0) spec[i] = -300.0;
            }
        }
        for (auto& w : hr.warnings) std::cout << "  WARNING " << w << "\n";
        plug->releaseResources(); plug.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);
        return 0;
    }
    std::cout << "Not found\n";
    return 1;
}
