// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Overlays.h"
#include "OverlayCommon.h"
#include "../util/FuzzyMatch.h"

#include <algorithm>
#include <cmath>

namespace tr::ui
{

namespace
{

using namespace overlay;

enum class Filter { all, effects, instruments, favourites };

const char* filterName (Filter f)
{
    switch (f)
    {
        case Filter::all:         return "All";
        case Filter::effects:     return "Effects";
        case Filter::instruments: return "Instruments";
        case Filter::favourites:  return "Favourites";
    }
    return "All";
}

Icon filterIcon (Filter f)
{
    switch (f)
    {
        case Filter::all:         return Icon::search;
        case Filter::effects:     return Icon::plugin;
        case Filter::instruments: return Icon::instrument;
        case Filter::favourites:  return Icon::starFilled;
    }
    return Icon::search;
}

struct Item
{
    enum class Kind { section, plugin, command, bindExample, run };

    Kind kind = Kind::plugin;
    juce::String title;                 // section text / plugin name / dispatcher / "dispatcher args"
    juce::String subtitle;              // manufacturer / argument hint
    juce::String detail;                // command description
    juce::PluginDescription desc;
    juce::String identifier;            // plugin: createIdentifierString
    bool favourite = false, instrument = false;
    std::vector<int> titleMatch, subtitleMatch;
    juce::String dispatcher, args;      // command / bind / run
    bool needsArgs = false;
    juce::StringArray combo;
    int score = 0;

    bool isSelectable() const noexcept  { return kind != Kind::section; }

    juce::String key() const
    {
        switch (kind)
        {
            case Kind::plugin:      return "p:" + identifier;
            case Kind::command:     return "c:" + dispatcher;
            case Kind::bindExample: return "b:" + dispatcher + " " + args;
            case Kind::run:         return "r:";
            case Kind::section:     break;
        }
        return {};
    }
};

constexpr int kHeaderH = 54;
constexpr int kTargetH = 30;
constexpr int kFooterH = 34;
constexpr int kRowH = 34;
constexpr int kSectionH = 28;

//==============================================================================
class LauncherPanel final : public PanelBase,
                            private juce::ChangeListener,
                            private juce::Timer
{
public:
    LauncherPanel (RackSession& s, const Theme& t, const juce::String& initialQuery)
        : PanelBase (s, t),
          search (t, 16.0f, utf8 ("Search plugins\xe2\x80\xa6  (> for commands)")),
          rescanButton (t, "Scan plugins", Icon::search, true)
    {
        setWantsKeyboardFocus (false);

        addAndMakeVisible (search);
        search.onKey = [this] (const juce::KeyPress& k) { return handleKey (k); };
        search.onTextChange = [this] { queryChanged(); };

        addChildComponent (rescanButton);
        rescanButton.onClick = [this] { run ("rescan", {}); needsRebuild = true; };

        session.getCatalog().addChangeListener (this);

        const auto [rack, query] = splitRackArgument (initialQuery);
        wantedRack = rack;
        updateTarget();
        search.setText (query, false);
        search.moveCaretToEnd();
        rebuild (false);

        startTimerHz (8);
    }

    ~LauncherPanel() override
    {
        session.getCatalog().removeChangeListener (this);
    }

    juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> desktopArea) const override
    {
        return placeInArea (desktopArea, 620, 480, 1.0f / 3.0f);
    }

    void panelOpened() override
    {
        focusRetries = 6;
        search.grabKeyboardFocus();
        search.moveCaretToEnd();
    }

    //==========================================================================
    void resized() override
    {
        auto area = getContentArea();
        auto header = area.removeFromTop (kHeaderH);
        targetArea = showsTarget() ? area.removeFromTop (kTargetH) : juce::Rectangle<int>();
        footerArea = area.removeFromBottom (kFooterH);
        listArea = area.reduced (6, 4);
        headerArea = header;

        chipArea = {};

        auto h = header.reduced (16, 0);
        searchIconArea = h.removeFromLeft (18).withSizeKeepingCentre (18, 18);
        h.removeFromLeft (12);

        const auto chipW = juce::jmin (150, juce::roundToInt (chipWidth()));
        chipArea = h.removeFromRight (chipW).withSizeKeepingCentre (chipW, 26);
        h.removeFromRight (10);

        search.setBounds (h.withSizeKeepingCentre (h.getWidth(), 30));

        const auto bw = rescanButton.getIdealWidth();
        rescanButton.setBounds (juce::Rectangle<int> (bw, 30).withCentre ({ listArea.getCentreX(),
                                                                            listArea.getCentreY() + 64 }));
        clampScroll();
    }

    void paint (juce::Graphics& g) override
    {
        PanelBase::paint (g);

        paintHeader (g);
        paintTarget (g);
        paintList (g);
        paintFooter (g);
    }

