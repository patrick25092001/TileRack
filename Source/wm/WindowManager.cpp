// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WindowManager.h"
#include "DwindleTree.h"
#include "MasterLayout.h"

#include <algorithm>
#include <regex>
#include <set>

namespace tr::wm
{

namespace
{
    namespace ids
    {
        const juce::Identifier wm ("WM"), version ("version"), active ("active"), previous ("previous"),
            specialVisible ("specialVisible"), focused ("focused"), nextWindowId ("nextWindowId"),
            nextGroupId ("nextGroupId"), history ("history"),
            window ("WINDOW"), id ("id"), workspace ("workspace"), title ("title"), klass ("class"),
            floating ("floating"), pseudo ("pseudo"), fullscreen ("fullscreen"), fx ("fx"), fy ("fy"), fw ("fw"),
            fh ("fh"), pw ("pw"), ph ("ph"), resizable ("resizable"), group ("group"),
            groupNode ("GROUP"), members ("members"), activeIndex ("active"),
            workspaceNode ("WORKSPACE"), layout ("layout"), preselect ("preselect"),
            dwindle ("DWINDLE"), master ("MASTER");
    }

    struct WorkspaceData
    {
        std::optional<LayoutKind> layout;           // nullopt = settings.layout
        DwindleTree dwindle;
        MasterLayout master;
        std::optional<Direction> preselect;

        bool isDefault() const
        {
            return dwindle.isEmpty() && dwindle.getNextNodeId() == 1 && master.windows.empty()
                && master.nMasters == 1 && ! master.mfact.has_value() && ! master.orientation.has_value()
                && ! layout.has_value() && ! preselect.has_value();
        }
    };

    /** Shrinks each side, never producing negative sizes and never leaving the original rectangle. */
    Rect shrinkClamped (Rect r, int l, int t, int ri, int b)
    {
        const auto w = r.getWidth(), h = r.getHeight();
        return { r.getX() + juce::jlimit (0, juce::jmax (0, w), l),
                 r.getY() + juce::jlimit (0, juce::jmax (0, h), t),
                 juce::jmax (0, w - l - ri),
                 juce::jmax (0, h - t - b) };
    }

    int safeLimit (int lo, int hi, int v)
    {
        return lo > hi ? lo : juce::jlimit (lo, hi, v);
    }

    bool regexMatches (const juce::String& pattern, const juce::String& text, bool* invalid = nullptr)
    {
        if (pattern.isEmpty())
            return true;

        try
        {
            const std::regex re (pattern.toStdString(), std::regex::ECMAScript);
            return std::regex_search (text.toStdString(), re);
        }
        catch (const std::exception&)
        {
            if (invalid != nullptr)
                *invalid = true;

            return false;
        }
    }

    juce::String joinIds (const std::vector<WindowId>& list)
    {
        juce::StringArray s;

        for (auto w : list)
            s.add (juce::String ((juce::int64) w));

        return s.joinIntoString (",");
    }

    std::vector<WindowId> parseIds (const juce::String& text)
    {
        std::vector<WindowId> out;

        for (auto& t : juce::StringArray::fromTokens (text, ",", {}))
        {
            const auto v = t.trim().getLargeIntValue();

            if (v > 0 && v <= (juce::int64) std::numeric_limits<WindowId>::max())
                out.push_back ((WindowId) v);
        }

        return out;
    }

    bool isInteger (const juce::String& t)
    {
        const auto s = t.trim();

        if (s.isEmpty())
            return false;

        auto body = (s[0] == '+' || s[0] == '-') ? s.substring (1) : s;
        return body.isNotEmpty() && body.containsOnly ("0123456789");
    }

    bool isNumber (const juce::String& t)
    {
        const auto s = t.trim();

        if (s.isEmpty())
            return false;

        auto body = (s[0] == '+' || s[0] == '-') ? s.substring (1) : s;
        return body.isNotEmpty() && body.containsOnly ("0123456789.") && body.indexOfChar ('.') == body.lastIndexOfChar ('.')
            && body != ".";
    }

    std::optional<std::vector<int>> parseIntList (const juce::String& args, int count)
    {
        auto tokens = juce::StringArray::fromTokens (args, " \t,", {});
        tokens.removeEmptyStrings();

        if (tokens.size() != count)
            return std::nullopt;

        std::vector<int> out;

        for (auto& t : tokens)
        {
            if (! isInteger (t))
                return std::nullopt;

            out.push_back (t.getIntValue());
        }

        return out;
    }

    const MasterOrientation orientationCycle[] = { MasterOrientation::left, MasterOrientation::top, MasterOrientation::right,
                                                   MasterOrientation::bottom, MasterOrientation::center };
}

//==============================================================================
struct WindowManager::Impl
{
    explicit Impl (WindowManager& o) : owner (o) {}

    WindowManager& owner;
    WmSettings settings;
    Rect monitor;
    juce::BorderSize<int> reserved;
    std::optional<Point> cursorHint;                // last known mouse position (not part of the state)

    /** The mouse position for a window that gets tiled on this workspace (it only means something on the visible one). */
    std::optional<Point> cursorFor (WorkspaceId wsId) const
    {
        return wsId == visibleWorkspace() ? cursorHint : std::nullopt;
    }

    std::map<WindowId, Window> windows;
    std::map<GroupId, Group> groups;
    std::map<WorkspaceId, WorkspaceData> workspaces;
    WorkspaceId active = 1, previous = 1;
    bool specialVisible = false;
    WindowId focused = kNoWindow;
    std::vector<WindowId> history;                  // most recent first
    WindowId nextWindowId = 1;
    GroupId nextGroupId = 1;
    std::uint64_t revision = 0;

    //==========================================================================
    // basics

    Rect desktopArea() const
    {
        return { monitor.getX() + reserved.getLeft(), monitor.getY() + reserved.getTop(),
                 juce::jmax (0, monitor.getWidth() - reserved.getLeftAndRight()),
                 juce::jmax (0, monitor.getHeight() - reserved.getTopAndBottom()) };
    }

    int gapsIn() const       { return juce::jmax (0, settings.gapsIn); }
    int gapsOut() const      { return juce::jmax (0, settings.gapsOut); }
    int borderSize() const   { return juce::jmax (0, settings.borderSize); }
    int workspaceCount() const { return juce::jlimit (1, kMaxWorkspaces, settings.workspaceCount); }

    DwindleParams dwindleParams() const
    {
        return { settings.preserveSplit, std::isfinite (settings.splitWidthMultiplier) && settings.splitWidthMultiplier > 0
                                             ? (double) settings.splitWidthMultiplier : 1.0 };
    }

    double newSplitRatio() const    { return clampRatio ((double) settings.defaultSplitRatio / 2.0); }

    WorkspaceId visibleWorkspace() const noexcept   { return specialVisible ? kSpecialWorkspace : active; }

    static bool isValidWorkspaceId (WorkspaceId ws)  { return ws == kSpecialWorkspace || (ws >= 1 && ws <= kMaxWorkspaces); }

    Window* win (WindowId id)
    {
        auto it = windows.find (id);
        return it != windows.end() ? &it->second : nullptr;
    }

    const Window* win (WindowId id) const
    {
        auto it = windows.find (id);
        return it != windows.end() ? &it->second : nullptr;
    }

    WorkspaceData& ws (WorkspaceId id)              { return workspaces[id]; }

    const WorkspaceData* findWs (WorkspaceId id) const
    {
        auto it = workspaces.find (id);
        return it != workspaces.end() ? &it->second : nullptr;
    }

    LayoutKind layoutOf (WorkspaceId id) const
    {
        auto* w = findWs (id);
        return w != nullptr && w->layout.has_value() ? *w->layout : settings.layout;
    }

    double mfactOf (const WorkspaceData& w) const
    {
        return clampRatio (w.master.mfact.value_or ((double) settings.mfact));
    }

    MasterOrientation orientationOf (const WorkspaceData& w) const
    {
        if (w.master.orientation.has_value())
            return *w.master.orientation;

        return parseMasterOrientation (settings.orientation).value_or (MasterOrientation::left);
    }

    WindowId activeMember (GroupId g) const
    {
        auto it = groups.find (g);

        if (it == groups.end() || it->second.members.empty())
            return kNoWindow;

        return it->second.members[(size_t) juce::jlimit (0, (int) it->second.members.size() - 1, it->second.active)];
    }

    /** Not an inactive group member. */
    bool isShown (const Window& w) const
    {
        return w.group == kNoGroup || activeMember (w.group) == w.id;
    }

    /** Member of its workspace's layouts (tiled and shown). */
    bool isInLayout (const Window& w) const
    {
        return ! w.floating && isShown (w);
    }

    WindowId fullscreenOn (WorkspaceId wsId) const
    {
        for (auto& [id, w] : windows)
            if (w.workspace == wsId && w.fullscreen != FullscreenMode::none && isShown (w))
                return id;

        return kNoWindow;
    }

    int historyIndex (WindowId id) const
    {
        for (size_t i = 0; i < history.size(); ++i)
            if (history[i] == id)
                return (int) i;

        return std::numeric_limits<int>::max();
    }

    bool isVisibleNow (WindowId id) const
    {
        auto* w = win (id);

        if (w == nullptr || w->workspace != visibleWorkspace() || ! isShown (*w))
            return false;

        const auto fs = fullscreenOn (w->workspace);
        return fs == kNoWindow || fs == id;
    }

    //==========================================================================
    // focus

    void setFocusRaw (WindowId id)
    {
        focused = id;

        if (id != kNoWindow)
        {
            history.erase (std::remove (history.begin(), history.end(), id), history.end());
            history.insert (history.begin(), id);
        }
    }

    /** The window that gets focus when a workspace becomes visible. */
    WindowId mostRecentShown (WorkspaceId wsId) const
    {
        if (auto fs = fullscreenOn (wsId))
            return fs;

        for (auto id : history)
            if (auto* w = win (id); w != nullptr && w->workspace == wsId && isShown (*w))
                return id;

        for (auto& [id, w] : windows)
            if (w.workspace == wsId && isShown (w))
                return id;

        return kNoWindow;
    }

    /** Dwindle insert target: the most recently focused tiled window of the workspace (its group's tile). */
    WindowId mostRecentTiled (WorkspaceId wsId, WindowId exclude) const
    {
        for (auto id : history)
        {
            auto* w = win (id);

            if (w == nullptr || w->workspace != wsId || w->floating)
                continue;

            const auto rep = isShown (*w) ? id : activeMember (w->group);

            if (rep != exclude && rep != kNoWindow)
                if (auto* r = win (rep); r != nullptr && isInLayout (*r))
                    return rep;
        }

        return kNoWindow;
    }

