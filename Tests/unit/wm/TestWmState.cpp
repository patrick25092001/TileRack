// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

TEST_CASE ("wm/state/round trip of a hand-built state")
{
    auto s = defaultSettings();
    s.preserveSplit = true;
    Fixture f (s);
    const auto a = f.add ("Pro-Q 4", "FabFilter");
    const auto b = f.add ("Pro-C 3", "FabFilter");
    const auto c = f.add ("Ozone 12", "iZotope");
    f.run ("togglesplit");
    f.run ("resizeactive", "37 -21");
    f.wm.focusWindow (b);
    f.run ("moveintogroup", "l");
    f.run ("workspace", "2");
    const auto d = f.addFloating ({ 640, 480 }, "Serum 2");
    f.wm.setFloatingBounds (d, { 123, 145, 640, 480 });
    f.add ("Phase Plant", "kiloHearts");
    f.run ("setlayout", "master");
    f.run ("layoutmsg", "mfact exact 0.63");
    f.run ("layoutmsg", "orientationcenter");
    f.run ("togglespecialworkspace");
    const auto sp = f.add ("Scope", "Vendor");
    f.run ("fullscreen", "1");
    f.run ("togglespecialworkspace");
    f.run ("workspace", "1");
    f.run ("layoutmsg", "preselect u");
    juce::ignoreUnused (a, c, sp);

    const auto tree = f.wm.toValueTree();
    Fixture g (s);
    g.wm.fromValueTree (tree);

    CHECK (g.wm.toValueTree().isEquivalentTo (tree));
    CHECK_EQ (describePlacements (g.wm), describePlacements (f.wm));
    CHECK (g.wm.getFocusHistory() == f.wm.getFocusHistory());
    CHECK_EQ (g.wm.getActiveWorkspace(), 1);
    CHECK_EQ (g.wm.getPreviousWorkspace(), f.wm.getPreviousWorkspace());
    CHECK (g.wm.getLayout (2) == LayoutKind::master);
    CHECK_EQ (g.wm.getWindow (d)->floatingBounds, (Rect { 123, 145, 640, 480 }));
    CHECK_EQ (g.wm.getWindow (a)->group, f.wm.getWindow (a)->group);
    CHECK (g.wm.getWindow (sp)->fullscreen == FullscreenMode::maximize);

    // The preselect survives too: the next window goes on top.
    const auto n1 = f.add();
    const auto n2 = g.add();
    CHECK_EQ (n1, n2);
    CHECK_EQ (describePlacements (g.wm), describePlacements (f.wm));
    CHECK_EQ (checkInvariants (g.wm), juce::String());
}

TEST_CASE ("wm/state/random sequences round trip losslessly and behave identically")
{
    for (int seed = 1; seed <= 25; ++seed)
    {
        auto s = defaultSettings();
        juce::Random cfg (seed);
        s.preserveSplit = cfg.nextBool();
        s.smartSplit = cfg.nextInt (4) == 0;
        s.forceSplit = cfg.nextInt (3);
        s.noGapsWhenOnly = cfg.nextInt (4) == 0;
        s.layout = cfg.nextInt (3) == 0 ? LayoutKind::master : LayoutKind::dwindle;

        Fixture f (s);
        juce::Random rng (seed * 977);

        for (int i = 0; i < 160; ++i)
            randomStep (f, rng);

        const auto tree = f.wm.toValueTree();
        Fixture g (s);
        g.wm.fromValueTree (tree);

        CHECK_MSG (g.wm.toValueTree().isEquivalentTo (tree), "seed " + juce::String (seed));
        CHECK_EQ (describePlacements (g.wm), describePlacements (f.wm));

        // Through XML text, as the session stores it.
        const auto xml = tree.createXml();
        REQUIRE (xml != nullptr);
        const auto parsed = juce::parseXML (xml->toString());
        REQUIRE (parsed != nullptr);
        Fixture h (s);
        h.wm.fromValueTree (juce::ValueTree::fromXml (*parsed));
        CHECK_EQ (describePlacements (h.wm), describePlacements (f.wm));

        // The next dispatches behave identically on the original and the restored models.
        juce::Random r1 (seed * 31), r2 (seed * 31), r3 (seed * 31);
        bool same = true;

        for (int i = 0; i < 120 && same; ++i)
        {
            randomStep (f, r1);
            randomStep (g, r2);
            randomStep (h, r3);
            same = describePlacements (f.wm) == describePlacements (g.wm)
                && describePlacements (f.wm) == describePlacements (h.wm);
        }

        CHECK_MSG (same, "behaviour diverged after restore, seed " + juce::String (seed));
        CHECK (g.wm.toValueTree().isEquivalentTo (f.wm.toValueTree()));
    }
}

