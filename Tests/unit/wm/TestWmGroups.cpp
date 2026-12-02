// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

namespace
{
    std::vector<WindowId> membersOf (Fixture& f, WindowId w)
    {
        auto* win = f.wm.getWindow (w);

        if (win == nullptr || win->group == kNoGroup)
            return {};

        return f.wm.getGroup (win->group)->members;
    }

    int activeIndexOf (Fixture& f, WindowId w)
    {
        return f.wm.getGroup (f.wm.getWindow (w)->group)->active;
    }
}

TEST_CASE ("wm/groups/togglegroup creates a group of one and dissolves it")
{
    Fixture f;
    const auto a = f.add();
    f.run ("togglegroup");
    REQUIRE (f.wm.getWindow (a)->group != kNoGroup);
    CHECK (membersOf (f, a) == std::vector<WindowId> { a });
    CHECK_EQ ((int) f.place (a).groupMembers.size(), 1);
    CHECK_EQ (f.place (a).groupActive, 0);

    f.run ("togglegroup");
    CHECK (f.wm.getWindow (a)->group == kNoGroup);
    CHECK (f.place (a).groupMembers.empty());
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/moveintogroup groups the neighbour and shares its tile")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();                     // [a | b]
    f.run ("moveintogroup", "l");
    REQUIRE (f.wm.getWindow (a)->group != kNoGroup);
    CHECK_EQ (f.wm.getWindow (a)->group, f.wm.getWindow (b)->group);
    CHECK (membersOf (f, a) == (std::vector<WindowId> { a, b }));
    CHECK_EQ (activeIndexOf (f, a), 1);          // the moved window becomes the active tab
    CHECK_EQ (f.wm.getFocusedWindow(), b);

    CHECK (f.visible (b));
    CHECK (! f.visible (a));
    CHECK_RECT (f.frame (b), 22, 54, 1556, 824);  // alone in the layout now
    CHECK_RECT (f.frame (a), 22, 54, 1556, 824);  // inactive members share the frame
    CHECK_EQ ((int) f.place (a).groupMembers.size(), 2);
    CHECK_EQ (f.place (a).groupActive, 1);
    CHECK_EQ (checkInvariants (f.wm), juce::String());

    CHECK (! f.run ("moveintogroup", "r").changed);   // no neighbour
}

TEST_CASE ("wm/groups/changegroupactive forward back and index")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                     // [a | b / c]
    f.wm.focusWindow (b);
    f.run ("moveintogroup", "l");               // group [a, b], b active
    f.wm.focusWindow (c);
    f.run ("moveintogroup", "l");               // c joins: [a, b, c], c active
    CHECK (membersOf (f, a) == (std::vector<WindowId> { a, b, c }));
    CHECK_EQ (activeIndexOf (f, a), 2);

    f.run ("changegroupactive", "f");           // wraps to a
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK (f.visible (a));
    CHECK (! f.visible (c));
    f.run ("changegroupactive", "b");
    CHECK_EQ (f.wm.getFocusedWindow(), c);
    f.run ("changegroupactive", "2");
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK_EQ (activeIndexOf (f, a), 1);
    CHECK (f.run ("changegroupactive", "4").error.isNotEmpty());
    CHECK (f.run ("changegroupactive", "x").error.isNotEmpty());
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/closing the active member activates the next or previous")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (b);
    f.run ("moveintogroup", "l");
    f.wm.focusWindow (c);
    f.run ("moveintogroup", "l");               // [a, b, c]
    f.run ("changegroupactive", "2");           // b active
    const auto tile = f.frame (b);

    f.wm.closeWindow (b);                       // next one (c) takes over
    CHECK (membersOf (f, a) == (std::vector<WindowId> { a, c }));
    CHECK_EQ (f.wm.getFocusedWindow(), c);
    CHECK (f.visible (c));
    CHECK_EQ (str (f.frame (c)), str (tile));

    f.wm.closeWindow (c);                       // last index: previous (a) takes over
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK (f.visible (a));
    CHECK (membersOf (f, a) == std::vector<WindowId> { a });
    CHECK_EQ (checkInvariants (f.wm), juce::String());

    f.wm.closeWindow (a);
    CHECK_EQ (f.wm.getNumWindows(), 0);
}

