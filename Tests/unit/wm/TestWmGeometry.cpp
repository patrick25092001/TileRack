// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

TEST_CASE ("wm/geometry/desktop area is monitor minus reserved")
{
    Fixture f;
    CHECK_RECT (f.wm.getMonitorArea(), 0, 0, 1600, 900);
    CHECK_RECT (f.wm.getDesktopArea(), 0, 32, 1600, 868);

    f.wm.setMonitor ({ 0, 0, 1000, 600 }, juce::BorderSize<int> (0, 0, 40, 0));
    CHECK_RECT (f.wm.getDesktopArea(), 0, 0, 1000, 560);

    f.wm.setMonitor ({ 0, 0, 100, 50 }, juce::BorderSize<int> (60, 0, 0, 0));
    CHECK_EQ (f.wm.getDesktopArea().getHeight(), 0);
}

TEST_CASE ("wm/geometry/one dwindle window")
{
    Fixture f;
    const auto a = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 1560, 828);
    CHECK_RECT (f.frame (a), 22, 54, 1556, 824);
    CHECK (f.place (a).drawBorder);
    CHECK (f.place (a).visible);
    CHECK (f.place (a).focused);
}

TEST_CASE ("wm/geometry/two dwindle windows")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 775, 828);
    CHECK_RECT (f.frame (a), 22, 54, 771, 824);
    CHECK_RECT (f.cell (b), 805, 52, 775, 828);
    CHECK_RECT (f.frame (b), 807, 54, 771, 824);
    // Neighbours are 2 * gapsIn apart.
    CHECK_EQ (f.cell (b).getX() - f.cell (a).getRight(), 10);
}

TEST_CASE ("wm/geometry/three dwindle windows")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    CHECK_RECT (f.frame (a), 22, 54, 771, 824);
    CHECK_RECT (f.cell (b), 805, 52, 775, 409);
    CHECK_RECT (f.frame (b), 807, 54, 771, 405);
    CHECK_RECT (f.cell (c), 805, 471, 775, 409);
    CHECK_RECT (f.frame (c), 807, 473, 771, 405);
}

TEST_CASE ("wm/geometry/four dwindle windows")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    const auto d = f.add();
    CHECK_RECT (f.frame (a), 22, 54, 771, 824);
    CHECK_RECT (f.frame (b), 807, 54, 771, 405);
    CHECK_RECT (f.cell (c), 805, 471, 390, 409);
    CHECK_RECT (f.frame (c), 807, 473, 386, 405);
    CHECK_RECT (f.cell (d), 1205, 471, 375, 409);
    CHECK_RECT (f.frame (d), 1207, 473, 371, 405);
}

TEST_CASE ("wm/geometry/zero gaps and border give the raw boxes")
{
    auto s = defaultSettings();
    s.gapsIn = 0;
    s.gapsOut = 0;
    s.borderSize = 0;
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    CHECK_RECT (f.frame (a), 0, 32, 800, 868);
    CHECK_RECT (f.frame (b), 800, 32, 800, 868);
}

TEST_CASE ("wm/geometry/gaps 10 30 border 4")
{
    auto s = defaultSettings();
    s.gapsIn = 10;
    s.gapsOut = 30;
    s.borderSize = 4;
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    CHECK_RECT (f.cell (a), 30, 62, 760, 808);
    CHECK_RECT (f.frame (a), 34, 66, 752, 800);
    CHECK_RECT (f.cell (b), 810, 62, 760, 808);
}

TEST_CASE ("wm/geometry/noGapsWhenOnly")
{
    auto s = defaultSettings();
    s.noGapsWhenOnly = true;
    Fixture f (s);
    const auto a = f.add();
    CHECK_RECT (f.frame (a), 0, 32, 1600, 868);
    CHECK_RECT (f.cell (a), 0, 32, 1600, 868);
    CHECK (! f.place (a).drawBorder);

    const auto b = f.add();
    CHECK_RECT (f.frame (a), 22, 54, 771, 824);
    CHECK (f.place (a).drawBorder);

    f.wm.closeWindow (b);
    CHECK_RECT (f.frame (a), 0, 32, 1600, 868);

    // A floating window next to it counts as a visible window: gaps come back.
    const auto fl = f.addFloating ({ 300, 200 });
    CHECK_RECT (f.frame (a), 22, 54, 1556, 824);
    CHECK (f.place (fl).floating);
}