TEST_CASE ("wm/state/clear and empty trees")
{
    Fixture f;
    f.add();
    f.add();
    int calls = 0;
    f.wm.onChange = [&] { ++calls; };
    f.wm.clear();
    CHECK_EQ (f.wm.getNumWindows(), 0);
    CHECK_EQ (f.wm.getFocusedWindow(), kNoWindow);
    CHECK_EQ (calls, 1);
    CHECK_EQ (f.add(), (WindowId) 1);              // ids restart only after clear()

    f.wm.fromValueTree ({});
    CHECK_EQ (f.wm.getNumWindows(), 0);
    f.wm.fromValueTree (juce::ValueTree ("SOMETHING"));
    CHECK_EQ (f.wm.getNumWindows(), 0);
}

TEST_CASE ("wm/state/garbage input is repaired")
{
    juce::ValueTree v ("WM");
    v.setProperty ("active", 77, nullptr);
    v.setProperty ("focused", 5, nullptr);
    v.setProperty ("history", "5,x,9,5,1", nullptr);

    auto addWin = [&] (int id, int ws, bool floating, int group)
    {
        juce::ValueTree w ("WINDOW");
        w.setProperty ("id", id, nullptr);
        w.setProperty ("workspace", ws, nullptr);
        w.setProperty ("floating", floating, nullptr);
        w.setProperty ("group", group, nullptr);
        w.setProperty ("fullscreen", 0, nullptr);
        v.appendChild (w, nullptr);
    };

    addWin (1, 1, false, 0);
    addWin (1, 2, false, 0);                    // duplicate id
    addWin (0, 1, false, 0);                    // invalid id
    addWin (5, 1, false, 3);                    // group 3 lists it
    addWin (6, 1, true, 3);                     // floating windows cannot be grouped
    addWin (7, 555, false, 0);                  // bad workspace -> 1
    addWin (8, 1, false, 0);                    // second fullscreen on workspace 1 -> dropped

    juce::ValueTree g ("GROUP");
    g.setProperty ("id", 3, nullptr);
    g.setProperty ("members", "5,6,42", nullptr);
    g.setProperty ("active", 9, nullptr);
    v.appendChild (g, nullptr);

    juce::ValueTree ws ("WORKSPACE");
    ws.setProperty ("id", 1, nullptr);
    juce::ValueTree dw ("DWINDLE");
    juce::ValueTree split ("NODE");
    split.setProperty ("ratio", 7.5, nullptr);
    juce::ValueTree leafA ("NODE"); leafA.setProperty ("window", 1, nullptr);
    juce::ValueTree leafB ("NODE"); leafB.setProperty ("window", 99, nullptr);   // unknown window
    split.appendChild (leafA, nullptr);
    split.appendChild (leafB, nullptr);
    dw.appendChild (split, nullptr);
    ws.appendChild (dw, nullptr);
    juce::ValueTree ms ("MASTER");
    juce::ValueTree mw ("WIN"); mw.setProperty ("id", 1, nullptr);
    juce::ValueTree mw2 ("WIN"); mw2.setProperty ("id", 1, nullptr);              // duplicate
    ms.appendChild (mw, nullptr);
    ms.appendChild (mw2, nullptr);
    ws.appendChild (ms, nullptr);
    v.appendChild (ws, nullptr);

    Fixture f;
    f.wm.fromValueTree (v);
    CHECK_EQ (f.wm.getNumWindows(), 5);
    CHECK (f.wm.getWindow (6)->group == kNoGroup);
    CHECK_EQ (f.wm.getWindow (7)->workspace, 1);
    CHECK_EQ (f.wm.getActiveWorkspace(), 10);
    CHECK_EQ (checkInvariants (f.wm), juce::String());

    // Random junk never crashes.
    juce::Random rng (99);

    for (int i = 0; i < 200; ++i)
    {
        juce::ValueTree junk ("WM");

        for (int k = 0; k < 12; ++k)
        {
            static const char* types[] = { "WINDOW", "GROUP", "WORKSPACE", "NODE", "WIN", "X" };
            juce::ValueTree c (types[rng.nextInt (6)]);
            c.setProperty ("id", rng.nextInt (12) - 2, nullptr);
            c.setProperty ("workspace", rng.nextInt (14) - 3, nullptr);
            c.setProperty ("group", rng.nextInt (4), nullptr);
            c.setProperty ("members", juce::String (rng.nextInt (8)) + "," + juce::String (rng.nextInt (8)), nullptr);
            c.setProperty ("floating", rng.nextBool(), nullptr);
            c.setProperty ("fullscreen", rng.nextInt (4) - 1, nullptr);
            juce::ValueTree d ("DWINDLE");
            juce::ValueTree n ("NODE");
            n.setProperty ("window", rng.nextInt (10), nullptr);
            d.appendChild (n, nullptr);
            c.appendChild (d, nullptr);
            junk.appendChild (c, nullptr);
        }

        junk.setProperty ("focused", rng.nextInt (10), nullptr);
        junk.setProperty ("specialVisible", rng.nextBool(), nullptr);
        f.wm.fromValueTree (junk);
        CHECK_EQ (checkInvariants (f.wm), juce::String());

        juce::Random steps (i);

        for (int k = 0; k < 10; ++k)
            randomStep (f, steps);

        CHECK_EQ (checkInvariants (f.wm), juce::String());
    }
}