    //==========================================================================
    void mouseMove (const juce::MouseEvent& e) override
    {
        setHover (itemAt (e.getPosition()));
        setMouseCursor (chipArea.contains (e.getPosition()) && ! isCommandMode()
                            ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        setHover (-1);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (chipArea.contains (e.getPosition()) && ! isCommandMode())
        {
            cycleFilter (e.mods.isShiftDown() || e.mods.isRightButtonDown() ? -1 : 1);
            return;
        }

        const auto index = itemAt (e.getPosition());

        if (index < 0)
            return;

        selected = index;
        repaint();

        if (items[(size_t) index].kind == Item::Kind::plugin && starArea (index).contains (e.position))
        {
            toggleFavourite();
            return;
        }

        // rofi-style: click selects, double-click (or Enter) activates
        search.grabKeyboardFocus();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        const auto index = itemAt (e.getPosition());

        if (index < 0 || e.mods.isPopupMenu())
            return;

        if (items[(size_t) index].kind == Item::Kind::plugin && starArea (index).contains (e.position))
            return;

        selected = index;
        activate (e.mods.isShiftDown(), e.mods.isCtrlDown());
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        scroll -= w.deltaY * (float) kRowH * 6.0f;
        clampScroll();
        repaint();
    }

private:
    //== target rack ============================================================================================
    // "exec launcher @RACK": plugins are loaded into that rack of the project instead of this one.

    bool hasTarget() const      { return wantedRack.isNotEmpty(); }
    /** Commands always run here. */
    bool showsTarget() const    { return hasTarget() && ! isCommandMode(); }

    void updateTarget()
    {
        if (! hasTarget())
            return;

        std::optional<RackInfo> found;
        const auto id = link::parseInstanceId (wantedRack);
        auto numNamed = 0;

        for (auto& r : session.getLinkedRacks())
        {
            const auto named = ! id.has_value() && r.name.equalsIgnoreCase (wantedRack);
            const auto meant = id.has_value() && (r.id == *id || std::find (r.formerIds.begin(), r.formerIds.end(), *id)
                                                                   != r.formerIds.end());
            numNamed += named ? 1 : 0;

            if (named || (meant && (! found.has_value() || r.id == *id)))
                found = std::move (r);
        }

        if (numNamed > 1)
            found.reset();      // which one?

        juce::String problem;

        if (! found.has_value())
            problem = numNamed > 1 ? "several racks are called " + wantedRack
                                   : id.has_value() ? juce::String ("this rack is no longer in the project")
                                                    : "there is no rack " + wantedRack + " in the project";

        if (found.has_value())
        {
            // stays with this rack, whatever it is called later
            wantedRack = link::toString (found->id);

            if (found->id == link::kNoInstance)
                wantedRack = found->name;
        }

        const auto same = target.has_value() == found.has_value() && targetProblem == problem
                            && (! found.has_value() || (target->name == found->name && target->colour == found->colour
                                                          && target->getNumPlugins() == found->getNumPlugins()));
        target = std::move (found);
        targetProblem = problem;

        if (! same)
            repaint();
    }

    void loadIntoTarget (const juce::String& plugin)
    {
        updateTarget();

        if (! target.has_value())
        {
            session.postNotification ({ Notification::Kind::error, "Not loaded: " + targetProblem, 4000 });
            return;
        }

        // Errors come back as notifications. Then on to where the result can be seen.
        session.dispatchTo (target->id, "load " + plugin);
        runAndClose ("exec", "wiring project");
    }

    void paintTarget (juce::Graphics& g)
    {
        if (targetArea.isEmpty())
            return;

        auto r = targetArea.toFloat();
        const auto ok = target.has_value();
        const auto colour = ! ok ? theme.error : target->colour.isTransparent() ? theme.accent2 : target->colour.withAlpha (1.0f);

        g.setColour (colour.withAlpha (0.10f));
        g.fillRect (r);
        g.setColour (theme.surfaceHover);
        g.fillRect (r.removeFromBottom (1.0f));
        g.setColour (colour);
        g.fillRect (r.removeFromLeft (3.0f));

        r.removeFromLeft (13.0f);
        r.removeFromRight (16.0f);
        const auto font = theme.font (12.5f), boldFont = theme.font (12.5f, true);

        if (! ok)
        {
            drawIcon (g, Icon::warning, r.removeFromLeft (18.0f).withSizeKeepingCentre (14.0f, 14.0f), theme.error, 1.6f);
            r.removeFromLeft (12.0f);
            g.setFont (font);
            g.setColour (theme.error);
            g.drawText (ellipsize (font, targetProblem, r.getWidth()), r, juce::Justification::centredLeft, false);
            return;
        }

        drawIcon (g, Icon::rack, r.removeFromLeft (18.0f).withSizeKeepingCentre (14.0f, 14.0f), colour, 1.6f);
        r.removeFromLeft (12.0f);

        const juce::String into ("load into ");
        g.setFont (font);
        g.setColour (theme.textDim);
        g.drawText (into, r.removeFromLeft (textWidth (font, into) + 2.0f), juce::Justification::centredLeft, false);

        const auto count = target->getNumPlugins();
        const auto info = target->isSelf ? juce::String ("this rack")
                        : count == 0     ? juce::String ("empty")
                                         : juce::String (count) + (count == 1 ? " plugin" : " plugins");
        const auto infoW = textWidth (font, info) + 2.0f;

        if (r.getWidth() > infoW + 120.0f)
        {
            g.setColour (theme.textFaint);
            g.drawText (info, r.removeFromRight (infoW), juce::Justification::centredRight, false);
            r.removeFromRight (12.0f);
        }

        g.setFont (boldFont);
        g.setColour (theme.text);
        g.drawText (ellipsize (boldFont, target->name, r.getWidth()), r, juce::Justification::centredLeft, false);
    }

    //== model ==================================================================================================
    bool isCommandMode() const
    {
        return search.getText().trimStart().startsWithChar ('>');
    }

    juce::String commandText() const
    {
        return search.getText().trimStart().substring (1).trimStart();
    }

    void queryChanged()
    {
        rebuild (true);
        resized();
    }

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        needsRebuild = true;
    }

