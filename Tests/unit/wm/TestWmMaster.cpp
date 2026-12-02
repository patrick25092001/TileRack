// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

namespace
{
    WmSettings masterSettings (const juce::String& orientation = "left", const juce::String& status = "slave")
    {
        auto s = defaultSettings();
        s.layout = LayoutKind::master;
        s.orientation = orientation;
        s.newStatus = status;
        return s;
    }

    std::vector<WindowId> masterOrder (const WindowManager& wm, int ws = 1)
    {
        return layoutRefs (wm).master[ws];
    }
}

TEST_CASE ("wm/master/left orientation geometry")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 1560, 828);          // no slaves: masters take the whole width

    const auto b = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 855, 828);
    CHECK_RECT (f.cell (b), 885, 52, 695, 828);

    const auto c = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 855, 828);
    CHECK_RECT (f.cell (b), 885, 52, 695, 409);
    CHECK_RECT (f.cell (c), 885, 471, 695, 409);
    CHECK_RECT (f.frame (c), 887, 473, 691, 405);
}

TEST_CASE ("wm/master/right orientation geometry")
{
    Fixture f (masterSettings ("right"));
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    CHECK_RECT (f.cell (a), 725, 52, 855, 828);
    CHECK_RECT (f.cell (b), 20, 52, 695, 409);
    CHECK_RECT (f.cell (c), 20, 471, 695, 409);
}

TEST_CASE ("wm/master/top and bottom orientation geometry")
{
    {
        Fixture f (masterSettings ("top"));
        const auto a = f.add();
        const auto b = f.add();
        const auto c = f.add();
        CHECK_RECT (f.cell (a), 20, 52, 1560, 452);
        CHECK_RECT (f.cell (b), 20, 514, 775, 366);
        CHECK_RECT (f.cell (c), 805, 514, 775, 366);
    }
    {
        Fixture f (masterSettings ("bottom"));
        const auto a = f.add();
        const auto b = f.add();
        const auto c = f.add();
        CHECK_RECT (f.cell (a), 20, 428, 1560, 452);
        CHECK_RECT (f.cell (b), 20, 52, 775, 366);
        CHECK_RECT (f.cell (c), 805, 52, 775, 366);
    }
}

TEST_CASE ("wm/master/center orientation geometry")
{
    Fixture f (masterSettings ("center"));
    const auto a = f.add();
    const auto b = f.add();
    CHECK_RECT (f.cell (a), 20, 52, 855, 828);           // one slave: behaves like left
    CHECK_RECT (f.cell (b), 885, 52, 695, 828);

    const auto c = f.add();
    CHECK_RECT (f.cell (c), 20, 52, 335, 828);           // second slave: left column
    CHECK_RECT (f.cell (a), 365, 52, 870, 828);          // master centred, 880 wide
    CHECK_RECT (f.cell (b), 1245, 52, 335, 828);         // first slave: right column

    const auto d = f.add();                              // third slave: right column again, under b
    CHECK_RECT (f.cell (b), 1245, 52, 335, 409);
    CHECK_RECT (f.cell (d), 1245, 471, 335, 409);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}

TEST_CASE ("wm/master/new_status master slave newOnTop inherit")
{
    {
        Fixture f (masterSettings ("left", "master"));
        const auto a = f.add();
        const auto b = f.add();
        CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, a }));
        CHECK_EQ (f.cell (b).getX(), 20);
    }
    {
        auto s = masterSettings();
        s.newOnTop = true;
        Fixture f (s);
        const auto a = f.add();
        const auto b = f.add();
        const auto c = f.add();
        CHECK (masterOrder (f.wm) == (std::vector<WindowId> { a, c, b }));
        CHECK_EQ (f.cell (c).getY(), 52);
    }
    {
        Fixture f (masterSettings ("left", "inherit"));
        const auto a = f.add();
        const auto b = f.add();                          // a (focused) is master -> b becomes master
        CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, a }));
        f.wm.focusWindow (a);                            // a is a slave now
        const auto c = f.add();
        CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, a, c }));
    }
}

