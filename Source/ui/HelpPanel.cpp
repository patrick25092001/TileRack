// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Overlays.h"
#include "OverlayCommon.h"
#include "../AppInfo.h"
#include "../cfg/KeyNames.h"
#include "../util/FuzzyMatch.h"

namespace tr::ui
{

namespace
{

using namespace overlay;

struct HelpRow
{
    juce::StringArray combo;
    juce::String description;
    juce::String searchText;            // dispatcher line + combo, for the filter
};

struct HelpGroup
{
    juce::String title;
    std::vector<HelpRow> rows;
};

enum class KeyClass { other, digit, arrow };

KeyClass classifyKey (int vk)
{
    if (vk >= '0' && vk <= '9')         return KeyClass::digit;
    if (vk >= 0x25 && vk <= 0x28)       return KeyClass::arrow;   // VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN
    return KeyClass::other;
}

int groupIndexFor (const juce::String& dispatcher)
{
    static const juce::StringArray launch  { "exec", "load", "loadfloat", "reload", "rescan", "notify", "togglebar",
                                             "closeoverlay" };
    static const juce::StringArray focus   { "movefocus", "cyclenext", "focuswindow", "focuscurrentorlast",
                                             "chainfocus" };
    static const juce::StringArray move    { "movewindow", "swapwindow", "resizeactive", "moveactive",
                                             "centerwindow" };
    static const juce::StringArray windows { "killactive", "closewindow", "reopenclosed", "togglefloating", "setfloating", "settiled",
                                             "fullscreen", "pseudo", "bringactivetotop", "togglegroup",
                                             "changegroupactive", "moveintogroup", "moveoutofgroup" };
    static const juce::StringArray spaces  { "workspace", "movetoworkspace", "movetoworkspacesilent",
                                             "togglespecialworkspace" };
    static const juce::StringArray layout  { "togglesplit", "swapsplit", "setlayout", "layoutmsg" };
    static const juce::StringArray rack    { "bypass", "mix", "gain", "routing", "wire", "unwire", "wiring", "chainmove",
                                             "chainorder", "learn", "unmap", "on", "rackname", "showplugin" };

    if (launch.contains (dispatcher))   return 0;
    if (focus.contains (dispatcher))    return 1;
    if (move.contains (dispatcher))     return 2;
    if (windows.contains (dispatcher))  return 3;
    if (spaces.contains (dispatcher))   return 4;
    if (layout.contains (dispatcher))   return 5;
    if (rack.contains (dispatcher))     return 6;
    return 7;
}

const char* const groupTitles[] { "Launch & panels", "Focus", "Move & resize", "Windows", "Workspaces", "Layout",
                                  "Rack", "Other", "Mouse" };
constexpr int kNumGroups = 9;
constexpr int kMouseGroup = 8;

juce::String familyDescription (const cfg::Bind& first, const juce::String& range)
{
    const auto& d = first.dispatcher;

    if (d == "workspace")               return "go to workspace " + range;
    if (d == "movetoworkspace")         return "move window to workspace " + range;
    if (d == "movetoworkspacesilent")   return "send window to workspace " + range;
    if (d == "movefocus")               return "move focus";
    if (d == "movewindow")              return "move window";
    if (d == "swapwindow")              return "swap window";
    if (d == "resizeactive")            return "resize window";
    if (d == "moveactive")              return "move floating window";
    if (d == "moveintogroup")           return "join a neighbour's group";
    if (d == "changegroupactive")       return "switch to tab " + range;
    return describeDispatcher (first.dispatcher, first.args) + utf8 (" \xe2\x80\xa6");
}

std::vector<HelpGroup> buildGroups (const cfg::Config& config)
{
    std::vector<HelpGroup> groups (kNumGroups);

    for (int i = 0; i < kNumGroups; ++i)
        groups[(size_t) i].title = groupTitles[i];

    const auto& binds = config.binds;

    for (size_t i = 0; i < binds.size();)
    {
        const auto& b = binds[i];

        if (b.dispatcher.isEmpty())
        {
            ++i;
            continue;
        }

        const auto isMouse = b.type == "bindm" || b.keyCode >= cfg::kKeyMouseLeft;

        if (isMouse)
        {
            HelpRow row;
            row.combo = comboParts (b.mods, b.keyCode);

            if (b.type == "bindm")
                row.description = b.dispatcher == "movewindow"   ? juce::String ("drag to move a window")
                                : b.dispatcher == "resizewindow" ? juce::String ("drag to resize a window")
                                                                 : "drag: " + b.dispatcher;
            else
                row.description = describeDispatcher (b.dispatcher, b.args);

            row.searchText = b.dispatcher + " " + b.args + " " + row.combo.joinIntoString (" ");
            groups[(size_t) kMouseGroup].rows.push_back (std::move (row));
            ++i;
            continue;
        }

        // Collapse runs like ALT+1..9 -> workspace 1..9 and ALT+arrows -> movefocus l/r/u/d into one row.
        const auto cls = classifyKey (b.keyCode);
        size_t end = i + 1;

        if (cls != KeyClass::other)
            while (end < binds.size() && binds[end].mods == b.mods && binds[end].dispatcher == b.dispatcher
                   && binds[end].type != "bindm" && classifyKey (binds[end].keyCode) == cls)
                ++end;

        HelpRow row;

        if (end - i >= 2)
        {
            juce::String range;

            if (cls == KeyClass::digit)
            {
                auto lo = binds[i].keyCode, hi = binds[i].keyCode;

                for (auto k = i; k < end; ++k)
                {
                    lo = juce::jmin (lo, binds[k].keyCode);
                    hi = juce::jmax (hi, binds[k].keyCode);
                }

                range = cfg::keyCodeToDisplayName (lo) + "-" + cfg::keyCodeToDisplayName (hi);
            }
            else
            {
                range = "arrows";
            }

            row.combo = comboParts (b.mods, 0);
            row.combo.add (range);
            row.description = familyDescription (b, range);

            for (auto k = i; k < end; ++k)
                row.searchText << binds[k].dispatcher << " " << binds[k].args << " ";
        }
        else
        {
            row.combo = comboParts (b.mods, b.keyCode);
            row.description = describeDispatcher (b.dispatcher, b.args);
            row.searchText = b.dispatcher + " " + b.args;
        }

        row.searchText << " " << row.combo.joinIntoString (" ") << " " << row.description;
        groups[(size_t) groupIndexFor (b.dispatcher)].rows.push_back (std::move (row));
        i = end;
    }

    return groups;
}

//==============================================================================
class HelpContent final : public juce::Component
{
public:
    explicit HelpContent (const Theme& t) : theme (t)
    {
        setInterceptsMouseClicks (false, false);
    }

