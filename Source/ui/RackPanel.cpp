// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Overlays.h"
#include "OverlayCommon.h"

#include <cmath>

namespace tr::ui
{

namespace
{

using namespace overlay;

constexpr int kRowH = 42;
constexpr int kMacroRowH = 30;

juce::String formatLatency (int samples, double sampleRate)
{
    if (samples <= 0)
        return utf8 ("\xe2\x80\x94");   // em dash

    if (sampleRate <= 0.0)
        return juce::String (samples) + " smp";

    const auto ms = (double) samples * 1000.0 / sampleRate;
    return juce::String (ms, ms < 100.0 ? 1 : 0) + " ms";
}

juce::String formatGain (double db)
{
    if (std::abs (db) < 0.05)
        return "0.0 dB";

    return (db > 0.0 ? "+" : "") + juce::String (db, 1) + " dB";
}

//==============================================================================
/** Compact horizontal value slider: pill track, filled from the zero point to the value, thumb dot, value text. */
class MiniSlider final : public juce::Component
{
public:
    MiniSlider (const Theme& t, double minV, double maxV, double defaultV, double zeroV, double wheelStepV,
                std::function<juce::String (double)> fmt)
        : theme (t), minValue (minV), maxValue (maxV), defaultValue (defaultV), zeroValue (zeroV),
          wheelStep (wheelStepV), formatter (std::move (fmt)), value (defaultV)
    {
        setRepaintsOnMouseActivity (true);
        setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    }

    std::function<void (double)> onChange;

    void setValue (double v)
    {
        if (dragging)
            return;

        v = juce::jlimit (minValue, maxValue, v);

        if (! juce::approximatelyEqual (v, value))
        {
            value = v;
            repaint();
        }
    }

    bool isDragging() const noexcept    { return dragging; }

    void paint (juce::Graphics& g) override
    {
        const auto track = trackArea();
        const auto cy = track.getCentreY();
        const auto active = isEnabled();

        g.setColour (theme.surfaceHover);
        g.fillRoundedRectangle (track.withSizeKeepingCentre (track.getWidth(), 4.0f), 2.0f);

        const auto x0 = valueToX (zeroValue), x1 = valueToX (value);
        const auto fillR = juce::Rectangle<float> (juce::jmin (x0, x1), cy - 2.0f, std::abs (x1 - x0), 4.0f);

        g.setColour (active ? theme.accent.withAlpha (0.85f) : theme.textFaint);
        g.fillRoundedRectangle (fillR, 2.0f);

        if (zeroValue > minValue && zeroValue < maxValue)
        {
            g.setColour (theme.textFaint.withAlpha (0.6f));
            g.fillRect (juce::Rectangle<float> (x0 - 0.5f, cy - 5.0f, 1.0f, 10.0f));
        }

        const auto hot = dragging || isMouseOver();
        const auto r = hot ? 6.0f : 5.0f;
        g.setColour (theme.text);
        g.fillEllipse (x1 - r, cy - r, r * 2.0f, r * 2.0f);
        g.setColour (active ? theme.accent : theme.textFaint);
        g.drawEllipse (x1 - r + 0.75f, cy - r + 0.75f, r * 2.0f - 1.5f, r * 2.0f - 1.5f, 1.5f);

        g.setFont (theme.font (11.5f));
        g.setColour (hot ? theme.text : theme.textDim);
        g.drawText (formatter (value), getLocalBounds().toFloat().withTrimmedLeft (track.getRight() + 6.0f),
                    juce::Justification::centredRight, false);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        dragging = true;
        lastX = e.position.x;

        if (! e.mods.isShiftDown())
            setAndNotify (snap (xToValue (e.position.x)));
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isShiftDown())
        {
            // fine adjustment: relative, 1/5 of the normal speed
            const auto dx = e.position.x - lastX;
            setAndNotify (value + (double) dx / juce::jmax (1.0, (double) trackArea().getWidth()) * (maxValue - minValue) * 0.2);
        }
        else
        {
            setAndNotify (snap (xToValue (e.position.x)));
        }

        lastX = e.position.x;
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        dragging = false;
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent&) override
    {
        setAndNotify (defaultValue);
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        const auto delta = (w.deltaY != 0.0f ? w.deltaY : w.deltaX) * (w.isReversed ? -1.0f : 1.0f);

        if (delta == 0.0f)
            return;

        const auto step = wheelStep * (e.mods.isShiftDown() ? 0.2 : 1.0);
        setAndNotify (value + (delta > 0.0f ? step : -step));
    }

private:
    juce::Rectangle<float> trackArea() const
    {
        const auto b = getLocalBounds().toFloat();
        const auto textW = juce::jmin (54.0f, b.getWidth() * 0.45f);
        return b.withTrimmedRight (textW + 6.0f).reduced (6.0f, 0.0f);
    }

    float valueToX (double v) const
    {
        const auto t = trackArea();
        const auto p = (v - minValue) / juce::jmax (1.0e-9, maxValue - minValue);
        return t.getX() + (float) juce::jlimit (0.0, 1.0, p) * t.getWidth();
    }

    double xToValue (float x) const
    {
        const auto t = trackArea();
        const auto p = (double) ((x - t.getX()) / juce::jmax (1.0f, t.getWidth()));
        return minValue + juce::jlimit (0.0, 1.0, p) * (maxValue - minValue);
    }

    double snap (double v) const
    {
        // magnetic zero / default point
        const auto range = maxValue - minValue;

        if (std::abs (v - zeroValue) < range * 0.02)
            return zeroValue;

        if (std::abs (v - defaultValue) < range * 0.02)
            return defaultValue;

        return v;
    }

    void setAndNotify (double v)
    {
        v = juce::jlimit (minValue, maxValue, v);

        if (juce::approximatelyEqual (v, value))
            return;

        value = v;
        repaint();

        if (onChange)
            onChange (value);
    }

    Theme theme;
    double minValue, maxValue, defaultValue, zeroValue, wheelStep;
    std::function<juce::String (double)> formatter;
    double value;
    bool dragging = false;
    float lastX = 0.0f;
};

//==============================================================================
/** Round icon toggle (bypass). */
class IconToggle final : public juce::Button
{
public:
    IconToggle (const Theme& t, Icon i, juce::Colour onColour)
        : juce::Button ({}), theme (t), icon (i), lit (onColour)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setWantsKeyboardFocus (false);
    }

