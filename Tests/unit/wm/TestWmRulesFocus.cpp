// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

namespace
{
    WmSettings withRules (std::vector<WindowRule> rules)
    {
        auto s = defaultSettings();
        s.rules = std::move (rules);
        return s;
    }
}

TEST_CASE ("wm/rules/float by class regex")
{
    Fixture f (withRules ({ { "float", "", "^(FabFilter)$", "" } }));
    const auto a = f.add ("Pro-Q 4", "FabFilter");
    const auto b = f.add ("Ozone 12", "iZotope");
    CHECK (f.wm.getWindow (a)->floating);
    CHECK (! f.wm.getWindow (b)->floating);
    CHECK_RECT (f.cell (b), 20, 52, 1560, 828);
}

TEST_CASE ("wm/rules/title regex and later rules override earlier ones")
{
    Fixture f (withRules ({ { "float", "", "", "Pro-" },
                            { "tile", "", "", "^Pro-C" } }));
    const auto q = f.add ("Pro-Q 4", "FabFilter");
    const auto c = f.add ("Pro-C 3", "FabFilter");
    CHECK (f.wm.getWindow (q)->floating);
    CHECK (! f.wm.getWindow (c)->floating);
}

TEST_CASE ("wm/rules/class and title must both match")
{
    Fixture f (withRules ({ { "float", "", "kiloHearts", "Phase" } }));
    CHECK (f.wm.getWindow (f.add ("Phase Plant", "kiloHearts"))->floating);
    CHECK (! f.wm.getWindow (f.add ("Multipass", "kiloHearts"))->floating);
    CHECK (! f.wm.getWindow (f.add ("Phase", "Other"))->floating);
}

TEST_CASE ("wm/rules/workspace silent does not switch or focus")
{
    Fixture f (withRules ({ { "workspace", "2 silent", "iZotope", "" } }));
    const auto a = f.add ("Pro-Q 4", "FabFilter");
    const auto b = f.add ("Neutron 5", "iZotope");
    CHECK_EQ (f.wm.getWindow (b)->workspace, 2);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK (! f.visible (b));
}

TEST_CASE ("wm/rules/workspace without silent switches to it")
{
    Fixture f (withRules ({ { "workspace", "3", "iZotope", "" } }));
    f.add ("Pro-Q 4", "FabFilter");
    const auto b = f.add ("Ozone 12", "iZotope");
    CHECK_EQ (f.wm.getWindow (b)->workspace, 3);
    CHECK_EQ (f.wm.getActiveWorkspace(), 3);
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK (f.visible (b));
}

TEST_CASE ("wm/rules/workspace special")
{
    Fixture f (withRules ({ { "workspace", "special silent", "", "Scope" } }));
    const auto s = f.add ("Scope", "Vendor");
    CHECK_EQ (f.wm.getWindow (s)->workspace, kSpecialWorkspace);
    CHECK (! f.wm.isSpecialVisible());
}

TEST_CASE ("wm/rules/spec fields override rules")
{
    Fixture f (withRules ({ { "float", "", "", "" }, { "workspace", "4", "", "" }, { "pseudo", "", "", "" } }));
    WindowSpec spec;
    spec.title = "X";
    spec.floating = false;
    spec.workspace = 2;
    spec.pseudo = false;
    const auto a = f.addSpec (spec);
    CHECK (! f.wm.getWindow (a)->floating);
    CHECK (! f.wm.getWindow (a)->pseudo);
    CHECK_EQ (f.wm.getWindow (a)->workspace, 2);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);           // an explicit spec workspace never switches
}

TEST_CASE ("wm/rules/size and center for floating windows")
{
    Fixture f (withRules ({ { "float", "", "", "" }, { "size", "900 600", "", "" }, { "center", "", "", "" } }));
    const auto a = f.add();
    CHECK_RECT (f.frame (a), 350, 166, 900, 600);
}

TEST_CASE ("wm/rules/pseudo fullscreen maximize")
{
    {
        Fixture f (withRules ({ { "pseudo", "", "", "Fixed" } }));
        WindowSpec spec;
        spec.title = "Fixed";
        spec.preferredSize = { 500, 400 };
        const auto a = f.addSpec (spec);
        CHECK (f.wm.getWindow (a)->pseudo);
        CHECK_RECT (f.frame (a), 550, 266, 500, 400);
    }
    {
        Fixture f (withRules ({ { "fullscreen", "", "", "Big" } }));
        const auto other = f.add ("Small");
        const auto a = f.add ("Big");
        CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::fullscreen);
        CHECK (! f.visible (other));

        // A new window on a workspace with a fullscreen window ends that fullscreen.
        const auto c = f.add ("Small");
        CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::none);
        CHECK (f.visible (other));
        CHECK (f.visible (c));
    }
    {
        Fixture f (withRules ({ { "maximize", "", "", "" } }));
        const auto a = f.add();
        CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::maximize);
        CHECK_RECT (f.frame (a), 22, 54, 1556, 824);
    }
}