    void setGroups (std::vector<HelpGroup> g)
    {
        groups = std::move (g);
        relayout();
    }

    bool isEmpty() const
    {
        for (auto& g : groups)
            if (! g.rows.empty())
                return false;

        return true;
    }

    /** Lays the groups out for the current width (1 or 2 masonry columns) and sets the height. */
    void relayout()
    {
        const auto w = (float) getWidth();
        const auto twoColumns = w >= 620.0f;
        const auto numCols = twoColumns ? 2 : 1;
        const auto gutter = 36.0f;
        colWidth = (w - gutter * (float) (numCols - 1)) / (float) numCols;

        placed.clear();
        std::vector<float> colHeights ((size_t) numCols, 0.0f);

        for (size_t gi = 0; gi < groups.size(); ++gi)
        {
            if (groups[gi].rows.empty())
                continue;

            const auto h = kGroupHeaderH + (float) groups[gi].rows.size() * kRowH + kGroupGap;
            const auto col = (size_t) std::distance (colHeights.begin(),
                                                     std::min_element (colHeights.begin(), colHeights.end()));

            placed.push_back ({ gi, col, (float) col * (colWidth + gutter), colHeights[col] });
            colHeights[col] += h;
        }

        // one description column per layout column (widest combo of every group in it), so the descriptions of
        // stacked groups line up instead of jumping between groups
        comboCols.assign ((size_t) numCols, 0.0f);

        for (auto& p : placed)
            for (auto& row : groups[p.group].rows)
                comboCols[p.col] = juce::jmax (comboCols[p.col], comboWidth (theme, row.combo, kCapH));

        for (auto& c : comboCols)
            c = juce::jlimit (90.0f, juce::jmax (90.0f, colWidth * 0.58f), c);

        const auto total = colHeights.empty() ? 0.0f : *std::max_element (colHeights.begin(), colHeights.end());
        setSize (getWidth(), juce::jmax (1, juce::roundToInt (total)));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto capH = kCapH;
        const auto descFont = theme.font (13.0f);

        for (auto& p : placed)
        {
            const auto& group = groups[p.group];
            auto y = p.y;

            // group title with a short accent tick
            g.setColour (p.group == (size_t) kMouseGroup ? theme.accent2 : theme.accent);
            g.fillRoundedRectangle ({ p.x, y + 10.0f, 3.0f, 12.0f }, 1.5f);

            auto titleFont = theme.font (11.0f, true);
            titleFont.setExtraKerningFactor (0.12f);
            g.setFont (titleFont);
            g.setColour (theme.textDim);
            g.drawText (group.title.toUpperCase(), juce::Rectangle<float> (p.x + 10.0f, y + 4.0f, colWidth, 24.0f),
                        juce::Justification::centredLeft, false);
            y += kGroupHeaderH;

            const auto comboCol = p.col < comboCols.size() ? comboCols[p.col] : 90.0f;

            for (size_t r = 0; r < group.rows.size(); ++r)
            {
                const auto& row = group.rows[r];
                const juce::Rectangle<float> rowR (p.x, y, colWidth, kRowH);

                if (r % 2 == 1)
                {
                    g.setColour (theme.surfaceHover.withAlpha (0.18f));
                    g.fillRoundedRectangle (rowR, 5.0f);
                }

                const auto used = drawCombo (g, theme, row.combo, { rowR.getX() + 8.0f, rowR.getCentreY() }, capH);
                const auto descX = rowR.getX() + 8.0f + juce::jmax (comboCol, used) + 16.0f;

                g.setFont (descFont);
                g.setColour (theme.text);
                g.drawText (ellipsize (descFont, row.description, rowR.getRight() - descX - 6.0f),
                            juce::Rectangle<float> (descX, rowR.getY(), rowR.getRight() - descX, rowR.getHeight()),
                            juce::Justification::centredLeft, false);

                y += kRowH;
            }
        }
    }

