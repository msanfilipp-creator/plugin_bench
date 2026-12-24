#include "Engine.h"
#include "Graph.h"
#include "Host.h"
#include <thread>
using namespace bench;

static juce::File crashNote()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
             .getChildFile ("Application Support/Plugin Bench/plugin-in-use.txt");
}

struct Look : juce::LookAndFeel_V4
{
    Look()
    {
        using namespace juce;
        setColour (ResizableWindow::backgroundColourId, theme::page);
        setColour (TextButton::buttonColourId, theme::raised);
        setColour (TextButton::textColourOffId, theme::ink);
        setColour (ComboBox::backgroundColourId, theme::raised);
        setColour (ComboBox::outlineColourId, theme::axis);
        setColour (ComboBox::textColourId, theme::ink);
        setColour (PopupMenu::backgroundColourId, theme::raised);
        setColour (PopupMenu::highlightedBackgroundColourId, theme::left);
        setColour (TextEditor::backgroundColourId, theme::raised);
        setColour (TextEditor::outlineColourId, theme::axis);
        setColour (TextEditor::focusedOutlineColourId, theme::left);
        setColour (ListBox::backgroundColourId, theme::surface);
        setColour (TableHeaderComponent::backgroundColourId, theme::raised);
        setColour (TableHeaderComponent::textColourId, theme::dim);
        setColour (TableHeaderComponent::outlineColourId, theme::line);
        setColour (Label::textColourId, theme::ink);
        setColour (ToggleButton::textColourId, theme::ink);
        setColour (ToggleButton::tickColourId, theme::ink);
        setColour (ToggleButton::tickDisabledColourId, theme::dim);
    }
};