    void setOn (bool shouldBeOn)
    {
        if (on != shouldBeOn)
        {
            on = shouldBeOn;
            repaint();
        }
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto r = getLocalBounds().toFloat().withSizeKeepingCentre (24.0f, 24.0f);

        if (on)
        {
            g.setColour (lit.withAlpha (down ? 0.32f : 0.2f));
            g.fillEllipse (r);
        }
        else if (over || down)
        {
            g.setColour (theme.surfaceHover.withAlpha (down ? 1.0f : 0.8f));
            g.fillEllipse (r);
        }

        drawIcon (g, icon, r.reduced (5.0f), on ? lit : (over ? theme.text : theme.textDim), 1.6f);
    }

private:
    Theme theme;
    Icon icon;
    juce::Colour lit;
    bool on = false;
};

//==============================================================================
struct RowData
{
    wm::WindowId id = wm::kNoWindow;
    juce::String name, manufacturer;
    wm::WorkspaceId workspace = 1;
    bool focused = false, bypassed = false, crashed = false, missing = false, instrument = false;
    float mix = 1.0f, gainDb = 0.0f;
    int latency = 0;
};

/** Column geometry shared by the column header and the rows. */
struct Columns
{
    juce::Rectangle<int> grip, index, name, ws, bypass, mix, gain, latency;
};

Columns computeColumns (juce::Rectangle<int> row)
{
    Columns c;
    auto r = row.reduced (8, 0);
    const auto narrow = r.getWidth() < 600;

    c.grip = r.removeFromLeft (22);
    c.index = r.removeFromLeft (26);
    r.removeFromLeft (4);

    if (! narrow)
    {
        c.latency = r.removeFromRight (66);
        r.removeFromRight (6);
    }

    const auto sliderW = narrow ? 100 : 128;
    c.gain = r.removeFromRight (sliderW);
    r.removeFromRight (8);
    c.mix = r.removeFromRight (sliderW);
    r.removeFromRight (8);
    c.bypass = r.removeFromRight (30);
    r.removeFromRight (4);
    c.ws = r.removeFromRight (34);
    r.removeFromRight (8);
    c.name = r;
    return c;
}

//==============================================================================
class ChainRow final : public juce::Component
{
public:
    ChainRow (const Theme& t, PanelBase& p)
        : theme (t),
          bypass (t, Icon::power, t.bypassed),
          mix (t, 0.0, 100.0, 100.0, 0.0, 5.0, [] (double v) { return juce::String (juce::roundToInt (v)) + "%"; }),
          gain (t, -24.0, 24.0, 0.0, 0.0, 0.5, [] (double v) { return formatGain (v); })
    {
        juce::ignoreUnused (p);
        addAndMakeVisible (bypass);
        addAndMakeVisible (mix);
        addAndMakeVisible (gain);
        setRepaintsOnMouseActivity (true);
    }

    std::function<void (ChainRow&, const juce::MouseEvent&)> onGripDown, onGripDrag, onGripUp;
    std::function<void (ChainRow&)> onNameClicked, onSelected;

    void setData (const RowData& d, int index, bool isSelected, bool routingByWorkspace)
    {
        const auto changed = d.id != data.id || d.name != data.name || d.manufacturer != data.manufacturer
                              || d.workspace != data.workspace || d.focused != data.focused
                              || d.bypassed != data.bypassed || d.crashed != data.crashed || d.missing != data.missing
                              || d.latency != data.latency || index != rowIndex || isSelected != selected
                              || routingByWorkspace != byWorkspace;

        data = d;
        rowIndex = index;
        selected = isSelected;
        byWorkspace = routingByWorkspace;

        bypass.setOn (d.bypassed);
        mix.setValue ((double) d.mix * 100.0);
        gain.setValue ((double) d.gainDb);

        const auto controls = ! d.missing;
        bypass.setVisible (controls);
        mix.setVisible (controls);
        gain.setVisible (controls);
        mix.setEnabled (! d.crashed);
        gain.setEnabled (! d.crashed);

        if (changed)
            repaint();
    }

    const RowData& getData() const noexcept     { return data; }
    bool isEditing() const noexcept             { return mix.isDragging() || gain.isDragging(); }

    void setLifted (bool shouldBeLifted)
    {
        if (lifted != shouldBeLifted)
        {
            lifted = shouldBeLifted;
            repaint();
        }
    }

    IconToggle bypass;
    MiniSlider mix, gain;

    void resized() override
    {
        const auto c = computeColumns (getLocalBounds());
        bypass.setBounds (c.bypass);
        mix.setBounds (c.mix.withSizeKeepingCentre (c.mix.getWidth(), 24));
        gain.setBounds (c.gain.withSizeKeepingCentre (c.gain.getWidth(), 24));
    }

    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat().reduced (1.0f, 2.0f);
        const auto c = computeColumns (getLocalBounds());

        if (lifted)
        {
            drawSoftShadow (g, b, 7.0f, 10, 2, juce::Colours::black.withAlpha (0.6f));
            g.setColour (theme.surface);
            g.fillRoundedRectangle (b, 7.0f);
            g.setColour (theme.accent.withAlpha (0.7f));
            g.drawRoundedRectangle (b.reduced (0.5f), 7.0f, 1.0f);
        }
        else if (selected)
        {
            g.setColour (theme.accent.withAlpha (0.09f));
            g.fillRoundedRectangle (b, 7.0f);
            g.setColour (theme.accent);
            g.fillRoundedRectangle ({ b.getX() + 1.0f, b.getY() + 9.0f, 3.0f, b.getHeight() - 18.0f }, 1.5f);
        }
        else if (isMouseOver (true))
        {
            g.setColour (theme.surfaceHover.withAlpha (0.35f));
            g.fillRoundedRectangle (b, 7.0f);
        }

        // grip
        const auto overGrip = isMouseOver() && c.grip.contains (getMouseXYRelative());
        drawIcon (g, Icon::grip, c.grip.toFloat().withSizeKeepingCentre (14.0f, 14.0f),
                  lifted || overGrip ? theme.text : theme.textFaint, 1.6f);

        // index
        g.setFont (theme.font (12.0f));
        g.setColour (theme.textFaint);
        g.drawText (juce::String (rowIndex + 1).paddedLeft ('0', 2), c.index, juce::Justification::centredLeft, false);

        // status dot + name + manufacturer
        auto nameArea = c.name.toFloat();
        const auto dotColour = data.missing || data.crashed ? theme.error
                             : data.bypassed               ? theme.bypassed
                             : data.focused                ? theme.accent
                                                           : theme.textFaint;
        g.setColour (dotColour);
        g.fillEllipse (nameArea.getX(), nameArea.getCentreY() - 3.0f, 6.0f, 6.0f);
        nameArea.removeFromLeft (14.0f);

        juce::String tag;
        juce::Colour tagColour;