    void fixFocus()
    {
        if (focused != kNoWindow && ! isVisibleNow (focused))
            setFocusRaw (mostRecentShown (visibleWorkspace()));

        history.erase (std::remove_if (history.begin(), history.end(), [this] (WindowId id) { return win (id) == nullptr; }),
                       history.end());
    }

    void switchTo (WorkspaceId target)
    {
        if (target == kSpecialWorkspace)
        {
            specialVisible = true;
        }
        else
        {
            if (target != active)
            {
                previous = active;
                active = target;
            }

            specialVisible = false;
        }

        setFocusRaw (mostRecentShown (visibleWorkspace()));
    }

    /** Focus with everything that implies: switch workspace, activate group tab, take over fullscreen (monocle). */
    void reveal (WindowId id)
    {
        auto* w = win (id);

        if (w == nullptr)
            return;

        if (w->group != kNoGroup && activeMember (w->group) != id)
            activateGroupMember (w->group, id);

        if (w->workspace != visibleWorkspace())
            switchTo (w->workspace);

        if (auto fs = fullscreenOn (w->workspace); fs != kNoWindow && fs != id)
        {
            w->fullscreen = windows[fs].fullscreen;
            windows[fs].fullscreen = FullscreenMode::none;
        }

        setFocusRaw (id);
    }

    //==========================================================================
    // layout membership

    struct InsertHint
    {
        WindowId target = kNoWindow;                // 0 = the workspace's most recently focused tiled window
        std::optional<Point> cursor;
        std::optional<bool> newFirst;               // side relative to target, direction from the formula
        bool consumePreselect = true;
    };

    void insertDwindle (WindowId id, WorkspaceId wsId, const InsertHint& hint)
    {
        auto& data = ws (wsId);
        auto& tree = data.dwindle;

        if (tree.contains (id))
            return;

        if (tree.isEmpty())
        {
            tree.setSingle (id);

            if (hint.consumePreselect)
                data.preselect.reset();

            return;
        }

        auto target = hint.target;

        if (target == kNoWindow || target == id || ! tree.contains (target))
            target = mostRecentTiled (wsId, id);

        if (target == kNoWindow || ! tree.contains (target))
            target = tree.getWindows().back();

        const auto params = dwindleParams();
        const auto box = tree.getNodeBox (tree.findLeaf (target), desktopArea(), params).value_or (desktopArea());

        bool splitTop = DwindleTree::formulaSplitTop (box, params.splitWidthMultiplier);
        bool newFirst = false;
        bool locked = false;

        if (hint.newFirst.has_value())
        {
            newFirst = *hint.newFirst;
        }
        else if (hint.consumePreselect && data.preselect.has_value())
        {
            const auto dir = *data.preselect;
            splitTop = ! isHorizontal (dir);
            newFirst = dir == Direction::left || dir == Direction::up;
            locked = true;
        }
        else if (settings.smartSplit && hint.cursor.has_value())
        {
            // The triangle between the box's diagonals that holds the cursor picks the edge.
            const auto c = box.toDouble().getCentre();
            const auto dx = (hint.cursor->x - c.x) / juce::jmax (1.0, (double) box.getWidth());
            const auto dy = (hint.cursor->y - c.y) / juce::jmax (1.0, (double) box.getHeight());

            if (std::abs (dx) >= std::abs (dy))
            {
                splitTop = false;
                newFirst = dx < 0;
            }
            else
            {
                splitTop = true;
                newFirst = dy < 0;
            }

            locked = true;
        }
        else if (settings.forceSplit == 1)
        {
            newFirst = true;
        }
        else if (settings.forceSplit == 2)
        {
            newFirst = false;
        }
        else if (hint.cursor.has_value() && box.contains (*hint.cursor))
        {
            const auto c = box.toDouble().getCentre();
            newFirst = splitTop ? hint.cursor->y < c.y : hint.cursor->x < c.x;
        }

        if (hint.consumePreselect)
            data.preselect.reset();

        tree.splitLeaf (target, id, newFirst, splitTop, locked, newSplitRatio());
    }

    void insertMaster (WindowId id, WorkspaceId wsId, const InsertHint& hint)
    {
        auto& ml = ws (wsId).master;

        if (ml.contains (id))
            return;

        if (hint.newFirst.has_value() && hint.target != kNoWindow && ml.contains (hint.target))
        {
            const auto i = ml.indexOf (hint.target);
            ml.insert (id, *hint.newFirst ? i : i + 1);
            return;
        }

        const auto status = settings.newStatus.trim().toLowerCase();
        bool asMaster = status == "master";

        if (status == "inherit")
        {
            auto ref = hint.target != kNoWindow ? hint.target : mostRecentTiled (wsId, id);
            asMaster = ref != kNoWindow && ml.isMaster (ref);
        }

        if (asMaster || ml.windows.empty())
            ml.insert (id, 0);
        else if (settings.newOnTop)
            ml.insert (id, ml.getNumMasters());
        else
            ml.insert (id, ml.size());
    }

    void insertTiled (WindowId id, WorkspaceId wsId, const InsertHint& hint = {})
    {
        insertMaster (id, wsId, hint);       // first: inherit looks at the current master list
        insertDwindle (id, wsId, hint);
    }

    void layoutRemove (WindowId id)
    {
        for (auto& [wsId, data] : workspaces)
        {
            data.dwindle.remove (id);
            data.master.remove (id);
        }
    }

    void layoutReplace (WindowId oldId, WindowId newId)
    {
        for (auto& [wsId, data] : workspaces)
        {
            data.dwindle.replaceWindow (oldId, newId);
            data.master.replaceWindow (oldId, newId);
        }
    }

    //==========================================================================
    // groups

    GroupId createGroup (WindowId id)
    {
        auto& w = windows[id];
        Group g;
        g.id = nextGroupId++;
        g.members = { id };
        g.active = 0;
        groups[g.id] = g;
        w.group = g.id;
        return g.id;
    }

    void activateGroupMember (GroupId gid, WindowId id)
    {
        auto it = groups.find (gid);

        if (it == groups.end())
            return;

        auto& g = it->second;
        const auto old = activeMember (gid);
        const auto idx = (int) (std::find (g.members.begin(), g.members.end(), id) - g.members.begin());

        if (idx >= (int) g.members.size() || old == id)
            return;

        g.active = idx;
        layoutReplace (old, id);

        if (auto* o = win (old); o != nullptr && o->fullscreen != FullscreenMode::none)
        {
            windows[id].fullscreen = o->fullscreen;
            o->fullscreen = FullscreenMode::none;
        }
    }

    /** Takes a window out of its group. If it was the active member, the next (or previous) member takes over its
        layout leaf and is returned; a group of one simply dissolves (the window keeps its leaf). */
    WindowId removeFromGroup (WindowId id)
    {
        auto* w = win (id);

        if (w == nullptr || w->group == kNoGroup)
            return kNoWindow;

        const auto gid = w->group;
        auto it = groups.find (gid);
        w->group = kNoGroup;

        if (it == groups.end())
            return kNoWindow;

        auto& g = it->second;
        const auto idx = (int) (std::find (g.members.begin(), g.members.end(), id) - g.members.begin());

        if (idx >= (int) g.members.size())
            return kNoWindow;

        if (g.members.size() == 1)
        {
            groups.erase (it);
            return kNoWindow;
        }

        const bool wasActive = idx == juce::jlimit (0, (int) g.members.size() - 1, g.active);
        g.members.erase (g.members.begin() + idx);

        if (! wasActive)
        {
            if (idx < g.active)
                --g.active;

            g.active = juce::jlimit (0, (int) g.members.size() - 1, g.active);
            return kNoWindow;
        }

        g.active = juce::jmin (idx, (int) g.members.size() - 1);
        const auto successor = g.members[(size_t) g.active];
        layoutReplace (id, successor);

        if (w->fullscreen != FullscreenMode::none)
        {
            windows[successor].fullscreen = w->fullscreen;
            w->fullscreen = FullscreenMode::none;
        }

        return successor;
    }

    //==========================================================================
    // floating

    Rect clampFloating (Rect r) const
    {
        const auto d = desktopArea();
        const auto w = juce::jmax (120, r.getWidth());
        const auto h = juce::jmax (80, r.getHeight());
        const auto x = safeLimit (d.getX() + 40 - w, d.getRight() - 40, r.getX());
        const auto y = safeLimit (d.getY(), d.getBottom() - 40, r.getY());
        return { x, y, w, h };
    }

    Rect defaultFloatingBounds (const Window& w) const
    {
        auto size = w.preferredSize;

        if (size.x <= 0 || size.y <= 0)
        {
            size = settings.defaultFloatingSize;
        }
        else if (w.resizable)
        {
            // A resizable editor's natural size can be as big as the last tile it had (FabFilter's plugins, for
            // example, remember their last window size): floating at that size would cover the whole workspace.
            const auto d = desktopArea();

            if (d.getWidth() > 0 && d.getHeight() > 0)
                size = { juce::jmin (size.x, d.getWidth() * 3 / 4), juce::jmin (size.y, d.getHeight() * 3 / 4) };
        }

        return clampFloating (Rect (size.x, size.y).withCentre (desktopArea().getCentre()));
    }

    //==========================================================================
    // geometry

    Rect cellFor (Rect box) const
    {
        const auto d = desktopArea();
        const auto gi = gapsIn(), go = gapsOut();
        const auto l = std::abs (box.getX() - d.getX()) <= 1 ? go : gi;
        const auto t = std::abs (box.getY() - d.getY()) <= 1 ? go : gi;
        const auto r = std::abs (box.getRight() - d.getRight()) <= 1 ? go : gi;
        const auto b = std::abs (box.getBottom() - d.getBottom()) <= 1 ? go : gi;
        return shrinkClamped (box, l, t, r, b);
    }

    Rect frameFromCell (Rect cell) const
    {
        const auto bs = borderSize();
        return shrinkClamped (cell, bs, bs, bs, bs);
    }

    std::map<WindowId, Rect> layoutBoxes (WorkspaceId wsId) const
    {
        std::map<WindowId, Rect> out;
        auto* data = findWs (wsId);

        if (data == nullptr)
            return out;

        if (layoutOf (wsId) == LayoutKind::dwindle)
        {
            for (auto& [id, box] : data->dwindle.computeBoxes (desktopArea(), dwindleParams()))
                out[id] = box;
        }
        else
        {
            for (auto& c : data->master.layout (desktopArea(), mfactOf (*data), orientationOf (*data)))
                out[c.id] = c.box;
        }

        return out;
    }