TEST_CASE ("wm/groups/closing an inactive member keeps the active one")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("moveintogroup", "l");               // [a, b], b active
    f.wm.closeWindow (a);
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK (membersOf (f, b) == std::vector<WindowId> { b });
    CHECK_EQ (activeIndexOf (f, b), 0);
}

TEST_CASE ("wm/groups/focusing an inactive member makes it active")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("moveintogroup", "l");
    f.wm.focusWindow (a);
    CHECK_EQ (activeIndexOf (f, a), 0);
    CHECK (f.visible (a));
    CHECK (! f.visible (b));
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/dissolve re-inserts members next to the active one in tab order")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    const auto d = f.add();                     // [a | b / (c | d)]
    f.wm.focusWindow (b);
    f.run ("moveintogroup", "l");               // group [a, b] in a's tile, b active
    f.wm.focusWindow (c);
    f.run ("moveintogroup", "l");               // c joins: [a, b, c], c active
    f.run ("changegroupactive", "2");           // b active
    f.run ("togglegroup");                      // dissolve

    CHECK (f.wm.getWindow (a)->group == kNoGroup);
    CHECK (f.visible (a) && f.visible (b) && f.visible (c) && f.visible (d));
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    // a (before b in tab order) sits before b, c after it, all inside the old group tile (left half).
    CHECK_LT (f.frame (c).getRight(), f.frame (d).getX());
    CHECK (f.frame (a).getX() < f.frame (b).getX() || f.frame (a).getY() < f.frame (b).getY());
    CHECK (f.frame (b).getX() < f.frame (c).getX() || f.frame (b).getY() < f.frame (c).getY());
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/moveoutofgroup inserts next to the group's tile")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("moveintogroup", "l");               // [a, b] in one tile
    f.run ("moveoutofgroup");
    CHECK (f.wm.getWindow (b)->group == kNoGroup);
    CHECK (membersOf (f, a) == std::vector<WindowId> { a });
    CHECK (f.visible (a));
    CHECK (f.visible (b));
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK_RECT (f.cell (a), 20, 52, 775, 828);
    CHECK_RECT (f.cell (b), 805, 52, 775, 828);

    f.wm.focusWindow (a);
    f.run ("moveoutofgroup");                   // a group of one simply dissolves
    CHECK (f.wm.getWindow (a)->group == kNoGroup);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
    CHECK (! f.run ("moveoutofgroup").changed);
}

TEST_CASE ("wm/groups/movetoworkspace moves the whole group")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (b);
    f.run ("moveintogroup", "l");               // [a, b] + c
    f.run ("movetoworkspace", "3");
    CHECK_EQ (f.wm.getWindow (a)->workspace, 3);
    CHECK_EQ (f.wm.getWindow (b)->workspace, 3);
    CHECK_EQ (f.wm.getWindow (c)->workspace, 1);
    CHECK_EQ (f.wm.getActiveWorkspace(), 3);
    CHECK (f.visible (b));
    CHECK (! f.visible (a));
    CHECK_RECT (f.frame (b), 22, 54, 1556, 824);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/floating windows leave groups and never join")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("moveintogroup", "l");
    f.run ("togglefloating");
    CHECK (f.wm.getWindow (b)->floating);
    CHECK (f.wm.getWindow (b)->group == kNoGroup);
    CHECK (f.visible (a));
    CHECK_RECT (f.frame (a), 22, 54, 1556, 824);

    CHECK (! f.run ("togglegroup").changed);
    CHECK (f.wm.getWindow (b)->group == kNoGroup);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/fullscreen follows the active tab")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("moveintogroup", "l");
    f.run ("fullscreen", "1");
    f.run ("changegroupactive", "f");           // a becomes active and inherits fullscreen
    CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::maximize);
    CHECK (f.wm.getWindow (b)->fullscreen == FullscreenMode::none);
    CHECK (f.visible (a));
}