    void resized() override
    {
        if (getWidth() != lastWidth)
        {
            lastWidth = getWidth();
            relayout();
        }
    }

private:
    static constexpr float kGroupHeaderH = 32.0f;
    static constexpr float kRowH = 28.0f;
    static constexpr float kGroupGap = 16.0f;
    static constexpr float kCapH = 20.0f;

    struct Placed
    {
        size_t group;
        size_t col;
        float x, y;
    };

    Theme theme;
    std::vector<HelpGroup> groups;
    std::vector<Placed> placed;
    std::vector<float> comboCols;
    float colWidth = 0.0f;
    int lastWidth = -1;
};

//==============================================================================
/** The About view: product line, copyright and the legal notices (licence, no warranty, source, third parties). */
class AboutContent final : public juce::Component
{
public:
    explicit AboutContent (const Theme& t) : theme (t)
    {
        setInterceptsMouseClicks (false, false);
    }

    void relayout()
    {
        const auto width = juce::jmax (80.0f, (float) getWidth() - kIndent);
        bodies.clear();

        auto total = kHeroH;

        for (const auto& section : about::getLegalNotices())
        {
            juce::AttributedString s;
            s.setWordWrap (juce::AttributedString::byWord);
            s.setJustification (juce::Justification::topLeft);
            s.setLineSpacing (3.0f);
            s.append (section.text, theme.textFont (13.5f), theme.text);

            juce::TextLayout layout;
            layout.createLayout (s, width);
            total += kSectionHeaderH + layout.getHeight() + kSectionGap;
            bodies.push_back ({ section.title, std::move (layout) });
        }

        setSize (getWidth(), juce::jmax (1, juce::roundToInt (total)));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        const auto w = (float) getWidth();

        g.setFont (theme.font (22.0f, true));
        g.setColour (theme.text);
        g.drawText (about::getProductLine(), juce::Rectangle<float> (0.0f, 6.0f, w, 30.0f),
                    juce::Justification::centredLeft, false);

        g.setFont (theme.textFont (13.5f));
        g.setColour (theme.textDim);
        g.drawText (about::getCopyrightLine(), juce::Rectangle<float> (0.0f, 38.0f, w, 20.0f),
                    juce::Justification::centredLeft, false);

        auto y = kHeroH;

        for (size_t i = 0; i < bodies.size(); ++i)
        {
            g.setColour (i % 2 == 0 ? theme.accent : theme.accent2);
            g.fillRoundedRectangle ({ 0.0f, y + 10.0f, 3.0f, 12.0f }, 1.5f);

            auto titleFont = theme.font (11.0f, true);
            titleFont.setExtraKerningFactor (0.12f);
            g.setFont (titleFont);
            g.setColour (theme.textDim);
            g.drawText (bodies[i].title.toUpperCase(), juce::Rectangle<float> (10.0f, y + 4.0f, w - 10.0f, 24.0f),
                        juce::Justification::centredLeft, false);
            y += kSectionHeaderH;

            const auto h = bodies[i].layout.getHeight();
            bodies[i].layout.draw (g, { kIndent, y, w - kIndent, h });
            y += h + kSectionGap;
        }
    }