    std::vector<Placement> computePlacements (bool ignoreFullscreen) const
    {
        std::vector<Placement> out;
        out.reserve (windows.size());

        const auto desk = desktopArea();
        const auto visibleWs = visibleWorkspace();

        std::set<WorkspaceId> used;

        for (auto& [id, w] : windows)
            used.insert (w.workspace);

        for (auto wsId : used)
        {
            const auto boxes = layoutBoxes (wsId);
            const auto fs = ignoreFullscreen ? kNoWindow : fullscreenOn (wsId);

            std::vector<WindowId> onWs, shown, floats, tiled;

            for (auto& [id, w] : windows)
            {
                if (w.workspace != wsId)
                    continue;

                onWs.push_back (id);

                if (isShown (w))
                {
                    shown.push_back (id);
                    (w.floating ? floats : tiled).push_back (id);
                }
            }

            const bool onlyOne = settings.noGapsWhenOnly && shown.size() == 1 && tiled.size() == 1;

            // Floating stacking: least recently focused lowest.
            std::sort (floats.begin(), floats.end(), [this] (WindowId a, WindowId b)
            {
                const auto ha = historyIndex (a), hb = historyIndex (b);
                return ha != hb ? ha > hb : a < b;
            });

            int tiledRank = 0;

            for (auto id : onWs)
            {
                const auto& w = windows.at (id);
                const auto rep = isShown (w) ? id : activeMember (w.group);
                const auto* r = win (rep);

                if (r == nullptr)
                    r = &w;

                Placement p;
                p.id = id;
                p.workspace = wsId;
                p.floating = w.floating;
                p.pseudo = w.pseudo;
                p.fullscreen = w.fullscreen;
                p.focused = id == focused;

                if (w.group != kNoGroup)
                {
                    if (auto it = groups.find (w.group); it != groups.end())
                    {
                        p.groupMembers = it->second.members;
                        p.groupActive = juce::jlimit (0, (int) p.groupMembers.size() - 1, it->second.active);
                    }
                }

                const auto mode = ignoreFullscreen ? FullscreenMode::none : r->fullscreen;

                if (mode == FullscreenMode::fullscreen)
                {
                    p.cell = p.frame = monitor;
                    p.drawBorder = false;
                    p.zOrder = 1000;
                }
                else if (mode == FullscreenMode::maximize)
                {
                    const auto go = gapsOut();
                    p.cell = shrinkClamped (desk, go, go, go, go);
                    p.frame = frameFromCell (p.cell);
                    p.zOrder = 1000;
                }
                else if (r->floating)
                {
                    p.cell = p.frame = clampFloating (r->floatingBounds.isEmpty() ? defaultFloatingBounds (*r)
                                                                                   : r->floatingBounds);
                    const auto rank = (int) (std::find (floats.begin(), floats.end(), rep) - floats.begin());
                    p.zOrder = 100 + juce::jmin (rank, 899);
                }
                else
                {
                    auto it = boxes.find (rep);
                    const auto box = it != boxes.end() ? it->second : desk;

                    if (onlyOne)
                    {
                        p.cell = p.frame = desk;
                        p.drawBorder = false;
                    }
                    else
                    {
                        p.cell = cellFor (box);
                        p.frame = frameFromCell (p.cell);
                    }

                    if (r->pseudo && r->preferredSize.x > 0 && r->preferredSize.y > 0)
                    {
                        const auto avail = p.frame;
                        const auto pw = juce::jmin (r->preferredSize.x, avail.getWidth());
                        const auto ph = juce::jmin (r->preferredSize.y, avail.getHeight());
                        p.frame = { avail.getX() + (avail.getWidth() - pw) / 2, avail.getY() + (avail.getHeight() - ph) / 2, pw, ph };
                    }

                    p.zOrder = juce::jmin (tiledRank++, 99);
                }

                p.visible = wsId == visibleWs && isShown (w) && (fs == kNoWindow || rep == fs);

                if (wsId == kSpecialWorkspace)
                    p.zOrder += 2000;

                out.push_back (std::move (p));
            }
        }

        std::stable_sort (out.begin(), out.end(), [] (const Placement& a, const Placement& b)
        {
            return a.zOrder != b.zOrder ? a.zOrder < b.zOrder : a.id < b.id;
        });

        return out;
    }

    //==========================================================================
    // neighbours (SPEC 3.5)

    WindowId findNeighbour (WindowId from, Direction dir, bool tiledOnly) const
    {
        const auto all = computePlacements (true);
        const Placement* self = nullptr;

        for (auto& p : all)
            if (p.id == from)
                self = &p;

        if (self == nullptr)
            return kNoWindow;

        const auto f = self->frame;

        struct Cand { WindowId id; int dist; int overlap; double centre; int recency; };
        std::vector<Cand> cands;

        for (auto& p : all)
        {
            if (p.id == from || ! p.visible || p.workspace != self->workspace || (tiledOnly && p.floating))
                continue;

            const auto c = p.frame;
            int dist = 0, overlap = 0;
            bool beyond = false;

            switch (dir)
            {
                case Direction::left:  beyond = c.getRight() <= f.getX() + 2;      dist = f.getX() - c.getRight(); break;
                case Direction::right: beyond = c.getX() >= f.getRight() - 2;      dist = c.getX() - f.getRight(); break;
                case Direction::up:    beyond = c.getBottom() <= f.getY() + 2;     dist = f.getY() - c.getBottom(); break;
                case Direction::down:  beyond = c.getY() >= f.getBottom() - 2;     dist = c.getY() - f.getBottom(); break;
            }

            if (! beyond)
                continue;

            if (isHorizontal (dir))
                overlap = juce::jmin (c.getBottom(), f.getBottom()) - juce::jmax (c.getY(), f.getY());
            else
                overlap = juce::jmin (c.getRight(), f.getRight()) - juce::jmax (c.getX(), f.getX());

            cands.push_back ({ p.id, dist, overlap, c.toDouble().getCentre().getDistanceFrom (f.toDouble().getCentre()),
                               historyIndex (p.id) });
        }

        if (std::any_of (cands.begin(), cands.end(), [] (const Cand& c) { return c.overlap > 0; }))
            cands.erase (std::remove_if (cands.begin(), cands.end(), [] (const Cand& c) { return c.overlap <= 0; }), cands.end());

        if (cands.empty())
            return kNoWindow;

        return std::min_element (cands.begin(), cands.end(), [] (const Cand& a, const Cand& b)
        {
            if (a.dist != b.dist)        return a.dist < b.dist;
            if (a.overlap != b.overlap)  return a.overlap > b.overlap;
            if (a.centre != b.centre)    return a.centre < b.centre;
            return a.recency < b.recency;
        })->id;
    }

    /** Tiled layout order of a workspace, then floating windows (by id). Shown windows only. */
    std::vector<WindowId> cycleOrder (WorkspaceId wsId) const
    {
        std::vector<WindowId> out;

        if (auto* data = findWs (wsId))
            out = layoutOf (wsId) == LayoutKind::dwindle ? data->dwindle.getWindows() : data->master.windows;

        for (auto& [id, w] : windows)
            if (w.workspace == wsId && w.floating && isShown (w))
                out.push_back (id);

        return out;
    }

    //==========================================================================
    // workspace argument parsing

    struct WsTarget
    {
        std::optional<WorkspaceId> ws;              // nullopt with empty error = nothing to do
        juce::String error;
    };

    WsTarget resolveWorkspace (const juce::String& argIn) const
    {
        const auto arg = argIn.trim().toLowerCase();
        const auto count = workspaceCount();

        if (arg.isEmpty())
            return { std::nullopt, "missing workspace" };

        if (arg == "special" || arg.startsWith ("special:"))
            return { kSpecialWorkspace, {} };

        if (arg == "previous")
            return { previous, {} };

        if (arg == "empty")
        {
            for (int i = 1; i <= count; ++i)
                if (std::none_of (windows.begin(), windows.end(), [i] (auto& kv) { return kv.second.workspace == i; }))
                    return { i, {} };

            return {};
        }

        if (arg.startsWith ("e") && isInteger (arg.substring (1)) && (arg[1] == '+' || arg[1] == '-'))
        {
            const auto delta = arg.substring (1).getIntValue();
            std::vector<WorkspaceId> occupied;

            for (int i = 1; i <= kMaxWorkspaces; ++i)
                if (std::any_of (windows.begin(), windows.end(), [i] (auto& kv) { return kv.second.workspace == i; }))
                    occupied.push_back (i);

            if (occupied.empty() || delta == 0)
                return {};

            // Position of the active workspace among the occupied ones (or between them).
            auto current = active;
            auto steps = std::abs (delta);

            for (int s = 0; s < steps; ++s)
            {
                if (delta > 0)
                {
                    auto it = std::upper_bound (occupied.begin(), occupied.end(), current);
                    current = it != occupied.end() ? *it : occupied.front();
                }
                else
                {
                    auto it = std::lower_bound (occupied.begin(), occupied.end(), current);
                    current = it != occupied.begin() ? *(it - 1) : occupied.back();
                }
            }

            return { current, {} };
        }

        if ((arg.startsWith ("+") || arg.startsWith ("-")) && isInteger (arg))
            return { juce::jlimit (1, count, active + arg.getIntValue()), {} };

        if (isInteger (arg))
        {
            const auto n = arg.getIntValue();

            if (n < 1 || n > count)
                return { std::nullopt, "workspace " + arg + " out of range 1.." + juce::String (count) };

            return { n, {} };
        }

        return { std::nullopt, "bad workspace '" + argIn.trim() + "'" };
    }

    //==========================================================================
    // window creation

