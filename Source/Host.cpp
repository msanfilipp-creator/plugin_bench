#include "Host.h"

namespace bench
{
Host::Host() { juce::addDefaultFormatsToManager (formats); }

juce::Array<PluginEntry> Host::listInstalled()
{
    juce::Array<PluginEntry> list;
    for (auto* f : formats.getFormats())
    {
        const bool au = f->getName() == "AudioUnit";
        for (auto& id : f->searchPathsForPlugins (f->getDefaultLocationsToSearch(), true, true))
        {
            // Audio Units say what they are up front; keep only effects.
            if (au && (id.contains (":Synths/") || id.contains (":Generators/") || id.contains (":MidiEffects/")
                       || id.contains (":Panners/") || id.contains (":Mixers/")))
                continue;

            PluginEntry e;
            e.format = au ? "AU" : "VST3";
            e.identifier = id;
            e.name = f->getNameOfPluginFromIdentifier (id);
            if (! au) e.name = juce::File (id).getFileNameWithoutExtension();
            if (au && e.name.contains (": "))
            {
                e.maker = e.name.upToFirstOccurrenceOf (": ", false, false).trim();
                e.name  = e.name.fromFirstOccurrenceOf (": ", false, false).trim();
            }
            list.add (e);
        }
    }
    std::sort (list.begin(), list.end(), [] (auto& a, auto& b)
    {
        // Apple's built-in effects go last
        const bool appleA = a.identifier.endsWith (",appl"), appleB = b.identifier.endsWith (",appl");
        if (appleA != appleB) return appleB;
        const int c = a.name.compareNatural (b.name);
        return c != 0 ? c < 0 : a.format > b.format;
    });
    return list;
}

juce::OwnedArray<juce::PluginDescription> Host::describe (const PluginEntry& e)
{
    juce::OwnedArray<juce::PluginDescription> found;
    for (auto* f : formats.getFormats())
        if ((f->getName() == "AudioUnit") == (e.format == "AU"))
            f->findAllTypesForFile (found, e.identifier);
    return found;
}

void Host::open (const juce::PluginDescription& d, double sampleRate, int blockSize, Callback cb)
{
    formats.createPluginInstanceAsync (d, sampleRate, blockSize,
        [done = std::move (cb)] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err)
        {
            if (p == nullptr) { done (nullptr, err.isNotEmpty() ? err : "The plugin could not be opened."); return; }

            // Prefer plain stereo with side-chains off; otherwise keep what the plugin wants.
            const auto current = p->getBusesLayout();
            auto plain = current;
            for (auto* buses : { &plain.inputBuses, &plain.outputBuses })
                for (int i = 0; i < buses->size(); ++i)
                    buses->set (i, i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled());
            if (! p->setBusesLayout (plain))
            {
                auto stereo = current;
                if (! stereo.inputBuses.isEmpty())  stereo.inputBuses.set (0, juce::AudioChannelSet::stereo());
                if (! stereo.outputBuses.isEmpty()) stereo.outputBuses.set (0, juce::AudioChannelSet::stereo());
                if (! p->setBusesLayout (stereo)) p->setBusesLayout (current);
            }
            prepare (*p, p->getSampleRate() > 0 ? p->getSampleRate() : 48000.0, juce::jmax (32, p->getBlockSize()));
            done (std::move (p), {});
        });
}

void Host::prepare (juce::AudioProcessor& p, double sampleRate, int blockSize)
{
    p.releaseResources();
    p.setRateAndBufferSizeDetails (sampleRate, blockSize);
    p.prepareToPlay (sampleRate, blockSize);
}
}