    void resized() override
    {
        if (getWidth() != lastWidth)
        {
            lastWidth = getWidth();
            relayout();
        }
    }

private:
    static constexpr float kHeroH = 76.0f;
    static constexpr float kSectionHeaderH = 32.0f;
    static constexpr float kSectionGap = 12.0f;
    static constexpr float kIndent = 10.0f;

    struct Body
    {
        juce::String title;
        juce::TextLayout layout;
    };

    Theme theme;
    std::vector<Body> bodies;
    int lastWidth = -1;
};

//==============================================================================
class HelpPanel final : public PanelBase,
                        private juce::Timer
{
public:
    HelpPanel (RackSession& s, const Theme& t, bool startWithAbout)
        : PanelBase (s, t),
          filterField (t, 13.0f, utf8 ("filter\xe2\x80\xa6")),
          content (t),
          aboutContent (t),
          editButton (t, "Edit config", Icon::gear),
          aboutButton (t, "About")
    {
        allGroups = buildGroups (session.getConfig());

        for (auto& g : allGroups)
            totalRows += (int) g.rows.size();

        addAndMakeVisible (filterField);
        filterField.onKey = [this] (const juce::KeyPress& k) { return handleKey (k); };
        filterField.onTextChange = [this] { applyFilter(); };

        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        viewport.setScrollBarThickness (10);
        addAndMakeVisible (viewport);

        addAndMakeVisible (editButton);
        editButton.onClick = [this] { runAndClose ("exec", "config"); };

        addAndMakeVisible (aboutButton);
        aboutButton.onClick = [this] { showAbout (! showingAbout); };

        // Keys reach the panel itself while the About view hides the filter field.
        setWantsKeyboardFocus (true);

        applyFilter();

        if (startWithAbout)
            showAbout (true);
    }

    bool keyPressed (const juce::KeyPress& key) override
    {
        return handleKey (key);
    }

    juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> desktopArea) const override
    {
        const auto w = juce::jmin (920, juce::roundToInt ((float) desktopArea.getWidth() * 0.9f));
        const auto h = juce::jmin (700, juce::roundToInt ((float) desktopArea.getHeight() * 0.88f));
        return placeInArea (desktopArea, w, h, 0.5f);
    }

    void panelOpened() override
    {
        focusRetries = 6;
        grabFocusForView();
        startTimerHz (8);
    }