//==============================================================================
// group:auto_group (Hyprland's default): a new window opened while a grouped window has the focus becomes a tab.

TEST_CASE ("wm/groups/auto_group: a new window joins the focused group as the active tab")
{
    Fixture f;
    const auto a = f.add();
    f.run ("togglegroup");                      // ALT + G on the only window
    const auto b = f.add();                     // ...then load another plugin

    REQUIRE (f.wm.getWindow (b)->group != kNoGroup);
    CHECK_EQ (f.wm.getWindow (a)->group, f.wm.getWindow (b)->group);
    CHECK (membersOf (f, a) == (std::vector<WindowId> { a, b }));
    CHECK_EQ (activeIndexOf (f, a), 1);
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK (f.visible (b));
    CHECK (! f.visible (a));
    CHECK_RECT (f.frame (b), 22, 54, 1556, 824);    // the tile is shared, not split

    const auto c = f.add();
    CHECK (membersOf (f, a) == (std::vector<WindowId> { a, b, c }));
    CHECK_EQ (checkInvariants (f.wm), juce::String());

    // Focus on an ungrouped window: the next one splits as usual.
    f.run ("moveoutofgroup");                   // c leaves the group and gets its own tile
    CHECK (f.wm.getWindow (c)->group == kNoGroup);
    const auto d = f.add();
    CHECK (f.wm.getWindow (d)->group == kNoGroup);
    CHECK (f.visible (c) && f.visible (d));
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/groups/auto_group: floating windows, other workspaces and auto_group = false don't join")
{
    {
        Fixture f;
        const auto a = f.add();
        f.run ("togglegroup");

        const auto fl = f.addFloating();
        CHECK (f.wm.getWindow (fl)->group == kNoGroup);
        CHECK (f.wm.getWindow (fl)->floating);

        f.wm.focusWindow (a);
        WindowSpec other;
        other.title = "Elsewhere";
        other.workspace = 2;
        const auto o = f.addSpec (other);
        CHECK (f.wm.getWindow (o)->group == kNoGroup);
        CHECK (membersOf (f, a) == std::vector<WindowId> { a });
        CHECK_EQ (checkInvariants (f.wm), juce::String());
    }

    {
        // WindowSpec::autoGroup = false (a reopened plugin that wasn't a tab) opts out; the "group" rule doesn't.
        Fixture f;
        const auto a = f.add();
        f.run ("togglegroup");

        WindowSpec own;
        own.title = "Own tile";
        own.autoGroup = false;
        const auto o = f.addSpec (own);
        CHECK (f.wm.getWindow (o)->group == kNoGroup);
        CHECK (membersOf (f, a) == std::vector<WindowId> { a });
        CHECK (f.visible (a) && f.visible (o));
        CHECK_EQ (checkInvariants (f.wm), juce::String());
    }

    {
        auto s = defaultSettings();
        s.autoGroup = false;
        Fixture f (s);
        const auto a = f.add();
        f.run ("togglegroup");
        const auto b = f.add();
        CHECK (f.wm.getWindow (b)->group == kNoGroup);
        CHECK (f.visible (a) && f.visible (b));
        CHECK_EQ (checkInvariants (f.wm), juce::String());
    }
}

TEST_CASE ("wm/groups/auto_group: a window that must not take the focus becomes a background tab")
{
    Fixture f;
    const auto a = f.add();
    f.run ("togglegroup");

    WindowSpec quiet;
    quiet.title = "Quiet";
    quiet.focus = false;
    const auto q = f.addSpec (quiet);

    CHECK (membersOf (f, a) == (std::vector<WindowId> { a, q }));
    CHECK_EQ (activeIndexOf (f, a), 0);         // the focused member stays the visible one
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK (f.visible (a));
    CHECK (! f.visible (q));
    CHECK_EQ (checkInvariants (f.wm), juce::String());

    f.run ("changegroupactive", "f");
    CHECK_EQ (f.wm.getFocusedWindow(), q);
    CHECK (f.visible (q));
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}