    WindowId createWindow (const WindowSpec& spec)
    {
        WindowId id = spec.forcedId;

        if (id == kNoWindow || windows.count (id) != 0)
            id = nextWindowId;

        while (windows.count (id) != 0)
            ++id;

        nextWindowId = juce::jmax (nextWindowId, id + 1);

        // Rules: all matching rules apply in order; later ones override earlier ones.
        std::optional<bool> ruleFloat, rulePseudo;
        std::optional<WorkspaceId> ruleWs;
        bool ruleSilent = false, ruleCenter = false, ruleGroup = false, ruleNoFocus = false;
        std::optional<Point> ruleSize;
        std::optional<FullscreenMode> ruleFs;

        for (auto& rule : settings.rules)
        {
            if (! regexMatches (rule.classRegex, spec.klass) || ! regexMatches (rule.titleRegex, spec.title))
                continue;

            const auto effect = rule.effect.trim().toLowerCase();
            auto args = juce::StringArray::fromTokens (rule.args, " \t,", {});
            args.removeEmptyStrings();

            if (effect == "float")            ruleFloat = true;
            else if (effect == "tile")        ruleFloat = false;
            else if (effect == "pseudo")      rulePseudo = true;
            else if (effect == "center")      ruleCenter = true;
            else if (effect == "fullscreen")  ruleFs = FullscreenMode::fullscreen;
            else if (effect == "maximize")    ruleFs = FullscreenMode::maximize;
            else if (effect == "group")       ruleGroup = true;
            else if (effect == "nofocus")     ruleNoFocus = true;
            else if (effect == "size")
            {
                if (args.size() >= 2 && isInteger (args[0]) && isInteger (args[1]))
                    ruleSize = Point (juce::jmax (1, args[0].getIntValue()), juce::jmax (1, args[1].getIntValue()));
            }
            else if (effect == "workspace" && ! args.isEmpty())
            {
                const auto a = args[0].toLowerCase();

                if (a == "special" || a.startsWith ("special:"))
                    ruleWs = kSpecialWorkspace;
                else if (isInteger (a) && a.getIntValue() >= 1 && a.getIntValue() <= workspaceCount())
                    ruleWs = a.getIntValue();

                ruleSilent = args.size() > 1 && args[1].equalsIgnoreCase ("silent");
            }
        }

        Window w;
        w.id = id;
        w.title = spec.title;
        w.klass = spec.klass;
        w.preferredSize = spec.preferredSize;
        w.resizable = spec.resizable;

        WorkspaceId target = visibleWorkspace();

        if (spec.workspace.has_value() && isValidWorkspaceId (*spec.workspace))
            target = *spec.workspace;
        else if (ruleWs.has_value())
            target = *ruleWs;

        w.workspace = target;
        w.floating = spec.floating.value_or (ruleFloat.value_or (false));
        w.pseudo = spec.pseudo.value_or (rulePseudo.value_or (false));

        if (ruleSize.has_value())
            w.floatingBounds = Rect (ruleSize->x, ruleSize->y).withCentre (desktopArea().getCentre());

        juce::ignoreUnused (ruleCenter);    // floating windows open centred anyway

        windows[id] = w;
        auto& nw = windows[id];

        if (auto fs = fullscreenOn (target))
            windows[fs].fullscreen = FullscreenMode::none;

        const bool wantFocus = spec.focus && ! ruleNoFocus;
        bool joined = false;

        // Joining the focused window's group: always with the "group" rule (which makes a group if there is none),
        // and - Hyprland's group:auto_group - whenever the focused window already is in a group.
        if (! nw.floating && focused != kNoWindow)
        {
            auto& f = windows[focused];

            if (f.workspace == target && ! f.floating
                && (ruleGroup || (settings.autoGroup && spec.autoGroup && f.group != kNoGroup)))
            {
                const auto gid = f.group != kNoGroup ? f.group : createGroup (focused);
                auto& g = groups[gid];
                nw.group = gid;

                if (wantFocus)
                {
                    const auto old = activeMember (gid);
                    g.members.push_back (id);
                    g.active = (int) g.members.size() - 1;
                    layoutReplace (old, id);
                }
                else
                {
                    g.members.push_back (id);   // a background tab: the focused member stays the visible one
                }

                joined = true;
            }
        }

        if (! joined)
        {
            if (nw.floating)
                nw.floatingBounds = nw.floatingBounds.isEmpty() ? defaultFloatingBounds (nw) : clampFloating (nw.floatingBounds);
            else
                insertTiled (id, target, { kNoWindow, spec.cursor.has_value() ? spec.cursor : cursorFor (target), std::nullopt, true });
        }

        if (ruleFs.has_value() && ! (joined && ! wantFocus))   // a background tab can't be fullscreen
            nw.fullscreen = *ruleFs;

        if (wantFocus && ruleWs.has_value() && ! ruleSilent && ! spec.workspace.has_value() && target != visibleWorkspace())
            switchTo (target);

        if (wantFocus && target == visibleWorkspace())
            setFocusRaw (id);

        return id;
    }

    bool closeWindow (WindowId id)
    {
        auto* w = win (id);

        if (w == nullptr)
            return false;

        const auto wsId = w->workspace;
        const bool wasFocused = focused == id;
        const auto successor = removeFromGroup (id);

        layoutRemove (id);
        history.erase (std::remove (history.begin(), history.end(), id), history.end());
        windows.erase (id);

        if (wasFocused)
        {
            focused = kNoWindow;

            if (successor != kNoWindow)
                setFocusRaw (successor);
            else if (wsId == visibleWorkspace())
                setFocusRaw (mostRecentShown (wsId));
        }

        return true;
    }

    //==========================================================================
    // floating / tiled transitions

    void makeFloating (WindowId id)
    {
        auto& w = windows[id];

        if (w.floating)
            return;

        w.fullscreen = FullscreenMode::none;

        if (w.group != kNoGroup)
            removeFromGroup (id);

        layoutRemove (id);
        w.floating = true;
        w.floatingBounds = w.floatingBounds.isEmpty() ? defaultFloatingBounds (w) : clampFloating (w.floatingBounds);
    }

    void makeTiled (WindowId id)
    {
        auto& w = windows[id];

        if (! w.floating)
            return;

        w.fullscreen = FullscreenMode::none;
        w.floating = false;
        insertTiled (id, w.workspace, { mostRecentTiled (w.workspace, id), cursorFor (w.workspace), std::nullopt, true });
    }

    void moveToWorkspace (WindowId id, WorkspaceId target, bool silent)
    {
        auto& w = windows[id];
        const auto source = w.workspace;

        if (target == source)
            return;

        std::vector<WindowId> members { id };

        if (w.group != kNoGroup)
            if (auto it = groups.find (w.group); it != groups.end())
                members = it->second.members;

        const auto rep = isShown (w) ? id : activeMember (w.group);
        const bool tiled = ! w.floating;

        if (tiled)
            layoutRemove (rep);

        if (auto fs = fullscreenOn (target))
            windows[fs].fullscreen = FullscreenMode::none;

        for (auto m : members)
            if (auto* mw = win (m))
                mw->workspace = target;

        if (tiled)
            insertTiled (rep, target);

        const bool sourceVisible = source == visibleWorkspace();

        if (silent)
        {
            if (sourceVisible && focused == id)
                setFocusRaw (mostRecentShown (visibleWorkspace()));
        }
        else
        {
            switchTo (target);
            reveal (id);
        }
    }

    //==========================================================================
    // dwindle / master operations on the focused window

    DwindleNode* leafOf (WindowId id)
    {
        auto* w = win (id);
        return w != nullptr ? ws (w->workspace).dwindle.findLeaf (id) : nullptr;
    }

    bool toggleSplit (WindowId id)
    {
        auto& tree = ws (windows[id].workspace).dwindle;
        auto* leaf = tree.findLeaf (id);

        if (leaf == nullptr || leaf->parent == nullptr)
            return false;

        auto* parent = leaf->parent;
        const auto params = dwindleParams();
        const auto box = tree.getNodeBox (parent, desktopArea(), params).value_or (desktopArea());
        parent->splitTop = ! DwindleTree::effectiveSplitTop (*parent, box, params);
        parent->locked = true;
        return true;
    }

    bool swapSplit (WindowId id)
    {
        auto& tree = ws (windows[id].workspace).dwindle;
        auto* leaf = tree.findLeaf (id);

        if (leaf == nullptr || leaf->parent == nullptr)
            return false;

        std::swap (leaf->parent->children[0], leaf->parent->children[1]);
        return true;
    }

    void resizeTiled (WindowId id, int dx, int dy)
    {
        auto& w = windows[id];
        auto& data = ws (w.workspace);

        if (layoutOf (w.workspace) == LayoutKind::dwindle)
        {
            auto& tree = data.dwindle;
            const auto params = dwindleParams();
            const auto desk = desktopArea();

            auto adjust = [&] (int delta, bool wantTop)
            {
                if (delta == 0)
                    return;

                for (auto* node = tree.findLeaf (id); node != nullptr && node->parent != nullptr; node = node->parent)
                {
                    auto* p = node->parent;
                    const auto box = tree.getNodeBox (p, desk, params).value_or (desk);

                    if (DwindleTree::effectiveSplitTop (*p, box, params) != wantTop)
                        continue;

                    const auto len = wantTop ? box.getHeight() : box.getWidth();

                    if (len > 0)
                    {
                        const auto d = (double) delta / len;
                        p->ratio = clampRatio (p->ratio + (node->indexInParent() == 0 ? d : -d));
                    }

                    return;
                }
            };

            adjust (dx, false);
            adjust (dy, true);
            return;
        }

        auto& ml = data.master;

        if (! ml.contains (id))
            return;

        const auto numStack = ml.size() - ml.getNumMasters();
        const auto o = MasterLayout::effectiveOrientation (orientationOf (data), numStack);
        const bool vertical = MasterLayout::stacksVertically (o);
        const auto desk = desktopArea();
        const auto dMf = vertical ? dx : dy;
        const auto dWeight = vertical ? dy : dx;

        if (dMf != 0)
        {
            const auto total = vertical ? desk.getWidth() : desk.getHeight();

            if (total > 0)
            {
                // "Grow" semantics like dwindle: positive values grow the window, whatever the orientation.
                const auto delta = (double) dMf / total;
                data.master.mfact = clampRatio (mfactOf (data) + (ml.isMaster (id) ? delta : -delta));
            }
        }

        if (dWeight != 0)
        {
            for (auto& c : ml.layout (desk, mfactOf (data), orientationOf (data)))
            {
                if (c.id != id)
                    continue;

                const auto len = vertical ? c.box.getHeight() : c.box.getWidth();

                if (len > 0)
                    ml.setWeight (id, ml.getWeight (id) * juce::jmax (1, len + dWeight) / (double) len);
            }
        }
    }