    void timerCallback() override
    {
        if (focusRetries > 0)
        {
            --focusRetries;

            if (isShowing() && ! search.hasKeyboardFocus (false))
                search.grabKeyboardFocus();
        }

        updateTarget();
        const auto status = session.getCatalog().getScanStatus();

        if (needsRebuild)
        {
            needsRebuild = false;
            rebuild (false);
        }
        else if (status.scanning || wasScanning)
        {
            repaint();
        }

        wasScanning = status.scanning;
    }

    void rebuild (bool queryEdited)
    {
        const auto previousKey = juce::isPositiveAndBelow (selected, (int) items.size())
                                     ? items[(size_t) selected].key() : juce::String();

        items.clear();
        scanStatus = session.getCatalog().getScanStatus();

        if (isCommandMode())
            buildCommandItems();
        else
            buildPluginItems();

        // keep the selection on the same entry across catalog refreshes; a new query selects the best match
        selected = -1;

        if (! queryEdited && previousKey.isNotEmpty())
            for (size_t i = 0; i < items.size(); ++i)
                if (items[i].isSelectable() && items[i].key() == previousKey)
                    selected = (int) i;

        if (selected < 0)
            selected = nextSelectable (-1, 1, false);

        if (queryEdited)
            scroll = 0.0f;

        layoutItems();
        updateEmptyStateButton();
        clampScroll();
        ensureVisible (selected);
        repaint();
    }

    bool passesFilter (const juce::PluginDescription& d, bool fav) const
    {
        switch (filter)
        {
            case Filter::all:         return true;
            case Filter::effects:     return ! d.isInstrument;
            case Filter::instruments: return d.isInstrument;
            case Filter::favourites:  return fav;
        }
        return true;
    }

    Item makePluginItem (const juce::PluginDescription& d, bool fav) const
    {
        Item item;
        item.kind = Item::Kind::plugin;
        item.desc = d;
        item.title = d.name;
        item.subtitle = d.manufacturerName;
        item.identifier = d.createIdentifierString();
        item.favourite = fav;
        item.instrument = d.isInstrument;
        return item;
    }

    void buildPluginItems()
    {
        auto& catalog = session.getCatalog();
        const auto plugins = catalog.getPlugins();
        totalPlugins = plugins.size();

        const auto query = search.getText().trim();

        juce::StringArray recentIds;

        for (auto& d : catalog.getRecent (12))
            recentIds.add (d.createIdentifierString());

        if (query.isEmpty())
        {
            std::vector<Item> recent, all;

            for (auto& d : catalog.getRecent (8))
            {
                const auto fav = catalog.isFavourite (d);

                if (passesFilter (d, fav))
                    recent.push_back (makePluginItem (d, fav));
            }

            for (auto& d : plugins)
            {
                const auto fav = catalog.isFavourite (d);

                if (passesFilter (d, fav))
                    all.push_back (makePluginItem (d, fav));
            }

            matchCount = (int) all.size();

            if (! recent.empty() && ! all.empty())
            {
                addSection ("Recent");
                items.insert (items.end(), recent.begin(), recent.end());
            }

            if (! all.empty())
            {
                const auto label = filter == Filter::all ? juce::String ("All plugins") : juce::String (filterName (filter));
                addSection (label + "  " + juce::String (all.size()));
                items.insert (items.end(), all.begin(), all.end());
            }

            return;
        }

        std::vector<Item> results;

        for (auto& d : plugins)
        {
            const auto fav = catalog.isFavourite (d);

            if (! passesFilter (d, fav))
                continue;

            auto item = makePluginItem (d, fav);
            const auto byName = util::fuzzyMatch (query, d.name);
            const auto combinedText = d.manufacturerName.isNotEmpty() ? d.manufacturerName + " " + d.name : d.name;
            const auto combined = util::fuzzyMatch (query, combinedText);

            if (! byName.matched && ! combined.matched)
                continue;

            if (byName.matched && (! combined.matched || byName.score + 8 >= combined.score))
            {
                item.score = byName.score + 8;
                item.titleMatch = byName.positions;
            }
            else
            {
                item.score = combined.score;
                const auto split = d.manufacturerName.isNotEmpty() ? d.manufacturerName.length() + 1 : 0;

                for (auto p : combined.positions)
                {
                    if (p < split - 1)
                        item.subtitleMatch.push_back (p);
                    else if (p >= split)
                        item.titleMatch.push_back (p - split);
                }
            }

            if (const auto r = recentIds.indexOf (item.identifier); r >= 0)
                item.score += juce::jmax (1, 6 - r / 2);

            if (fav)
                item.score += 3;

            results.push_back (std::move (item));
        }

        std::stable_sort (results.begin(), results.end(), [] (const Item& a, const Item& b)
        {
            if (a.score != b.score)
                return a.score > b.score;

            return a.title.compareIgnoreCase (b.title) < 0;
        });

        matchCount = (int) results.size();
        items = std::move (results);
    }

    static bool argsRequired (const char* hint)
    {
        return hint != nullptr && hint[0] == '<';
    }