        if (data.missing)       { tag = "not installed"; tagColour = theme.error; }
        else if (data.crashed)  { tag = "crashed";       tagColour = theme.error; }
        else if (data.bypassed) { tag = "bypassed";      tagColour = theme.bypassed; }

        if (tag.isNotEmpty() && nameArea.getWidth() > 160.0f)
        {
            const auto tagFont = theme.font (10.5f);
            const auto tw = textWidth (tagFont, tag) + 14.0f;
            const auto tagR = nameArea.removeFromRight (tw).withSizeKeepingCentre (tw, 18.0f);
            g.setColour (tagColour.withAlpha (0.14f));
            g.fillRoundedRectangle (tagR, 9.0f);
            g.setColour (tagColour);
            g.setFont (tagFont);
            g.drawText (tag, tagR, juce::Justification::centred, false);
            nameArea.removeFromRight (6.0f);
        }

        const auto nameFont = theme.font (13.5f, data.focused);
        const auto hoverName = isMouseOver() && nameHitArea().contains (getMouseXYRelative().toFloat());
        auto nameColour = data.focused ? theme.accent : theme.text;

        if (data.bypassed || data.missing)
            nameColour = theme.textDim;

        if (hoverName)
            nameColour = nameColour.brighter (0.25f);

        const auto shownName = ellipsize (nameFont, data.name, nameArea.getWidth());
        const auto nameW = textWidth (nameFont, shownName);
        g.setFont (nameFont);
        g.setColour (nameColour);
        g.drawText (shownName, nameArea, juce::Justification::centredLeft, false);

        if (data.bypassed)
        {
            g.setColour (nameColour.withAlpha (0.8f));
            g.fillRect (juce::Rectangle<float> (nameArea.getX(), nameArea.getCentreY() - 0.5f, nameW, 1.0f));
        }

        if (hoverName)
        {
            g.setColour (nameColour.withAlpha (0.5f));
            g.fillRect (juce::Rectangle<float> (nameArea.getX(), nameArea.getCentreY() + 8.0f, nameW, 1.0f));
        }

        nameArea.removeFromLeft (nameW + 9.0f);

        if (data.manufacturer.isNotEmpty() && nameArea.getWidth() > 30.0f)
        {
            const auto manuFont = theme.font (11.5f);
            g.setFont (manuFont);
            g.setColour (theme.textFaint);
            g.drawText (ellipsize (manuFont, data.manufacturer, nameArea.getWidth()), nameArea,
                        juce::Justification::centredLeft, false);
        }

        // workspace badge
        {
            const auto label = data.workspace == wm::kSpecialWorkspace ? juce::String ("S") : juce::String (data.workspace);
            const auto badge = c.ws.toFloat().withSizeKeepingCentre (26.0f, 18.0f);
            g.setColour (byWorkspace ? theme.accent.withAlpha (0.14f) : theme.surfaceHover.withAlpha (0.6f));
            g.fillRoundedRectangle (badge, 9.0f);
            g.setColour (byWorkspace ? theme.accent : theme.textDim);
            g.setFont (theme.font (11.0f, byWorkspace));
            g.drawText (label, badge, juce::Justification::centred, false);
        }