    //==========================================================================
    DispatchResult layoutMessage (const juce::String& args)
    {
        DispatchResult r;
        r.handled = true;

        auto tokens = juce::StringArray::fromTokens (args.trim(), " \t", {});
        tokens.removeEmptyStrings();

        if (tokens.isEmpty())
        {
            r.error = "layoutmsg: missing message";
            return r;
        }

        const auto msg = tokens[0].toLowerCase();
        const auto rest = tokens.joinIntoString (" ", 1).trim();
        const auto wsId = visibleWorkspace();
        const auto kind = layoutOf (wsId);
        const auto f = focused;

        static const juce::StringArray dwindleMsgs { "togglesplit", "swapsplit", "preselect" };
        static const juce::StringArray masterMsgs { "swapwithmaster", "focusmaster", "addmaster", "removemaster",
                                                    "orientationleft", "orientationright", "orientationtop",
                                                    "orientationbottom", "orientationcenter", "orientationnext",
                                                    "orientationprev", "mfact", "cyclenext", "cycleprev",
                                                    "swapnext", "swapprev", "rollnext", "rollprev" };

        if (! dwindleMsgs.contains (msg) && ! masterMsgs.contains (msg))
        {
            r.error = "layoutmsg: unknown message '" + tokens[0] + "'";
            return r;
        }

        if (kind == LayoutKind::dwindle)
        {
            if (! dwindleMsgs.contains (msg))
                return r;       // a master message on a dwindle workspace: ignored

            if (msg == "preselect")
            {
                const auto d = parseDirection (rest);

                if (! d.has_value())
                {
                    r.error = "layoutmsg preselect: bad direction '" + rest + "'";
                    return r;
                }

                ws (wsId).preselect = *d;
                return r;
            }

            if (f == kNoWindow || windows[f].floating)
                return r;

            if (msg == "togglesplit")  toggleSplit (f);
            else                       swapSplit (f);

            return r;
        }

        if (! masterMsgs.contains (msg))
            return r;           // a dwindle message on a master workspace: ignored

        auto& data = ws (wsId);
        auto& ml = data.master;
        const bool inList = f != kNoWindow && ml.contains (f);

        if (msg == "mfact")
        {
            auto parts = juce::StringArray::fromTokens (rest, " \t", {});
            parts.removeEmptyStrings();
            const bool exact = ! parts.isEmpty() && parts[0].equalsIgnoreCase ("exact");
            const auto value = exact ? parts[1] : parts[0];

            if (parts.isEmpty() || ! isNumber (value) || (exact && parts.size() < 2))
            {
                r.error = "layoutmsg mfact: bad value '" + rest + "'";
                return r;
            }

            const bool relative = ! exact && (value.startsWith ("+") || value.startsWith ("-"));
            const auto v = value.getDoubleValue();
            data.master.mfact = clampRatio (relative ? mfactOf (data) + v : v);
            return r;
        }

        if (msg.startsWith ("orientation"))
        {
            const auto current = orientationOf (data);
            const auto suffix = msg.fromFirstOccurrenceOf ("orientation", false, false);

            if (suffix == "next" || suffix == "prev")
            {
                int idx = 0;

                for (int i = 0; i < 5; ++i)
                    if (orientationCycle[i] == current)
                        idx = i;

                idx = (idx + (suffix == "next" ? 1 : 4)) % 5;
                ml.orientation = orientationCycle[idx];
            }
            else
            {
                ml.orientation = parseMasterOrientation (suffix);
            }

            return r;
        }

        if (msg == "addmaster")
        {
            if (ml.getNumMasters() + 1 < ml.size())      // Hyprland keeps at least one stack window
                ml.nMasters = ml.getNumMasters() + 1;

            return r;
        }

        if (msg == "removemaster")
        {
            if (ml.getNumMasters() > 1)
                ml.nMasters = ml.getNumMasters() - 1;

            return r;
        }

        if (msg == "focusmaster")
        {
            if (! ml.windows.empty())
                reveal (ml.windows.front());

            return r;
        }

        if (! inList)
            return r;

        const auto n = ml.size();
        const auto idx = ml.indexOf (f);

        if (msg == "swapwithmaster")
        {
            if (n < 2)
                return r;

            const auto mode = rest.toLowerCase();
            const auto other = idx == 0 ? ml.windows[(size_t) (ml.getNumMasters() < n ? ml.getNumMasters() : 1)]
                                        : ml.windows.front();
            ml.swapWindows (f, other);

            if (mode == "master")       reveal (ml.windows.front());
            else if (mode == "child")   reveal (ml.windows.front() == f ? other : f);
            return r;
        }

        if (msg == "cyclenext" || msg == "cycleprev")
        {
            reveal (ml.windows[(size_t) ((idx + (msg == "cyclenext" ? 1 : n - 1)) % n)]);
            return r;
        }

        if (msg == "swapnext" || msg == "swapprev")
        {
            ml.swapWindows (f, ml.windows[(size_t) ((idx + (msg == "swapnext" ? 1 : n - 1)) % n)]);
            return r;
        }

        if (msg == "rollnext" || msg == "rollprev")
        {
            if (n < 2)
                return r;

            if (msg == "rollnext")
                std::rotate (ml.windows.begin(), ml.windows.begin() + 1, ml.windows.end());
            else
                std::rotate (ml.windows.begin(), ml.windows.end() - 1, ml.windows.end());

            reveal (ml.windows.front());
            return r;
        }

        return r;
    }