struct PluginWindow : juce::DocumentWindow
{
    PluginWindow (juce::AudioProcessor& p, std::function<void()> closed)
        : DocumentWindow (p.getName(), theme::page, closeButton | minimiseButton), onClose (std::move (closed))
    {
        setUsingNativeTitleBar (true);
        auto* ed = p.hasEditor() ? p.createEditorAndMakeActive() : nullptr;
        if (ed == nullptr) ed = new juce::GenericAudioProcessorEditor (p);
        const bool canResize = ed->isResizable();
        setContentOwned (ed, true);
        setResizable (canResize, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    ~PluginWindow() override { clearContentComponent(); }
    void closeButtonPressed() override { onClose(); }
    std::function<void()> onClose;
};

class Main : public juce::Component, juce::ListBoxModel, juce::Timer
{
public:
    Main()
    {
        for (auto* c : std::initializer_list<juce::Component*> { &search, &list, &title, &openButton, &measureButton, &autoButton,
                 &rateBox, &levelBox, &toneBox, &rateLabel, &levelLabel, &toneLabel, &status, &tabFr, &tabHarm, &tabCheck,
                 &frGraph, &harmGraph, &frTable, &harmTable, &checkTable, &info, &channelBox, &checkIntro })
            addChildComponent (c);
        for (auto* c : std::initializer_list<juce::Component*> { &search, &list, &title, &openButton, &measureButton, &autoButton,
                 &rateBox, &levelBox, &toneBox, &rateLabel, &levelLabel, &toneLabel, &status, &tabFr, &tabHarm, &tabCheck, &info })
            c->setVisible (true);

        search.setTextToShowWhenEmpty ("Search plugins", theme::dim);
        search.onTextChange = [this] { filter(); };
        list.setModel (this);
        list.setRowHeight (40);

        title.setFont (theme::font (20.0f, true));
        title.setText ("Choose a plugin on the left", juce::dontSendNotification);
        info.setColour (juce::Label::textColourId, theme::dim);
        info.setFont (theme::font (13.0f));
        info.setJustificationType (juce::Justification::topLeft);
        status.setFont (theme::font (13.0f));
        checkIntro.setFont (theme::font (14.0f));
        checkIntro.setJustificationType (juce::Justification::topLeft);

        openButton.onClick = [this] { showEditor(); };
        measureButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff1b64be));
        measureButton.onClick = [this] { if (busy) cancel = true; else measure(); };
        autoButton.setToggleState (true, juce::dontSendNotification);

        for (int r : { 44100, 48000, 88200, 96000, 192000 }) rateBox.addItem (juce::String (r / 1000.0, r % 1000 ? 1 : 0).replace (".0", "") + " kHz", r);
        for (int l : { -36, -30, -24, -18, -12, -6, -3, 0 }) levelBox.addItem (juce::String (l) + " dBFS", l + 100);
        for (int t : { 50, 100, 200, 440, 1000, 2000, 5000 }) toneBox.addItem (juce::String (t) + " Hz", t);
        rateBox.setSelectedId (48000, juce::dontSendNotification);
        levelBox.setSelectedId (82, juce::dontSendNotification);
        toneBox.setSelectedId (1000, juce::dontSendNotification);
        rateBox.onChange  = [this] { runCheck(); settingsChanged(); };
        levelBox.onChange = toneBox.onChange = [this] { settingsChanged(); };
        rateLabel.setText ("Sample rate", juce::dontSendNotification);
        levelLabel.setText ("Test level (peak)", juce::dontSendNotification);
        toneLabel.setText ("Harmonics tone", juce::dontSendNotification);
        for (auto* l : { &rateLabel, &levelLabel, &toneLabel }) { l->setFont (theme::font (12.0f)); l->setColour (juce::Label::textColourId, theme::dim); }

        tabFr.onClick = [this] { showTab (0); }; tabHarm.onClick = [this] { showTab (1); }; tabCheck.onClick = [this] { showTab (2); };
        channelBox.addItem ("Left", 1); channelBox.addItem ("Right", 2);
        channelBox.setSelectedId (1, juce::dontSendNotification);
        channelBox.onChange = [this] { showHarmonics(); };

        frTable.setColumns ({ { "Frequency", 110 }, { "Left", 130 }, { "Right", 130 } });
        harmTable.setColumns ({ { "Harmonic", 110 }, { "Musical distance", 210 }, { "Frequency", 100 }, { "Compared with tone", 190 }, { "Percent", 90 } });
        checkTable.setColumns ({ { "Result", 70 }, { "Test processor", 170 }, { "What is checked", 290 }, { "Expected", 100 }, { "Measured", 110 }, { "Allowed", 90 } });

        clearResults ("No measurement yet.\nChoose a plugin on the left to load and measure it.");
        entries = host.listInstalled();
        filter();
        showTab (0);
        setSize (1180, 780);
        startTimer (200);
        runCheck();

        const auto note = crashNote();
        if (note.existsAsFile())
        {
            const auto name = note.loadFileAsString();
            note.deleteFile();
            setStatus ("Plugin Bench closed unexpectedly last time while " + name + " was loaded. That plugin may have caused it.", theme::warn);
        }
        else setStatus (juce::String (entries.size()) + " plugins found.", theme::dim);
    }

    ~Main() override
    {
        stopTimer();
        unload();
        checkCancel = true;
        if (checkThread.joinable()) checkThread.join();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::page);
        g.setColour (theme::surface);
        g.fillRect (getLocalBounds().removeFromLeft (270));
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto side = r.removeFromLeft (270).reduced (12);
        search.setBounds (side.removeFromTop (30));
        side.removeFromTop (8);
        list.setBounds (side);

        r = r.reduced (18, 14);
        status.setBounds (r.removeFromBottom (22));
        r.removeFromBottom (6);

        auto top = r.removeFromTop (34);
        measureButton.setBounds (top.removeFromRight (120).reduced (0, 1)); top.removeFromRight (8);
        openButton.setBounds (top.removeFromRight (170).reduced (0, 1));    top.removeFromRight (8);
        title.setBounds (top);
        r.removeFromTop (10);

        auto labels = r.removeFromTop (16), boxes = r.removeFromTop (28);
        auto place = [&] (juce::Label& l, juce::ComboBox& b, int w) { l.setBounds (labels.removeFromLeft (w)); b.setBounds (boxes.removeFromLeft (w)); labels.removeFromLeft (12); boxes.removeFromLeft (12); };
        place (levelLabel, levelBox, 130); place (toneLabel, toneBox, 130); place (rateLabel, rateBox, 120);
        autoButton.setBounds (boxes.removeFromLeft (300));
        r.removeFromTop (14);

