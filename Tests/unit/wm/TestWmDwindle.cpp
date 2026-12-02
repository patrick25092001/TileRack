// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

namespace
{
    WmSettings withForceSplit (int mode)
    {
        auto s = defaultSettings();
        s.forceSplit = mode;
        return s;
    }
}

TEST_CASE ("wm/dwindle/forceSplit 0 without cursor puts the new window second")
{
    Fixture f (withForceSplit (0));
    const auto a = f.add();
    const auto b = f.add();
    CHECK_LT (f.frame (a).getX(), f.frame (b).getX());
}

TEST_CASE ("wm/dwindle/forceSplit 0 follows the cursor half")
{
    Fixture f (withForceSplit (0));
    const auto a = f.add();
    const auto b = f.addAt ({ 300, 400 });             // left half of a's box
    CHECK_RECT (f.cell (b), 20, 52, 775, 828);
    CHECK_RECT (f.cell (a), 805, 52, 775, 828);

    // b is focused; its box is the left half (0..800 x 32..900): tall -> top/bottom split, cursor in the bottom half.
    const auto c = f.addAt ({ 300, 800 });
    CHECK_GT (f.cell (c).getY(), f.cell (b).getY());

    // Cursor outside the target box: second child.
    f.wm.focusWindow (a);
    const auto d = f.addAt ({ 100, 100 });
    CHECK_GT (f.cell (d).getY(), f.cell (a).getY());
}

TEST_CASE ("wm/dwindle/forceSplit 1 and 2 ignore the cursor")
{
    {
        Fixture f (withForceSplit (1));
        const auto a = f.add();
        const auto b = f.addAt ({ 1500, 400 });
        CHECK_RECT (f.cell (b), 20, 52, 775, 828);
        CHECK_RECT (f.cell (a), 805, 52, 775, 828);
    }
    {
        Fixture f (withForceSplit (2));
        const auto a = f.add();
        const auto b = f.addAt ({ 100, 400 });
        CHECK_RECT (f.cell (a), 20, 52, 775, 828);
        CHECK_RECT (f.cell (b), 805, 52, 775, 828);
    }
}

TEST_CASE ("wm/dwindle/smartSplit picks the edge by triangle and locks it")
{
    auto s = defaultSettings();
    s.smartSplit = true;

    {
        Fixture f (s);
        const auto a = f.add();
        const auto b = f.addAt ({ 800, 60 });           // top triangle
        CHECK_RECT (f.cell (b), 20, 52, 1560, 409);
        CHECK_RECT (f.cell (a), 20, 471, 1560, 409);

        // Locked: even though preserveSplit is off and the box is wide, the direction stays top/bottom.
        f.wm.setMonitor ({ 0, 0, 2000, 900 }, juce::BorderSize<int> (32, 0, 0, 0));
        CHECK_LT (f.cell (b).getBottom(), f.cell (a).getY());
    }
    {
        Fixture f (s);
        const auto a = f.add();
        const auto b = f.addAt ({ 800, 880 });          // bottom
        CHECK_GT (f.cell (b).getY(), f.cell (a).getY());
        CHECK_EQ (f.cell (b).getX(), f.cell (a).getX());
    }
    {
        Fixture f (s);
        const auto a = f.add();
        const auto b = f.addAt ({ 30, 466 });           // left
        CHECK_LT (f.cell (b).getX(), f.cell (a).getX());
    }
    {
        Fixture f (s);
        const auto a = f.add();
        const auto b = f.addAt ({ 1580, 466 });         // right
        CHECK_GT (f.cell (b).getX(), f.cell (a).getX());
    }
}

TEST_CASE ("wm/dwindle/preserveSplit off follows the aspect ratio")
{
    auto s = defaultSettings();
    s.preserveSplit = false;
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    CHECK_EQ (f.cell (a).getY(), f.cell (b).getY());          // side by side

    f.wm.setMonitor ({ 0, 0, 600, 1400 }, {});                  // tall: recomputed
    CHECK_EQ (f.cell (a).getX(), f.cell (b).getX());
    CHECK_LT (f.cell (a).getY(), f.cell (b).getY());
}

TEST_CASE ("wm/dwindle/preserveSplit on keeps the creation direction")
{
    auto s = defaultSettings();
    s.preserveSplit = true;
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    f.wm.setMonitor ({ 0, 0, 600, 1400 }, {});
    CHECK_EQ (f.cell (a).getY(), f.cell (b).getY());
    CHECK_LT (f.cell (a).getX(), f.cell (b).getX());

    f.run ("togglesplit");
    CHECK_EQ (f.cell (a).getX(), f.cell (b).getX());
}