TEST_CASE ("wm/geometry/pseudo centres the preferred size in the cell")
{
    Fixture f;
    WindowSpec spec;
    spec.title = "Fixed";
    spec.preferredSize = { 400, 300 };
    spec.pseudo = true;
    const auto a = f.addSpec (spec);
    CHECK (f.place (a).pseudo);
    CHECK_RECT (f.cell (a), 20, 52, 1560, 828);
    CHECK_RECT (f.frame (a), 600, 316, 400, 300);

    // Larger than the cell on one axis: clamped to the frame area on that axis.
    f.wm.setPreferredSize (a, { 2000, 300 }, false);
    CHECK_RECT (f.frame (a), 22, 316, 1556, 300);

    // Toggling pseudo off restores the full tile.
    f.run ("pseudo");
    CHECK_RECT (f.frame (a), 22, 54, 1556, 824);
    f.run ("pseudo");
    CHECK (f.wm.getWindow (a)->pseudo);
}

TEST_CASE ("wm/geometry/pseudo dispatcher needs settings.pseudotile")
{
    auto s = defaultSettings();
    s.pseudotile = false;
    Fixture f (s);
    const auto a = f.add();
    const auto r = f.run ("pseudo");
    CHECK (r.handled);
    CHECK (! r.changed);
    CHECK (! f.wm.getWindow (a)->pseudo);
}

TEST_CASE ("wm/geometry/floating default bounds and clamps")
{
    Fixture f;
    const auto fl = f.addFloating ({ 800, 500 });
    CHECK_RECT (f.frame (fl), 400, 216, 800, 500);
    CHECK_RECT (f.cell (fl), 400, 216, 800, 500);
    CHECK (f.place (fl).floating);

    // No preferred size: settings.defaultFloatingSize (800x520), centred.
    const auto g = f.addFloating();
    CHECK_RECT (f.frame (g), 400, 206, 800, 520);

    f.wm.setFloatingBounds (fl, { -2000, 500, 50, 30 });
    CHECK_RECT (f.frame (fl), -80, 500, 120, 80);           // min size 120x80, 40 px stay inside

    f.wm.setFloatingBounds (fl, { 1590, 2000, 300, 200 });
    CHECK_RECT (f.frame (fl), 1560, 860, 300, 200);

    f.wm.setFloatingBounds (fl, { 100, -50, 300, 200 });
    CHECK_RECT (f.frame (fl), 100, 32, 300, 200);            // title bar never hides under the bar
}

TEST_CASE ("wm/geometry/a resizable window floats at most 3/4 of the desktop by default")
{
    // The natural size of a resizable editor can be its last tile (plugins remember their window size).
    Fixture f;
    const auto a = f.add();
    f.wm.setPreferredSize (a, { 1546, 450 }, true);
    f.run ("togglefloating");
    CHECK_RECT (f.frame (a), 200, 241, 1200, 450);           // desktop 1600x868 -> at most 1200x651, centred

    // A fixed-size editor can't shrink: it keeps its size.
    const auto b = f.add();
    f.wm.setPreferredSize (b, { 1546, 450 }, false);
    f.run ("togglefloating");
    CHECK_RECT (f.frame (b), 27, 241, 1546, 450);

    // Bounds the user gave a floating window stay as they are.
    f.wm.setFloatingBounds (a, { 10, 40, 1500, 800 });
    f.wm.focusWindow (a);
    f.run ("togglefloating");
    CHECK (! f.wm.getWindow (a)->floating);
    f.run ("togglefloating");
    CHECK_RECT (f.frame (a), 10, 40, 1500, 800);
}

TEST_CASE ("wm/geometry/fullscreen 0 covers the monitor and hides the others")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("fullscreen", "0");

    const auto pb = f.place (b);
    CHECK_RECT (pb.frame, 0, 0, 1600, 900);
    CHECK (! pb.drawBorder);
    CHECK_EQ (pb.zOrder, 1000);
    CHECK (pb.fullscreen == FullscreenMode::fullscreen);
    CHECK (! f.visible (a));

    f.run ("fullscreen", "0");
    CHECK (f.visible (a));
    CHECK_RECT (f.frame (b), 807, 54, 771, 824);
}