        auto tabs = r.removeFromTop (30);
        tabFr.setBounds (tabs.removeFromLeft (170)); tabs.removeFromLeft (6);
        tabHarm.setBounds (tabs.removeFromLeft (130)); tabs.removeFromLeft (6);
        tabCheck.setBounds (tabs.removeFromLeft (230));
        channelBox.setBounds (tabs.removeFromRight (90).reduced (0, 2));
        r.removeFromTop (8);

        checkIntro.setBounds (r.withHeight (64));
        checkTable.setBounds (r.withTrimmedTop (68));

        info.setBounds (r.removeFromTop (38));
        auto fr = r;
        frTable.setBounds (fr.removeFromRight (270)); fr.removeFromRight (10);
        frGraph.setBounds (fr);
        auto h = r;
        harmTable.setBounds (h.removeFromBottom (juce::jmin (268, h.getHeight() / 2))); h.removeFromBottom (10);
        harmGraph.setBounds (h);
    }

    // For automated screenshots of the real app
    void snapshotTest (const juce::String& name, const juce::String& format, const juce::File& folder)
    {
        for (auto& e : entries) if (e.name == name && e.format == format) { load (e); break; }
        juce::Timer::callAfterDelay (12000, [this, folder]
        {
            folder.createDirectory();
            for (int t = 0; t < 3; ++t)
            {
                showTab (t);
                auto img = createComponentSnapshot (getLocalBounds(), true, 1.5f);
                auto f = folder.getChildFile ("tab" + juce::String (t) + ".png"); f.deleteFile();
                juce::FileOutputStream os (f);
                juce::PNGImageFormat().writeImageToStream (img, os);
            }
            showEditor();
            const int before = jobId;
            if (plugin && ! plugin->getParameters().isEmpty())
                plugin->getParameters()[0]->setValueNotifyingHost (plugin->getParameters()[0]->getValue() > 0.5f ? 0.3f : 0.7f);
            juce::Timer::callAfterDelay (7000, [this, folder, before]
            {
                folder.getChildFile ("editor.txt").replaceWithText (window ? window->getContentComponent()->getBounds().toString() : juce::String ("none"));
                folder.getChildFile ("editor.txt").appendText ("\nmeasurements before control move: " + juce::String (before) + ", after: " + juce::String (jobId)
                                                               + ", up to date: " + juce::String ((int) (controls() == measured && ! busy)) + "\n");
                juce::JUCEApplication::getInstance()->systemRequestedQuit();
            });
        });
    }