    void resized() override
    {
        auto area = getContentArea();
        headerArea = area.removeFromTop (64);
        footerArea = area.removeFromBottom (40);
        listArea = area.reduced (22, 6);

        auto h = headerArea.reduced (22, 0);
        auto filterR = h.removeFromRight (juce::jmin (220, h.getWidth() / 3));
        filterBox = filterR.withSizeKeepingCentre (filterR.getWidth(), 30);
        filterField.setBounds (filterBox.reduced (30, 0).withTrimmedRight (-20));

        auto f = footerArea.reduced (22, 0);
        const auto bw = editButton.getIdealWidth();
        editButton.setBounds (f.removeFromRight (bw).withSizeKeepingCentre (bw, 26));
        f.removeFromRight (8);
        const auto aw = aboutButton.getIdealWidth();
        aboutButton.setBounds (f.removeFromRight (aw).withSizeKeepingCentre (aw, 26));

        viewport.setBounds (listArea);
        content.setSize (viewport.getMaximumVisibleWidth() - 12, content.getHeight());
        content.relayout();
        aboutContent.setSize (juce::jmin (760, viewport.getMaximumVisibleWidth() - 12), aboutContent.getHeight());
        aboutContent.relayout();
    }

    void paint (juce::Graphics& g) override
    {
        PanelBase::paint (g);

        // header: icon, title, subtitle
        auto h = headerArea.reduced (22, 0).toFloat();
        drawIcon (g, Icon::help, { h.getX(), h.getCentreY() - 11.0f, 22.0f, 22.0f }, theme.accent, 1.8f);

        g.setFont (theme.font (18.0f, true));
        g.setColour (theme.text);
        g.drawText (showingAbout ? "About TileRack" : "Keybinds",
                    juce::Rectangle<float> (h.getX() + 34.0f, h.getY() + 10.0f, 300.0f, 24.0f),
                    juce::Justification::centredLeft, false);

        juce::String sub;

        if (showingAbout)
        {
            sub << "version " << about::getVersionString()
                << utf8 ("  \xc2\xb7  free software, GNU AGPLv3 or later");
        }
        else
        {
            sub << totalRows << " binds from tilerack.conf";

            const auto& vars = session.getConfig().variables;

            if (auto it = vars.find ("$mainMod"); it != vars.end())
                sub << utf8 ("  \xc2\xb7  $mainMod = ") << it->second;
        }

        g.setFont (theme.font (11.5f));
        g.setColour (theme.textFaint);
        g.drawText (sub, juce::Rectangle<float> (h.getX() + 34.0f, h.getY() + 33.0f, h.getWidth() * 0.6f, 18.0f),
                    juce::Justification::centredLeft, true);

        // filter box
        if (! showingAbout)
        {
            const auto fb = filterBox.toFloat();
            g.setColour (theme.surfaceAlt.withAlpha (0.8f));
            g.fillRoundedRectangle (fb, 7.0f);
            g.setColour (filterField.hasKeyboardFocus (false) ? theme.accent.withAlpha (0.55f) : theme.surfaceHover);
            g.drawRoundedRectangle (fb.reduced (0.5f), 7.0f, 1.0f);
            drawIcon (g, Icon::search, { fb.getX() + 9.0f, fb.getCentreY() - 7.0f, 14.0f, 14.0f }, theme.textFaint, 1.6f);
        }

        // separators
        g.setColour (theme.surfaceHover);
        g.fillRect (juce::Rectangle<int> (headerArea.getX(), headerArea.getBottom() - 1, headerArea.getWidth(), 1));
        g.fillRect (juce::Rectangle<int> (footerArea.getX(), footerArea.getY(), footerArea.getWidth(), 1));

        // empty states
        if (! showingAbout && content.isEmpty())
        {
            if (totalRows == 0)
                drawEmptyState (g, theme, listArea.toFloat(), Icon::help, "No binds in tilerack.conf",
                                "add lines like  bind = ALT, RETURN, exec, launcher");
            else
                drawEmptyState (g, theme, listArea.toFloat(), Icon::search,
                                utf8 ("No binds match \xe2\x80\x9c") + filterField.getText().trim() + utf8 ("\xe2\x80\x9d"),
                                "Esc closes");
        }

        // footer: config path + hints
        auto f = footerArea.reduced (22, 0).toFloat();
        f.removeFromRight ((float) editButton.getWidth() + (float) aboutButton.getWidth() + 24.0f);

        drawKeyHints (g, theme, f.removeFromLeft (juce::jmin (260.0f, f.getWidth() * 0.4f)),
                      { { "Esc", "close" }, { "PgDn", "scroll" } });

        const auto pathFont = theme.font (11.5f);
        const auto path = session.getConfigManager().getFile().getFullPathName();
        g.setFont (pathFont);
        g.setColour (theme.textFaint);
        g.drawText (ellipsize (pathFont, path, f.getWidth()), f, juce::Justification::centredRight, false);
    }

private:
    void timerCallback() override
    {
        if (focusRetries > 0)
        {
            --focusRetries;

            if (isShowing() && ! (showingAbout ? hasKeyboardFocus (true) : filterField.hasKeyboardFocus (false)))
                grabFocusForView();
        }
        else
        {
            stopTimer();
        }

        repaint (filterBox.expanded (2));
    }

