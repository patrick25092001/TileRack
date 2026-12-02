// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Shared helpers for the window-manager tests (Tests/unit/wm).

#include "framework/TestFramework.h"
#include "wm/WindowManager.h"

#include <map>
#include <set>

namespace tr::wm::test
{

/** 1600x900 monitor with a 32 px bar at the top: desktop area (0, 32, 1600, 868). */
inline void setStandardMonitor (WindowManager& wm)
{
    wm.setMonitor ({ 0, 0, 1600, 900 }, juce::BorderSize<int> (32, 0, 0, 0));
}

inline WmSettings defaultSettings()
{
    WmSettings s;
    s.gapsIn = 5;
    s.gapsOut = 20;
    s.borderSize = 2;
    return s;
}

struct Fixture
{
    WindowManager wm;

    explicit Fixture (const WmSettings& s = defaultSettings())
    {
        wm.setSettings (s);
        setStandardMonitor (wm);
    }

    WindowId add (const juce::String& title = "Plugin", const juce::String& klass = "Vendor")
    {
        WindowSpec spec;
        spec.title = title;
        spec.klass = klass;
        return wm.createWindow (spec);
    }

    WindowId addSpec (WindowSpec spec)
    {
        return wm.createWindow (spec);
    }

    WindowId addFloating (Point preferred = {}, const juce::String& title = "Float")
    {
        WindowSpec spec;
        spec.title = title;
        spec.floating = true;
        spec.preferredSize = preferred;
        return wm.createWindow (spec);
    }

    WindowId addAt (Point cursor)
    {
        WindowSpec spec;
        spec.title = "Plugin";
        spec.cursor = cursor;
        return wm.createWindow (spec);
    }

    WindowManager::DispatchResult run (const juce::String& dispatcher, const juce::String& args = {})
    {
        return wm.dispatch (dispatcher, args);
    }

    Placement place (WindowId id) const
    {
        return wm.getPlacement (id).value_or (Placement {});
    }