    //==========================================================================
    DispatchResult dispatch (const juce::String& nameIn, const juce::String& argsIn)
    {
        DispatchResult r;
        r.handled = true;

        const auto name = nameIn.trim().toLowerCase();
        const auto args = argsIn.trim();
        const auto f = focused;
        auto* fw = win (f);

        auto needDirection = [&] (std::optional<Direction>& out)
        {
            out = parseDirection (args);

            if (! out.has_value())
                r.error = name + ": bad direction '" + args + "'";

            return out.has_value();
        };

        if (name == "movefocus")
        {
            std::optional<Direction> d;

            if (needDirection (d) && fw != nullptr)
                if (auto n = findNeighbour (f, *d, false))
                    reveal (n);
        }
        else if (name == "movewindow")
        {
            std::optional<Direction> d;

            if (! needDirection (d) || fw == nullptr)
                return r;

            if (fw->floating)
            {
                auto b = fw->floatingBounds;
                const auto delta = Point (*d == Direction::left ? -50 : *d == Direction::right ? 50 : 0,
                                          *d == Direction::up ? -50 : *d == Direction::down ? 50 : 0);
                fw->floatingBounds = clampFloating (b + delta);
                return r;
            }

            auto& data = ws (fw->workspace);
            const auto n = findNeighbour (f, *d, true);

            if (layoutOf (fw->workspace) == LayoutKind::master)
            {
                if (n != kNoWindow)
                    data.master.swapWindows (f, n);

                return r;
            }

            auto& tree = data.dwindle;

            if (! tree.contains (f))
                return r;

            if (n != kNoWindow && tree.contains (n))
            {
                tree.remove (f);
                tree.splitLeaf (n, f, *d == Direction::left || *d == Direction::up, ! isHorizontal (*d), true, newSplitRatio());
            }
            else if (n == kNoWindow && tree.size() > 1)
            {
                tree.remove (f);
                tree.addAtEdge (f, *d, newSplitRatio());
            }
        }
        else if (name == "swapwindow")
        {
            std::optional<Direction> d;

            if (! needDirection (d) || fw == nullptr || fw->floating)
                return r;

            if (auto n = findNeighbour (f, *d, true))
            {
                auto& data = ws (fw->workspace);

                if (layoutOf (fw->workspace) == LayoutKind::master)
                    data.master.swapWindows (f, n);
                else
                    data.dwindle.swapWindows (f, n);
            }
        }
        else if (name == "togglefloating" || name == "setfloating" || name == "settiled")
        {
            if (fw == nullptr)
                return r;

            const bool toFloat = name == "togglefloating" ? ! fw->floating : name == "setfloating";

            if (toFloat)
                makeFloating (f);
            else
                makeTiled (f);
        }
        else if (name == "fullscreen")
        {
            FullscreenMode mode;

            if (args.isEmpty() || args == "0")  mode = FullscreenMode::fullscreen;
            else if (args == "1")               mode = FullscreenMode::maximize;
            else
            {
                r.error = "fullscreen: expected 0 or 1, got '" + args + "'";
                return r;
            }

            if (fw == nullptr)
                return r;

            if (fw->fullscreen == mode)
            {
                fw->fullscreen = FullscreenMode::none;
            }
            else
            {
                if (auto other = fullscreenOn (fw->workspace); other != kNoWindow && other != f)
                    windows[other].fullscreen = FullscreenMode::none;

                fw->fullscreen = mode;
            }
        }
        else if (name == "pseudo")
        {
            if (fw != nullptr && settings.pseudotile && ! fw->floating)
                fw->pseudo = ! fw->pseudo;
        }
        else if (name == "togglesplit" || name == "swapsplit")
        {
            if (fw != nullptr && ! fw->floating && layoutOf (fw->workspace) == LayoutKind::dwindle)
            {
                if (name == "togglesplit")  toggleSplit (f);
                else                        swapSplit (f);
            }
        }
        else if (name == "resizeactive" || name == "moveactive")
        {
            const bool exact = args.startsWithIgnoreCase ("exact");
            const auto values = parseIntList (exact ? args.substring (5) : args, 2);

            if (! values.has_value())
            {
                r.error = name + ": expected two integers, got '" + args + "'";
                return r;
            }

            if (fw == nullptr)
                return r;

            const auto a = (*values)[0], b = (*values)[1];

            if (fw->floating)
            {
                auto bounds = fw->floatingBounds;

                if (name == "resizeactive")
                    bounds = exact ? bounds.withSize (a, b) : bounds.withSize (bounds.getWidth() + a, bounds.getHeight() + b);
                else
                    bounds = exact ? bounds.withPosition (a, b) : bounds.translated (a, b);

                fw->floatingBounds = clampFloating (bounds);
            }
            else if (name == "resizeactive" && ! exact)
            {
                resizeTiled (f, a, b);
            }
        }
        else if (name == "centerwindow")
        {
            if (fw != nullptr && fw->floating)
                fw->floatingBounds = clampFloating (fw->floatingBounds.withCentre (desktopArea().getCentre()));
        }
        else if (name == "workspace")
        {
            const auto t = resolveWorkspace (args);
            r.error = t.error;

            if (! t.ws.has_value())
                return r;

            if (*t.ws == kSpecialWorkspace)
            {
                if (! specialVisible)
                    switchTo (kSpecialWorkspace);
            }
            else if (*t.ws != active || specialVisible)
            {
                switchTo (*t.ws);
            }
        }
        else if (name == "movetoworkspace" || name == "movetoworkspacesilent")
        {
            const auto t = resolveWorkspace (args);
            r.error = t.error;

            if (t.ws.has_value() && fw != nullptr)
                moveToWorkspace (f, *t.ws, name == "movetoworkspacesilent");
        }
        else if (name == "togglespecialworkspace")
        {
            specialVisible = ! specialVisible;
            setFocusRaw (mostRecentShown (visibleWorkspace()));
        }
        else if (name == "togglegroup")
        {
            if (fw == nullptr || fw->floating)
                return r;

            if (fw->group == kNoGroup)
            {
                createGroup (f);
                return r;
            }

            const auto gid = fw->group;
            const auto g = groups[gid];
            const auto activeIdx = juce::jlimit (0, (int) g.members.size() - 1, g.active);
            const auto a = g.members[(size_t) activeIdx];
            const auto wsId = windows[a].workspace;
            groups.erase (gid);

            for (auto m : g.members)
                windows[m].group = kNoGroup;

            auto cur = a;

            for (int i = activeIdx - 1; i >= 0; --i)
            {
                insertTiled (g.members[(size_t) i], wsId, { cur, std::nullopt, true, false });
                cur = g.members[(size_t) i];
            }

            cur = a;

            for (int i = activeIdx + 1; i < (int) g.members.size(); ++i)
            {
                insertTiled (g.members[(size_t) i], wsId, { cur, std::nullopt, false, false });
                cur = g.members[(size_t) i];
            }
        }
        else if (name == "changegroupactive")
        {
            if (fw == nullptr || fw->group == kNoGroup)
                return r;

            auto& g = groups[fw->group];
            const auto n = (int) g.members.size();
            int idx = g.active;
            const auto a = args.toLowerCase();

            if (a.isEmpty() || a == "f" || a == "forward")  idx = (g.active + 1) % n;
            else if (a == "b" || a == "back")               idx = (g.active - 1 + n) % n;
            else if (isInteger (a) && a.getIntValue() >= 1 && a.getIntValue() <= n)  idx = a.getIntValue() - 1;
            else
            {
                r.error = "changegroupactive: bad argument '" + args + "'";
                return r;
            }

            const auto target = g.members[(size_t) idx];
            activateGroupMember (fw->group, target);
            setFocusRaw (target);
        }
        else if (name == "moveintogroup")
        {
            std::optional<Direction> d;

            if (! needDirection (d) || fw == nullptr || fw->floating)
                return r;

            const auto n = findNeighbour (f, *d, true);

            if (n == kNoWindow)
                return r;

            auto& nw = windows[n];

            if (nw.group != kNoGroup && nw.group == fw->group)
                return r;

            const auto gid = nw.group != kNoGroup ? nw.group : createGroup (n);

            if (fw->group != kNoGroup)
                removeFromGroup (f);

            layoutRemove (f);
            fw->fullscreen = FullscreenMode::none;

            auto& g = groups[gid];
            const auto old = activeMember (gid);
            g.members.push_back (f);
            g.active = (int) g.members.size() - 1;
            fw->group = gid;
            layoutReplace (old, f);
            setFocusRaw (f);
        }
        else if (name == "moveoutofgroup")
        {
            if (fw == nullptr || fw->group == kNoGroup)
                return r;

            const auto successor = removeFromGroup (f);

            if (successor != kNoWindow)
                insertTiled (f, fw->workspace, { successor, std::nullopt, false, false });

            setFocusRaw (f);
        }
        else if (name == "cyclenext")
        {
            const auto order = cycleOrder (visibleWorkspace());

            if (order.empty())
                return r;

            const bool prev = args.equalsIgnoreCase ("prev") || args.equalsIgnoreCase ("b");
            const auto it = std::find (order.begin(), order.end(), f);
            const auto n = (int) order.size();
            int idx;

            if (it == order.end())
                idx = prev ? n - 1 : 0;
            else
                idx = ((int) (it - order.begin()) + (prev ? n - 1 : 1)) % n;

            reveal (order[(size_t) idx]);
        }
        else if (name == "focuswindow")
        {
            const auto colon = args.indexOfChar (':');
            const auto key = colon > 0 ? args.substring (0, colon).trim().toLowerCase() : juce::String();
            const auto value = colon > 0 ? args.substring (colon + 1).trim() : args;
            WindowId found = kNoWindow;

            if (key == "id" || (key.isEmpty() && isInteger (value)))
            {
                const auto id = (WindowId) value.getLargeIntValue();

                if (win (id) != nullptr)
                    found = id;
            }
            else if (key == "title" || key == "class" || key.isEmpty())
            {
                bool invalid = false;
                std::vector<WindowId> order (history.begin(), history.end());

                for (auto& [id, w] : windows)
                    if (std::find (order.begin(), order.end(), id) == order.end())
                        order.push_back (id);

                for (auto id : order)
                {
                    auto& w = windows[id];

                    if (regexMatches (value, key == "class" ? w.klass : w.title, &invalid))
                    {
                        found = id;
                        break;
                    }
                }

                if (invalid)
                {
                    r.error = "focuswindow: invalid regex '" + value + "'";
                    return r;
                }
            }
            else
            {
                r.error = "focuswindow: expected id:N, title:regex or class:regex";
                return r;
            }

            if (found == kNoWindow)
                r.error = "focuswindow: no window matches '" + args + "'";
            else
                reveal (found);
        }
        else if (name == "focuscurrentorlast")
        {
            WindowId target = kNoWindow;

            if (! history.empty())
                target = (history.front() == f && history.size() > 1) ? history[1]
                       : (history.front() != f ? history.front() : kNoWindow);

            if (target != kNoWindow)
                reveal (target);
        }
        else if (name == "bringactivetotop")
        {
            if (fw != nullptr && fw->floating)
                setFocusRaw (f);
        }
        else if (name == "layoutmsg")
        {
            return layoutMessage (args);
        }
        else if (name == "setlayout")
        {
            const auto wsId = visibleWorkspace();
            const auto current = layoutOf (wsId);
            std::optional<LayoutKind> kind;

            if (args.equalsIgnoreCase ("toggle") || args.isEmpty())
                kind = current == LayoutKind::dwindle ? LayoutKind::master : LayoutKind::dwindle;
            else
                kind = parseLayoutKind (args);

            if (! kind.has_value())
            {
                r.error = "setlayout: expected dwindle, master or toggle, got '" + args + "'";
                return r;
            }

            if (*kind != current)
                ws (wsId).layout = *kind;
        }
        else
        {
            r.handled = false;
        }

        return r;
    }

    //==========================================================================
    // mouse helpers

    std::optional<SplitHandle> hitTestSplit (Point p, int tol) const
    {
        const auto wsId = visibleWorkspace();
        auto* data = findWs (wsId);

        if (data == nullptr || fullscreenOn (wsId) != kNoWindow)
            return std::nullopt;

        const auto desk = desktopArea();
        const auto gi = gapsIn();
        std::optional<SplitHandle> best;
        int bestDepth = -1, bestDist = std::numeric_limits<int>::max();

        if (layoutOf (wsId) == LayoutKind::dwindle)
        {
            data->dwindle.visit (desk, dwindleParams(), [&] (DwindleNode& node, Rect box, bool top)
            {
                if (node.isLeaf())
                    return;

                const auto [a, b] = DwindleTree::splitBox (box, top, node.ratio);
                juce::ignoreUnused (a);
                int depth = 0;

                for (auto* n = node.parent; n != nullptr; n = n->parent)
                    ++depth;

                const auto dist = top ? std::abs (p.y - b.getY()) : std::abs (p.x - b.getX());
                const bool along = top ? (p.x >= box.getX() && p.x <= box.getRight())
                                       : (p.y >= box.getY() && p.y <= box.getBottom());

                if (dist > tol || ! along)
                    return;

                if (depth > bestDepth || (depth == bestDepth && dist < bestDist))
                {
                    SplitHandle h;
                    h.workspace = wsId;
                    h.layout = LayoutKind::dwindle;
                    h.nodeId = node.id;
                    h.horizontalBoundary = top;
                    h.box = box;
                    h.gapRect = top ? Rect (box.getX(), b.getY() - gi, box.getWidth(), 2 * gi)
                                    : Rect (b.getX() - gi, box.getY(), 2 * gi, box.getHeight());
                    best = h;
                    bestDepth = depth;
                    bestDist = dist;
                }
            });

            return best;
        }

        for (auto& b : data->master.boundaries (desk, mfactOf (*data), orientationOf (*data)))
        {
            const auto& l = b.line;
            const auto dist = b.horizontal ? std::abs (p.y - l.getY()) : std::abs (p.x - l.getX());
            const bool along = b.horizontal ? (p.x >= l.getX() && p.x <= l.getRight())
                                            : (p.y >= l.getY() && p.y <= l.getBottom());

            if (dist > tol || ! along || dist >= bestDist)
                continue;

            SplitHandle h;
            h.workspace = wsId;
            h.layout = LayoutKind::master;
            h.nodeId = b.nodeId;
            h.horizontalBoundary = b.horizontal;
            h.box = b.box;
            h.gapRect = b.horizontal ? Rect (l.getX(), l.getY() - gi, l.getWidth(), 2 * gi)
                                     : Rect (l.getX() - gi, l.getY(), 2 * gi, l.getHeight());
            best = h;
            bestDist = dist;
        }

        return best;
    }