        // latency
        if (! c.latency.isEmpty())
        {
            g.setFont (theme.font (11.5f));
            g.setColour (data.latency > 0 ? theme.textDim : theme.textFaint);
            g.drawText (latencyText, c.latency, juce::Justification::centredRight, false);
        }
    }

    void setLatencyText (const juce::String& t)
    {
        if (latencyText != t)
        {
            latencyText = t;
            repaint();
        }
    }

    juce::Rectangle<float> nameHitArea() const
    {
        const auto c = computeColumns (getLocalBounds());
        const auto nameFont = theme.font (13.5f, data.focused);
        auto r = c.name.toFloat().withTrimmedLeft (14.0f);
        return r.withWidth (juce::jmin (r.getWidth(), textWidth (nameFont, data.name)))
                .withSizeKeepingCentre (juce::jmin (r.getWidth(), textWidth (nameFont, data.name)), 22.0f);
    }

    bool isOnGrip (juce::Point<int> p) const
    {
        return computeColumns (getLocalBounds()).grip.expanded (4, 0).contains (p);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto onGrip = isOnGrip (e.getPosition());
        const auto onName = nameHitArea().contains (e.position) && ! data.missing;
        setMouseCursor (onGrip ? juce::MouseCursor::DraggingHandCursor
                               : (onName ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor));
        repaint();
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        gripDrag = isOnGrip (e.getPosition());

        if (onSelected)
            onSelected (*this);

        if (gripDrag && onGripDown)
            onGripDown (*this, e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (gripDrag && onGripDrag)
            onGripDrag (*this, e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (gripDrag)
        {
            gripDrag = false;

            if (onGripUp)
                onGripUp (*this, e);

            return;
        }

        if (! e.mouseWasDraggedSinceMouseDown() && nameHitArea().contains (e.position) && ! data.missing && onNameClicked)
            onNameClicked (*this);
    }

private:
    Theme theme;
    RowData data;
    int rowIndex = 0;
    bool selected = false, byWorkspace = false, lifted = false, gripDrag = false;
    juce::String latencyText;
};

//==============================================================================
/** Scrollable content: chain rows, then the macros section. */
class RackContent final : public juce::Component
{
public:
    RackContent (const Theme& t, PanelBase& p) : theme (t), panel (p),
        learnButton (t, "Learn", Icon::learn, true),
        addButton (t, "Add plugin", Icon::plus, true)
    {
        addChildComponent (learnButton);
        addChildComponent (addButton);
    }

    std::function<void (const juce::String&, const juce::String&)> runDispatcher;
    std::function<void()> onOpenLauncher;

    FlatButton learnButton, addButton;

    struct MacroData
    {
        int macro = 0;                  // 0-based
        juce::String plugin, parameter;
        float value = 0.0f;
    };

    //== model updates ==========================================================================================
    void update (const std::vector<RowData>& data, double sampleRate, bool routingByWorkspace,
                 const std::vector<MacroData>& newMacros, bool macrosAvailable, bool learning, int learnTarget)
    {
        if (dragRow == nullptr)
        {
            std::vector<wm::WindowId> ids;

            for (auto& d : data)
                ids.push_back (d.id);

            if (ids != rowIds())
                rebuildRows (ids);

            for (size_t i = 0; i < rows.size() && i < data.size(); ++i)
            {
                if (rows[i]->isEditing())
                    continue;

                rows[i]->setData (data[i], (int) i, data[i].id == selectedId, routingByWorkspace);
                rows[i]->setLatencyText (formatLatency (data[i].latency, sampleRate));
            }
        }

        const auto macrosChanged = newMacros.size() != macros.size() || learning != isLearning
                                    || learnTarget != currentLearnTarget || macrosAvailable != hasMacros;

        bool valuesChanged = macrosChanged;

        if (! macrosChanged)
            for (size_t i = 0; i < macros.size(); ++i)
                if (macros[i].macro != newMacros[i].macro || macros[i].plugin != newMacros[i].plugin
                     || macros[i].parameter != newMacros[i].parameter
                     || std::abs (macros[i].value - newMacros[i].value) > 0.002f)
                    valuesChanged = true;

        macros = newMacros;
        hasMacros = macrosAvailable;
        byWorkspace = routingByWorkspace;
        isLearning = learning;
        currentLearnTarget = learnTarget;

        learnButton.setLabel (learning ? "Cancel learn" : "Learn");
        learnButton.setVisible (hasMacros);
        addButton.setVisible (rows.empty());

        if (macrosChanged)
            layout();
        else if (valuesChanged)
            repaint (macrosArea);
    }

    std::vector<wm::WindowId> rowIds() const
    {
        std::vector<wm::WindowId> ids;

        for (auto& r : rows)
            ids.push_back (r->getData().id);

        return ids;
    }

    int getNumRows() const noexcept         { return (int) rows.size(); }

    wm::WindowId getSelectedId() const noexcept     { return selectedId; }

    void setSelectedId (wm::WindowId id)
    {
        selectedId = id;

        for (auto& r : rows)
        {
            auto d = r->getData();
            const auto index = (int) (&r - rows.data());
            r->setData (d, index, d.id == selectedId, byWorkspace);
        }
    }

    /** Selected row index (or -1). */
    int getSelectedIndex() const
    {
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i]->getData().id == selectedId)
                return (int) i;

        return -1;
    }

    juce::Rectangle<int> getRowBounds (int index) const
    {
        return { 0, index * kRowH, getWidth(), kRowH };
    }

    //== layout =================================================================================================
    void layout()
    {
        const auto w = getWidth();
        int y = 0;

        if (rows.empty())
        {
            emptyArea = { 0, 0, w, 150 };
            const auto bw = addButton.getIdealWidth();
            addButton.setBounds (juce::Rectangle<int> (bw, 30).withCentre ({ w / 2, 118 }));
            y = emptyArea.getBottom();
        }
        else
        {
            emptyArea = {};

            for (size_t i = 0; i < rows.size(); ++i)
                if (rows[i].get() != dragRow)
                    rows[i]->setBounds (getRowBounds ((int) i));

            y = (int) rows.size() * kRowH;
        }

        y += 18;
        macrosArea = { 0, y, w, macrosHeight() };

        const auto bw = learnButton.getIdealWidth();
        learnButton.setBounds (juce::Rectangle<int> (w - 8 - bw, y + 4, bw, 26));

        setSize (w, macrosArea.getBottom() + 8);
        repaint();
    }

    int macrosHeight() const
    {
        // title row + hint + rows (or an empty line)
        return 34 + 22 + juce::jmax (1, (int) macros.size()) * kMacroRowH + 6;
    }

    void resized() override
    {
        if (getWidth() != lastWidth)
        {
            lastWidth = getWidth();
            layout();
        }
    }

    //== painting ===============================================================================================
    void paint (juce::Graphics& g) override
    {
        if (rows.empty() && ! emptyArea.isEmpty())
        {
            juce::String hint = "open the launcher to add a plugin";

            if (auto* b = sessionPtr != nullptr ? findBind (sessionPtr->getConfig(), "exec", "launcher") : nullptr)
                hint = comboText (b->mods, b->keyCode) + "  opens the launcher";

            drawEmptyState (g, theme, emptyArea.toFloat().withTrimmedBottom (44.0f), Icon::rack, "The rack is empty", hint);
        }

        paintMacros (g);
    }

    void paintMacros (juce::Graphics& g)
    {
        auto area = macrosArea.toFloat();

        // section separator + title
        g.setColour (theme.surfaceHover.withAlpha (0.8f));
        g.fillRect (juce::Rectangle<float> (area.getX() + 8.0f, area.getY() - 9.0f, area.getWidth() - 16.0f, 1.0f));

        auto titleRow = area.removeFromTop (34.0f).reduced (8.0f, 0.0f);
        drawIcon (g, Icon::learn, titleRow.removeFromLeft (16.0f).withSizeKeepingCentre (16.0f, 16.0f), theme.accent2, 1.6f);
        titleRow.removeFromLeft (10.0f);

        g.setFont (theme.font (13.5f, true));
        g.setColour (theme.text);
        g.drawText ("Macros", titleRow, juce::Justification::centredLeft, false);

        g.setFont (theme.font (11.5f));
        g.setColour (theme.textFaint);
        g.drawText (juce::String (macros.size()) + " / " + juce::String (engine::MacroBank::numMacros) + " mapped",
                    titleRow.withTrimmedLeft (70.0f), juce::Justification::centredLeft, false);

        auto hintRow = area.removeFromTop (22.0f).reduced (8.0f, 0.0f);
        juce::String hint;
        auto hintColour = theme.textFaint;

        if (! hasMacros)
        {
            hint = "Macros are not available here.";
        }
        else if (isLearning)
        {
            hint = utf8 ("Move any parameter on a plugin to map it to ")
                     + (currentLearnTarget >= 0 ? "Macro " + juce::String (currentLearnTarget + 1)
                                                : juce::String ("the next free macro"))
                     + utf8 ("\xe2\x80\xa6");
            hintColour = theme.accent;
        }
        else
        {
            hint = utf8 ("Learn maps the next parameter you touch; automate it in your DAW as \xe2\x80\x9cMacro N\xe2\x80\x9d.");
        }

        const auto hintFont = theme.font (11.5f);
        g.setFont (hintFont);
        g.setColour (hintColour);
        g.drawText (ellipsize (hintFont, hint, hintRow.getWidth()), hintRow, juce::Justification::centredLeft, false);

        if (macros.empty())
        {
            auto r = area.removeFromTop ((float) kMacroRowH).reduced (8.0f, 0.0f);
            g.setColour (theme.textFaint.withAlpha (0.8f));
            g.setFont (theme.font (12.0f));
            g.drawText ("No macros mapped yet", r, juce::Justification::centredLeft, false);
            return;
        }

        const auto mouse = getMouseXYRelative();

        for (size_t i = 0; i < macros.size(); ++i)
        {
            const auto& m = macros[i];
            auto r = area.removeFromTop ((float) kMacroRowH).reduced (4.0f, 1.0f);

            if (r.contains (mouse.toFloat()))
            {
                g.setColour (theme.surfaceHover.withAlpha (0.35f));
                g.fillRoundedRectangle (r, 6.0f);
            }

            auto row = r.reduced (4.0f, 0.0f);

            // "M3" pill
            const auto label = "M" + juce::String (m.macro + 1);
            const auto pill = row.removeFromLeft (40.0f).withSizeKeepingCentre (36.0f, 18.0f);
            g.setColour (theme.accent2.withAlpha (0.12f));
            g.fillRoundedRectangle (pill, 9.0f);
            g.setColour (theme.accent2);
            g.setFont (theme.font (11.0f, true));
            g.drawText (label, pill, juce::Justification::centred, false);
            row.removeFromLeft (8.0f);

            // clear button (x) on the right, value bar left of it
            const auto clear = clearButtonArea ((int) i);
            const auto overClear = clear.contains (mouse.toFloat());

            if (overClear)
            {
                g.setColour (theme.error.withAlpha (0.18f));
                g.fillEllipse (clear.withSizeKeepingCentre (22.0f, 22.0f));
            }

            drawIcon (g, Icon::close, clear.withSizeKeepingCentre (12.0f, 12.0f), overClear ? theme.error : theme.textFaint, 1.6f);
            row.setRight (clear.getX() - 8.0f);

            const auto bar = row.removeFromRight (64.0f).withSizeKeepingCentre (64.0f, 4.0f);
            g.setColour (theme.surfaceHover);
            g.fillRoundedRectangle (bar, 2.0f);
            g.setColour (theme.accent2.withAlpha (0.8f));
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, m.value)), 2.0f);
            row.removeFromRight (12.0f);

            const auto pluginFont = theme.font (12.0f);
            const auto paramFont = theme.font (12.5f);
            const auto pluginW = juce::jmin (row.getWidth() * 0.45f, textWidth (pluginFont, m.plugin) + 2.0f);

            g.setFont (pluginFont);
            g.setColour (theme.textDim);
            g.drawText (ellipsize (pluginFont, m.plugin, pluginW), row.removeFromLeft (pluginW),
                        juce::Justification::centredLeft, false);

            g.setColour (theme.textFaint);
            g.drawText (utf8 ("\xe2\x80\xba"), row.removeFromLeft (18.0f), juce::Justification::centred, false);

            g.setFont (paramFont);
            g.setColour (theme.text);
            g.drawText (ellipsize (paramFont, m.parameter, row.getWidth()), row, juce::Justification::centredLeft, false);
        }
    }

    juce::Rectangle<float> clearButtonArea (int macroRow) const
    {
        const auto y = (float) macrosArea.getY() + 34.0f + 22.0f + (float) (macroRow * kMacroRowH);
        return { (float) getWidth() - 40.0f, y, 30.0f, (float) kMacroRowH };
    }

    void mouseMove (const juce::MouseEvent&) override       { repaint (macrosArea); }
    void mouseExit (const juce::MouseEvent&) override       { repaint (macrosArea); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;

        for (size_t i = 0; i < macros.size(); ++i)
        {
            if (clearButtonArea ((int) i).contains (e.position))
            {
                if (runDispatcher)
                    runDispatcher ("unmap", juce::String (macros[i].macro + 1));

                return;
            }
        }
    }

    //== drag to reorder ========================================================================================
    void beginDrag (ChainRow& row, const juce::MouseEvent& e)
    {
        dragRow = &row;
        dragStartIndex = indexOf (row);
        dragGrabOffset = e.getEventRelativeTo (&row).position.y;
        row.setLifted (true);
        row.toFront (false);
    }

    void dragTo (const juce::MouseEvent& e)
    {
        if (dragRow == nullptr)
            return;

        const auto y = e.getEventRelativeTo (this).position.y - dragGrabOffset;
        const auto maxY = (float) ((int) rows.size() - 1) * (float) kRowH;
        const auto clampedY = juce::jlimit (0.0f, juce::jmax (0.0f, maxY), y);

        dragRow->setTopLeftPosition (0, juce::roundToInt (clampedY));

        const auto insertAt = juce::jlimit (0, (int) rows.size() - 1, juce::roundToInt (clampedY / (float) kRowH));
        dragInsertIndex = insertAt;

        // the other rows make room
        int slot = 0;

        for (auto& r : rows)
        {
            if (r.get() == dragRow)
                continue;

            if (slot == insertAt)
                ++slot;

            r->setBounds (getRowBounds (slot));
            ++slot;
        }

        // auto-scroll when dragging near the viewport edges
        if (auto* vp = findParentComponentOfClass<juce::Viewport>())
            vp->autoScroll (e.getEventRelativeTo (vp).x, e.getEventRelativeTo (vp).y, 20, 8);
    }

    void endDrag()
    {
        if (dragRow == nullptr)
            return;

        auto* row = dragRow;
        dragRow = nullptr;
        row->setLifted (false);

        const auto from = dragStartIndex;
        const auto to = dragInsertIndex;

        if (from >= 0 && to >= 0 && from != to)
        {
            auto moved = std::move (rows[(size_t) from]);
            rows.erase (rows.begin() + from);
            rows.insert (rows.begin() + to, std::move (moved));

            juce::StringArray ids;

            for (auto& r : rows)
                ids.add (juce::String ((juce::int64) r->getData().id));

            if (runDispatcher)
                runDispatcher ("chainorder", ids.joinIntoString (","));
        }

        dragStartIndex = dragInsertIndex = -1;
        layout();
    }

    bool isDragging() const noexcept    { return dragRow != nullptr; }

    RackSession* sessionPtr = nullptr;
    std::function<void (ChainRow&)> onRowSelected;
    std::function<void (ChainRow&)> onRowNameClicked;