TEST_CASE ("wm/rules/group joins the focused window's group")
{
    Fixture f (withRules ({ { "group", "", "", "^Tab" } }));
    const auto a = f.add ("Base");
    const auto b = f.add ("Tab 1");
    REQUIRE (f.wm.getWindow (b)->group != kNoGroup);
    CHECK_EQ (f.wm.getWindow (a)->group, f.wm.getWindow (b)->group);
    CHECK (f.visible (b));
    CHECK (! f.visible (a));
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    const auto c = f.add ("Tab 2");
    CHECK_EQ ((int) f.wm.getGroup (f.wm.getWindow (c)->group)->members.size(), 3);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/rules/nofocus and spec.focus false")
{
    Fixture f (withRules ({ { "nofocus", "", "", "Meter" } }));
    const auto a = f.add ("Synth");
    const auto m = f.add ("Meter");
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK (f.visible (m));

    WindowSpec spec;
    spec.title = "Quiet";
    spec.focus = false;
    f.addSpec (spec);
    CHECK_EQ (f.wm.getFocusedWindow(), a);
}

TEST_CASE ("wm/rules/invalid regex never matches and never throws")
{
    Fixture f (withRules ({ { "float", "", "([", "" } }));
    const auto a = f.add();
    CHECK (! f.wm.getWindow (a)->floating);
}

TEST_CASE ("wm/rules/forced ids are reused and never duplicated")
{
    Fixture f;
    WindowSpec spec;
    spec.forcedId = 42;
    CHECK_EQ (f.addSpec (spec), (WindowId) 42);
    CHECK_NE (f.addSpec (spec), (WindowId) 42);           // in use: a fresh id
    CHECK_GT (f.add(), (WindowId) 42);
}

//==============================================================================
TEST_CASE ("wm/focus/history and close fallback")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (a);
    CHECK (f.wm.getFocusHistory() == (std::vector<WindowId> { a, c, b }));

    f.wm.closeWindow (a);                               // most recent remaining on the workspace
    CHECK_EQ (f.wm.getFocusedWindow(), c);
    CHECK (f.wm.getFocusHistory() == (std::vector<WindowId> { c, b }));

    f.wm.closeWindow (b);                               // not focused: focus unchanged
    CHECK_EQ (f.wm.getFocusedWindow(), c);

    f.run ("workspace", "2");
    const auto d = f.add();
    f.run ("workspace", "1");
    f.wm.closeWindow (c);                               // nothing else on workspace 1
    CHECK_EQ (f.wm.getFocusedWindow(), kNoWindow);
    f.run ("workspace", "2");
    CHECK_EQ (f.wm.getFocusedWindow(), d);
}

TEST_CASE ("wm/focus/cyclenext layout order then floating")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto fl = f.addFloating ({ 300, 200 });
    f.wm.focusWindow (a);
    f.run ("cyclenext");
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    f.run ("cyclenext");
    CHECK_EQ (f.wm.getFocusedWindow(), fl);
    f.run ("cyclenext");
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    f.run ("cyclenext", "prev");
    CHECK_EQ (f.wm.getFocusedWindow(), fl);

    // Layout order follows the dwindle tree, not ids.
    f.wm.focusWindow (b);
    f.run ("movewindow", "l");                         // [b | a]
    f.run ("cyclenext");
    CHECK_EQ (f.wm.getFocusedWindow(), a);

    Fixture empty;
    CHECK (! empty.run ("cyclenext").changed);
}

TEST_CASE ("wm/focus/focuscurrentorlast")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("focuscurrentorlast");
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    f.run ("focuscurrentorlast");
    CHECK_EQ (f.wm.getFocusedWindow(), b);

    f.run ("workspace", "2");                           // nothing focused: the last one comes back
    f.run ("focuscurrentorlast");
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
}