    void dragSplit (const SplitHandle& h, Point p)
    {
        auto it = workspaces.find (h.workspace);

        if (it == workspaces.end())
            return;

        auto& data = it->second;
        const auto desk = desktopArea();

        if (h.layout == LayoutKind::dwindle)
        {
            auto* node = data.dwindle.findNode (h.nodeId);

            if (node == nullptr || node->isLeaf())
                return;

            const auto params = dwindleParams();
            const auto box = data.dwindle.getNodeBox (node, desk, params).value_or (h.box);
            const bool top = DwindleTree::effectiveSplitTop (*node, box, params);
            const auto len = top ? box.getHeight() : box.getWidth();

            if (len > 0)
                node->ratio = clampRatio ((top ? p.y - box.getY() : p.x - box.getX()) / (double) len);

            return;
        }

        auto& ml = data.master;

        if (h.nodeId < 0)
        {
            const auto o = MasterLayout::effectiveOrientation (orientationOf (data), ml.size() - ml.getNumMasters());
            const auto w = (double) desk.getWidth(), hh = (double) desk.getHeight();
            double mf = mfactOf (data);

            switch (o)
            {
                case MasterOrientation::left:   if (w > 0)  mf = (p.x - desk.getX()) / w; break;
                case MasterOrientation::right:  if (w > 0)  mf = (desk.getRight() - p.x) / w; break;
                case MasterOrientation::top:    if (hh > 0) mf = (p.y - desk.getY()) / hh; break;
                case MasterOrientation::bottom: if (hh > 0) mf = (desk.getBottom() - p.y) / hh; break;
                case MasterOrientation::center:
                    if (w > 0)
                    {
                        const bool leftEdge = h.gapRect.getCentreX() < desk.getCentreX();
                        mf = leftEdge ? (w - 2.0 * (p.x - desk.getX())) / w : (2.0 * (p.x - desk.getX()) - w) / w;
                    }
                    break;
            }

            ml.mfact = clampRatio (mf);
            return;
        }

        if (h.nodeId >= ml.size())
            return;

        const auto cells = ml.layout (desk, mfactOf (data), orientationOf (data));
        const auto first = ml.windows[(size_t) h.nodeId];
        const MasterCell* a = nullptr;
        const MasterCell* b = nullptr;

        for (auto& c : cells)
        {
            if (c.id == first)
                a = &c;
            else if (a != nullptr && b == nullptr && c.column == a->column)
                b = &c;
        }

        if (a == nullptr || b == nullptr)
            return;

        const bool vertical = h.horizontalBoundary;
        const auto start = vertical ? a->box.getY() : a->box.getX();
        const auto end = vertical ? b->box.getBottom() : b->box.getRight();

        if (end <= start)
            return;

        const auto frac = juce::jlimit (0.05, 0.95, ((vertical ? p.y : p.x) - start) / (double) (end - start));
        const auto total = ml.getWeight (a->id) + ml.getWeight (b->id);
        ml.setWeight (a->id, total * frac);
        ml.setWeight (b->id, total * (1.0 - frac));
    }

    DropTarget computeDropTarget (WindowId dragged, Point p) const
    {
        DropTarget t;
        const auto all = computePlacements (false);

        for (auto it = all.rbegin(); it != all.rend(); ++it)
        {
            const auto& pl = *it;

            if (! pl.visible || pl.id == dragged || pl.floating || pl.fullscreen != FullscreenMode::none
                || ! pl.cell.contains (p))
                continue;

            const auto c = pl.cell.toDouble();
            const auto w = juce::jmax (1.0, c.getWidth()), h = juce::jmax (1.0, c.getHeight());
            const double dl = (p.x - c.getX()) / w, dr = (c.getRight() - p.x) / w;
            const double dt = (p.y - c.getY()) / h, db = (c.getBottom() - p.y) / h;

            t.target = pl.id;
            t.zone = DropZone::center;
            double best = 0.3;

            auto consider = [&] (double d, DropZone z)
            {
                if (d < best)
                {
                    best = d;
                    t.zone = z;
                }
            };

            consider (dl, DropZone::left);
            consider (dr, DropZone::right);
            consider (dt, DropZone::top);
            consider (db, DropZone::bottom);

            const auto cell = pl.cell;

            switch (t.zone)
            {
                case DropZone::left:   t.highlight = cell.withWidth (cell.getWidth() / 2); break;
                case DropZone::right:  t.highlight = cell.withTrimmedLeft (cell.getWidth() / 2); break;
                case DropZone::top:    t.highlight = cell.withHeight (cell.getHeight() / 2); break;
                case DropZone::bottom: t.highlight = cell.withTrimmedTop (cell.getHeight() / 2); break;
                case DropZone::center:
                case DropZone::none:   t.highlight = cell; break;
            }

            return t;
        }

        return t;
    }

    bool dropWindow (WindowId dragged, const DropTarget& t)
    {
        auto* d = win (dragged);
        auto* tw = win (t.target);

        if (d == nullptr || tw == nullptr || dragged == t.target || d->floating || tw->floating
            || d->workspace != tw->workspace || ! isInLayout (*d) || ! isInLayout (*tw) || t.zone == DropZone::none)
            return false;

        auto& data = ws (d->workspace);
        const bool master = layoutOf (d->workspace) == LayoutKind::master;

        if (t.zone == DropZone::center)
            return master ? data.master.swapWindows (dragged, t.target) : data.dwindle.swapWindows (dragged, t.target);

        const bool before = t.zone == DropZone::left || t.zone == DropZone::top;

        if (master)
        {
            auto& ml = data.master;
            const auto weight = ml.getWeight (dragged);
            ml.remove (dragged);
            const auto i = ml.indexOf (t.target);
            ml.insert (dragged, before ? i : i + 1);
            ml.setWeight (dragged, weight);
            return true;
        }

        const bool top = t.zone == DropZone::top || t.zone == DropZone::bottom;
        data.dwindle.remove (dragged);
        return data.dwindle.splitLeaf (t.target, dragged, before, top, true, newSplitRatio());
    }

    //==========================================================================
    // state

    juce::ValueTree toTree() const
    {
        juce::ValueTree v (ids::wm);
        v.setProperty (ids::version, 1, nullptr);
        v.setProperty (ids::active, active, nullptr);
        v.setProperty (ids::previous, previous, nullptr);
        v.setProperty (ids::specialVisible, specialVisible, nullptr);
        v.setProperty (ids::focused, (juce::int64) focused, nullptr);
        v.setProperty (ids::nextWindowId, (juce::int64) nextWindowId, nullptr);
        v.setProperty (ids::nextGroupId, (juce::int64) nextGroupId, nullptr);
        v.setProperty (ids::history, joinIds (history), nullptr);

        for (auto& [id, w] : windows)
        {
            juce::ValueTree c (ids::window);
            c.setProperty (ids::id, (juce::int64) id, nullptr);
            c.setProperty (ids::workspace, w.workspace, nullptr);
            c.setProperty (ids::title, w.title, nullptr);
            c.setProperty (ids::klass, w.klass, nullptr);
            c.setProperty (ids::floating, w.floating, nullptr);
            c.setProperty (ids::pseudo, w.pseudo, nullptr);
            c.setProperty (ids::fullscreen, (int) w.fullscreen, nullptr);
            c.setProperty (ids::fx, w.floatingBounds.getX(), nullptr);
            c.setProperty (ids::fy, w.floatingBounds.getY(), nullptr);
            c.setProperty (ids::fw, w.floatingBounds.getWidth(), nullptr);
            c.setProperty (ids::fh, w.floatingBounds.getHeight(), nullptr);
            c.setProperty (ids::pw, w.preferredSize.x, nullptr);
            c.setProperty (ids::ph, w.preferredSize.y, nullptr);
            c.setProperty (ids::resizable, w.resizable, nullptr);
            c.setProperty (ids::group, (juce::int64) w.group, nullptr);
            v.appendChild (c, nullptr);
        }

        for (auto& [gid, g] : groups)
        {
            juce::ValueTree c (ids::groupNode);
            c.setProperty (ids::id, (juce::int64) gid, nullptr);
            c.setProperty (ids::members, joinIds (g.members), nullptr);
            c.setProperty (ids::activeIndex, g.active, nullptr);
            v.appendChild (c, nullptr);
        }

        for (auto& [wsId, data] : workspaces)
        {
            if (data.isDefault())
                continue;

            juce::ValueTree c (ids::workspaceNode);
            c.setProperty (ids::id, wsId, nullptr);

            if (data.layout.has_value())
                c.setProperty (ids::layout, juce::String (toString (*data.layout)), nullptr);

            if (data.preselect.has_value())
                c.setProperty (ids::preselect, juce::String (toString (*data.preselect)), nullptr);

            c.appendChild (data.dwindle.toValueTree(), nullptr);
            c.appendChild (data.master.toValueTree(), nullptr);
            v.appendChild (c, nullptr);
        }

        return v;
    }

    void resetModel()
    {
        windows.clear();
        groups.clear();
        workspaces.clear();
        active = previous = 1;
        specialVisible = false;
        focused = kNoWindow;
        history.clear();
        nextWindowId = 1;
        nextGroupId = 1;
    }