private:
    int indexOf (const ChainRow& row) const
    {
        for (size_t i = 0; i < rows.size(); ++i)
            if (rows[i].get() == &row)
                return (int) i;

        return -1;
    }

    void rebuildRows (const std::vector<wm::WindowId>& ids)
    {
        // keep existing row components (and their slider state) for ids that are still there
        std::vector<std::unique_ptr<ChainRow>> next;

        for (auto id : ids)
        {
            std::unique_ptr<ChainRow> row;

            for (auto& r : rows)
                if (r != nullptr && r->getData().id == id)
                    row = std::move (r);

            if (row == nullptr)
            {
                row = std::make_unique<ChainRow> (theme, panel);
                row->onGripDown = [this] (ChainRow& r, const juce::MouseEvent& e) { beginDrag (r, e); };
                row->onGripDrag = [this] (ChainRow&, const juce::MouseEvent& e) { dragTo (e); };
                row->onGripUp   = [this] (ChainRow&, const juce::MouseEvent&) { endDrag(); };
                row->onSelected = [this] (ChainRow& r) { if (onRowSelected) onRowSelected (r); };
                row->onNameClicked = [this] (ChainRow& r) { if (onRowNameClicked) onRowNameClicked (r); };

                auto* raw = row.get();
                row->bypass.onClick = [this, raw]
                {
                    if (runDispatcher)
                        runDispatcher ("bypass", "id:" + juce::String ((juce::int64) raw->getData().id));
                };
                row->mix.onChange = [this, raw] (double v)
                {
                    if (runDispatcher)
                        runDispatcher ("mix", juce::String (v, 1) + " id:" + juce::String ((juce::int64) raw->getData().id));
                };
                row->gain.onChange = [this, raw] (double v)
                {
                    if (runDispatcher)
                        runDispatcher ("gain", juce::String (v, 2) + " id:" + juce::String ((juce::int64) raw->getData().id));
                };

                addAndMakeVisible (*row);
            }

            next.push_back (std::move (row));
        }

        rows = std::move (next);    // rows left behind are destroyed here
        layout();
    }

    Theme theme;
    PanelBase& panel;
    std::vector<std::unique_ptr<ChainRow>> rows;
    std::vector<MacroData> macros;
    bool hasMacros = false, isLearning = false, byWorkspace = false;
    int currentLearnTarget = -1;
    wm::WindowId selectedId = wm::kNoWindow;
    juce::Rectangle<int> emptyArea, macrosArea;
    int lastWidth = -1;

    ChainRow* dragRow = nullptr;
    int dragStartIndex = -1, dragInsertIndex = -1;
    float dragGrabOffset = 0.0f;
};