TEST_CASE ("wm/dwindle/togglesplit flips and locks the parent")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    CHECK (f.run ("togglesplit").changed);
    CHECK_RECT (f.cell (a), 20, 52, 1560, 409);
    CHECK_RECT (f.cell (b), 20, 471, 1560, 409);

    // Locked with preserveSplit off: the aspect ratio no longer decides.
    f.wm.setMonitor ({ 0, 0, 3000, 600 }, {});
    CHECK_EQ (f.cell (a).getX(), f.cell (b).getX());

    f.run ("togglesplit");
    CHECK_EQ (f.cell (a).getY(), f.cell (b).getY());

    // A lone window has no parent: nothing changes.
    Fixture g;
    g.add();
    CHECK (! g.run ("togglesplit").changed);
    CHECK (g.run ("layoutmsg", "togglesplit").handled);
}

TEST_CASE ("wm/dwindle/swapsplit swaps the parent's children")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("swapsplit");
    CHECK_RECT (f.cell (b), 20, 52, 775, 828);
    CHECK_RECT (f.cell (a), 805, 52, 775, 828);
    f.run ("layoutmsg", "swapsplit");
    CHECK_RECT (f.cell (a), 20, 52, 775, 828);
}

TEST_CASE ("wm/dwindle/preselect overrides the next insert once")
{
    Fixture f;
    const auto a = f.add();
    CHECK (f.run ("layoutmsg", "preselect l").changed);
    const auto b = f.add();
    CHECK_RECT (f.cell (b), 20, 52, 775, 828);
    CHECK_RECT (f.cell (a), 805, 52, 775, 828);

    // Consumed: the next window uses the normal rules (b focused, tall box -> below b).
    const auto c = f.add();
    CHECK_EQ (f.cell (c).getX(), f.cell (b).getX());
    CHECK_GT (f.cell (c).getY(), f.cell (b).getY());

    f.wm.focusWindow (a);
    f.run ("layoutmsg", "preselect u");
    const auto d = f.add();
    CHECK_EQ (f.cell (d).getX(), f.cell (a).getX());
    CHECK_LT (f.cell (d).getY(), f.cell (a).getY());

    CHECK (f.run ("layoutmsg", "preselect sideways").error.isNotEmpty());
}

TEST_CASE ("wm/dwindle/resizeactive moves the nearest matching boundary")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();

    f.wm.focusWindow (a);                       // child 0: grows to the right
    f.run ("resizeactive", "100 0");
    CHECK_EQ (f.cell (a).getWidth(), 900 - 25);
    CHECK_EQ (f.cell (b).getX(), 905);

    f.wm.focusWindow (b);                       // child 1: grows to the left
    f.run ("resizeactive", "200 0");
    CHECK_EQ (f.cell (a).getWidth(), 700 - 25);

    // No top/bottom split above: dy does nothing.
    CHECK (! f.run ("resizeactive", "0 50").changed);

    CHECK (f.run ("resizeactive", "abc").error.isNotEmpty());
    CHECK (f.run ("resizeactive", "10").error.isNotEmpty());
}

TEST_CASE ("wm/dwindle/resizeactive dy and clamping")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                     // [a | b / c], c focused (child 1 of the top/bottom split)
    f.run ("resizeactive", "0 50");             // grows upwards: ratio 0.5 - 50/868
    CHECK_EQ (f.cell (c).getHeight(), 434 + 50 - 25);
    CHECK_EQ (f.cell (b).getHeight(), 434 - 50 - 25);

    f.run ("resizeactive", "0 -5000");          // c child 1: ratio clamped to 0.95 -> b gets 95 %
    CHECK_EQ (f.cell (b).getHeight(), juce::roundToInt (868 * 0.95) - 25);
    f.run ("resizeactive", "5000 0");           // root ratio clamped to 0.05: a keeps 80 px
    CHECK_EQ (f.cell (a).getWidth(), 80 - 25);
}

TEST_CASE ("wm/dwindle/movewindow re-inserts beside the neighbour")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("movewindow", "l");                  // [a | b] -> [b | a]
    CHECK_RECT (f.cell (b), 20, 52, 775, 828);
    CHECK_RECT (f.cell (a), 805, 52, 775, 828);
    CHECK_EQ (f.wm.getFocusedWindow(), b);

    f.run ("movewindow", "r");
    CHECK_RECT (f.cell (a), 20, 52, 775, 828);
    CHECK_RECT (f.cell (b), 805, 52, 775, 828);
}