private:
    //== plugin list
    int getNumRows() override { return shown.size(); }
    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override
    {
        if (row >= shown.size()) return;
        auto& e = shown.getReference (row);
        if (sel) { g.setColour (juce::Colour (0xff1757ac)); g.fillRoundedRectangle (0, 1, (float) w, (float) h - 2, 5); }
        g.setColour (theme::ink); g.setFont (theme::font (14.5f));
        g.drawText (e.name, 10, 3, w - 16, 19, juce::Justification::centredLeft, true);
        g.setColour (sel ? theme::ink : theme::dim); g.setFont (theme::font (12.0f));
        g.drawText (e.format == "AU" ? "Audio Unit" : "VST3", 10, 20, w - 16, 16, juce::Justification::centredLeft, true);
    }
    void listBoxItemClicked (int row, const juce::MouseEvent&) override { if (row < shown.size()) load (shown[row]); }
    void returnKeyPressed (int row) override { if (juce::isPositiveAndBelow (row, shown.size())) load (shown[row]); }
    void filter()
    {
        shown.clear();
        for (auto& e : entries) if (e.name.containsIgnoreCase (search.getText().trim()) || search.isEmpty()) shown.add (e);
        list.deselectAllRows(); list.updateContent(); list.repaint();
    }

    //== loading
    void load (const PluginEntry& e)
    {
        if (loading) return;
        unload();
        clearResults ("Opening " + e.name + "...");
        title.setText (e.name, juce::dontSendNotification);
        setStatus ("Opening " + e.name + " (" + e.format + ")...", theme::dim);
        loading = true;
        crashNote().getParentDirectory().createDirectory();
        crashNote().replaceWithText (e.name + " (" + e.format + ")");

        juce::Component::SafePointer<Main> safe (this);
        juce::Timer::callAfterDelay (30, [safe, e] { if (safe) safe->loadNow (e); });
    }

    void loadNow (const PluginEntry& e)
    {
        auto types = host.describe (e);
        if (types.isEmpty()) { loadFailed (e.name + " could not be opened. It may need a licence, or may not work on this Mac."); return; }
        if (types.size() == 1) { create (*types[0], e); return; }

        juce::PopupMenu m;
        m.addSectionHeader ("This file contains several plugins");
        for (int i = 0; i < types.size(); ++i) m.addItem (i + 1, types[i]->name);
        auto kept = std::make_shared<juce::OwnedArray<juce::PluginDescription>> (std::move (types));
        juce::Component::SafePointer<Main> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (title), [safe, kept, e] (int pick)
        {
            if (! safe) return;
            if (pick > 0) safe->create (*(*kept)[pick - 1], e); else safe->loadFailed ("Nothing was loaded.");
        });
    }

    void create (const juce::PluginDescription& d, const PluginEntry& e)
    {
        if (d.isInstrument) { loadFailed (d.name + " is an instrument. Plugin Bench measures effects only."); return; }
        juce::Component::SafePointer<Main> safe (this);
        host.open (d, settings().sampleRate, settings().blockSize, [safe, e, name = d.name] (auto p, juce::String err)
        {
            if (! safe) return;
            if (p == nullptr) { safe->loadFailed (name + " could not be opened: " + err); return; }
            if (p->getMainBusNumInputChannels() == 0 || p->getMainBusNumOutputChannels() == 0)
            {
                p.reset();
                safe->loadFailed (name + " has no audio input or no audio output, so it can't be measured as an effect.");
                return;
            }
            safe->loading = false;
            safe->plugin = std::move (p);
            safe->pluginName = name + " (" + (e.format == "AU" ? "Audio Unit" : "VST3") + ")";
            safe->title.setText (safe->pluginName, juce::dontSendNotification);
            safe->updateButtons();
            safe->measure();
        });
    }

    void loadFailed (const juce::String& why)
    {
        loading = false;
        crashNote().deleteFile();
        clearResults (why);
        setStatus (why, theme::bad);
        updateButtons();
    }

    void unload()
    {
        cancel = true;
        if (worker.joinable()) worker.join();
        busy = false;
        ++jobId;
        window.reset();
        if (plugin) { plugin->releaseResources(); plugin.reset(); crashNote().deleteFile(); }
        updateButtons();
    }

    void showEditor()
    {
        if (! plugin) return;
        if (window) { window->toFront (true); return; }
        window = std::make_unique<PluginWindow> (*plugin, [this] { juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<Main> (this)] { if (safe) safe->window.reset(); }); });
    }

    //== measuring
    Settings settings() const
    {
        Settings s;
        s.sampleRate = rateBox.getSelectedId();
        s.levelDb = levelBox.getSelectedId() - 100;
        s.toneHz = toneBox.getSelectedId();
        return s;
    }

    std::vector<float> controls() const
    {
        std::vector<float> v;
        if (plugin) for (auto* p : plugin->getParameters()) v.push_back (p->isAutomatable() ? p->getValue() : 0.0f);
        return v;
    }

    void settingsChanged()
    {
        markStale();
        if (plugin && autoButton.getToggleState()) { if (busy) again = true; else measure(); }
    }

    void markStale() { frGraph.setStale (true); harmGraph.setStale (true); }

    void measure()
    {
        if (! plugin || busy) return;
        if (worker.joinable()) worker.join();
        busy = true; cancel = false; again = false; progress = 0.0;
        measured = lastSeen = controls();
        updateButtons();
        const auto s = settings();
        Host::prepare (*plugin, s.sampleRate, s.blockSize);

        const int id = ++jobId;
        juce::Component::SafePointer<Main> safe (this);
        worker = std::thread ([this, safe, s, id, p = plugin.get()]
        {
            juce::Thread::sleep (150);      // some plugins finish setting up in the background
            auto h = measureHarmonics (*p, s, cancel, [this] (double v) { progress = v * 0.2; });
            auto f = measureResponse  (*p, s, cancel, [this] (double v) { progress = 0.2 + v * 0.8; });
            juce::MessageManager::callAsync ([safe, id, s, h = std::move (h), f = std::move (f)]() mutable
            {
                if (safe && safe->jobId == id) safe->finished (s, std::move (h), std::move (f));
            });
        });
    }

    void finished (const Settings& s, HarmonicsResult h, ResponseResult f)
    {
        if (worker.joinable()) worker.join();
        busy = false;
        updateButtons();
        if (cancel) { setStatus ("Measurement stopped.", theme::dim); if (! frResult.ok()) clearResults ("Measurement stopped. Press Measure to try again."); return; }

        harmResult = std::move (h); frResult = std::move (f); shownSettings = s;
        stamp = pluginName + "   |   " + juce::String (s.levelDb, 0) + " dBFS peak   |   " + juce::String (s.sampleRate / 1000.0, 1) + " kHz   |   measured at "
                + juce::Time::getCurrentTime().toString (false, true, true, true);
        frGraph.setStale (false); harmGraph.setStale (false);
        showResponse(); showHarmonics(); updateInfo();
        setStatus (frResult.ok() && harmResult.ok() ? "Measured." : "Some measurements were not possible. See the message in the graph.",
                   frResult.ok() && harmResult.ok() ? theme::dim : theme::warn);

        if (controls() != measured) markStale();   // a control moved while measuring
        if (again) measure();
    }

    void timerCallback() override
    {
        if (busy) { setStatus ("Measuring " + pluginName + "... " + juce::String (juce::roundToInt (progress.load() * 100)) + "%", theme::dim); return; }
        if (! plugin) return;
        const auto now = controls();
        if (now != measured)
        {
            markStale();
            steadyTicks = 0;
            if (now == lastSeen && autoButton.getToggleState())
            {
                if (++autoRuns <= 8) measure();
                else setStatus ("This plugin's controls keep moving by themselves. Press Measure when you want a new measurement.", theme::warn);
            }
        }
        else if (++steadyTicks > 5) autoRuns = 0;
        lastSeen = now;
    }

    //== showing results
    void clearResults (const juce::String& m)
    {
        frResult = {}; harmResult = {}; stamp = {};
        frGraph.setMessage (m); harmGraph.setMessage (m);
        frTable.setRows ({}); harmTable.setRows ({});
        updateInfo();
    }

    void showResponse()
    {
        if (! frResult.ok()) { frGraph.setMessage (frResult.error); frTable.setRows ({}); return; }
        auto& r = frResult;
        double lo = 1e9, hi = -1e9, diff = 0;
        for (auto& ch : r.db)
            for (size_t i = 0; i < r.freq.size(); ++i)
                if (r.freq[i] >= 20 && r.freq[i] <= 20000) { lo = juce::jmin (lo, ch[i]); hi = juce::jmax (hi, ch[i]); diff = juce::jmax (diff, std::abs (ch[i] - r.db[0][i])); }
        lo = juce::jmax (lo, hi - 72.0);
        const double step = hi - lo > 40 ? 12 : hi - lo > 14 ? 6 : 3;
        double top = juce::jmax (0.0, (std::floor (hi / step) + 1) * step), bottom = juce::jmin (0.0, (std::ceil (lo / step) - 1) * step);
        while (top - bottom < 12) { top += step; bottom -= step; }

        std::vector<Graph::Trace> t;
        const bool same = r.db.size() < 2 || diff < 0.01;
        t.push_back ({ "Left", theme::left, r.freq, r.db[0] });
        if (! same) t.push_back ({ "Right", theme::right, r.freq, r.db[1] });
        frGraph.setXRange (20, juce::jmin (r.freq.back(), 40000.0));
        frGraph.setTraces (std::move (t), bottom, top, step, same ? "Level change (dB), left and right identical" : "Level change (dB)");

        std::vector<std::vector<Table::Cell>> rows;
        for (double f : { 20., 30., 50., 100., 200., 500., 1000., 2000., 3000., 5000., 8000., 10000., 12000., 15000., 20000., 30000., 40000. })
        {
            if (f > r.freq.back() * 1.001) break;
            size_t b = 0;
            for (size_t i = 0; i < r.freq.size(); ++i) if (std::abs (r.freq[i] - f) < std::abs (r.freq[b] - f)) b = i;
            rows.push_back ({ { f >= 1000 ? juce::String (juce::roundToInt (f / 1000)) + " kHz" : juce::String (juce::roundToInt (f)) + " Hz", theme::dim },
                              { dbText (r.db[0][b]) }, { r.db.size() > 1 ? dbText (r.db[1][b]) : juce::String ("mono") } });
        }
        frTable.setRows (std::move (rows));
    }

    void showHarmonics()
    {
        if (! harmResult.ok()) { harmGraph.setMessage (harmResult.error); harmTable.setRows ({}); return; }
        const size_t c = juce::jmin ((size_t) channelBox.getSelectedId() - 1, harmResult.harmonics.size() - 1);
        harmGraph.setXRange (20, juce::jmin (shownSettings.sampleRate * 0.5, 40000.0));
        harmGraph.setTraces ({ { c == 0 ? "Left" : "Right", c == 0 ? theme::left : theme::right, harmResult.freq, harmResult.spectrumDb[c] } },
                             -160, 12, 20, juce::String ("Output level (dBFS peak), ") + (c == 0 ? "left" : "right"));

        static const char* distance[] = { "the tone itself", "1 octave up", "1 octave + a fifth", "2 octaves", "2 octaves + major third", "2 octaves + a fifth",
                                          "2 octaves + flat seventh", "3 octaves", "3 octaves + a second", "3 octaves + major third" };
        std::vector<std::vector<Table::Cell>> rows;
        for (int order = 1; order <= 10; ++order)
        {
            const juce::String n = order == 1 ? "Tone (1st)" : order == 2 ? "2nd (even)" : order == 3 ? "3rd (odd)" : juce::String (order) + "th" + (order % 2 ? " (odd)" : " (even)");
            if (order > (int) harmResult.harmonics[c].size())
            {
                rows.push_back ({ { n, theme::dim }, { distance[order - 1], theme::dim }, { "" }, { "above this sample rate's limit", theme::dim }, { "" } });
                continue;
            }
            auto& h = harmResult.harmonics[c][(size_t) order - 1];
            const auto col = h.detected ? theme::ink : theme::dim;
            rows.push_back ({ { n, col }, { distance[order - 1], theme::dim }, { hzText (h.freq), theme::dim },
                { order == 1 ? juce::String (h.dbfs, 2) + " dBFS out"
                  : h.detected ? juce::String (h.dbc, 1) + " dB" : "none found above " + juce::String (juce::roundToInt (h.floorDbfs + 12 - harmResult.harmonics[c][0].dbfs)) + " dB", col },
                { order == 1 ? juce::String ("100%") : h.detected ? juce::String (100.0 * dbToGain (h.dbc), h.dbc > -60 ? 3 : 5) + "%" : juce::String ("-"), col } });
        }
        harmTable.setRows (std::move (rows));
    }

    void updateInfo()
    {
        juce::String t = stamp;
        juce::StringArray w = tab == 1 ? harmResult.warnings : frResult.warnings;
        if (stamp.isNotEmpty()) t << "\n" << (w.isEmpty() ? (tab == 1 ? "Test tone: " + juce::String (harmResult.toneHz, 1) + " Hz. Peaks that aren't in the table can be fold-back (aliasing) or noise."
                                                                    : juce::String ("The curve is for this test level. Compressors and saturators can give a different curve at another level."))
                                                       : "Caution: " + w.joinIntoString (" "));
        info.setColour (juce::Label::textColourId, w.isEmpty() ? theme::dim : theme::warn);
        info.setText (t, juce::dontSendNotification);
    }

    //== accuracy check
    void runCheck()
    {
        checkCancel = true;
        if (checkThread.joinable()) checkThread.join();
        checkCancel = false;
        const int id = ++checkId;
        const double fs = settings().sampleRate;
        checkTable.setRows ({});
        tabCheck.setButtonText ("Accuracy check: running...");
        checkIntro.setColour (juce::Label::textColourId, theme::dim);
        checkIntro.setText ("Running the known-answer tests...", juce::dontSendNotification);
        juce::Component::SafePointer<Main> safe (this);
        checkThread = std::thread ([this, safe, fs, id]
        {
            auto rows = runSelfTest (fs, checkCancel);
            juce::MessageManager::callAsync ([safe, id, fs, rows = std::move (rows)] { if (safe && safe->checkId == id && ! rows.empty()) safe->checkDone (fs, rows); });
        });
    }

    void checkDone (double fs, const std::vector<CheckRow>& rows)
    {
        int ok = 0;
        std::vector<std::vector<Table::Cell>> cells;
        for (auto& r : rows)
        {
            ok += r.pass;
            cells.push_back ({ { r.pass ? "Pass" : "FAIL", r.pass ? theme::good : theme::bad }, { r.processor }, { r.quantity }, { r.expected }, { r.measured }, { r.allowed, theme::dim } });
        }
        const bool all = ok == (int) rows.size();
        checkTable.setRows (std::move (cells));
        tabCheck.setButtonText ("Accuracy check: " + juce::String (ok) + " of " + juce::String ((int) rows.size()) + " pass");
        checkIntro.setColour (juce::Label::textColourId, all ? theme::ink : theme::bad);
        checkIntro.setText ((all ? juce::String ("All checks passed at ") : juce::String ("SOME CHECKS FAILED. Don't trust measurements at "))
                            + juce::String (fs / 1000.0, 1) + " kHz.\nThese are simple built-in processors whose exact answers are known from math. "
                              "They go through the same measurement code as your plugins, every time the app opens.", juce::dontSendNotification);
        if (! all) setStatus ("Accuracy check failed. Don't trust measurements until this is fixed.", theme::bad);
    }

    //== misc
    void showTab (int t)
    {
        tab = t;
        frGraph.setVisible (t == 0); frTable.setVisible (t == 0);
        harmGraph.setVisible (t == 1); harmTable.setVisible (t == 1); channelBox.setVisible (t == 1);
        checkTable.setVisible (t == 2); checkIntro.setVisible (t == 2);
        info.setVisible (t != 2);
        int i = 0;
        for (auto* b : { &tabFr, &tabHarm, &tabCheck }) b->setColour (juce::TextButton::buttonColourId, i++ == t ? juce::Colour (0xff1757ac) : theme::raised);
        updateInfo();
    }
    void updateButtons()
    {
        openButton.setEnabled (plugin != nullptr);
        measureButton.setEnabled (plugin != nullptr);
        measureButton.setButtonText (busy ? "Stop" : "Measure");
    }
    void setStatus (const juce::String& s, juce::Colour c) { status.setColour (juce::Label::textColourId, c); status.setText (s, juce::dontSendNotification); }

    Host host;
    juce::Array<PluginEntry> entries, shown;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::unique_ptr<PluginWindow> window;
    juce::String pluginName, stamp;

    std::thread worker, checkThread;
    std::atomic<bool> cancel { false }, checkCancel { false };
    std::atomic<double> progress { 0.0 };
    bool busy = false, again = false, loading = false;
    int autoRuns = 0, steadyTicks = 0;
    int jobId = 0, checkId = 0, tab = 0;
    std::vector<float> measured, lastSeen;

    ResponseResult frResult;
    HarmonicsResult harmResult;
    Settings shownSettings;

    juce::TextEditor search;
    juce::ListBox list;
    juce::Label title, info, status, rateLabel, levelLabel, toneLabel, checkIntro;
    juce::TextButton openButton { "Open plugin window" }, measureButton { "Measure" };
    juce::ToggleButton autoButton { "Re-measure when I move a control" };
    juce::ComboBox rateBox, levelBox, toneBox, channelBox;
    juce::TextButton tabFr { "Frequency response" }, tabHarm { "Harmonics" }, tabCheck { "Accuracy check" };
    Graph frGraph, harmGraph;
    Table frTable, harmTable, checkTable;
};

struct App : juce::JUCEApplication
{
    const juce::String getApplicationName() override    { return "Plugin Bench"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    struct Window : juce::DocumentWindow
    {
        Window() : DocumentWindow ("Plugin Bench", theme::page, allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new Main, true);
            setResizable (true, false);
            setResizeLimits (980, 640, 4000, 3000);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };

    void initialise (const juce::String&) override
    {
        juce::LookAndFeel::setDefaultLookAndFeel (&look);
        window = std::make_unique<Window>();
        const auto a = getCommandLineParameterArray();
        if (a.size() == 4 && a[0] == "--snapshot")
            dynamic_cast<Main*> (window->getContentComponent())->snapshotTest (a[1], a[2], juce::File (a[3]));
    }
    void shutdown() override { window.reset(); juce::LookAndFeel::setDefaultLookAndFeel (nullptr); }

    Look look;
    std::unique_ptr<Window> window;
};
START_JUCE_APPLICATION (App)