TEST_CASE ("wm/geometry/fullscreen 1 maximises inside the desktop area")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("fullscreen", "1");
    CHECK_RECT (f.cell (b), 20, 52, 1560, 828);
    CHECK_RECT (f.frame (b), 22, 54, 1556, 824);
    CHECK (f.place (b).drawBorder);
    CHECK (! f.visible (a));

    // Switching mode directly: 1 -> 0.
    f.run ("fullscreen", "0");
    CHECK_RECT (f.frame (b), 0, 0, 1600, 900);

    // Default argument is 0 (toggles it off again).
    f.run ("fullscreen");
    CHECK (f.place (b).fullscreen == FullscreenMode::none);
    CHECK (f.run ("fullscreen", "7").error.isNotEmpty());
}

TEST_CASE ("wm/geometry/another fullscreen window exits first")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("fullscreen", "0");
    f.wm.focusWindow (a);           // takes over fullscreen (monocle)
    CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::fullscreen);
    CHECK (f.wm.getWindow (b)->fullscreen == FullscreenMode::none);
    f.run ("fullscreen", "1");
    CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::maximize);
}

TEST_CASE ("wm/geometry/zOrder tiled floating fullscreen special")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto fl1 = f.addFloating ({ 300, 200 });
    const auto fl2 = f.addFloating ({ 300, 200 });
    CHECK_EQ (f.place (a).zOrder, 0);
    CHECK_EQ (f.place (b).zOrder, 1);
    CHECK_GE (f.place (fl1).zOrder, 100);
    CHECK_GT (f.place (fl2).zOrder, f.place (fl1).zOrder);

    f.wm.focusWindow (fl1);         // more recently focused floating = higher
    CHECK_GT (f.place (fl1).zOrder, f.place (fl2).zOrder);

    const auto placements = f.wm.computePlacements();
    for (size_t i = 1; i < placements.size(); ++i)
        CHECK_LE (placements[i - 1].zOrder, placements[i].zOrder);

    f.run ("togglespecialworkspace");
    const auto s = f.add();
    CHECK_EQ (f.place (s).zOrder, 2000);
    CHECK_EQ (f.place (s).workspace, kSpecialWorkspace);
}

TEST_CASE ("wm/geometry/split width multiplier")
{
    auto s = defaultSettings();
    s.splitWidthMultiplier = 2.0f;           // 868 * 2 > 1600 -> stacked
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 1560, 409);
    CHECK_RECT (f.cell (b), 20, 471, 1560, 409);
}

TEST_CASE ("wm/geometry/default split ratio")
{
    auto s = defaultSettings();
    s.defaultSplitRatio = 1.5f;              // child 0 gets 0.75
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 1175, 828);
    CHECK_RECT (f.cell (b), 1205, 52, 375, 828);
}

TEST_CASE ("wm/geometry/zero size desktop never yields negative sizes")
{
    Fixture f;
    f.wm.setMonitor ({ 0, 0, 0, 0 }, {});

    for (int i = 0; i < 5; ++i)
        f.add();

    f.addFloating();

    for (auto& p : f.wm.computePlacements())
    {
        CHECK_GE (p.frame.getWidth(), 0);
        CHECK_GE (p.frame.getHeight(), 0);
        CHECK_GE (p.cell.getWidth(), 0);
        CHECK_GE (p.cell.getHeight(), 0);
    }

    CHECK_EQ (checkInvariants (f.wm, false), juce::String());
}

TEST_CASE ("wm/geometry/monitor change re-lays out")
{
    Fixture f;
    const auto a = f.add();
    int changes = 0;
    f.wm.onChange = [&] { ++changes; };
    const auto rev = f.wm.getRevision();
    f.wm.setMonitor ({ 0, 0, 800, 600 }, juce::BorderSize<int> (0));
    CHECK_EQ (changes, 1);
    CHECK_GT (f.wm.getRevision(), rev);
    CHECK_RECT (f.frame (a), 22, 22, 756, 556);
    f.wm.setMonitor ({ 0, 0, 800, 600 }, juce::BorderSize<int> (0));
    CHECK_EQ (changes, 1);
}