TEST_CASE ("wm/master/swapwithmaster and focusmaster")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.run ("layoutmsg", "swapwithmaster");                // c <-> a, focus stays on c (auto)
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { c, b, a }));
    CHECK_EQ (f.wm.getFocusedWindow(), c);

    f.run ("layoutmsg", "swapwithmaster");                // c is master: swap with the first child (b)
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, c, a }));
    CHECK_EQ (f.wm.getFocusedWindow(), c);

    f.wm.focusWindow (a);
    f.run ("layoutmsg", "swapwithmaster master");         // focus the new master
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { a, c, b }));
    CHECK_EQ (f.wm.getFocusedWindow(), a);

    f.wm.focusWindow (b);
    f.run ("layoutmsg", "swapwithmaster child");          // focus the window now in the child position
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, c, a }));
    CHECK_EQ (f.wm.getFocusedWindow(), a);

    f.run ("layoutmsg", "focusmaster");
    CHECK_EQ (f.wm.getFocusedWindow(), b);
}

TEST_CASE ("wm/master/addmaster removemaster")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.run ("layoutmsg", "addmaster");
    CHECK_RECT (f.cell (a), 20, 52, 855, 409);
    CHECK_RECT (f.cell (b), 20, 471, 855, 409);
    CHECK_RECT (f.cell (c), 885, 52, 695, 828);

    CHECK (! f.run ("layoutmsg", "addmaster").changed);   // at least one slave must stay
    f.run ("layoutmsg", "removemaster");
    CHECK_RECT (f.cell (a), 20, 52, 855, 828);
    CHECK (! f.run ("layoutmsg", "removemaster").changed);
}

TEST_CASE ("wm/master/orientation messages")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    f.add();
    f.run ("layoutmsg", "orientationright");
    CHECK_EQ (f.cell (a).getX(), 725);
    f.run ("layoutmsg", "orientationtop");
    CHECK_RECT (f.cell (a), 20, 52, 1560, 452);
    f.run ("layoutmsg", "orientationbottom");
    CHECK_EQ (f.cell (a).getY(), 428);
    f.run ("layoutmsg", "orientationleft");
    CHECK_EQ (f.cell (a).getX(), 20);
    f.run ("layoutmsg", "orientationnext");               // left -> top
    CHECK_EQ (f.cell (a).getWidth(), 1560);
    f.run ("layoutmsg", "orientationprev");               // top -> left
    CHECK_RECT (f.cell (a), 20, 52, 855, 828);
    f.run ("layoutmsg", "orientationprev");               // left -> center (wraps)
    f.run ("layoutmsg", "orientationnext");               // center -> left
    CHECK_RECT (f.cell (a), 20, 52, 855, 828);
}

TEST_CASE ("wm/master/mfact forms")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    f.add();
    f.run ("layoutmsg", "mfact exact 0.7");
    CHECK_EQ (f.cell (a).getWidth(), 1120 - 25);
    f.run ("layoutmsg", "mfact +0.1");
    CHECK_EQ (f.cell (a).getWidth(), 1280 - 25);
    f.run ("layoutmsg", "mfact -0.2");
    CHECK_EQ (f.cell (a).getWidth(), 960 - 25);
    f.run ("layoutmsg", "mfact 0.5");                     // unsigned = absolute
    CHECK_EQ (f.cell (a).getWidth(), 800 - 25);
    f.run ("layoutmsg", "mfact 2");                       // clamped to 0.95
    CHECK_EQ (f.cell (a).getWidth(), 1520 - 25);
    CHECK (f.run ("layoutmsg", "mfact abc").error.isNotEmpty());
    CHECK (f.run ("layoutmsg", "mfact exact").error.isNotEmpty());
    CHECK (f.run ("layoutmsg", "mfact").error.isNotEmpty());

    // Per workspace.
    f.run ("workspace", "2");
    const auto c = f.add();
    f.add();
    CHECK_EQ (f.cell (c).getWidth(), 880 - 25);
}

TEST_CASE ("wm/master/cycle swap roll")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (a);
    f.run ("layoutmsg", "cyclenext");
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    f.run ("layoutmsg", "cycleprev");
    f.run ("layoutmsg", "cycleprev");
    CHECK_EQ (f.wm.getFocusedWindow(), c);               // wraps

    f.wm.focusWindow (a);
    f.run ("layoutmsg", "swapnext");
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, a, c }));
    CHECK_EQ (f.wm.getFocusedWindow(), a);
    f.run ("layoutmsg", "swapprev");
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { a, b, c }));

    f.run ("layoutmsg", "rollnext");
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { b, c, a }));
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    f.run ("layoutmsg", "rollprev");
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { a, b, c }));
    CHECK_EQ (f.wm.getFocusedWindow(), a);
}

