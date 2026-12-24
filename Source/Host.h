#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

namespace bench
{
struct PluginEntry
{
    juce::String name, maker, format, identifier;   // identifier: file path (VST3) or component id (AU)
};

// Lists and opens plugins. Use from the main thread only.
class Host
{
public:
    Host();
    juce::Array<PluginEntry> listInstalled();

    // The kinds of plugin inside one file. This opens the plugin's code.
    juce::OwnedArray<juce::PluginDescription> describe (const PluginEntry&);

    using Callback = std::function<void (std::unique_ptr<juce::AudioPluginInstance>, juce::String error)>;
    void open (const juce::PluginDescription&, double sampleRate, int blockSize, Callback);

    // Resets the plugin's audio engine before a measurement.
    static void prepare (juce::AudioProcessor&, double sampleRate, int blockSize);

private:
    juce::AudioPluginFormatManager formats;
};
}
