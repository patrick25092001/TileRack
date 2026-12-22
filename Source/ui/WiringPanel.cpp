// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Overlays.h"
#include "OverlayCommon.h"
#include "WiringCanvas.h"
#include "WiringPanel.h"

namespace tr::ui
{

namespace
{

using namespace overlay;
using namespace wiring;

// Point and Rect are also names in tr::wm, and Windows headers may define a Rect: be explicit.
using Point = wiring::Point;
using Rect = wiring::Rect;

const char* const kViewKey = "wiring.view";     // in RackSession::getUiMemory: "project" or "rack"

//==============================================================================
/** Serial | Parallel | Workspaces | Wired; only icons (and the active label) when it is narrow. */
class ModeSelector final : public juce::Component
{
public:
    explicit ModeSelector (const Theme& t) : theme (t)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setRepaintsOnMouseActivity (true);
    }

    std::function<void (Routing)> onSelect;
    std::function<void (std::optional<Routing>)> onHover;

    void setRouting (Routing r)
    {
        if (r != routing)
        {
            routing = r;
            repaint();
        }
    }

    void setTheme (const Theme& t)      { theme = t; repaint(); }

    static constexpr int kFullWidth = 460, kIconWidth = 152;

    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat().reduced (0.5f);
        fillPill (g, b, theme.surfaceAlt);
        g.setColour (theme.surfaceHover);
        g.drawRoundedRectangle (b, b.getHeight() * 0.5f, 1.0f);

        for (int i = 0; i < kCount; ++i)
        {
            static const Icon icons[] { Icon::serial, Icon::parallel, Icon::workspaces, Icon::wired };

            const auto seg = segment (i);
            const auto active = (int) routing == i;
            const auto over = hovered == i;

            if (active || over)
            {
                const auto pill = seg.reduced (3.0f);
                fillPill (g, pill, active ? theme.accent.withAlpha (0.16f) : theme.surfaceHover.withAlpha (0.7f));

                if (active)
                {
                    g.setColour (theme.accent.withAlpha (0.6f));
                    g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
                }
            }

            const auto font = theme.font (12.5f, active);
            const auto label = juce::String (nameOf ((Routing) i));
            const auto full = 23.0f + textWidth (font, label);
            const auto showLabel = full + 14.0f <= seg.getWidth();
            const auto x = seg.getCentreX() - (showLabel ? full : 16.0f) * 0.5f;
            const auto ink = active ? theme.accent : (over ? theme.text : theme.textDim);

            drawIcon (g, icons[i], { x, seg.getCentreY() - 8.0f, 16.0f, 16.0f }, ink, 1.6f);

            if (showLabel)
            {
                g.setFont (font);
                g.setColour (ink);
                g.drawText (label, seg.withLeft (x + 23.0f), juce::Justification::centredLeft, false);
            }
        }
    }

    void mouseMove (const juce::MouseEvent& e) override     { setHovered (indexAt (e.position)); }
    void mouseExit (const juce::MouseEvent&) override       { setHovered (-1); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (const auto i = indexAt (e.position); i >= 0 && onSelect)
            onSelect ((Routing) i);
    }

private:
    static constexpr int kCount = 4;

    Rect segment (int i) const
    {
        const auto w = (float) getWidth() / (float) kCount;
        return { w * (float) i, 0.0f, w, (float) getHeight() };
    }

    int indexAt (Point p) const
    {
        for (int i = 0; i < kCount; ++i)
            if (segment (i).contains (p))
                return i;

        return -1;
    }

    void setHovered (int i)
    {
        if (i == hovered)
            return;

        hovered = i;
        repaint();

        if (onHover)
            onHover (i >= 0 ? std::optional ((Routing) i) : std::nullopt);
    }

    Theme theme;
    Routing routing = Routing::serial;
    int hovered = -1;
};

//==============================================================================
/** This rack | All tracks */
class ViewSwitch final : public juce::Component
{
public:
    explicit ViewSwitch (const Theme& t) : theme (t)
    {
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
        setRepaintsOnMouseActivity (true);
    }

    static constexpr int kWidth = 212, kNarrowWidth = 172;

    std::function<void (bool allTracks)> onSelect;
    std::function<void (juce::String)> onHover;

    void setAllTracks (bool shouldShowAll)
    {
        if (allTracks != shouldShowAll)
        {
            allTracks = shouldShowAll;
            repaint();
        }
    }