//==============================================================================
/** Serial | Parallel | Workspaces | Wired segmented control. The segments are as wide as their labels need. */
class RoutingSelector final : public juce::Component
{
public:
    explicit RoutingSelector (const Theme& t) : theme (t)
    {
        setRepaintsOnMouseActivity (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    std::function<void (engine::Routing)> onSelect;

    int getIdealWidth() const
    {
        auto w = 0.0f;

        for (int i = 0; i < numSegments; ++i)
            w += contentWidth (i, true) + 26.0f;

        return juce::roundToInt (w);
    }

    void setRouting (engine::Routing r)
    {
        if (r != routing)
        {
            routing = r;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat().reduced (0.5f);
        const auto radius = b.getHeight() * 0.5f;

        g.setColour (theme.surfaceAlt);
        g.fillRoundedRectangle (b, radius);
        g.setColour (theme.surfaceHover);
        g.drawRoundedRectangle (b, radius, 1.0f);

        const auto mouse = getMouseXYRelative();
        const auto withIcons = getWidth() >= getIdealWidth() - numSegments * 14;

        for (int i = 0; i < numSegments; ++i)
        {
            const auto seg = segment (i);
            const auto active = (int) routing == i;
            const auto over = isMouseOver() && seg.contains (mouse.toFloat());

            if (active)
            {
                const auto pill = seg.reduced (3.0f);
                g.setColour (theme.accent.withAlpha (0.16f));
                g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
                g.setColour (theme.accent.withAlpha (0.6f));
                g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
            }
            else if (over)
            {
                const auto pill = seg.reduced (3.0f);
                g.setColour (theme.surfaceHover.withAlpha (0.7f));
                g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
            }

            static const Icon icons[] { Icon::serial, Icon::parallel, Icon::workspaces, Icon::wired };

            const auto font = theme.font (12.5f, active);
            auto x = juce::jmax (seg.getX() + 4.0f, seg.getCentreX() - contentWidth (i, withIcons) * 0.5f);
            const auto ink = active ? theme.accent : (over ? theme.text : theme.textDim);

            if (withIcons)
            {
                drawIcon (g, icons[i], { x, seg.getCentreY() - 8.0f, 16.0f, 16.0f }, ink, 1.6f);
                x += 23.0f;
            }

            g.setFont (font);
            g.setColour (ink);
            g.drawText (labels[i], juce::Rectangle<float> (x, seg.getY(), seg.getRight() - x, seg.getHeight()),
                        juce::Justification::centredLeft, false);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;

        for (int i = 0; i < numSegments; ++i)
            if (segment (i).contains (e.position) && onSelect)
                onSelect ((engine::Routing) i);
    }

private:
    juce::Rectangle<float> segment (int i) const
    {
        const auto b = getLocalBounds().toFloat();
        auto before = 0.0f, total = 0.0f;

        for (int k = 0; k < numSegments; ++k)
        {
            const auto w = contentWidth (k, true) + 26.0f;
            before += k < i ? w : 0.0f;
            total += w;
        }

        const auto scale = b.getWidth() / total;
        return { b.getX() + before * scale, b.getY(), (contentWidth (i, true) + 26.0f) * scale, b.getHeight() };
    }

    /** With the bold font of the active segment, so that the segments don't move when the mode changes. */
    float contentWidth (int i, bool withIcon) const
    {
        return textWidth (theme.font (12.5f, true), labels[i]) + (withIcon ? 23.0f : 0.0f);
    }

    static constexpr int numSegments = 4;
    static constexpr const char* labels[numSegments] { "Serial", "Parallel", "Workspaces", "Wired" };

    Theme theme;
    engine::Routing routing = engine::Routing::serial;
};

//==============================================================================
class RackPanel final : public PanelBase,
                        private RackSession::Listener,
                        private juce::Timer
{
public:
    RackPanel (RackSession& s, const Theme& t)
        : PanelBase (s, t), routingSelector (t), wiringButton (t, utf8 ("Wiring\xe2\x80\xa6"), Icon::wired), content (t, *this)
    {
        setWantsKeyboardFocus (true);

        addAndMakeVisible (routingSelector);
        routingSelector.onSelect = [this] (engine::Routing r) { run ("routing", engine::toString (r)); refresh(); };

        addAndMakeVisible (wiringButton);
        wiringButton.onClick = [this] { runAndClose ("exec", "wiring"); };

        content.sessionPtr = &session;
        content.runDispatcher = [this] (const juce::String& d, const juce::String& a) { run (d, a); refresh(); };
        content.onRowSelected = [this] (ChainRow& r) { content.setSelectedId (r.getData().id); grabKeyboardFocus(); };
        content.onRowNameClicked = [this] (ChainRow& r)
        {
            run ("focuswindow", "id:" + juce::String ((juce::int64) r.getData().id));
            refresh();
        };

        content.learnButton.onClick = [this]
        {
            const auto* bank = session.getMacroBank();
            run ("learn", bank != nullptr && bank->isLearning() ? "cancel" : "");
            refresh();
        };
        content.addButton.onClick = [this] { runAndClose ("exec", "launcher"); };

        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (10);
        addAndMakeVisible (viewport);

        session.addListener (this);
        refresh();
        startTimerHz (4);
    }

    ~RackPanel() override
    {
        session.removeListener (this);
    }

    juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> desktopArea) const override
    {
        const auto h = juce::jmax (360, juce::roundToInt ((float) desktopArea.getHeight() * 0.7f));
        return placeInArea (desktopArea, 760, h, 0.5f);
    }

    void panelOpened() override
    {
        grabKeyboardFocus();
        focusRetries = 3;
    }

    void resized() override
    {
        auto area = getContentArea();
        headerArea = area.removeFromTop (58);
        footerArea = area.removeFromBottom (34);

        auto routingRow = area.removeFromTop (46).reduced (18, 6);
        const auto buttonW = wiringButton.getIdealWidth();
        wiringButton.setBounds (routingRow.removeFromRight (buttonW).withSizeKeepingCentre (buttonW, 28));
        routingRow.removeFromRight (12);
        routingSelector.setBounds (routingRow.removeFromLeft (juce::jmin (routingSelector.getIdealWidth(), routingRow.getWidth())));
        routingInfoArea = area.removeFromTop (20).reduced (22, 0);

        columnHeaderArea = area.removeFromTop (24).reduced (12, 0);
        listArea = area.reduced (12, 2);

        viewport.setBounds (listArea);
        content.setSize (viewport.getMaximumVisibleWidth() - 2, content.getHeight());
        content.layout();
    }

    void paint (juce::Graphics& g) override
    {
        PanelBase::paint (g);

        auto& engine = session.getEngine();
        auto h = headerArea.reduced (20, 0).toFloat();

        drawIcon (g, Icon::rack, { h.getX(), h.getCentreY() - 11.0f, 22.0f, 22.0f }, theme.accent, 1.8f);

        g.setFont (theme.font (18.0f, true));
        g.setColour (theme.text);
        g.drawText ("Rack", juce::Rectangle<float> (h.getX() + 34.0f, h.getY() + 8.0f, 200.0f, 24.0f),
                    juce::Justification::centredLeft, false);

        const auto count = content.getNumRows();
        g.setFont (theme.font (11.5f));
        g.setColour (theme.textFaint);
        g.drawText (juce::String (count) + (count == 1 ? " plugin" : " plugins") + utf8 ("  \xc2\xb7  ")
                        + (session.isInstrumentVariant() ? "instrument" : "effect") + " rack",
                    juce::Rectangle<float> (h.getX() + 34.0f, h.getY() + 31.0f, 300.0f, 18.0f),
                    juce::Justification::centredLeft, false);

        // totals (right): latency + load pills
        auto right = h;
        const auto latency = session.getLatencySamples();
        const auto sr = engine.getSampleRate();
        auto latencyText = formatLatency (latency, sr);

        if (latency > 0 && sr > 0.0)
            latencyText << utf8 ("  \xc2\xb7  ") << latency << " smp";

        const auto load = juce::roundToInt (engine.getLoad() * 100.0f);
        drawStat (g, right, Icon::cpu, "cpu " + juce::String (load) + "%",
                  load >= 80 ? theme.error : (load >= 50 ? theme.warning : theme.textDim));
        right.removeFromRight (8.0f);
        drawStat (g, right, Icon::latency, latencyText, latency > 0 ? theme.text : theme.textDim);

        // routing description
        juce::String info;

        switch (engine.getRouting())
        {
            case engine::Routing::serial:     info = utf8 ("IN \xe2\x80\xba each plugin in order \xe2\x80\xba OUT"); break;
            case engine::Routing::parallel:   info = "every plugin gets the input; outputs summed"; break;
            case engine::Routing::workspaces: info = "one serial chain per workspace; chains summed"; break;
            case engine::Routing::wired:      info = "along your own wires; the order of this list doesn't change the sound"; break;
        }

        const auto infoFont = theme.font (11.5f);
        g.setFont (infoFont);
        g.setColour (theme.textFaint);
        g.drawText (ellipsize (infoFont, info, (float) routingInfoArea.getWidth()), routingInfoArea,
                    juce::Justification::centredLeft, false);

        // column header
        if (content.getNumRows() > 0)
        {
            const auto c = computeColumns (columnHeaderArea.withWidth (content.getWidth()));
            auto font = theme.font (10.5f, true);
            font.setExtraKerningFactor (0.1f);
            g.setFont (font);
            g.setColour (theme.textFaint);
            g.drawText ("#", c.index, juce::Justification::centredLeft, false);
            g.drawText ("PLUGIN", c.name.withTrimmedLeft (14), juce::Justification::centredLeft, false);
            g.drawText ("WS", c.ws, juce::Justification::centred, false);
            g.drawText ("MIX", c.mix.withTrimmedLeft (6), juce::Justification::centredLeft, false);
            g.drawText ("GAIN", c.gain.withTrimmedLeft (6), juce::Justification::centredLeft, false);

            if (! c.latency.isEmpty())
                g.drawText ("LATENCY", c.latency, juce::Justification::centredRight, false);
        }

        // separators
        g.setColour (theme.surfaceHover);
        g.fillRect (juce::Rectangle<int> (headerArea.getX(), headerArea.getBottom() - 1, headerArea.getWidth(), 1));
        g.fillRect (juce::Rectangle<int> (footerArea.getX(), footerArea.getY(), footerArea.getWidth(), 1));

        drawKeyHints (g, theme, footerArea.reduced (18, 0).toFloat(),
                      { { "Up/Down", "select" }, { "Space", "bypass" }, { "Enter", "focus" },
                        { "Ctrl+Up/Down", "move" }, { "Tab", "routing" }, { "L", "learn" }, { "Esc", "close" }, { "W", "wiring" } });
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        const auto code = key.getKeyCode();
        const auto mods = key.getModifiers();
        const auto ids = content.rowIds();
        const auto index = content.getSelectedIndex();
        const auto selectedId = index >= 0 ? ids[(size_t) index] : wm::kNoWindow;
        const auto idArg = "id:" + juce::String ((juce::int64) selectedId);

        if (code == juce::KeyPress::escapeKey)
        {
            closePanel();
            return true;
        }

        if ((code == juce::KeyPress::upKey || code == juce::KeyPress::downKey) && ! ids.empty())
        {
            const auto delta = code == juce::KeyPress::upKey ? -1 : 1;

            if (mods.isCtrlDown() || mods.isAltDown())
            {
                if (selectedId != wm::kNoWindow)
                {
                    run ("chainmove", (delta < 0 ? "-1 " : "+1 ") + idArg);
                    refresh();
                }

                return true;
            }

            const auto next = index < 0 ? 0 : juce::jlimit (0, (int) ids.size() - 1, index + delta);
            content.setSelectedId (ids[(size_t) next]);
            viewport.setViewPosition (0, juce::jlimit (0, juce::jmax (0, content.getHeight() - viewport.getViewHeight()),
                                                       scrollToShow (next)));
            return true;
        }

        if (code == juce::KeyPress::spaceKey && selectedId != wm::kNoWindow)
        {
            run ("bypass", idArg);
            refresh();
            return true;
        }

        if (code == juce::KeyPress::returnKey && selectedId != wm::kNoWindow)
        {
            run ("focuswindow", idArg);
            refresh();
            return true;
        }

        if (code == juce::KeyPress::tabKey)
        {
            run ("routing", mods.isShiftDown() ? "prev" : "next");
            refresh();
            return true;
        }

        if (! mods.isAnyModifierKeyDown() && juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) code) == 'l')
        {
            content.learnButton.triggerClick();
            return true;
        }

        if (! mods.isAnyModifierKeyDown() && juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) code) == 'w')
        {
            runAndClose ("exec", "wiring");
            return true;
        }