TEST_CASE ("wm/dwindle/movewindow into a deeper split")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                     // [a | b / c], c focused
    f.run ("movewindow", "l");                  // c splits a's leaf on the left: [c | a] | b
    CHECK_RECT (f.cell (c), 20, 52, 375, 828);
    CHECK_RECT (f.cell (a), 405, 52, 390, 828);
    CHECK_RECT (f.cell (b), 805, 52, 775, 828);
}

TEST_CASE ("wm/dwindle/movewindow without neighbour moves to the workspace edge")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                     // [a | b / c]
    f.wm.focusWindow (b);
    f.run ("movewindow", "u");                  // nothing above b -> new root, b on top
    CHECK_RECT (f.cell (b), 20, 52, 1560, 409);
    CHECK_RECT (f.cell (a), 20, 471, 775, 409);
    CHECK_RECT (f.cell (c), 805, 471, 775, 409);

    // A single window cannot move anywhere.
    Fixture g;
    g.add();
    CHECK (! g.run ("movewindow", "r").changed);
    CHECK (g.run ("movewindow", "nowhere").error.isNotEmpty());
}

TEST_CASE ("wm/dwindle/movewindow on floating windows moves 50 px")
{
    Fixture f;
    const auto fl = f.addFloating ({ 400, 300 });
    const auto before = f.frame (fl);
    f.run ("movewindow", "r");
    CHECK_EQ (f.frame (fl).getX(), before.getX() + 50);
    f.run ("movewindow", "u");
    CHECK_EQ (f.frame (fl).getY(), before.getY() - 50);
}

TEST_CASE ("wm/dwindle/swapwindow swaps leaves and keeps focus")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                     // [a | b / c]
    f.wm.focusWindow (a);
    f.run ("swapwindow", "r");                  // neighbour to the right: most recent of b/c (c)
    CHECK_RECT (f.cell (c), 20, 52, 775, 828);
    CHECK_RECT (f.cell (a), 805, 471, 775, 409);
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    CHECK_RECT (f.cell (b), 805, 52, 775, 409);
    CHECK (! f.run ("swapwindow", "r").changed);  // nothing to the right of a now
}

TEST_CASE ("wm/dwindle/movefocus neighbour rules")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                     // [a | b / c]

    f.wm.focusWindow (a);
    f.run ("movefocus", "r");                   // b and c tie on distance/overlap/centre -> most recent (c)
    CHECK_EQ (f.wm.getFocusedWindow(), c);

    f.run ("movefocus", "u");
    CHECK_EQ (f.wm.getFocusedWindow(), b);

    f.wm.focusWindow (a);
    f.run ("movefocus", "right");               // now b is the more recent one
    CHECK_EQ (f.wm.getFocusedWindow(), b);

    f.run ("movefocus", "d");
    CHECK_EQ (f.wm.getFocusedWindow(), c);
    f.run ("movefocus", "l");
    CHECK_EQ (f.wm.getFocusedWindow(), a);

    CHECK (! f.run ("movefocus", "l").changed);  // nothing to the left
    CHECK (f.run ("movefocus", "x").error.isNotEmpty());
}

TEST_CASE ("wm/dwindle/movefocus prefers perpendicular overlap and smaller distance")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    const auto d = f.add();                     // [a | b / (c | d)]
    f.wm.focusWindow (d);
    f.run ("movefocus", "l");                   // c is adjacent (distance 14), a further away
    CHECK_EQ (f.wm.getFocusedWindow(), c);
    f.run ("movefocus", "l");
    CHECK_EQ (f.wm.getFocusedWindow(), a);

    f.wm.focusWindow (d);
    f.run ("movefocus", "u");                   // b overlaps d horizontally
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    juce::ignoreUnused (a);
}

TEST_CASE ("wm/dwindle/movefocus includes floating windows")
{
    Fixture f;
    const auto a = f.add();
    const auto fl = f.addFloating ({ 200, 200 });
    f.wm.setFloatingBounds (fl, { 1300, 300, 200, 200 });
    f.wm.focusWindow (a);
    f.run ("movefocus", "r");                   // the floating window lies beyond a's right edge? a spans the desktop
    CHECK_EQ (f.wm.getFocusedWindow(), a);       // no: a covers 22..1578, so the float is not beyond its edge

    f.wm.setFloatingBounds (fl, { 1300, 300, 200, 200 });
    const auto b = f.add();                     // [a | b], float at x 1300 over b
    f.wm.focusWindow (a);
    f.run ("movefocus", "r");
    CHECK (f.wm.getFocusedWindow() == b || f.wm.getFocusedWindow() == fl);
}