TEST_CASE ("wm/focus/focuswindow id title class")
{
    Fixture f;
    const auto q = f.add ("Pro-Q 4", "FabFilter");
    const auto o = f.add ("Ozone 12", "iZotope");
    f.run ("workspace", "3");
    const auto s = f.add ("Serum 2", "Xfer Records");

    f.run ("focuswindow", "id:" + juce::String (q));
    CHECK_EQ (f.wm.getFocusedWindow(), q);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);

    f.run ("focuswindow", "title:^Serum");
    CHECK_EQ (f.wm.getFocusedWindow(), s);
    CHECK_EQ (f.wm.getActiveWorkspace(), 3);

    f.run ("focuswindow", "class:iZo");
    CHECK_EQ (f.wm.getFocusedWindow(), o);

    CHECK (f.run ("focuswindow", "title:Nope").error.isNotEmpty());
    CHECK (f.run ("focuswindow", "id:999").error.isNotEmpty());
    CHECK (f.run ("focuswindow", "title:([").error.isNotEmpty());
    CHECK (f.run ("focuswindow", "pid:3").error.isNotEmpty());
}

TEST_CASE ("wm/focus/bringactivetotop and floating raise")
{
    Fixture f;
    const auto a = f.addFloating ({ 300, 200 });
    const auto b = f.addFloating ({ 300, 200 });
    f.wm.focusWindow (a);
    CHECK_GT (f.place (a).zOrder, f.place (b).zOrder);
    CHECK (f.run ("bringactivetotop").handled);
    CHECK_GT (f.place (a).zOrder, f.place (b).zOrder);
}

TEST_CASE ("wm/focus/dispatchers without a focused window do nothing")
{
    Fixture f;
    static const char* names[] = { "movefocus l", "movewindow r", "swapwindow u", "togglefloating", "fullscreen",
                                   "pseudo", "togglesplit", "swapsplit", "resizeactive 10 10", "moveactive 5 5",
                                   "centerwindow", "togglegroup", "changegroupactive f", "moveintogroup l",
                                   "moveoutofgroup", "bringactivetotop", "movetoworkspace 2", "setfloating", "settiled" };

    for (auto* line : names)
    {
        const auto text = juce::String (line);
        const auto r = f.run (text.upToFirstOccurrenceOf (" ", false, false), text.fromFirstOccurrenceOf (" ", false, false));
        CHECK_MSG (r.handled, text);
        CHECK_MSG (! r.changed, text);
        CHECK_MSG (r.error.isEmpty(), text);
    }

    const auto u = f.run ("killactive");
    CHECK (! u.handled);                                // the session handles it
}

TEST_CASE ("wm/focus/onChange and revision")
{
    Fixture f;
    int calls = 0;
    f.wm.onChange = [&] { ++calls; };
    const auto rev = f.wm.getRevision();
    f.add();
    CHECK_EQ (calls, 1);
    CHECK_EQ (f.wm.getRevision(), rev + 1);
    f.run ("movefocus", "l");                           // nothing changes: no notification
    CHECK_EQ (calls, 1);
    f.run ("togglefloating");
    CHECK_EQ (calls, 2);
    f.wm.setTitle (1, "Renamed");
    CHECK_EQ (calls, 3);
    CHECK_EQ (f.wm.getWindow (1)->title, juce::String ("Renamed"));
}

TEST_CASE ("wm/focus/floating toggles and moves")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("togglefloating");
    CHECK (f.wm.getWindow (b)->floating);
    CHECK_RECT (f.frame (b), 400, 206, 800, 520);
    CHECK_RECT (f.cell (a), 20, 52, 1560, 828);

    f.run ("moveactive", "10 -20");
    CHECK_RECT (f.frame (b), 410, 186, 800, 520);
    f.run ("moveactive", "exact 100 100");
    CHECK_RECT (f.frame (b), 100, 100, 800, 520);
    f.run ("resizeactive", "-100 50");
    CHECK_RECT (f.frame (b), 100, 100, 700, 570);
    f.run ("resizeactive", "exact 300 200");
    CHECK_RECT (f.frame (b), 100, 100, 300, 200);
    f.run ("centerwindow");
    CHECK_RECT (f.frame (b), 650, 366, 300, 200);

    f.run ("settiled");                                 // re-inserted like a new window next to a
    CHECK (! f.wm.getWindow (b)->floating);
    CHECK_RECT (f.cell (b), 805, 52, 775, 828);

    f.run ("setfloating");                              // remembers the last floating bounds
    CHECK_RECT (f.frame (b), 650, 366, 300, 200);
    CHECK (! f.run ("setfloating").changed);
}