    void setTheme (const Theme& t)      { theme = t; repaint(); }

    void paint (juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat().reduced (0.5f);
        fillPill (g, b, theme.surfaceAlt);
        g.setColour (theme.surfaceHover);
        g.drawRoundedRectangle (b, b.getHeight() * 0.5f, 1.0f);

        for (const auto all : { false, true })
        {
            const auto seg = getLocalBounds().toFloat().withWidth ((float) getWidth() * 0.5f).translated (all ? (float) getWidth() * 0.5f : 0.0f, 0.0f);
            const auto active = all == allTracks;
            const auto over = isMouseOver() && seg.contains (getMouseXYRelative().toFloat());
            const auto pill = seg.reduced (3.0f);

            if (active || over)
                fillPill (g, pill, active ? theme.accent.withAlpha (0.16f) : theme.surfaceHover.withAlpha (0.7f));

            if (active)
            {
                g.setColour (theme.accent.withAlpha (0.6f));
                g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
            }

            g.setFont (theme.font (getWidth() < kWidth ? 11.0f : 12.5f, active));
            g.setColour (active ? theme.accent : (over ? theme.text : theme.textDim));
            g.drawText (all ? "All tracks" : "This rack", seg, juce::Justification::centred, false);
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        repaint();

        if (onHover)
            onHover (isAllAt (e) ? "Every track with a TileRack, and the wires between them (T)" : "Only the rack this window belongs to (T)");
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (onHover)
            onHover ({});
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (getLocalBounds().toFloat().contains (e.position) && onSelect)
            onSelect (isAllAt (e));
    }

private:
    bool isAllAt (const juce::MouseEvent& e) const      { return e.position.x >= (float) getWidth() * 0.5f; }

    Theme theme;
    bool allTracks = false;
};

//==============================================================================
class WiringPanel final : public PanelBase,
                          public WiringPanelProbe,
                          private RackSession::Listener,
                          private juce::Timer
{
public:
    WiringPanel (RackSession& s, const Theme& t, bool allTracks)
        : PanelBase (s, t), views (t), modes (t), canvas (s, t, allTracks)
    {
        setWantsKeyboardFocus (true);

        views.onSelect = [this] (bool all) { canvas.setAllTracks (all); };
        views.onHover = [this] (const juce::String& text) { setHint (text); };
        addAndMakeVisible (views);

        modes.onSelect = [this] (Routing r) { canvas.setRouting (kThisRack, r); };
        modes.onHover = [this] (std::optional<Routing> r) { setHint (r.has_value() ? describeMode (*r) : juce::String()); };
        addAndMakeVisible (modes);

        canvas.run = [this] (const juce::String& d, const juce::String& a) { run (d, a); };
        canvas.runAndClose = [this] (const juce::String& d, const juce::String& a) { runAndClose (d, a); };
        canvas.onStatusChanged = [this] { statusChanged(); };
        canvas.onViewChosen = [this] { viewChosen(); };
        addAndMakeVisible (canvas);

        createButtons();
        session.addListener (this);
        session.setLinkFastPolling (true);
        rememberView();
        canvas.refresh();
        startTimerHz (4);
    }

    ~WiringPanel() override
    {
        session.removeListener (this);
        session.setLinkFastPolling (false);     // (a panel that replaces this one asks for it again)
    }

    //== OverlayPanel ===========================================================================================
    juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> desktopArea) const override
    {
        return placeInArea (desktopArea, juce::roundToInt ((float) desktopArea.getWidth() * 0.92f),
                            juce::roundToInt ((float) desktopArea.getHeight() * 0.92f), 0.5f);
    }

    void panelOpened() override
    {
        grabKeyboardFocus();
        focusRetries = 3;
    }

    bool wantsEscapeKey() const override    { return canvas.isDragging() || canvas.isMenuOpen() || canvas.getRenameEditor() != nullptr; }