TEST_CASE ("wm/dwindle/fullscreen monocle focus")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (a);
    f.run ("fullscreen", "0");
    CHECK (! f.visible (b));

    f.run ("movefocus", "r");                   // neighbour by the tiled layout, becomes fullscreen
    const auto now = f.wm.getFocusedWindow();
    CHECK (now == b || now == c);
    CHECK (f.wm.getWindow (now)->fullscreen == FullscreenMode::fullscreen);
    CHECK (f.wm.getWindow (a)->fullscreen == FullscreenMode::none);
    CHECK (f.visible (now));
    CHECK (! f.visible (a));
    CHECK_RECT (f.frame (now), 0, 0, 1600, 900);
}

TEST_CASE ("wm/dwindle/remove lets the sibling take the parent")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.closeWindow (b);
    CHECK_RECT (f.cell (a), 20, 52, 775, 828);
    CHECK_RECT (f.cell (c), 805, 52, 775, 828);
    f.wm.closeWindow (a);
    CHECK_RECT (f.cell (c), 20, 52, 1560, 828);
    CHECK (! f.wm.closeWindow (a));
}

TEST_CASE ("wm/dwindle/new windows split the most recently focused tile")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.wm.focusWindow (a);
    const auto c = f.add();                     // splits a (tall box -> stacked)
    CHECK_EQ (f.cell (c).getX(), f.cell (a).getX());
    CHECK_GT (f.cell (c).getY(), f.cell (a).getY());
    CHECK_RECT (f.cell (b), 805, 52, 775, 828);

    // Focus on a floating window: the target is still the most recent tiled one (c).
    const auto fl = f.addFloating ({ 200, 200 });
    CHECK_EQ (f.wm.getFocusedWindow(), fl);
    const auto d = f.add();
    CHECK_EQ (f.cell (d).getY(), f.cell (c).getY());
}

//==============================================================================
// The UI reports the mouse position (setCursorPosition); windows that get tiled without their own cursor use it.

TEST_CASE ("wm/dwindle/the reported cursor position picks the split side of new and re-tiled windows")
{
    {
        Fixture f (withForceSplit (0));
        const auto a = f.add();
        const auto revision = f.wm.getRevision();
        f.wm.setCursorPosition (Point (300, 400));          // left half of a's box
        CHECK_EQ (f.wm.getRevision(), revision);            // not a state change

        const auto b = f.add();                             // no WindowSpec::cursor: the reported one counts
        CHECK_RECT (f.cell (b), 20, 52, 775, 828);
        CHECK_RECT (f.cell (a), 805, 52, 775, 828);

        // A WindowSpec cursor wins over the reported one.
        f.wm.focusWindow (a);
        f.wm.setCursorPosition (Point (1000, 100));         // top half of a's (tall) box
        const auto c = f.addAt ({ 1000, 800 });             // ...but the spec says bottom half
        CHECK_GT (f.cell (c).getY(), f.cell (a).getY());

        // Without a position (mouse outside the desktop): right / bottom, as before.
        f.wm.focusWindow (b);
        f.wm.setCursorPosition (std::nullopt);
        const auto d = f.add();
        CHECK_GT (f.cell (d).getY(), f.cell (b).getY());
        CHECK_EQ (checkInvariants (f.wm), juce::String());
    }

    {
        // togglefloating back to tiled: the cursor decides the side as well.
        Fixture f (withForceSplit (0));
        const auto a = f.add();
        const auto b = f.add();                             // [a | b]
        f.run ("togglefloating");                           // b floats, a fills the desktop
        CHECK (f.wm.getWindow (b)->floating);
        f.wm.setCursorPosition (Point (300, 400));          // left half of a
        f.run ("togglefloating");
        CHECK (! f.wm.getWindow (b)->floating);
        CHECK_LT (f.cell (b).getX(), f.cell (a).getX());
    }

    {
        // A window opened on a hidden workspace ignores the cursor (it is over the visible one).
        Fixture f (withForceSplit (0));
        WindowSpec spec;
        spec.workspace = 2;
        const auto a = f.addSpec (spec);
        f.wm.setCursorPosition (Point (300, 400));
        const auto b = f.addSpec (spec);
        f.run ("workspace", "2");
        CHECK_GT (f.cell (b).getX(), f.cell (a).getX());
    }

    {
        auto s = defaultSettings();
        s.smartSplit = true;
        Fixture f (s);
        const auto a = f.add();
        f.wm.setCursorPosition (Point (800, 60));           // top triangle
        const auto b = f.add();
        CHECK_RECT (f.cell (b), 20, 52, 1560, 409);
        CHECK_RECT (f.cell (a), 20, 471, 1560, 409);
    }
}