    void buildCommandItems()
    {
        const auto cmd = commandText();
        const auto word = cmd.upToFirstOccurrenceOf (" ", false, false).trim().toLowerCase();
        const auto rest = cmd.fromFirstOccurrenceOf (" ", false, false).trim();
        const auto& known = getKnownDispatchers();
        const auto& config = session.getConfig();

        std::vector<Item> dispatchers, examples;

        for (auto& info : known)
        {
            Item item;
            item.kind = Item::Kind::command;
            item.dispatcher = info.name;
            item.title = info.name;
            item.subtitle = info.argsHint;
            item.detail = info.description;
            item.needsArgs = argsRequired (info.argsHint);

            if (! item.needsArgs)
                if (auto* b = findBind (config, info.name))
                    item.combo = comboParts (b->mods, b->keyCode);

            if (word.isNotEmpty())
            {
                const auto m = util::fuzzyMatch (word, info.name);

                if (! m.matched)
                    continue;

                item.score = m.score + (word == info.name ? 1000 : 0);
                item.titleMatch = m.positions;
            }

            dispatchers.push_back (std::move (item));
        }

        if (word.isNotEmpty())
            std::stable_sort (dispatchers.begin(), dispatchers.end(), [] (const Item& a, const Item& b)
                              { return a.score > b.score; });

        juce::StringArray seen;

        for (auto& b : config.binds)
        {
            if (b.type == "bindm" || b.dispatcher.isEmpty())
                continue;

            const auto line = b.args.isNotEmpty() ? b.dispatcher + " " + b.args : b.dispatcher;

            if (seen.contains (line))
                continue;

            seen.add (line);

            Item item;
            item.kind = Item::Kind::bindExample;
            item.dispatcher = b.dispatcher;
            item.args = b.args;
            item.title = line;
            item.detail = describeDispatcher (b.dispatcher, b.args);
            item.combo = comboParts (b.mods, b.keyCode);

            if (cmd.isNotEmpty())
            {
                const auto m = util::fuzzyMatch (cmd, line);

                if (! m.matched)
                    continue;

                item.score = m.score;
                item.titleMatch = m.positions;
            }

            examples.push_back (std::move (item));
        }

        if (cmd.isNotEmpty())
            std::stable_sort (examples.begin(), examples.end(), [] (const Item& a, const Item& b)
                              { return a.score > b.score; });

        // A typed line with arguments can always be run as is (resolving a fuzzy dispatcher name).
        if (rest.isNotEmpty() && word.isNotEmpty())
        {
            Item runItem;
            runItem.kind = Item::Kind::run;
            runItem.dispatcher = resolveDispatcherName (word, dispatchers);
            runItem.args = rest;
            runItem.title = runItem.dispatcher + " " + rest;
            runItem.detail = describeDispatcher (runItem.dispatcher, rest);
            items.push_back (std::move (runItem));
        }

        matchCount = (int) (dispatchers.size() + examples.size());

        if (! dispatchers.empty())
        {
            addSection ("Dispatchers");
            items.insert (items.end(), dispatchers.begin(), dispatchers.end());
        }

        if (! examples.empty())
        {
            addSection ("From your binds");
            items.insert (items.end(), examples.begin(), examples.end());
        }
    }

    static juce::String resolveDispatcherName (const juce::String& word, const std::vector<Item>& matches)
    {
        for (auto& info : getKnownDispatchers())
            if (word == info.name)
                return word;

        if (! matches.empty())
            return matches.front().dispatcher;

        return word;
    }

    void addSection (const juce::String& title)
    {
        Item s;
        s.kind = Item::Kind::section;
        s.title = title;
        items.push_back (std::move (s));
    }

    //== layout =================================================================================================
    void layoutItems()
    {
        itemY.resize (items.size());
        float y = 0.0f;

        for (size_t i = 0; i < items.size(); ++i)
        {
            itemY[i] = y;
            y += (float) itemHeight (i);
        }

        contentHeight = y;
    }

    int itemHeight (size_t i) const
    {
        return items[i].kind == Item::Kind::section ? kSectionH : kRowH;
    }

    juce::Rectangle<float> itemBounds (int index) const
    {
        if (! juce::isPositiveAndBelow (index, (int) items.size()))
            return {};

        return { (float) listArea.getX(), (float) listArea.getY() + itemY[(size_t) index] - scroll,
                 (float) listArea.getWidth(), (float) itemHeight ((size_t) index) };
    }

    int itemAt (juce::Point<int> p) const
    {
        if (! listArea.contains (p) || showsEmptyState())
            return -1;

        const auto y = (float) (p.y - listArea.getY()) + scroll;

        for (size_t i = 0; i < items.size(); ++i)
            if (y >= itemY[i] && y < itemY[i] + (float) itemHeight (i))
                return items[i].isSelectable() ? (int) i : -1;

        return -1;
    }

    void clampScroll()
    {
        const auto maxScroll = juce::jmax (0.0f, contentHeight - (float) listArea.getHeight());
        scroll = juce::jlimit (0.0f, maxScroll, scroll);
    }

