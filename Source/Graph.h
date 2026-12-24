#pragma once
#include <juce_gui_extra/juce_gui_extra.h>

namespace theme
{
const juce::Colour page (0xff0b0b0b), surface (0xff191919), raised (0xff242424), line (0xff303030), axis (0xff474747),
                   ink (0xffefefef), dim (0xff9c9c9c), left (0xff338ced), right (0xffe76624),
                   good (0xff0aac23), warn (0xfffbb315), bad (0xffeb6263);
inline juce::Font font (float h, bool bold = false) { return juce::Font (juce::FontOptions (h, bold ? juce::Font::bold : juce::Font::plain)); }
}

inline juce::String hzText (double f)
{
    if (f >= 1000.0) return juce::String (f / 1000.0, f >= 10000.0 ? 1 : 2) + " kHz";
    return (f < 100.0 ? juce::String (f, 1) : juce::String (juce::roundToInt (f))) + " Hz";
}
inline juce::String dbText (double v, int places = 2)
{
    if (std::abs (v) < 0.5 * std::pow (10.0, -places)) v = 0.0;
    return (v > 0 ? "+" : "") + juce::String (v, places) + " dB";
}

// Frequency (log) against level (dB). Draws nothing but measured data.
class Graph : public juce::Component
{
public:
    struct Trace { juce::String name; juce::Colour colour; std::vector<double> x, y; };

    void setMessage (const juce::String& m)  { message = m; traces.clear(); repaint(); }
    void setTraces (std::vector<Trace> t, double low, double high, double grid, const juce::String& unitName)
    {
        traces = std::move (t); yMin = low; yMax = high; yStep = grid; unit = unitName; message = {}; repaint();
    }
    void setXRange (double lo, double hi) { xMin = lo; xMax = hi; }
    void setStale (bool s) { if (stale != s) { stale = s; repaint(); } }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::surface);
        const auto a = plot();

        if (traces.empty())
        {
            g.setColour (theme::dim);
            g.setFont (theme::font (15.0f));
            g.drawFittedText (message, getLocalBounds().reduced (60, 20), juce::Justification::centred, 5);
            return;
        }

        g.setFont (theme::font (12.0f));
        for (double f : { 20., 50., 100., 200., 500., 1000., 2000., 5000., 10000., 20000., 40000. })
        {
            if (f < xMin * 0.999 || f > xMax * 1.001) continue;
            const float x = xToPx (f, a);
            g.setColour (theme::line);
            g.drawVerticalLine (juce::roundToInt (x), a.getY(), a.getBottom());
            g.setColour (theme::dim);
            g.drawText (f >= 1000 ? juce::String (juce::roundToInt (f / 1000)) + "k" : juce::String (juce::roundToInt (f)),
                        juce::Rectangle<float> (x - 24, a.getBottom() + 4, 48, 16), juce::Justification::centred);
        }
        for (double y = std::ceil (yMin / yStep) * yStep; y <= yMax + 1e-6; y += yStep)
        {
            const float py = yToPx (y, a);
            g.setColour (std::abs (y) < 1e-6 ? theme::axis : theme::line);
            g.drawHorizontalLine (juce::roundToInt (py), a.getX(), a.getRight());
            g.setColour (theme::dim);
            g.drawText (juce::String (juce::roundToInt (y)), juce::Rectangle<float> (0, py - 8, a.getX() - 8, 16), juce::Justification::centredRight);
        }
        g.drawText (unit, juce::Rectangle<float> (a.getX(), 6, 300, 16), juce::Justification::centredLeft);
        g.drawText ("Frequency (Hz)", a.withY (a.getBottom() + 20).withHeight (16), juce::Justification::centred);

        float lx = a.getRight();
        if (traces.size() > 1)
            for (size_t i = traces.size(); i-- > 0;)
            {
                lx -= 70;
                g.setColour (traces[i].colour); g.fillRoundedRectangle (lx, 13, 14, 3, 1.5f);
                g.setColour (theme::dim);       g.drawText (traces[i].name, juce::Rectangle<float> (lx + 20, 6, 50, 16), juce::Justification::centredLeft);
            }

        {
            juce::Graphics::ScopedSaveState ss (g);
            g.reduceClipRegion (a.toNearestInt());
            for (auto& t : traces)
            {
                g.setColour (t.colour.withMultipliedAlpha (stale ? 0.35f : 1.0f));
                g.strokePath (makePath (t, a), juce::PathStrokeType (traces.size() == 1 && t.x.size() > 5000 ? 1.2f : 2.0f, juce::PathStrokeType::curved));
            }
        }
        if (stale)
        {
            g.setColour (theme::warn);
            g.setFont (theme::font (14.0f, true));
            g.drawText ("Out of date: settings changed since this was measured", a.reduced (12), juce::Justification::topLeft);
        }
        drawHover (g, a);
    }

    void mouseMove (const juce::MouseEvent& e) override { hover = e.position; hovering = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override   { hovering = false; repaint(); }

private:
    juce::Rectangle<float> plot() const { return getLocalBounds().toFloat().withTrimmedLeft (52).withTrimmedRight (18).withTrimmedTop (30).withTrimmedBottom (42); }
    float xToPx (double f, juce::Rectangle<float> a) const { return a.getX() + a.getWidth() * (float) (std::log (f / xMin) / std::log (xMax / xMin)); }
    float yToPx (double y, juce::Rectangle<float> a) const { return a.getBottom() - a.getHeight() * (float) ((y - yMin) / (yMax - yMin)); }

    // One point per pixel column, keeping the highest value, so no harmonic peak is lost.
    juce::Path makePath (const Trace& t, juce::Rectangle<float> a) const
    {
        juce::Path p; bool started = false; int col = -100000; double best = 0; 
        auto flush = [&] { if (col == -100000) return; const float y = yToPx (juce::jmax (best, yMin - 100.0), a);
                           if (started) p.lineTo ((float) col, y); else p.startNewSubPath ((float) col, y); started = true; };
        for (size_t i = 0; i < t.x.size(); ++i)
        {
            if (t.x[i] < xMin * 0.9 || t.x[i] <= 0 || t.x[i] > xMax * 1.05) continue;
            const int c = juce::roundToInt (xToPx (t.x[i], a));
            if (c != col) { flush(); col = c; best = t.y[i]; } else best = juce::jmax (best, t.y[i]);
        }
        flush();
        return p;
    }

    void drawHover (juce::Graphics& g, juce::Rectangle<float> a)
    {
        if (! hovering || ! a.contains (hover) || traces[0].x.empty()) return;
        const double span = std::log (xMax / xMin) / a.getWidth();
        const double f = xMin * std::exp ((hover.x - a.getX()) * span), lo = f * std::exp (-2 * span), hi = f * std::exp (2 * span);
        juce::StringArray lines; double shown = f;
        for (auto& t : traces)
        {
            // Nearest point, or the highest one within two pixels.
            size_t b = (size_t) (std::lower_bound (t.x.begin(), t.x.end(), f) - t.x.begin());
            b = juce::jmin (b, t.x.size() - 1);
            if (t.x.size() > 5000)
                for (size_t i = (size_t) (std::lower_bound (t.x.begin(), t.x.end(), lo) - t.x.begin()); i < t.x.size() && t.x[i] <= hi; ++i)
                    if (t.y[i] > t.y[b]) b = i;
            shown = t.x[b];
            lines.add ((traces.size() > 1 ? t.name + "  " : juce::String()) + (t.y[b] < -200 ? juce::String ("silence") : juce::String (t.y[b], 2) + " dB"));
            const float x = xToPx (shown, a), y = yToPx (t.y[b], a);
            g.setColour (theme::axis); g.drawVerticalLine (juce::roundToInt (x), a.getY(), a.getBottom());
            if (a.contains (x, y)) { g.setColour (theme::surface); g.fillEllipse (x - 6, y - 6, 12, 12); g.setColour (t.colour); g.fillEllipse (x - 4, y - 4, 8, 8); }
        }
        lines.insert (0, hzText (shown));
        juce::Rectangle<float> box (hover.x + 14, hover.y - 10, 130, 10.0f + 18.0f * (float) lines.size());
        if (box.getRight() > a.getRight()) box.setX (hover.x - 144);
        box = box.constrainedWithin (a);
        g.setColour (theme::raised); g.fillRoundedRectangle (box, 5);
        g.setColour (theme::axis);   g.drawRoundedRectangle (box, 5, 1);
        g.setColour (theme::ink);    g.setFont (theme::font (13.0f));
        for (int i = 0; i < lines.size(); ++i)
            g.drawText (lines[i], juce::Rectangle<float> (box.getX() + 10, box.getY() + 5 + 18.0f * (float) i, 115, 18), juce::Justification::centredLeft);
    }

    std::vector<Trace> traces;
    juce::String message, unit;
    double xMin = 20, xMax = 20000, yMin = -24, yMax = 24, yStep = 6;
    bool stale = false, hovering = false;
    juce::Point<float> hover;
};