TEST_CASE ("wm/master/unknown and cross-layout messages")
{
    Fixture f (masterSettings());
    f.add();
    f.add();
    const auto r = f.run ("layoutmsg", "frobnicate");
    CHECK (r.handled);
    CHECK (r.error.isNotEmpty());
    CHECK (f.run ("layoutmsg", "").error.isNotEmpty());

    const auto t = f.run ("layoutmsg", "togglesplit");   // dwindle message on a master workspace
    CHECK (t.error.isEmpty());
    CHECK (! t.changed);

    Fixture d;
    d.add();
    d.add();
    const auto m = d.run ("layoutmsg", "addmaster");      // master message on a dwindle workspace
    CHECK (m.error.isEmpty());
    CHECK (! m.changed);
}

TEST_CASE ("wm/master/resizeactive changes mfact and weights")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (a);
    f.run ("resizeactive", "100 0");                     // master grows
    CHECK_EQ (f.cell (a).getWidth(), 980 - 25);
    f.wm.focusWindow (b);
    f.run ("resizeactive", "100 0");                     // a slave grows -> master shrinks
    CHECK_EQ (f.cell (a).getWidth(), 880 - 25);

    f.run ("resizeactive", "0 100");                     // weight inside the stack column
    CHECK_EQ (f.cell (b).getHeight(), 479 - 25);
    CHECK_EQ (f.cell (c).getHeight(), 389 - 25);

    Fixture t (masterSettings ("top"));
    const auto m = t.add();
    t.add();
    t.run ("workspace", "1");
    t.wm.focusWindow (m);
    t.run ("resizeactive", "0 100");                     // top orientation: dy changes mfact
    CHECK_EQ (t.cell (m).getHeight(), juce::roundToInt (868 * (0.55 + 100.0 / 868)) - 25);
}

TEST_CASE ("wm/master/movewindow and swapwindow swap with the neighbour")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.run ("movewindow", "l");                          // c (bottom right) <-> a (left)
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { c, b, a }));
    CHECK_EQ (f.wm.getFocusedWindow(), c);

    f.wm.focusWindow (a);                               // a is bottom right now
    f.run ("swapwindow", "u");
    CHECK (masterOrder (f.wm) == (std::vector<WindowId> { c, a, b }));
}

TEST_CASE ("wm/master/split drag changes mfact and weights")
{
    Fixture f (masterSettings());
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();

    auto h = f.wm.hitTestSplit ({ 880, 400 }, 10);
    REQUIRE (h.has_value());
    CHECK (h->layout == LayoutKind::master);
    CHECK_EQ (h->nodeId, -1);
    CHECK (! h->horizontalBoundary);
    f.wm.dragSplit (*h, { 1000, 400 });
    CHECK_EQ (f.cell (a).getWidth(), 1000 - 25);

    auto s = f.wm.hitTestSplit ({ 1200, 466 }, 10);
    REQUIRE (s.has_value());
    CHECK_EQ (s->nodeId, 1);
    CHECK (s->horizontalBoundary);
    f.wm.dragSplit (*s, { 1200, 566 });
    CHECK_EQ (f.cell (b).getHeight(), 534 - 25);
    CHECK_EQ (f.cell (c).getY(), 32 + 534 + 5);

    CHECK (! f.wm.hitTestSplit ({ 400, 400 }, 10).has_value());
}

TEST_CASE ("wm/master/setlayout toggle keeps both arrangements")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.add();
    f.wm.focusWindow (a);
    f.run ("movewindow", "u");                          // rearranges the dwindle tree only
    f.run ("resizeactive", "0 100");
    const auto dwindleLayout = describePlacements (f.wm);

    f.run ("setlayout", "toggle");
    CHECK (f.wm.getLayout (1) == LayoutKind::master);
    f.wm.focusWindow (b);
    f.run ("layoutmsg", "swapwithmaster");
    f.run ("layoutmsg", "mfact exact 0.6");
    const auto masterLayout = describePlacements (f.wm);
    CHECK_NE (masterLayout, dwindleLayout);

    f.run ("setlayout", "toggle");
    CHECK (f.wm.getLayout (1) == LayoutKind::dwindle);
    f.run ("setlayout", "master");
    const auto masterAgain = describePlacements (f.wm);
    CHECK_EQ (masterAgain, masterLayout);
    f.run ("setlayout", "dwindle");
    f.wm.focusWindow (a);
    CHECK_EQ (describePlacements (f.wm), dwindleLayout);
    CHECK_EQ (checkInvariants (f.wm), juce::String());
}