    void grabFocusForView()
    {
        if (showingAbout)
            grabKeyboardFocus();
        else
            filterField.grabKeyboardFocus();
    }

    /** Switches between the keybind list and the About view (same viewport, same scroll keys). */
    void showAbout (bool shouldShow)
    {
        showingAbout = shouldShow;
        aboutButton.setLabel (showingAbout ? "Keybinds" : "About");
        filterField.setVisible (! showingAbout);
        viewport.setViewedComponent (showingAbout ? static_cast<juce::Component*> (&aboutContent) : &content, false);
        viewport.setViewPosition (0, 0);

        if (! getLocalBounds().isEmpty())
            resized();

        grabFocusForView();
        repaint();
    }

    void applyFilter()
    {
        const auto query = filterField.getText().trim();

        if (query.isEmpty())
        {
            content.setGroups (allGroups);
        }
        else
        {
            std::vector<HelpGroup> filtered;

            for (auto& g : allGroups)
            {
                HelpGroup copy;
                copy.title = g.title;

                const auto groupHit = g.title.containsIgnoreCase (query);

                for (auto& row : g.rows)
                    if (groupHit || row.searchText.containsIgnoreCase (query)
                         || util::fuzzyMatch (query, row.description).matched)
                        copy.rows.push_back (row);

                filtered.push_back (std::move (copy));
            }

            content.setGroups (std::move (filtered));
        }

        viewport.setViewPosition (0, 0);
        repaint();
    }

    bool handleKey (const juce::KeyPress& key)
    {
        const auto code = key.getKeyCode();
        const auto page = juce::jmax (40, viewport.getViewHeight() - 40);

        auto scrollBy = [this] (int dy)
        {
            viewport.setViewPosition (0, juce::jmax (0, viewport.getViewPositionY() + dy));
        };

        if (code == juce::KeyPress::escapeKey)    { closePanel(); return true; }
        if (code == juce::KeyPress::upKey)        { scrollBy (-40); return true; }
        if (code == juce::KeyPress::downKey)      { scrollBy (40); return true; }
        if (code == juce::KeyPress::pageUpKey)    { scrollBy (-page); return true; }
        if (code == juce::KeyPress::pageDownKey)  { scrollBy (page); return true; }
        if (code == juce::KeyPress::tabKey)       return true;

        if (key.getModifiers().isCtrlDown() && code == juce::KeyPress::homeKey) { viewport.setViewPosition (0, 0); return true; }
        if (key.getModifiers().isCtrlDown() && code == juce::KeyPress::endKey)  { scrollBy (content.getHeight()); return true; }

        if (code == juce::KeyPress::returnKey)
            return true;

        return false;
    }

    SearchField filterField;
    HelpContent content;
    AboutContent aboutContent;
    juce::Viewport viewport;
    FlatButton editButton, aboutButton;

    std::vector<HelpGroup> allGroups;
    int totalRows = 0;
    int focusRetries = 0;
    bool showingAbout = false;
    juce::Rectangle<int> headerArea, footerArea, listArea, filterBox;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HelpPanel)
};

} // namespace

std::unique_ptr<OverlayPanel> createHelpPanel (RackSession& session, const Theme& theme, const juce::String& view)
{
    return std::make_unique<HelpPanel> (session, theme, view.trim().equalsIgnoreCase ("about"));
}

} // namespace tr::ui