    //== WiringPanelProbe =======================================================================================
    juce::Component& getCanvas() override                                   { return canvas; }
    std::optional<Point> getPortCentre (PortRef p) const override           { return canvas.getPortCentre ({ canvas.getScene().toSpot (p.node), p.port }); }
    std::optional<Rect> getNodeBounds (NodeRef node) const override         { return canvas.getNodeBounds (canvas.getScene().toSpot (node)); }
    std::optional<Point> getWireMidpoint (const Wire& wire) const override  { return canvas.getWireMidpoint (canvas.getScene().toRackWire (wire)); }
    float getZoom() const override                                          { return canvas.getZoom(); }
    juce::String getStatusText() const override                             { return getStatus().text; }
    bool isDragging() const override                                        { return canvas.isDragging(); }

    std::optional<NodeRef> getSelectedNode() const override
    {
        const auto spot = canvas.getSelectedNode();
        return spot.has_value() ? std::optional (canvas.getScene().toCanonical (*spot)) : std::nullopt;
    }

    std::optional<Wire> getSelectedWire() const override
    {
        const auto wire = canvas.getSelectedWire();
        return wire.has_value() ? std::optional (canvas.getScene().toCanonical (*wire)) : std::nullopt;
    }

    bool showsAllTracks() const override                                    { return canvas.showsAllTracks(); }
    void setAllTracks (bool all) override                                   { canvas.setAllTracks (all); }

    std::vector<link::InstanceId> getLaneOrder() const override
    {
        std::vector<link::InstanceId> order;

        for (auto& lane : canvas.getScene().getLanes())
            order.push_back (canvas.getScene().idOf (lane.key));

        return order;
    }

    std::optional<Rect> getLaneTitle (link::InstanceId rack) const override { return canvas.getLaneTitle (canvas.getScene().keyOf (rack)); }

    std::optional<Rect> getLaneButton (link::InstanceId rack, LaneButton button) const override
    {
        return canvas.getLaneButton (canvas.getScene().keyOf (rack), button == LaneButton::toggle ? Hit::Kind::laneToggle
                                                                   : button == LaneButton::add    ? Hit::Kind::laneAdd : Hit::Kind::laneMenu);
    }

    juce::TextEditor* getRenameEditor() const override                      { return canvas.getRenameEditor(); }

    juce::StringArray getMenuAt (Point p) override
    {
        juce::StringArray texts;

        for (auto& [text, entry] : flatten (canvas.getMenuEntries (p)))
            texts.add (text);

        return texts;
    }

    bool chooseFromMenuAt (Point p, const juce::String& chosen) override
    {
        for (auto& [text, entry] : flatten (canvas.getMenuEntries (p)))
        {
            if (text == chosen && entry.enabled && entry.action)
            {
                entry.action();
                return true;
            }
        }

        return false;
    }

    //== juce::Component ========================================================================================
    void resized() override
    {
        auto area = getContentArea();
        compact = area.getHeight() < 470;

        footerArea = area.removeFromBottom (compact ? 28 : 34);
        statusArea = area.removeFromBottom (28);
        headerArea = area.removeFromTop (compact ? 46 : 58);
        modeArea = compact || canvas.showsAllTracks() ? juce::Rectangle<int>() : area.removeFromTop (46);

        layoutHeader();
        canvas.setBounds (area);

        const auto emptyHint = canvas.getEmptyHintArea().translated ((float) canvas.getX(), (float) canvas.getY());
        const auto addWidth = emptyAddButton->getIdealWidth();
        emptyAddButton->setBounds (juce::Rectangle<int> (addWidth, 30).withCentre ({ juce::roundToInt (emptyHint.getCentreX()),
                                                                                    juce::roundToInt (emptyHint.getBottom()) + 24 }));
    }

    void paint (juce::Graphics& g) override
    {
        PanelBase::paint (g);
        paintHeader (g);
        paintStatus (g);

        g.setColour (theme.surfaceHover);
        g.fillRect (canvas.getBounds().expanded (0, 1).removeFromTop (1));
        g.fillRect (canvas.getBounds().expanded (0, 1).removeFromBottom (1));
        g.fillRect (footerArea.withHeight (1));

        if (footerArea.getWidth() < 820)
            drawKeyHints (g, theme, footerArea.reduced (18, 0).toFloat(),
                          { { "T", canvas.showsAllTracks() ? "this rack" : "all tracks" }, { "Del", "remove" }, { "Ctrl+Z", "undo" }, { "F", "fit" },
                            { "A", "arrange" }, { "Esc", "close" }, { "Tab", "select" }, { "B", "bypass" } });
        else
            drawKeyHints (g, theme, footerArea.reduced (18, 0).toFloat(),
                          { { "T", canvas.showsAllTracks() ? "this rack" : "all tracks" }, { "Del", "remove" }, { "Ctrl+Z", "undo" }, { "Tab", "select" },
                            { "B", "bypass" }, { "F", "fit" },
                            { "A", "arrange" }, { "Ctrl+Wheel", "zoom" }, { "Enter", "show plugin" }, { "Esc", "close" } });
    }

