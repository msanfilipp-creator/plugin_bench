#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <functional>
#include <vector>

// Measurement engine. Every number it returns comes from audio that was really
// passed through the processor. When a measurement is not possible it returns an
// error and no data.
namespace bench
{
struct Settings
{
    double sampleRate = 48000.0;
    double levelDb    = -18.0;   // peak level of the test signal, dBFS
    double toneHz     = 1000.0;  // harmonics test tone
    int    blockSize  = 512;
};

struct ResponseResult
{
    juce::String error;                  // not empty: there is no data
    juce::StringArray warnings;
    std::vector<double> freq;            // Hz
    std::vector<std::vector<double>> db; // [channel][point], output relative to input
    double repeatDiffDb = 0.0;           // largest difference between two passes
    bool ok() const { return error.isEmpty() && ! freq.empty(); }
};

struct Harmonic
{
    int    order = 1;
    double freq  = 0.0;
    double dbfs  = -300.0;   // peak level
    double dbc   = -300.0;   // relative to the fundamental
    double floorDbfs = -300.0;
    bool   detected  = false; // clearly above the surrounding noise
};

struct HarmonicsResult
{
    juce::String error;
    juce::StringArray warnings;
    double toneHz = 0.0;
    std::vector<double> freq;
    std::vector<std::vector<double>> spectrumDb;   // [channel][bin] dBFS peak
    std::vector<std::vector<Harmonic>> harmonics;  // [channel][order - 1]
    bool ok() const { return error.isEmpty() && ! harmonics.empty(); }
};

using Progress = std::function<void (double)>;

// The processor must already be prepared at the given sample rate and block size.
ResponseResult  measureResponse  (juce::AudioProcessor&, const Settings&, const std::atomic<bool>& cancel, Progress = {});
HarmonicsResult measureHarmonics (juce::AudioProcessor&, const Settings&, const std::atomic<bool>& cancel, Progress = {});

double dbToGain (double db);
double gainToDb (double gain);

// Known-answer checks
struct CheckRow
{
    juce::String processor, quantity, expected, measured, allowed;
    bool pass = false;
};
std::vector<CheckRow> runSelfTest (double sampleRate, const std::atomic<bool>& cancel, Progress = {});
}
