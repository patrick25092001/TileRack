// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

namespace
{
    struct Coverage
    {
        int maxWindows = 0, groupedSteps = 0, floatingSteps = 0, fullscreenSteps = 0, specialSteps = 0, masterSteps = 0,
            pseudoSteps = 0, changedSteps = 0;
    };

    /** Runs 'steps' random dispatches and checks every invariant after each one. Returns the first failure. */
    juce::String fuzz (int seed, int steps, Rect monitor, juce::BorderSize<int> reserved, Coverage* coverage = nullptr)
    {
        auto s = defaultSettings();
        juce::Random cfg (seed);
        s.preserveSplit = cfg.nextBool();
        s.smartSplit = cfg.nextInt (3) == 0;
        s.forceSplit = cfg.nextInt (3);
        s.noGapsWhenOnly = cfg.nextInt (3) == 0;
        s.newStatus = juce::StringArray { "master", "slave", "inherit" } [cfg.nextInt (3)];
        s.newOnTop = cfg.nextBool();
        s.orientation = juce::StringArray { "left", "right", "top", "bottom", "center" } [cfg.nextInt (5)];
        s.layout = cfg.nextBool() ? LayoutKind::master : LayoutKind::dwindle;
        s.splitWidthMultiplier = 0.5f + cfg.nextFloat() * 1.5f;
        s.defaultSplitRatio = 0.3f + cfg.nextFloat() * 1.4f;
        s.gapsIn = cfg.nextInt (12);
        s.gapsOut = cfg.nextInt (30);
        s.borderSize = cfg.nextInt (4);
        s.rules = { { "float", "", "^K1$", "^P1$" }, { "group", "", "", "^P2$" }, { "workspace", "2 silent", "^K2$", "^P3$" } };

        Fixture f (s);
        f.wm.setMonitor (monitor, reserved);
        juce::Random rng (seed * 7919);

        std::set<WindowId> known;
        WindowId maxSeen = 0;
        std::vector<juce::String> log;

        for (int i = 0; i < steps; ++i)
        {
            const auto before = f.wm.getWindowIds();
            log.clear();
            randomStep (f, rng, &log);
            const auto after = f.wm.getWindowIds();
            const auto step = log.empty() ? juce::String ("?") : log.back();

            for (auto id : before)
                if (std::find (after.begin(), after.end(), id) == after.end() && ! step.startsWith ("close"))
                    return "window " + juce::String (id) + " vanished at step " + juce::String (i) + " (" + step + ")";

            for (auto id : after)
            {
                if (known.insert (id).second)
                {
                    if (id <= maxSeen)
                        return "id " + juce::String (id) + " reused/not increasing at step " + juce::String (i);

                    maxSeen = id;
                }
            }

            const auto problems = checkInvariants (f.wm);

            if (problems.isNotEmpty())
                return "seed " + juce::String (seed) + " step " + juce::String (i) + " (" + step + "): " + problems;

            if (coverage != nullptr)
            {
                auto& cv = *coverage;
                cv.maxWindows = juce::jmax (cv.maxWindows, (int) after.size());
                bool g = false, fl = false, fs = false, ps = false;

                for (auto id : after)
                {
                    auto* w = f.wm.getWindow (id);
                    g |= w->group != kNoGroup && f.wm.getGroup (w->group)->members.size() > 1;
                    fl |= w->floating;
                    fs |= w->fullscreen != FullscreenMode::none;
                    ps |= w->pseudo;
                }

                cv.groupedSteps += g ? 1 : 0;
                cv.floatingSteps += fl ? 1 : 0;
                cv.fullscreenSteps += fs ? 1 : 0;
                cv.pseudoSteps += ps ? 1 : 0;
                cv.specialSteps += f.wm.isSpecialVisible() ? 1 : 0;
                cv.masterSteps += f.wm.getLayout (f.wm.getActiveWorkspace()) == LayoutKind::master ? 1 : 0;
                cv.changedSteps += f.wm.getRevision() > 0 ? 1 : 0;
            }
        }

        return {};
    }
}