    void ensureVisible (int index)
    {
        if (! juce::isPositiveAndBelow (index, (int) items.size()) || listArea.isEmpty())
            return;

        auto top = itemY[(size_t) index];
        const auto bottom = top + (float) itemHeight ((size_t) index);

        // keep the section title above the first row visible too
        if (index > 0 && items[(size_t) index - 1].kind == Item::Kind::section)
            top = itemY[(size_t) index - 1];

        if (top < scroll)
            scroll = top;
        else if (bottom > scroll + (float) listArea.getHeight())
            scroll = bottom - (float) listArea.getHeight();

        clampScroll();
    }

    int nextSelectable (int from, int direction, bool wrap) const
    {
        const auto n = (int) items.size();

        if (n == 0)
            return -1;

        auto i = from;

        for (int step = 0; step < n; ++step)
        {
            i += direction;

            if (i < 0 || i >= n)
            {
                if (! wrap)
                    return from >= 0 && from < n && items[(size_t) from].isSelectable() ? from : -1;

                i = (i + n) % n;
            }

            if (items[(size_t) i].isSelectable())
                return i;
        }

        return -1;
    }

    void moveSelection (int delta, bool wrap)
    {
        if (items.empty())
            return;

        auto index = selected;

        if (index < 0)
        {
            index = nextSelectable (-1, 1, false);
        }
        else
        {
            const auto dir = delta > 0 ? 1 : -1;

            for (int i = 0; i < std::abs (delta); ++i)
            {
                const auto next = nextSelectable (index, dir, wrap && std::abs (delta) == 1);

                if (next < 0 || next == index)
                    break;

                index = next;
            }
        }

        selected = index;
        ensureVisible (selected);
        repaint();
    }

    int rowsPerPage() const
    {
        return juce::jmax (1, listArea.getHeight() / kRowH - 1);
    }

    void setHover (int index)
    {
        if (hover != index)
        {
            hover = index;
            repaint (listArea);
        }
    }

    //== actions ================================================================================================
    bool handleKey (const juce::KeyPress& key)
    {
        const auto code = key.getKeyCode();
        const auto mods = key.getModifiers();
        const auto letter = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) code);

        if (code == juce::KeyPress::escapeKey)
        {
            closePanel();
            return true;
        }

        if (code == juce::KeyPress::upKey)      { moveSelection (-1, true); return true; }
        if (code == juce::KeyPress::downKey)    { moveSelection (1, true); return true; }
        if (code == juce::KeyPress::pageUpKey)  { moveSelection (-rowsPerPage(), false); return true; }
        if (code == juce::KeyPress::pageDownKey){ moveSelection (rowsPerPage(), false); return true; }

        if (mods.isCtrlDown() && (code == juce::KeyPress::homeKey || code == juce::KeyPress::endKey))
        {
            selected = code == juce::KeyPress::homeKey ? nextSelectable (-1, 1, false)
                                                       : nextSelectable ((int) items.size(), -1, false);
            ensureVisible (selected);
            repaint();
            return true;
        }

        if (code == juce::KeyPress::returnKey)
        {
            activate (mods.isShiftDown(), mods.isCtrlDown());
            return true;
        }

        if (code == juce::KeyPress::tabKey)
        {
            if (isCommandMode())
                completeCommand();
            else
                cycleFilter (mods.isShiftDown() ? -1 : 1);

            return true;
        }

        if (mods.isCtrlDown() && ! mods.isAltDown() && letter == 'f')
        {
            toggleFavourite();
            return true;
        }

        if (mods.isCtrlDown() && ! mods.isAltDown() && letter == 'r')
        {
            run ("rescan", {});
            needsRebuild = true;
            return true;
        }