        return false;
    }

private:
    int scrollToShow (int rowIndex) const
    {
        const auto r = content.getRowBounds (rowIndex);
        const auto top = viewport.getViewPositionY();
        const auto bottom = top + viewport.getViewHeight();

        if (r.getY() < top)            return r.getY();
        if (r.getBottom() > bottom)    return r.getBottom() - viewport.getViewHeight();
        return top;
    }

    void drawStat (juce::Graphics& g, juce::Rectangle<float>& area, Icon icon, const juce::String& text,
                   juce::Colour ink) const
    {
        const auto font = theme.font (12.0f);
        const auto w = textWidth (font, text) + 16.0f + 6.0f + 22.0f;
        const auto pill = area.removeFromRight (w).withSizeKeepingCentre (w, 26.0f);

        fillPill (g, pill, theme.surfaceAlt);
        g.setColour (theme.surfaceHover);
        g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);

        drawIcon (g, icon, { pill.getX() + 11.0f, pill.getCentreY() - 7.0f, 14.0f, 14.0f }, ink, 1.5f);
        g.setFont (font);
        g.setColour (ink);
        g.drawText (text, pill.withTrimmedLeft (31.0f), juce::Justification::centredLeft, false);
    }

    //== model ==================================================================================================
    void refresh()
    {
        auto& wmRef = session.getWindowManager();
        auto& engine = session.getEngine();
        const auto focused = wmRef.getFocusedWindow();

        std::vector<RowData> rows;

        auto addRow = [&] (wm::WindowId id)
        {
            RowData d;
            d.id = id;
            d.focused = id == focused;

            if (auto* w = wmRef.getWindow (id))
                d.workspace = w->workspace;

            if (auto* p = session.getPlugin (id))
            {
                const auto desc = p->getDescription();
                d.name = p->getName();
                d.manufacturer = desc.manufacturerName;
                d.instrument = desc.isInstrument;
                d.bypassed = p->isBypassed();
                d.crashed = p->hasCrashed();
                d.mix = p->getMix();
                d.gainDb = p->getGainDb();
                d.latency = p->getLatencySamples();
            }
            else
            {
                d.missing = session.isMissing (id);
                d.name = session.getWindowTitle (id);
                d.manufacturer = d.missing ? juce::String ("not installed") : juce::String();
            }

            if (d.name.isEmpty())
                d.name = "Window " + juce::String ((juce::int64) id);

            rows.push_back (std::move (d));
        };

        std::vector<wm::WindowId> listed;

        for (auto id : engine.getChainOrder())
        {
            addRow (id);
            listed.push_back (id);
        }

        // plugins that couldn't be restored keep their place in the project; list them after the live chain
        for (auto id : wmRef.getWindowIds())
            if (std::find (listed.begin(), listed.end(), id) == listed.end() && session.isMissing (id))
                addRow (id);

        std::vector<RackContent::MacroData> macros;
        auto* bank = session.getMacroBank();
        bool learning = false;
        int learnTarget = -1;

        if (bank != nullptr)
        {
            learning = bank->isLearning();
            learnTarget = bank->getLearnTarget();

            for (int m = 0; m < engine::MacroBank::numMacros; ++m)
            {
                const auto mapping = bank->getMapping (m);

                if (mapping.window == wm::kNoWindow)
                    continue;

                RackContent::MacroData md;
                md.macro = m;
                md.plugin = session.getWindowTitle (mapping.window);
                md.parameter = mapping.parameterName.isNotEmpty() ? mapping.parameterName
                                                                  : "Parameter " + juce::String (mapping.parameterIndex + 1);

                if (auto* param = bank->getParameter (m))
                    md.value = param->getValue();

                macros.push_back (std::move (md));
            }
        }

        const auto routing = engine.getRouting();
        routingSelector.setRouting (routing);

        // keep the selection valid (default: the focused plugin)
        auto sel = content.getSelectedId();
        const auto stillThere = std::any_of (rows.begin(), rows.end(), [sel] (const RowData& r) { return r.id == sel; });

        if (! stillThere)
            sel = focused;

        content.update (rows, engine.getSampleRate(), routing == engine::Routing::workspaces, macros, bank != nullptr,
                        learning, learnTarget);

        if (sel != content.getSelectedId())
            content.setSelectedId (sel);

        repaint (headerArea);
        repaint (routingInfoArea);
        repaint (columnHeaderArea);
    }

    void timerCallback() override
    {
        if (focusRetries > 0)
        {
            --focusRetries;

            if (isShowing() && ! hasKeyboardFocus (true))
                grabKeyboardFocus();
        }

        if (! content.isDragging())
            refresh();
    }

    // RackSession::Listener
    void chainChanged() override    { if (! content.isDragging()) refresh(); }
    void layoutChanged() override   { if (! content.isDragging()) refresh(); }
    void windowAboutToClose (wm::WindowId) override {}

    RoutingSelector routingSelector;
    FlatButton wiringButton;
    RackContent content;
    juce::Viewport viewport;

    juce::Rectangle<int> headerArea, footerArea, routingInfoArea, columnHeaderArea, listArea;
    int focusRetries = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackPanel)
};

} // namespace

std::unique_ptr<OverlayPanel> createRackPanel (RackSession& session, const Theme& theme)
{
    return std::make_unique<RackPanel> (session, theme);
}

} // namespace tr::ui