    Rect frame (WindowId id) const  { return place (id).frame; }
    Rect cell (WindowId id) const   { return place (id).cell; }
    bool visible (WindowId id) const { return place (id).visible; }
};

inline juce::String str (Rect r)
{
    return r.toString();
}

#define CHECK_RECT(actual, x, y, w, h)  CHECK_EQ (tr::wm::test::str (actual), tr::wm::test::str (tr::wm::Rect (x, y, w, h)))

/** Window ids referenced by layouts in a toValueTree() snapshot: workspace -> (dwindle leaves, master list). */
struct LayoutRefs
{
    std::map<int, std::vector<WindowId>> dwindle, master;
};

inline void collectDwindleLeaves (const juce::ValueTree& node, std::vector<WindowId>& out)
{
    if (! node.hasType ("NODE"))
        return;

    if (node.getNumChildren() == 0)
    {
        out.push_back ((WindowId) (juce::int64) node.getProperty ("window"));
        return;
    }

    for (const auto& c : node)
        collectDwindleLeaves (c, out);
}

inline LayoutRefs layoutRefs (const WindowManager& wm)
{
    LayoutRefs refs;
    const auto tree = wm.toValueTree();

    for (const auto& c : tree)
    {
        if (! c.hasType ("WORKSPACE"))
            continue;

        const int ws = c.getProperty ("id");
        auto& d = refs.dwindle[ws];
        auto& m = refs.master[ws];

        for (const auto& n : c.getChildWithName ("DWINDLE"))
            collectDwindleLeaves (n, d);

        for (const auto& w : c.getChildWithName ("MASTER"))
            m.push_back ((WindowId) (juce::int64) w.getProperty ("id"));
    }

    return refs;
}

/** Checks every structural invariant; returns a description of the first problems found (empty = fine). */
inline juce::String checkInvariants (const WindowManager& wm, bool strictGeometry = true)
{
    juce::StringArray problems;
    const auto refs = layoutRefs (wm);
    const auto ids = wm.getWindowIds();
    const auto desk = wm.getDesktopArea();

    std::map<WindowId, int> inDwindle, inMaster;

    for (auto& [ws, list] : refs.dwindle)
        for (auto id : list)
        {
            ++inDwindle[id];
            auto* w = wm.getWindow (id);

            if (w == nullptr)               problems.add ("dwindle leaf for unknown window " + juce::String (id));
            else if (w->workspace != ws)    problems.add ("dwindle leaf " + juce::String (id) + " on wrong workspace");
        }

    for (auto& [ws, list] : refs.master)
        for (auto id : list)
        {
            ++inMaster[id];
            auto* w = wm.getWindow (id);

            if (w == nullptr)               problems.add ("master entry for unknown window " + juce::String (id));
            else if (w->workspace != ws)    problems.add ("master entry " + juce::String (id) + " on wrong workspace");
        }

    for (auto id : ids)
    {
        auto* w = wm.getWindow (id);

        if (w == nullptr || w->id != id)
        {
            problems.add ("id mismatch " + juce::String (id));
            continue;
        }

        bool inactiveMember = false;

        if (w->group != kNoGroup)
        {
            auto* g = wm.getGroup (w->group);

            if (g == nullptr)
                problems.add ("window " + juce::String (id) + " in missing group");
            else
            {
                if (std::find (g->members.begin(), g->members.end(), id) == g->members.end())
                    problems.add ("window " + juce::String (id) + " not listed in its group");

                if (g->active < 0 || g->active >= (int) g->members.size())
                    problems.add ("group active index out of range");
                else
                    inactiveMember = g->members[(size_t) g->active] != id;
            }

            if (w->floating)
                problems.add ("floating window " + juce::String (id) + " is grouped");
        }

        const bool shouldBeInLayout = ! w->floating && ! inactiveMember;
        const auto d = inDwindle[id], m = inMaster[id];

        if (shouldBeInLayout && (d != 1 || m != 1))
            problems.add ("window " + juce::String (id) + " in " + juce::String (d) + " dwindle / " + juce::String (m) + " master leaves");

        if (! shouldBeInLayout && (d != 0 || m != 0))
            problems.add ("window " + juce::String (id) + " (floating/inactive) has layout leaves");
    }

    const auto placements = wm.computePlacements();

    if (placements.size() != ids.size())
        problems.add ("placement count " + juce::String ((int) placements.size()) + " != windows " + juce::String ((int) ids.size()));

    std::vector<Rect> tiledFrames;
    int lastZ = std::numeric_limits<int>::min();

    for (auto& p : placements)
    {
        if (p.zOrder < lastZ)
            problems.add ("placements not sorted by zOrder");

        lastZ = p.zOrder;

        if (p.frame.getWidth() < 0 || p.frame.getHeight() < 0 || p.cell.getWidth() < 0 || p.cell.getHeight() < 0)
            problems.add ("negative size for " + juce::String (p.id));

        if (p.visible && p.workspace != (wm.isSpecialVisible() ? kSpecialWorkspace : wm.getActiveWorkspace()))
            problems.add ("window " + juce::String (p.id) + " visible on a hidden workspace");

        if (p.visible && ! p.floating && p.fullscreen == FullscreenMode::none)
        {
            const auto f = p.frame;

            if (strictGeometry && (f.getX() < desk.getX() || f.getY() < desk.getY() || f.getRight() > desk.getRight()
                                   || f.getBottom() > desk.getBottom()))
                problems.add ("tiled frame " + juce::String (p.id) + " " + f.toString() + " outside desktop " + desk.toString());

            for (auto& other : tiledFrames)
                if (other.intersects (f) && ! other.getIntersection (f).isEmpty())
                    problems.add ("tiled frames overlap: " + other.toString() + " / " + f.toString());

            tiledFrames.push_back (f);
        }
    }

    const auto focused = wm.getFocusedWindow();

    if (focused != kNoWindow)
    {
        auto p = wm.getPlacement (focused);

        if (! p.has_value())
            problems.add ("focused window does not exist");
        else if (! p->visible)
            problems.add ("focused window " + juce::String (focused) + " is not visible");
    }

    std::set<WindowId> seen;

    for (auto id : wm.getFocusHistory())
        if (wm.getWindow (id) == nullptr || ! seen.insert (id).second)
            problems.add ("bad focus history entry " + juce::String (id));

    problems.removeDuplicates (false);
    return problems.joinIntoString ("; ");
}

/** Placements reduced to a comparable string. */
inline juce::String describePlacements (const WindowManager& wm)
{
    juce::StringArray out;

    for (auto& p : wm.computePlacements())
        out.add (juce::String (p.id) + (p.visible ? " V " : " h ") + p.frame.toString() + " | " + p.cell.toString()
                 + " ws" + juce::String (p.workspace) + " z" + juce::String (p.zOrder) + (p.focused ? " F" : "")
                 + (p.floating ? " fl" : "") + (p.pseudo ? " ps" : "") + " fs" + juce::String ((int) p.fullscreen)
                 + (p.drawBorder ? "" : " nb") + " g" + juce::String ((int) p.groupMembers.size()) + "/" + juce::String (p.groupActive));

    return out.joinIntoString ("\n") + "\nactive=" + juce::String (wm.getActiveWorkspace())
         + " special=" + juce::String ((int) wm.isSpecialVisible()) + " focused=" + juce::String (wm.getFocusedWindow());
}

/** Picks and runs one random dispatcher (used by the state and fuzz tests). */
inline void randomStep (Fixture& f, juce::Random& rng, std::vector<juce::String>* log = nullptr)
{
    static const char* dirs[] = { "l", "r", "u", "d" };
    const auto dir = juce::String (dirs[rng.nextInt (4)]);
    auto ids = f.wm.getWindowIds();
    auto anyId = [&] { return ids.empty() ? (WindowId) 1 : ids[(size_t) rng.nextInt ((int) ids.size())]; };

    juce::String name, args;

    switch (rng.nextInt (40))
    {
        case 0: case 1: case 2: case 3:
        {
            if (ids.size() < 14)
            {
                WindowSpec spec;
                spec.title = "P" + juce::String (rng.nextInt (5));
                spec.klass = "K" + juce::String (rng.nextInt (3));
                spec.floating = rng.nextInt (6) == 0 ? std::optional<bool> (true) : std::nullopt;
                spec.preferredSize = rng.nextBool() ? Point (200 + rng.nextInt (900), 150 + rng.nextInt (700)) : Point();
                spec.pseudo = rng.nextInt (8) == 0 ? std::optional<bool> (true) : std::nullopt;
                spec.focus = rng.nextInt (8) != 0;

                if (rng.nextBool())
                    spec.cursor = Point (rng.nextInt (1700) - 50, rng.nextInt (1000) - 50);

                f.wm.createWindow (spec);

                if (log != nullptr)
                    log->push_back ("create");
            }
            return;
        }
        case 4: case 5:
            if (! ids.empty())
            {
                const auto id = rng.nextBool() ? f.wm.getFocusedWindow() : anyId();
                f.wm.closeWindow (id);

                if (log != nullptr)
                    log->push_back ("close " + juce::String (id));
            }
            return;
        case 6:  name = "movefocus"; args = dir; break;
        case 7:  name = "movewindow"; args = dir; break;
        case 8:  name = "swapwindow"; args = dir; break;
        case 9:  name = "togglefloating"; break;
        case 10: name = "fullscreen"; args = rng.nextBool() ? "0" : "1"; break;
        case 11: name = "pseudo"; break;
        case 12: name = "togglesplit"; break;
        case 13: name = "swapsplit"; break;
        case 14: name = "resizeactive"; args = juce::String (rng.nextInt (400) - 200) + " " + juce::String (rng.nextInt (400) - 200); break;
        case 15: name = "moveactive"; args = juce::String (rng.nextInt (400) - 200) + " " + juce::String (rng.nextInt (400) - 200); break;
        case 16:
        {
            static const char* forms[] = { "1", "2", "3", "+1", "-1", "e+1", "e-1", "previous", "empty", "special" };
            name = "workspace"; args = forms[rng.nextInt (10)]; break;
        }
        case 17:
        {
            static const char* forms[] = { "1", "2", "3", "+1", "e-1", "special", "previous" };
            name = rng.nextBool() ? "movetoworkspace" : "movetoworkspacesilent"; args = forms[rng.nextInt (7)]; break;
        }
        case 18: name = "togglespecialworkspace"; break;
        case 19: case 20: name = "togglegroup"; break;
        case 21: name = "changegroupactive"; args = rng.nextBool() ? "f" : "b"; break;
        case 22: case 23: name = "moveintogroup"; args = dir; break;
        case 24: name = "moveoutofgroup"; break;
        case 25: name = "cyclenext"; args = rng.nextBool() ? "" : "prev"; break;
        case 26: name = "focuscurrentorlast"; break;
        case 27: name = "focuswindow"; args = "id:" + juce::String (anyId()); break;
        case 28: name = "setlayout"; args = "toggle"; break;
        case 29:
        {
            static const char* msgs[] = { "swapwithmaster", "focusmaster", "addmaster", "removemaster", "orientationnext",
                                          "orientationprev", "mfact +0.05", "mfact -0.1", "cyclenext", "cycleprev",
                                          "swapnext", "swapprev", "rollnext", "rollprev", "togglesplit", "swapsplit",
                                          "preselect l", "preselect d", "orientationcenter" };
            name = "layoutmsg"; args = msgs[rng.nextInt (19)]; break;
        }
        case 30: name = "centerwindow"; break;
        case 31: name = "setfloating"; break;
        case 32: name = "settiled"; break;
        case 33:
        {
            const Point p (rng.nextInt (1600), rng.nextInt (900));
            const auto dragged = f.wm.getFocusedWindow();
            const auto target = f.wm.computeDropTarget (dragged, p);
            f.wm.dropWindow (dragged, target);

            if (log != nullptr)
                log->push_back ("drop " + p.toString());
            return;
        }
        case 34:
        {
            const Point p (rng.nextInt (1600), rng.nextInt (900));

            if (auto h = f.wm.hitTestSplit (p, 12))
                f.wm.dragSplit (*h, Point (rng.nextInt (1600), rng.nextInt (900)));

            if (log != nullptr)
                log->push_back ("drag " + p.toString());
            return;
        }
        case 35:
            f.wm.focusWindow (anyId());
            if (log != nullptr)
                log->push_back ("focus");
            return;
        case 36:
            if (! ids.empty())
                f.wm.setFloatingBounds (anyId(), { rng.nextInt (2000) - 200, rng.nextInt (1200) - 200, rng.nextInt (900), rng.nextInt (700) });
            if (log != nullptr)
                log->push_back ("setFloatingBounds");
            return;
        case 37: name = "resizeactive"; args = "exact " + juce::String (rng.nextInt (900)) + " " + juce::String (rng.nextInt (700)); break;
        case 38: name = "bringactivetotop"; break;
        default: name = "movefocus"; args = dir; break;
    }

    f.wm.dispatch (name, args);

    if (log != nullptr)
        log->push_back (name + " " + args);
}

} // namespace tr::wm::test