    void mouseEnter (const juce::MouseEvent& e) override    { showButtonHint (e.eventComponent); }

    void mouseExit (const juce::MouseEvent& e) override
    {
        if (e.eventComponent != this)
            setHint ({});
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        const auto code = key.getKeyCode();
        const auto mods = key.getModifiers();
        const auto letter = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) code);

        if (canvas.getRenameEditor() != nullptr && (code == juce::KeyPress::escapeKey || code == juce::KeyPress::returnKey))
        {
            canvas.endRename (code == juce::KeyPress::returnKey);
            return true;
        }

        if (code == juce::KeyPress::escapeKey)
        {
            if (! canvas.cancelGesture())
                closePanel();

            return true;
        }

        if (mods.isCtrlDown() && ! mods.isAltDown())
        {
            if (letter == 'z')      { mods.isShiftDown() ? canvas.redo() : canvas.undo(); return true; }
            if (letter == 'y')      { canvas.redo(); return true; }
            return false;
        }

        // No edits below a drag in progress.
        if (canvas.isDragging())
            return true;

        if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey)  { canvas.removeSelected(); return true; }
        if (code == juce::KeyPress::tabKey)     { canvas.selectNext (mods.isShiftDown() ? -1 : 1); return true; }
        if (code == juce::KeyPress::returnKey)  { canvas.showSelected(); return true; }

        if (! mods.isAnyModifierKeyDown())
        {
            if (letter == 't')  { canvas.setAllTracks (! canvas.showsAllTracks()); return true; }
            if (letter == 'f')  { canvas.fitView(); return true; }
            if (letter == 'a')  { canvas.arrange(); return true; }
            if (letter == 'b')  { canvas.bypassSelected(); return true; }
        }

        return false;
    }