TEST_CASE ("wm/fuzz/2000 random dispatches keep every invariant")
{
    Coverage cv;

    for (int seed = 1; seed <= 8; ++seed)
    {
        const auto r = fuzz (seed, 2000, { 0, 0, 1600, 900 }, juce::BorderSize<int> (32, 0, 0, 0), &cv);
        CHECK_MSG (r.isEmpty(), r);
    }

    // The random walk must actually reach the interesting states.
    CHECK_GE (cv.maxWindows, 8);
    CHECK_GT (cv.groupedSteps, 100);
    CHECK_GT (cv.floatingSteps, 100);
    CHECK_GT (cv.fullscreenSteps, 100);
    CHECK_GT (cv.pseudoSteps, 100);
    CHECK_GT (cv.specialSteps, 100);
    CHECK_GT (cv.masterSteps, 100);
    TEST_INFO ("coverage: max windows " + juce::String (cv.maxWindows) + ", grouped " + juce::String (cv.groupedSteps)
               + ", floating " + juce::String (cv.floatingSteps) + ", fullscreen " + juce::String (cv.fullscreenSteps)
               + ", special " + juce::String (cv.specialSteps) + ", master " + juce::String (cv.masterSteps));
}

TEST_CASE ("wm/fuzz/odd monitors")
{
    CHECK_EQ (fuzz (101, 2000, { 0, 0, 0, 0 }, {}), juce::String());
    CHECK_EQ (fuzz (102, 1000, { 0, 0, 37, 23 }, juce::BorderSize<int> (32, 0, 0, 0)), juce::String());
    CHECK_EQ (fuzz (103, 1000, { 100, 50, 900, 560 }, juce::BorderSize<int> (0, 0, 28, 0)), juce::String());
    CHECK_EQ (fuzz (104, 1000, { 0, 0, 7680, 4320 }, juce::BorderSize<int> (40, 0, 0, 0)), juce::String());
}

TEST_CASE ("wm/fuzz/settings changes mid-session")
{
    Fixture f;
    juce::Random rng (4242);
    juce::String failure;

    for (int i = 0; i < 1500 && failure.isEmpty(); ++i)
    {
        if (i % 100 == 0)
        {
            auto s = defaultSettings();
            s.preserveSplit = rng.nextBool();
            s.layout = rng.nextBool() ? LayoutKind::master : LayoutKind::dwindle;
            s.workspaceCount = 1 + rng.nextInt (10);
            s.gapsIn = rng.nextInt (20);
            s.gapsOut = rng.nextInt (40);
            s.borderSize = rng.nextInt (6);
            s.noGapsWhenOnly = rng.nextBool();
            f.wm.setSettings (s);
            f.wm.setMonitor ({ 0, 0, 400 + rng.nextInt (2000), 300 + rng.nextInt (1200) }, juce::BorderSize<int> (rng.nextInt (40), 0, 0, 0));
        }

        randomStep (f, rng);
        const auto problems = checkInvariants (f.wm);

        if (problems.isNotEmpty())
            failure = "step " + juce::String (i) + ": " + problems;
    }

    CHECK_EQ (failure, juce::String());
}

TEST_CASE ("wm/fuzz/every dispatcher with bad arguments")
{
    Fixture f;
    f.add();
    f.add();
    f.addFloating();
    static const char* names[] = { "movefocus", "movewindow", "swapwindow", "togglefloating", "setfloating", "settiled",
                                   "fullscreen", "pseudo", "togglesplit", "swapsplit", "resizeactive", "moveactive",
                                   "centerwindow", "workspace", "movetoworkspace", "movetoworkspacesilent",
                                   "togglespecialworkspace", "togglegroup", "changegroupactive", "moveintogroup",
                                   "moveoutofgroup", "cyclenext", "focuswindow", "focuscurrentorlast", "bringactivetotop",
                                   "layoutmsg", "setlayout" };
    static const char* args[] = { "", " ", "x", "-", "+", "e", "e+", "999999999999", "-5 -5", "exact", "exact a b",
                                  "1 2 3", "id:", "title:", "class:(", "special:", "mfact exact", "preselect" };

    for (auto* n : names)
        for (auto* a : args)
        {
            const auto r = f.run (n, a);
            CHECK (r.handled);
        }

    CHECK_EQ (checkInvariants (f.wm), juce::String());
}