// Simple read-only table
class Table : public juce::Component, juce::TableListBoxModel
{
public:
    struct Cell { juce::String text; juce::Colour colour = theme::ink; };
    Table()
    {
        box.setModel (this);
        box.setRowHeight (24);
        box.setHeaderHeight (26);
        box.setColour (juce::ListBox::backgroundColourId, theme::surface);
        box.getHeader().setStretchToFitActive (true);
        box.getHeader().setPopupMenuActive (false);
        addAndMakeVisible (box);
    }
    void setColumns (std::vector<std::pair<juce::String, int>> cols)
    {
        int id = 1;
        for (auto& [n, w] : cols) box.getHeader().addColumn (n, id++, w, 40, -1, juce::TableHeaderComponent::notSortable);
    }
    void setRows (std::vector<std::vector<Cell>> r) { rows = std::move (r); box.updateContent(); box.repaint(); }
    void resized() override { box.setBounds (getLocalBounds()); }
private:
    int getNumRows() override { return (int) rows.size(); }
    void paintRowBackground (juce::Graphics& g, int, int w, int h, bool) override { g.setColour (theme::line); g.fillRect (0, h - 1, w, 1); }
    void paintCell (juce::Graphics& g, int row, int col, int w, int h, bool) override
    {
        if (row >= (int) rows.size() || col > (int) rows[(size_t) row].size()) return;
        auto& c = rows[(size_t) row][(size_t) col - 1];
        g.setColour (c.colour); g.setFont (theme::font (13.5f));
        g.drawText (c.text, 8, 0, w - 10, h, juce::Justification::centredLeft, true);
    }
    juce::TableListBox box;
    std::vector<std::vector<Cell>> rows;
};