        return false;
    }

    void cycleFilter (int delta)
    {
        filter = (Filter) ((((int) filter + delta) % 4 + 4) % 4);
        rebuild (true);
        resized();
    }

    void completeCommand()
    {
        if (! juce::isPositiveAndBelow (selected, (int) items.size()))
            return;

        const auto& item = items[(size_t) selected];
        juce::String line;

        if (item.kind == Item::Kind::command)
            line = item.dispatcher + " ";
        else if (item.kind == Item::Kind::bindExample || item.kind == Item::Kind::run)
            line = item.dispatcher + " " + item.args;
        else
            return;

        search.setText ("> " + line, true);
        search.moveCaretToEnd();
    }

    void toggleFavourite()
    {
        if (! juce::isPositiveAndBelow (selected, (int) items.size()))
            return;

        auto& item = items[(size_t) selected];

        if (item.kind != Item::Kind::plugin)
            return;

        const auto fav = ! item.favourite;
        session.getCatalog().setFavourite (item.desc, fav);

        // every row of this plugin (it may be listed under Recent and All)
        for (auto& other : items)
            if (other.kind == Item::Kind::plugin && other.identifier == item.identifier)
                other.favourite = fav;

        if (filter == Filter::favourites)
            needsRebuild = true;

        repaint();
    }

    void activate (bool shift, bool ctrl)
    {
        if (! juce::isPositiveAndBelow (selected, (int) items.size()))
        {
            // nothing selected: in command mode run the typed line as is
            if (isCommandMode())
            {
                const auto cmd = commandText();

                if (cmd.isNotEmpty())
                    runAndClose (cmd.upToFirstOccurrenceOf (" ", false, false),
                                 cmd.fromFirstOccurrenceOf (" ", false, false).trim());
            }

            return;
        }

        const auto item = items[(size_t) selected];

        switch (item.kind)
        {
            case Item::Kind::plugin:
            {
                const auto id = item.identifier.isNotEmpty() ? item.identifier : item.desc.name;

                if (hasTarget() && ! (target.has_value() && target->isSelf))
                    loadIntoTarget (id);
                else if (ctrl)
                    runSequenceAndClose ({ { "workspace", "empty" }, { shift ? "loadfloat" : "load", id } });
                else
                    runAndClose (shift ? "loadfloat" : "load", id);

                return;
            }

            case Item::Kind::command:
            {
                const auto cmd = commandText();
                const auto typedWord = cmd.upToFirstOccurrenceOf (" ", false, false).trim().toLowerCase();
                const auto typedArgs = cmd.fromFirstOccurrenceOf (" ", false, false).trim();
                const auto args = typedArgs.isNotEmpty() && typedWord.isNotEmpty() ? typedArgs : juce::String();

                if (item.needsArgs && args.isEmpty())
                {
                    completeCommand();     // needs an argument: complete the name and let the user type it
                    return;
                }

                runAndClose (item.dispatcher, args);
                return;
            }

            case Item::Kind::bindExample:
            case Item::Kind::run:
                runAndClose (item.dispatcher, item.args);
                return;

            case Item::Kind::section:
                return;
        }
    }

    void runSequenceAndClose (const std::vector<std::pair<juce::String, juce::String>>& lines)
    {
        auto fn = dispatch;
        auto* s = &session;

        closePanel();

        for (auto& [d, a] : lines)
        {
            if (fn)
                fn (d, a);
            else
                s->dispatch (d, a);
        }
    }

    //== painting ===============================================================================================
    float chipWidth() const
    {
        const auto label = isCommandMode() ? juce::String ("commands") : juce::String (filterName (filter));
        return textWidth (theme.font (12.0f), label) + 46.0f;
    }

    void paintHeader (juce::Graphics& g)
    {
        drawIcon (g, isCommandMode() ? Icon::chevronRight : Icon::search, searchIconArea.toFloat(),
                  search.hasKeyboardFocus (false) ? theme.accent : theme.textDim, 1.8f);

        // filter chip
        if (! chipArea.isEmpty())
        {
            const auto r = chipArea.toFloat();
            const auto command = isCommandMode();
            const auto active = command || filter != Filter::all;

            fillPill (g, r, active ? theme.accent.withAlpha (0.14f) : theme.surfaceHover.withAlpha (0.6f));
            g.setColour (active ? theme.accent.withAlpha (0.55f) : theme.textFaint.withAlpha (0.35f));
            g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);

            const auto ink = active ? theme.accent : theme.textDim;
            drawIcon (g, command ? Icon::chevronRight : filterIcon (filter),
                      { r.getX() + 10.0f, r.getCentreY() - 6.5f, 13.0f, 13.0f }, ink, 1.6f);

            g.setFont (theme.font (12.0f));
            g.setColour (ink);
            g.drawText (command ? "commands" : filterName (filter), r.withTrimmedLeft (29.0f).withTrimmedRight (8.0f),
                        juce::Justification::centredLeft, true);

            // four dots under the chip text show the filter position (Tab cycles)
            if (! command)
            {
                const auto dotY = r.getBottom() + 4.0f;
                const auto startX = r.getCentreX() - 13.5f;

                for (int i = 0; i < 4; ++i)
                {
                    g.setColour (i == (int) filter ? theme.accent : theme.textFaint.withAlpha (0.4f));
                    g.fillEllipse (startX + (float) i * 9.0f, dotY, 3.0f, 3.0f);
                }
            }
        }

        // separator, or the scan progress line while scanning
        const auto lineY = (float) headerArea.getBottom() - 1.0f;
        const auto x0 = (float) headerArea.getX(), x1 = (float) headerArea.getRight();

        g.setColour (theme.surfaceHover);
        g.fillRect (juce::Rectangle<float> (x0, lineY, x1 - x0, 1.0f));

        if (scanStatus.scanning)
        {
            const auto proportion = scanStatus.total > 0 ? juce::jlimit (0.0, 1.0, (double) scanStatus.done
                                                                                      / (double) scanStatus.total)
                                                         : 0.0;
            const auto w = (x1 - x0) * (float) proportion;
            g.setGradientFill (juce::ColourGradient (theme.accent, x0, 0.0f, theme.accent2, x1, 0.0f, false));
            g.fillRect (juce::Rectangle<float> (x0, lineY - 0.5f, juce::jmax (2.0f, w), 2.0f));
        }
    }

    bool showsEmptyState() const
    {
        for (auto& item : items)
            if (item.isSelectable())
                return false;

        return true;
    }

    void updateEmptyStateButton()
    {
        const auto noPlugins = ! isCommandMode() && totalPlugins == 0 && ! scanStatus.scanning;
        rescanButton.setVisible (noPlugins);
    }

    void paintEmptyState (juce::Graphics& g)
    {
        const auto area = listArea.toFloat();
        const auto query = search.getText().trim();

        if (isCommandMode())
        {
            drawEmptyState (g, theme, area, Icon::chevronRight, "No matching dispatcher",
                            "Enter runs the line as typed");
            return;
        }

        if (totalPlugins == 0)
        {
            if (scanStatus.scanning)
            {
                juce::String title = utf8 ("Scanning plugins\xe2\x80\xa6");

                if (scanStatus.total > 0)
                    title << "  " << scanStatus.done << "/" << scanStatus.total;

                drawEmptyState (g, theme, area, Icon::search, title, scanStatus.current);
            }
            else
            {
                drawEmptyState (g, theme, area.withTrimmedBottom (40.0f), Icon::plugin,
                                utf8 ("No plugins yet \xe2\x80\x94 press Ctrl+R to scan"),
                                "VST3 plugins from C:\\Program Files\\Common Files\\VST3 (+ rack:scan_paths)");
            }

            return;
        }

        if (filter == Filter::favourites && query.isEmpty())
        {
            drawEmptyState (g, theme, area, Icon::star, "No favourites yet",
                            "select a plugin and press Ctrl+F to star it");
            return;
        }

        if (query.isNotEmpty())
        {
            drawEmptyState (g, theme, area, Icon::search,
                            utf8 ("No matches for \xe2\x80\x9c") + query + utf8 ("\xe2\x80\x9d"),
                            filter != Filter::all ? "Tab: search " + juce::String (filter == Filter::favourites ? "everything"
                                                                                                                : "all plugins")
                                                        + " (now: " + filterName (filter) + ")"
                                                  : juce::String ("type > to run a command instead"));
            return;
        }

        drawEmptyState (g, theme, area, filterIcon (filter), juce::String ("No ") + filterName (filter),
                        "Tab switches the filter");
    }

    juce::Rectangle<float> starArea (int index) const
    {
        const auto r = itemBounds (index);
        return { r.getRight() - 34.0f, r.getY(), 30.0f, r.getHeight() };
    }

    void paintList (juce::Graphics& g)
    {
        if (showsEmptyState())
        {
            paintEmptyState (g);
            return;
        }

        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (listArea);

        for (size_t i = 0; i < items.size(); ++i)
        {
            const auto r = itemBounds ((int) i);

            if (r.getBottom() < (float) listArea.getY() || r.getY() > (float) listArea.getBottom())
                continue;

            const auto& item = items[i];

            if (item.kind == Item::Kind::section)
            {
                drawSectionTitle (g, item.title, r.withTrimmedLeft (14.0f).withTrimmedTop (6.0f));
                continue;
            }

            paintRow (g, item, r, (int) i == selected, (int) i == hover);
        }

        // scroll indicator
        if (contentHeight > (float) listArea.getHeight() + 1.0f)
        {
            const auto h = (float) listArea.getHeight();
            const auto thumbH = juce::jmax (24.0f, h * h / contentHeight);
            const auto maxScroll = contentHeight - h;
            const auto y = (float) listArea.getY() + (h - thumbH) * (scroll / maxScroll);
            g.setColour (theme.textFaint.withAlpha (0.45f));
            g.fillRoundedRectangle ({ (float) listArea.getRight() - 3.0f, y, 3.0f, thumbH }, 1.5f);
        }
    }

    void paintRow (juce::Graphics& g, const Item& item, juce::Rectangle<float> r, bool isSelected, bool isHovered)
    {
        const auto row = r.reduced (2.0f, 1.0f);

        if (isSelected)
        {
            g.setColour (theme.accent.withAlpha (0.11f));
            g.fillRoundedRectangle (row, 6.0f);
            g.setColour (theme.accent);
            g.fillRoundedRectangle ({ row.getX() + 1.0f, row.getY() + 7.0f, 3.0f, row.getHeight() - 14.0f }, 1.5f);
        }
        else if (isHovered)
        {
            g.setColour (theme.surfaceHover.withAlpha (0.45f));
            g.fillRoundedRectangle (row, 6.0f);
        }

        auto content = row.withTrimmedLeft (14.0f).withTrimmedRight (10.0f);
        const auto iconColour = isSelected ? theme.accent : theme.textFaint;
        const auto nameFont = theme.font (14.0f, isSelected);
        const auto subFont = theme.font (12.0f);

        // right side first, so the name gets whatever is left
        auto right = content;
        float rightW = 0.0f;

        if (item.kind == Item::Kind::plugin)
        {
            const auto star = starArea ((int) (&item - items.data()));

            if (item.favourite)
                drawIcon (g, Icon::starFilled, star.withSizeKeepingCentre (14.0f, 14.0f), theme.warning, 1.4f);
            else if (isSelected || isHovered)
                drawIcon (g, Icon::star, star.withSizeKeepingCentre (14.0f, 14.0f), theme.textFaint, 1.4f);

            const auto tag = item.instrument ? juce::String ("Instrument") : juce::String ("FX");
            const auto tagFont = theme.font (10.5f);
            const auto tagW = textWidth (tagFont, tag) + 14.0f;
            const juce::Rectangle<float> tagR (star.getX() - 6.0f - tagW, row.getCentreY() - 9.0f, tagW, 18.0f);

            g.setColour (item.instrument ? theme.accent2.withAlpha (0.10f) : theme.surfaceHover.withAlpha (0.5f));
            g.fillRoundedRectangle (tagR, 9.0f);
            g.setColour (item.instrument ? theme.accent2.withAlpha (0.75f) : theme.textFaint);
            g.setFont (tagFont);
            g.drawText (tag, tagR, juce::Justification::centred, false);

            rightW = row.getRight() - tagR.getX() + 8.0f;
        }
        else if (! item.combo.isEmpty())
        {
            const auto capH = 18.0f;
            const auto w = comboWidth (theme, item.combo, capH);
            drawCombo (g, theme, item.combo, { row.getRight() - 10.0f - w, row.getCentreY() }, capH);
            rightW = w + 18.0f;
        }

        right = content.withTrimmedRight (rightW);

        // icon
        Icon icon = Icon::plugin;

        switch (item.kind)
        {
            case Item::Kind::plugin:      icon = item.instrument ? Icon::instrument : Icon::plugin; break;
            case Item::Kind::command:     icon = Icon::chevronRight; break;
            case Item::Kind::bindExample: icon = Icon::chevronRight; break;
            case Item::Kind::run:         icon = Icon::chevronRight; break;
            case Item::Kind::section:     break;
        }

        drawIcon (g, icon, { right.getX(), row.getCentreY() - 8.0f, 16.0f, 16.0f }, iconColour, 1.6f);
        right.removeFromLeft (28.0f);

        if (item.kind == Item::Kind::run)
        {
            g.setFont (theme.font (12.0f, true));
            g.setColour (theme.accent);
            g.drawText ("run", right.removeFromLeft (34.0f), juce::Justification::centredLeft, false);
        }

        // title (matched characters in the accent colour)
        const auto titleW = juce::jmin (right.getWidth(), textWidth (nameFont, item.title) + 2.0f);
        const auto drawn = drawHighlighted (g, item.title, item.titleMatch, nameFont, right.withWidth (titleW),
                                            theme.text, theme.accent);
        right.removeFromLeft (drawn + 10.0f);

        // manufacturer / argument hint / description
        if (item.subtitle.isNotEmpty() && right.getWidth() > 30.0f)
        {
            const auto subW = juce::jmin (right.getWidth(), textWidth (subFont, item.subtitle) + 2.0f);
            const auto used = drawHighlighted (g, item.subtitle, item.subtitleMatch, subFont, right.withWidth (subW),
                                               item.kind == Item::Kind::plugin ? theme.textDim : theme.textFaint,
                                               theme.accent);
            right.removeFromLeft (used + 12.0f);
        }

        if (item.detail.isNotEmpty() && right.getWidth() > 40.0f && item.kind != Item::Kind::plugin)
        {
            const auto detailFont = theme.font (11.5f);
            g.setFont (detailFont);
            g.setColour (theme.textFaint);
            g.drawText (ellipsize (detailFont, item.detail, right.getWidth()), right,
                        juce::Justification::centredRight, false);
        }
    }

    void paintFooter (juce::Graphics& g)
    {
        auto f = footerArea.toFloat().reduced (14.0f, 0.0f);

        g.setColour (theme.surfaceHover.withAlpha (0.7f));
        g.fillRect (juce::Rectangle<float> ((float) footerArea.getX(), (float) footerArea.getY(),
                                            (float) footerArea.getWidth(), 1.0f));

        // right: count / scan status
        juce::String status;

        if (scanStatus.scanning)
            status << "scan " << scanStatus.done << "/" << scanStatus.total;
        else if (isCommandMode())
            status << matchCount << " commands";
        else if (totalPlugins > 0)
            status << matchCount << (matchCount == 1 ? " plugin" : " plugins");

        const auto statusFont = theme.font (11.5f);
        const auto statusW = status.isNotEmpty() ? textWidth (statusFont, status) + 4.0f : 0.0f;

        if (status.isNotEmpty())
        {
            g.setFont (statusFont);
            g.setColour (scanStatus.scanning ? theme.accent : theme.textFaint);
            g.drawText (status, f.removeFromRight (statusW), juce::Justification::centredRight, false);
            f.removeFromRight (14.0f);
        }

        std::vector<KeyHint> hints;

        if (isCommandMode())
            hints = { { "Enter", "run" }, { "Tab", "complete" }, { "Esc", "close" } };
        else if (hasTarget() && ! (target.has_value() && target->isSelf))
            hints = { { "Enter", "load" }, { "Ctrl+F", "fav" }, { "Tab", "filter" }, { "Esc", "close" } };
        else
            hints = { { "Enter", "load" }, { "Shift+Enter", "float" }, { "Ctrl+Enter", "new ws" },
                      { "Ctrl+F", "fav" }, { "Tab", "filter" }, { "Esc", "close" } };

        drawKeyHints (g, theme, f, hints);
    }

    //==========================================================================
    SearchField search;
    FlatButton rescanButton;

    Filter filter = Filter::all;
    std::vector<Item> items;
    std::vector<float> itemY;
    float contentHeight = 0.0f, scroll = 0.0f;
    int selected = -1, hover = -1;
    int totalPlugins = 0, matchCount = 0;
    catalog::ScanStatus scanStatus;
    bool needsRebuild = false, wasScanning = false;
    int focusRetries = 0;

    juce::String wantedRack;                    // as given, then the rack's id; empty = load into this rack
    std::optional<RackInfo> target;
    juce::String targetProblem;                 // why there is no target

    juce::Rectangle<int> headerArea, targetArea, footerArea, listArea, chipArea, searchIconArea;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LauncherPanel)
};

} // namespace

std::unique_ptr<OverlayPanel> createLauncherPanel (RackSession& session, const Theme& theme,
                                                   const juce::String& initialQuery)
{
    return std::make_unique<LauncherPanel> (session, theme, initialQuery);
}

} // namespace tr::ui