private:
    using FlatEntries = std::vector<std::pair<juce::String, MenuEntry>>;

    static FlatEntries flatten (const std::vector<MenuEntry>& entries, const juce::String& prefix = {})
    {
        FlatEntries result;

        for (auto& entry : entries)
        {
            if (entry.text.isEmpty())
                continue;

            if (entry.children.empty())
            {
                result.push_back ({ prefix + entry.text, entry });
                continue;
            }

            for (auto& child : flatten (entry.children, prefix + entry.text + " > "))
                result.push_back (std::move (child));
        }

        return result;
    }

    //== header =================================================================================================
    struct HeaderButton
    {
        std::unique_ptr<FlatButton> button;
        juce::String label, hint;
    };

    void createButtons()
    {
        headerButtons.clear();

        const auto add = [this] (const char* label, Icon icon, const char* explanation, std::function<void()> onClick)
        {
            HeaderButton b { std::make_unique<FlatButton> (theme, label, icon), label, explanation };
            b.button->onClick = std::move (onClick);
            b.button->addMouseListener (this, false);
            addAndMakeVisible (*b.button);
            headerButtons.push_back (std::move (b));
        };

        if (! canvas.showsAllTracks())
            add ("Add plugin", Icon::plus, "Add a plugin from the launcher", [this] { runAndClose ("exec", "launcher"); });

        add ("Arrange", Icon::layoutDwindle, canvas.showsAllTracks() ? "Tidy up: place the nodes of all tracks automatically (A)"
                                                                     : "Tidy up: place all nodes automatically (A)", [this] { canvas.arrange(); });
        add ("Fit", Icon::maximize, "Show everything (F)", [this] { canvas.fitView(); });

        // Every lane has its own "add" and "reset".
        if (canvas.showsAllTracks())
            add ("Collapse", Icon::group, "Show all tracks as slim bars, or in full again", [this] { canvas.setAllCollapsed (! canvas.areAllCollapsed()); });
        else
            add ("Reset", Icon::serial, "Replace your wires by one chain in rack order", [this] { canvas.resetWiring (kThisRack); });

        emptyAddButton = std::make_unique<FlatButton> (theme, "Add plugin", Icon::plus, true);
        emptyAddButton->onClick = [this] { runAndClose ("exec", "launcher"); };
        addChildComponent (*emptyAddButton);
    }

    void showButtonHint (juce::Component* c)
    {
        for (auto& b : headerButtons)
            if (b.button.get() == c)
                setHint (b.hint);
    }

    void setHint (const juce::String& text)
    {
        if (hint != text)
        {
            hint = text;
            repaint (statusArea);
        }
    }

    /** Fits the header's contents into whatever width there is: labels go first, then the latency. */
    void layoutHeader()
    {
        auto right = headerArea.reduced (compact ? 12 : 18, 0);
        const auto narrow = headerArea.getWidth() < 900;
        const auto switchWidth = narrow ? ViewSwitch::kNarrowWidth : ViewSwitch::kWidth;
        titleArea = right.removeFromLeft (compact ? 30 : 190);
        views.setBounds (right.removeFromLeft (switchWidth).withSizeKeepingCentre (switchWidth, 32));
        right.removeFromLeft (compact ? 6 : 10);
        modes.setVisible (! canvas.showsAllTracks());

        if (canvas.showsAllTracks())
            modes.setBounds ({});
        else if (compact)
            modes.setBounds (right.removeFromLeft (ModeSelector::kIconWidth).withSizeKeepingCentre (ModeSelector::kIconWidth, 32));
        else
            modes.setBounds (modeArea.reduced (18, 7).withWidth (juce::jmin (ModeSelector::kFullWidth, modeArea.getWidth() - 36)));

        constexpr int gap = 8, iconWidth = 34;
        const auto latencyWidth = 118;

        const auto widthWithLabels = [&] (int numLabels)
        {
            auto w = 0;

            for (size_t i = 0; i < headerButtons.size(); ++i)
            {
                auto& b = headerButtons[i];
                b.button->setLabel ((int) i < numLabels ? b.label : juce::String());
                w += gap + ((int) i < numLabels ? b.button->getIdealWidth() : iconWidth);
            }

            return w;
        };

        auto labels = (int) headerButtons.size();

        while (labels > 0 && widthWithLabels (labels) + latencyWidth + gap > right.getWidth())
            labels = labels == (int) headerButtons.size() && ! canvas.showsAllTracks() ? 1 : labels - 1;     // all, "Add plugin" only, none

        widthWithLabels (labels);

        for (size_t i = headerButtons.size(); i-- > 0;)
        {
            auto& b = *headerButtons[i].button;
            const auto w = (int) i < labels ? b.getIdealWidth() : iconWidth;
            b.setBounds (right.removeFromRight (w).withSizeKeepingCentre (w, 28));
            right.removeFromRight (gap);
        }

        latencyArea = right.getWidth() >= latencyWidth && ! canvas.showsAllTracks() ? right.removeFromRight (latencyWidth) : juce::Rectangle<int>();
    }

    static juce::String describeMode (Routing r)
    {
        switch (r)
        {
            case Routing::serial:     return "Serial: every plugin in rack order";
            case Routing::parallel:   return "Parallel: every plugin gets the input, the outputs are summed";
            case Routing::workspaces: return "Workspaces: one chain per workspace, the chains are summed";
            case Routing::wired:      return "Wired: your own wires. They are kept while you try the other modes";
        }

        return {};
    }

    juce::String describeRouting() const
    {
        if (canvas.getRouting() == Routing::wired)
            return "Your own wiring";

        return juce::String (nameOf (canvas.getRouting())) + " routing: pull a wire to make it your own";
    }

    void paintHeader (juce::Graphics& g)
    {
        const auto t = titleArea.toFloat();
        drawIcon (g, Icon::wired, { t.getX(), t.getCentreY() - 11.0f, 22.0f, 22.0f }, theme.accent, 1.8f);

        const auto text = t.withTrimmedLeft (compact ? 30.0f : 34.0f);
        g.setFont (theme.font (compact ? 15.0f : 18.0f, true));
        g.setColour (theme.text);

        // (The small layout only has room for the icon.)
        if (! compact)
        {
            g.drawText ("Wiring", text.withTrimmedTop (8.0f).withHeight (24.0f), juce::Justification::centredLeft, false);

            const auto counted = [] (int n, const char* what) { return juce::String (n) + " " + what + (n == 1 ? "" : "s"); };
            const auto plugins = counted (canvas.getNumPlugins(), "plugin");
            g.setFont (theme.font (11.5f));
            g.setColour (theme.textFaint);
            g.drawText (canvas.showsAllTracks() ? counted ((int) canvas.getScene().getLanes().size(), "track") + utf8 (" \xc2\xb7 ") + plugins
                                                : plugins + utf8 (" \xc2\xb7 ") + counted (canvas.getNumWires(), "wire"),
                        text.withTrimmedTop (31.0f).withHeight (18.0f), juce::Justification::centredLeft, false);

            if (! canvas.showsAllTracks())
            {
                const auto info = modeArea.toFloat().withLeft ((float) modes.getRight() + 16.0f).withTrimmedRight (18.0f);
                const auto infoFont = theme.font (12.0f);
                g.setFont (infoFont);
                g.setColour (canvas.getRouting() == Routing::wired ? theme.accent : theme.textDim);
                g.drawText (ellipsize (infoFont, describeRouting(), info.getWidth()), info, juce::Justification::centredLeft, false);
            }
        }

        if (! latencyArea.isEmpty())
        {
            const auto latency = canvas.getTotalLatency();
            const auto ink = latency > 0 ? theme.text : theme.textDim;
            const auto font = theme.font (12.0f);
            const auto latencyText = formatLatency (latency, session.getEngine().getSampleRate());
            const auto pill = latencyArea.toFloat().removeFromRight (textWidth (font, latencyText) + 44.0f)
                                         .withSizeKeepingCentre (textWidth (font, latencyText) + 44.0f, 26.0f);

            fillPill (g, pill, theme.surfaceAlt);
            g.setColour (theme.surfaceHover);
            g.drawRoundedRectangle (pill.reduced (0.5f), pill.getHeight() * 0.5f, 1.0f);
            drawIcon (g, Icon::latency, { pill.getX() + 11.0f, pill.getCentreY() - 7.0f, 14.0f, 14.0f }, ink, 1.5f);
            g.setFont (font);
            g.setColour (ink);
            g.drawText (latencyText, pill.withTrimmedLeft (31.0f), juce::Justification::centredLeft, false);
        }
    }

    //== status line ============================================================================================
    Status getStatus() const
    {
        auto status = canvas.getStatus();

        if (hint.isNotEmpty() && ! canvas.isDragging())
            return { hint, Status::Tone::normal };

        // The small layout has no room for this next to the modes.
        if (compact && ! canvas.showsAllTracks() && status.tone == Status::Tone::hint && canvas.getNumPlugins() > 0 && canvas.getRouting() != Routing::wired)
            return { describeRouting(), Status::Tone::hint };

        return status;
    }

    void paintStatus (juce::Graphics& g)
    {
        auto area = statusArea.toFloat().reduced (18.0f, 0.0f);

        // legend on the right, if there is room
        if (area.getWidth() > 860.0f)
        {
            const auto font = theme.font (11.0f);

            for (const auto type : { WireType::midi, WireType::sidechain, WireType::audio })
            {
                const auto text = juce::String (type == WireType::midi ? "MIDI" : engine::toString (type));
                auto cell = area.removeFromRight (textWidth (font, text) + 48.0f);
                const auto sample = cell.removeFromLeft (32.0f).withTrimmedRight (6.0f);
                const auto y = sample.getCentreY();

                if (type == WireType::audio)
                {
                    g.setGradientFill (juce::ColourGradient::horizontal (theme.accent, sample.getX(), theme.accent2, sample.getRight()));
                    g.fillRect (sample.withY (y - 1.25f).withHeight (2.5f));
                }
                else if (type == WireType::sidechain)
                {
                    g.setColour (theme.accent2);

                    for (int i = 0; i < 3; ++i)
                        g.fillRect (Rect (sample.getX() + (float) i * 10.0f, y - 1.0f, 6.5f, 2.0f));
                }
                else
                {
                    g.setColour (theme.textDim);
                    g.fillRect (sample.withY (y - 0.75f).withHeight (1.5f));
                }

                g.setFont (font);
                g.setColour (theme.textFaint);
                g.drawText (text, cell, juce::Justification::centredLeft, false);
            }

            area.removeFromRight (12.0f);
        }

        const auto status = getStatus();
        const auto font = theme.font (12.0f);
        auto ink = theme.textFaint;

        switch (status.tone)
        {
            case Status::Tone::hint:    break;
            case Status::Tone::normal:  ink = theme.textDim; break;
            case Status::Tone::good:    ink = theme.success; break;
            case Status::Tone::warning: ink = theme.warning; break;
            case Status::Tone::error:   ink = theme.error; break;
        }

        if (status.tone == Status::Tone::warning || status.tone == Status::Tone::error)
        {
            drawIcon (g, Icon::warning, area.removeFromLeft (14.0f).withSizeKeepingCentre (14.0f, 14.0f), ink, 1.5f);
            area.removeFromLeft (8.0f);
        }

        g.setFont (font);
        g.setColour (ink);
        g.drawText (ellipsize (font, status.text, area.getWidth()), area, juce::Justification::centredLeft, false);
    }

    void statusChanged()
    {
        views.setAllTracks (canvas.showsAllTracks());
        modes.setRouting (canvas.getRouting());
        emptyAddButton->setVisible (canvas.showsEmptyHint());

        // "Reset" is about the user's own wires.
        if (canvas.showsAllTracks())
            headerButtons.back().button->setButtonText (headerButtons.back().button->getButtonText().isEmpty() ? juce::String()
                                                          : canvas.areAllCollapsed() ? "Expand" : "Collapse");
        else
            headerButtons.back().button->setEnabled (canvas.getRouting() == Routing::wired);

        repaint (statusArea);
        repaint (headerArea);
        repaint (modeArea);
    }

    void rememberView()     { session.getUiMemory().set (kViewKey, canvas.showsAllTracks() ? "project" : "rack"); }

    void viewChosen()
    {
        rememberView();
        setHint ({});

        // The buttons are others, and this may come from one of their neighbours: nothing is deleted under the mouse.
        createButtons();
        resized();
        statusChanged();
        repaint();
    }

    //== updates ================================================================================================
    void timerCallback() override
    {
        if (focusRetries > 0)
        {
            --focusRetries;

            if (isShowing() && ! hasKeyboardFocus (true))
                grabKeyboardFocus();
        }

        session.setLinkFastPolling (true);
        canvas.expireFlash();
        canvas.refresh();       // e.g. the host's sidechain was switched on: nobody tells
    }

    // RackSession::Listener
    void chainChanged() override                                { canvas.refresh(); }
    void layoutChanged() override                               { canvas.refresh(); }
    void linkChanged() override                                 { canvas.refresh(); }
    void windowAdded (wm::WindowId) override                    { canvas.forgetHistory (kThisRack); }
    void windowAboutToClose (wm::WindowId id) override          { canvas.nodeClosing (NodeRef::plugin (id)); }

    void configChanged() override
    {
        theme = Theme::fromConfig (session.getConfig());
        canvas.setTheme (theme);
        modes.setTheme (theme);
        views.setTheme (theme);
        createButtons();
        resized();
        statusChanged();
        repaint();
    }

    ViewSwitch views;
    ModeSelector modes;
    WiringCanvas canvas;
    std::vector<HeaderButton> headerButtons;
    std::unique_ptr<FlatButton> emptyAddButton;
    juce::String hint;                      // what the button under the mouse does

    juce::Rectangle<int> headerArea, titleArea, modeArea, latencyArea, statusArea, footerArea;
    bool compact = false;                   // a small window: one header row
    int focusRetries = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WiringPanel)
};

} // namespace

std::unique_ptr<OverlayPanel> createWiringPanel (RackSession& session, const Theme& theme, const juce::String& view)
{
    const auto wanted = view.isNotEmpty() ? view.toLowerCase() : session.getUiMemory()[kViewKey].toString();
    return std::make_unique<WiringPanel> (session, theme, wanted == "project" || wanted == "all");
}

bool showWiringView (OverlayPanel& panel, const juce::String& view)
{
    auto* wiringPanel = dynamic_cast<WiringPanelProbe*> (&panel);
    const auto all = view.equalsIgnoreCase ("project") || view.equalsIgnoreCase ("all");

    if (wiringPanel == nullptr || wiringPanel->showsAllTracks() == all)
        return false;

    wiringPanel->setAllTracks (all);
    return true;
}

} // namespace tr::ui