    void fromTree (const juce::ValueTree& v)
    {
        resetModel();

        if (! v.isValid())
            return;

        auto clampWs = [] (int wsId) { return isValidWorkspaceId (wsId) ? wsId : 1; };

        for (const auto& c : v)
        {
            if (! c.hasType (ids::window))
                continue;

            const auto idv = (juce::int64) c.getProperty (ids::id, 0);

            if (idv <= 0 || idv > (juce::int64) std::numeric_limits<WindowId>::max() || windows.count ((WindowId) idv) != 0)
                continue;

            Window w;
            w.id = (WindowId) idv;
            w.workspace = clampWs ((int) c.getProperty (ids::workspace, 1));
            w.title = c.getProperty (ids::title).toString();
            w.klass = c.getProperty (ids::klass).toString();
            w.floating = (bool) c.getProperty (ids::floating, false);
            w.pseudo = (bool) c.getProperty (ids::pseudo, false);
            const auto fs = (int) c.getProperty (ids::fullscreen, -1);
            w.fullscreen = fs == 0 ? FullscreenMode::fullscreen : fs == 1 ? FullscreenMode::maximize : FullscreenMode::none;
            w.floatingBounds = { (int) c.getProperty (ids::fx, 0), (int) c.getProperty (ids::fy, 0),
                                 juce::jmax (0, (int) c.getProperty (ids::fw, 0)), juce::jmax (0, (int) c.getProperty (ids::fh, 0)) };
            w.preferredSize = { juce::jmax (0, (int) c.getProperty (ids::pw, 0)), juce::jmax (0, (int) c.getProperty (ids::ph, 0)) };
            w.resizable = (bool) c.getProperty (ids::resizable, true);
            w.group = (GroupId) (juce::int64) c.getProperty (ids::group, 0);
            windows[w.id] = w;
        }

        for (const auto& c : v)
        {
            if (! c.hasType (ids::groupNode))
                continue;

            const auto gid = (GroupId) (juce::int64) c.getProperty (ids::id, 0);

            if (gid == kNoGroup || groups.count (gid) != 0)
                continue;

            Group g;
            g.id = gid;

            for (auto m : parseIds (c.getProperty (ids::members).toString()))
            {
                auto* w = win (m);

                if (w == nullptr || w->floating || w->group != gid
                    || std::find (g.members.begin(), g.members.end(), m) != g.members.end()
                    || (! g.members.empty() && windows[g.members.front()].workspace != w->workspace))
                    continue;

                g.members.push_back (m);
            }

            if (g.members.empty())
                continue;

            g.active = juce::jlimit (0, (int) g.members.size() - 1, (int) c.getProperty (ids::activeIndex, 0));
            groups[gid] = g;
        }

        for (auto& [id, w] : windows)
        {
            if (w.group == kNoGroup)
                continue;

            auto it = groups.find (w.group);

            if (it == groups.end() || std::find (it->second.members.begin(), it->second.members.end(), id) == it->second.members.end())
                w.group = kNoGroup;
        }

        for (const auto& c : v)
        {
            if (! c.hasType (ids::workspaceNode))
                continue;

            const auto wsId = (int) c.getProperty (ids::id, 0);

            if (! isValidWorkspaceId (wsId) || workspaces.count (wsId) != 0)
                continue;

            auto& data = workspaces[wsId];

            if (c.hasProperty (ids::layout))
                data.layout = parseLayoutKind (c.getProperty (ids::layout).toString());

            if (c.hasProperty (ids::preselect))
                data.preselect = parseDirection (c.getProperty (ids::preselect).toString());

            std::set<WindowId> seenDwindle, seenMaster;

            auto accept = [this, wsId] (std::set<WindowId>& seen, WindowId w)
            {
                auto* wp = win (w);
                return wp != nullptr && wp->workspace == wsId && isInLayout (*wp) && seen.insert (w).second;
            };

            data.dwindle.fromValueTree (c.getChildWithName (ids::dwindle),
                                        [&] (WindowId w) { return accept (seenDwindle, w); });
            data.master.fromValueTree (c.getChildWithName (ids::master),
                                       [&] (WindowId w) { return accept (seenMaster, w); });
        }

        // Windows missing from a layout (garbage / older state) get inserted like new windows.
        for (auto& [id, w] : windows)
        {
            if (! isInLayout (w))
                continue;

            auto& data = ws (w.workspace);

            if (! data.master.contains (id))
                insertMaster (id, w.workspace, { kNoWindow, std::nullopt, std::nullopt, false });

            if (! data.dwindle.contains (id))
                insertDwindle (id, w.workspace, { kNoWindow, std::nullopt, std::nullopt, false });
        }

        active = juce::jlimit (1, kMaxWorkspaces, (int) v.getProperty (ids::active, 1));
        previous = juce::jlimit (1, kMaxWorkspaces, (int) v.getProperty (ids::previous, 1));
        specialVisible = (bool) v.getProperty (ids::specialVisible, false);

        for (auto id : parseIds (v.getProperty (ids::history).toString()))
            if (win (id) != nullptr && std::find (history.begin(), history.end(), id) == history.end())
                history.push_back (id);

        std::uint64_t maxId = 0;
        std::uint64_t maxGroup = 0;

        for (auto& [id, w] : windows)
            maxId = juce::jmax (maxId, (std::uint64_t) id);

        for (auto& [gid, g] : groups)
            maxGroup = juce::jmax (maxGroup, (std::uint64_t) gid);

        nextWindowId = (WindowId) juce::jmax ((std::uint64_t) (juce::int64) v.getProperty (ids::nextWindowId, 1), maxId + 1);
        nextGroupId = (GroupId) juce::jmax ((std::uint64_t) (juce::int64) v.getProperty (ids::nextGroupId, 1), maxGroup + 1);

        // At most one fullscreen window per workspace.
        std::set<WorkspaceId> fsSeen;

        for (auto& [id, w] : windows)
            if (w.fullscreen != FullscreenMode::none && (! isShown (w) || ! fsSeen.insert (w.workspace).second))
                w.fullscreen = FullscreenMode::none;

        const auto f = (WindowId) (juce::int64) v.getProperty (ids::focused, 0);
        focused = win (f) != nullptr ? f : kNoWindow;
        fixFocus();
    }

    //==========================================================================
    bool commit (const juce::ValueTree& before)
    {
        fixFocus();

        if (before.isEquivalentTo (toTree()))
            return false;

        notify();
        return true;
    }

    void notify()
    {
        ++revision;

        if (owner.onChange)
            owner.onChange();
    }
};

//==============================================================================
WindowManager::WindowManager() : impl (std::make_unique<Impl> (*this)) {}
WindowManager::~WindowManager() = default;

void WindowManager::setSettings (const WmSettings& s)
{
    impl->settings = s;
    impl->notify();
}

const WmSettings& WindowManager::getSettings() const noexcept      { return impl->settings; }

void WindowManager::setMonitor (Rect monitor, juce::BorderSize<int> reserved)
{
    if (monitor == impl->monitor && reserved == impl->reserved)
        return;

    impl->monitor = monitor.withWidth (juce::jmax (0, monitor.getWidth())).withHeight (juce::jmax (0, monitor.getHeight()));
    impl->reserved = reserved;

    for (auto& [id, w] : impl->windows)
        if (w.floating && ! w.floatingBounds.isEmpty())
            w.floatingBounds = impl->clampFloating (w.floatingBounds);

    impl->notify();
}

Rect WindowManager::getMonitorArea() const noexcept    { return impl->monitor; }
Rect WindowManager::getDesktopArea() const noexcept    { return impl->desktopArea(); }

void WindowManager::setCursorPosition (std::optional<Point> position) noexcept   { impl->cursorHint = position; }
std::optional<Point> WindowManager::getCursorPosition() const noexcept           { return impl->cursorHint; }

WindowId WindowManager::createWindow (const WindowSpec& spec)
{
    const auto before = impl->toTree();
    const auto id = impl->createWindow (spec);
    impl->commit (before);
    return id;
}

bool WindowManager::closeWindow (WindowId id)
{
    const auto before = impl->toTree();

    if (! impl->closeWindow (id))
        return false;

    impl->commit (before);
    return true;
}

const Window* WindowManager::getWindow (WindowId id) const             { return impl->win (id); }

std::vector<WindowId> WindowManager::getWindowIds() const
{
    std::vector<WindowId> out;

    for (auto& [id, w] : impl->windows)
        out.push_back (id);

    return out;
}

std::vector<WindowId> WindowManager::getWindowsOnWorkspace (WorkspaceId wsId) const
{
    std::vector<WindowId> out;

    for (auto& [id, w] : impl->windows)
        if (w.workspace == wsId)
            out.push_back (id);

    return out;
}

int WindowManager::getNumWindows() const                                { return (int) impl->windows.size(); }

const Group* WindowManager::getGroup (GroupId g) const
{
    auto it = impl->groups.find (g);
    return it != impl->groups.end() ? &it->second : nullptr;
}

void WindowManager::setTitle (WindowId id, const juce::String& title)
{
    if (auto* w = impl->win (id); w != nullptr && w->title != title)
    {
        w->title = title;
        impl->notify();
    }
}

void WindowManager::setPreferredSize (WindowId id, Point size, bool resizable)
{
    auto* w = impl->win (id);

    if (w == nullptr)
        return;

    const auto before = impl->toTree();
    w->preferredSize = { juce::jmax (0, size.x), juce::jmax (0, size.y) };
    w->resizable = resizable;

    if (w->floating && ! w->floatingBounds.isEmpty() && size.x > 0 && size.y > 0)
        w->floatingBounds = impl->clampFloating (w->floatingBounds.withSize (size.x, size.y));

    impl->commit (before);
}

WorkspaceId WindowManager::getActiveWorkspace() const noexcept      { return impl->active; }
WorkspaceId WindowManager::getPreviousWorkspace() const noexcept    { return impl->previous; }
bool WindowManager::isSpecialVisible() const noexcept               { return impl->specialVisible; }

std::vector<WorkspaceId> WindowManager::getOccupiedWorkspaces() const
{
    std::set<WorkspaceId> s;

    for (auto& [id, w] : impl->windows)
        s.insert (w.workspace);

    return { s.begin(), s.end() };      // kSpecialWorkspace (-98) sorts first
}

LayoutKind WindowManager::getLayout (WorkspaceId wsId) const        { return impl->layoutOf (wsId); }
WindowId WindowManager::getFocusedWindow() const noexcept           { return impl->focused; }

void WindowManager::focusWindow (WindowId id)
{
    if (impl->win (id) == nullptr)
        return;

    const auto before = impl->toTree();
    impl->reveal (id);
    impl->commit (before);
}

std::vector<WindowId> WindowManager::getFocusHistory() const        { return impl->history; }

WindowManager::DispatchResult WindowManager::dispatch (const juce::String& dispatcher, const juce::String& args)
{
    const auto before = impl->toTree();
    auto result = impl->dispatch (dispatcher, args);

    if (result.handled)
        result.changed = impl->commit (before);

    return result;
}

std::vector<Placement> WindowManager::computePlacements() const     { return impl->computePlacements (false); }

std::optional<Placement> WindowManager::getPlacement (WindowId id) const
{
    for (auto& p : impl->computePlacements (false))
        if (p.id == id)
            return p;

    return std::nullopt;
}

WindowId WindowManager::windowAt (Point p, int tolerance) const
{
    const auto all = impl->computePlacements (false);

    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (it->visible && it->frame.expanded (tolerance).contains (p))
            return it->id;

    return kNoWindow;
}

std::optional<SplitHandle> WindowManager::hitTestSplit (Point p, int tolerance) const
{
    return impl->hitTestSplit (p, tolerance);
}

void WindowManager::dragSplit (const SplitHandle& h, Point p)
{
    const auto before = impl->toTree();
    impl->dragSplit (h, p);
    impl->commit (before);
}

DropTarget WindowManager::computeDropTarget (WindowId dragged, Point p) const
{
    return impl->computeDropTarget (dragged, p);
}

bool WindowManager::dropWindow (WindowId dragged, const DropTarget& t)
{
    const auto before = impl->toTree();
    const auto ok = impl->dropWindow (dragged, t);
    impl->commit (before);
    return ok;
}

void WindowManager::setFloatingBounds (WindowId id, Rect r)
{
    auto* w = impl->win (id);

    if (w == nullptr)
        return;

    const auto before = impl->toTree();
    w->floatingBounds = impl->clampFloating (r);
    impl->commit (before);
}

juce::ValueTree WindowManager::toValueTree() const                  { return impl->toTree(); }

void WindowManager::fromValueTree (const juce::ValueTree& v)
{
    impl->fromTree (v);
    impl->notify();
}

void WindowManager::clear()
{
    impl->resetModel();
    impl->notify();
}

std::uint64_t WindowManager::getRevision() const noexcept           { return impl->revision; }

} // namespace tr::wm
