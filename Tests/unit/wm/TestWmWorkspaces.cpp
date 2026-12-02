// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

TEST_CASE ("wm/workspaces/workspace N switches and restores focus")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.wm.focusWindow (a);

    CHECK (f.run ("workspace", "3").changed);
    CHECK_EQ (f.wm.getActiveWorkspace(), 3);
    CHECK_EQ (f.wm.getPreviousWorkspace(), 1);
    CHECK_EQ (f.wm.getFocusedWindow(), kNoWindow);
    CHECK (! f.visible (a));
    CHECK (! f.visible (b));

    const auto c = f.add();
    CHECK_EQ (f.wm.getWindow (c)->workspace, 3);
    CHECK_RECT (f.cell (c), 20, 52, 1560, 828);

    f.run ("workspace", "1");
    CHECK_EQ (f.wm.getFocusedWindow(), a);       // the workspace's most recent window
    CHECK (f.visible (a));
    CHECK (! f.visible (c));

    CHECK (! f.run ("workspace", "1").changed);   // already there
    CHECK (f.run ("workspace", "0").error.isNotEmpty());
    CHECK (f.run ("workspace", "10").error.isNotEmpty());
    CHECK (f.run ("workspace", "abc").error.isNotEmpty());
    CHECK (f.run ("workspace", " 2 ").changed);   // arguments are trimmed
}

TEST_CASE ("wm/workspaces/relative +1 -1 clamp")
{
    Fixture f;
    CHECK (! f.run ("workspace", "-1").changed);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    f.run ("workspace", "+1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 2);
    f.run ("workspace", "+3");
    CHECK_EQ (f.wm.getActiveWorkspace(), 5);
    f.run ("workspace", "9");
    f.run ("workspace", "+1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 9);
    f.run ("workspace", "-1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 8);

    auto s = defaultSettings();
    s.workspaceCount = 4;
    f.wm.setSettings (s);
    f.run ("workspace", "2");
    f.run ("workspace", "+5");
    CHECK_EQ (f.wm.getActiveWorkspace(), 4);
    CHECK (f.run ("workspace", "5").error.isNotEmpty());
}

TEST_CASE ("wm/workspaces/e+1 e-1 cycle occupied workspaces with wrap")
{
    Fixture f;
    f.run ("workspace", "2");
    f.add();
    f.run ("workspace", "5");
    f.add();
    f.run ("workspace", "1");

    f.run ("workspace", "e+1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 2);
    f.run ("workspace", "e+1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 5);
    f.run ("workspace", "e+1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 2);     // wrap
    f.run ("workspace", "e-1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 5);     // wrap backwards
    f.run ("workspace", "e-1");
    CHECK_EQ (f.wm.getActiveWorkspace(), 2);

    Fixture empty;
    CHECK (! empty.run ("workspace", "e+1").changed);
}

TEST_CASE ("wm/workspaces/previous and empty")
{
    Fixture f;
    f.add();
    f.run ("workspace", "4");
    f.run ("workspace", "previous");
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    f.run ("workspace", "previous");
    CHECK_EQ (f.wm.getActiveWorkspace(), 4);

    f.run ("workspace", "1");
    f.run ("workspace", "2");
    f.add();
    f.run ("workspace", "empty");
    CHECK_EQ (f.wm.getActiveWorkspace(), 3);
}

TEST_CASE ("wm/workspaces/occupied list puts special first")
{
    Fixture f;
    f.run ("workspace", "3");
    f.add();
    f.run ("togglespecialworkspace");
    f.add();
    f.run ("workspace", "1");
    f.add();

    const auto occ = f.wm.getOccupiedWorkspaces();
    REQUIRE (occ.size() == 3);
    CHECK_EQ (occ[0], kSpecialWorkspace);
    CHECK_EQ (occ[1], 1);
    CHECK_EQ (occ[2], 3);
    CHECK_EQ ((int) f.wm.getWindowsOnWorkspace (3).size(), 1);
}

TEST_CASE ("wm/workspaces/movetoworkspace follows the window")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("movetoworkspace", "2");
    CHECK_EQ (f.wm.getWindow (b)->workspace, 2);
    CHECK_EQ (f.wm.getActiveWorkspace(), 2);
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    CHECK_RECT (f.cell (b), 20, 52, 1560, 828);
    CHECK_RECT (f.cell (a), 20, 52, 1560, 828);
    CHECK (! f.visible (a));

    f.run ("movetoworkspace", "-1");            // relative to the active workspace
    CHECK_EQ (f.wm.getWindow (b)->workspace, 1);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    CHECK (f.visible (a));
    CHECK (f.visible (b));

    CHECK (! f.run ("movetoworkspace", "1").changed);
    CHECK (f.run ("movetoworkspace", "42").error.isNotEmpty());
}

TEST_CASE ("wm/workspaces/movetoworkspacesilent keeps the workspace and falls back")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    f.wm.focusWindow (b);
    f.run ("movetoworkspacesilent", "3");
    CHECK_EQ (f.wm.getWindow (b)->workspace, 3);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    CHECK_EQ (f.wm.getFocusedWindow(), c);        // most recent remaining on workspace 1
    CHECK (! f.visible (b));

    f.run ("workspace", "3");
    CHECK_EQ (f.wm.getFocusedWindow(), b);
    juce::ignoreUnused (a);
}

TEST_CASE ("wm/workspaces/moved windows end the target's fullscreen")
{
    Fixture f;
    f.run ("workspace", "2");
    const auto t = f.add();
    f.run ("fullscreen", "0");
    f.run ("workspace", "1");
    const auto a = f.add();
    f.run ("movetoworkspacesilent", "2");
    CHECK (f.wm.getWindow (t)->fullscreen == FullscreenMode::none);
    CHECK_EQ (f.wm.getWindow (a)->workspace, 2);
}

TEST_CASE ("wm/workspaces/special workspace show and hide")
{
    Fixture f;
    const auto a = f.add();
    f.run ("togglespecialworkspace");
    CHECK (f.wm.isSpecialVisible());
    CHECK_EQ (f.wm.getFocusedWindow(), kNoWindow);
    CHECK (! f.visible (a));                    // the active workspace hides under the special one

    const auto s = f.add();                     // new windows go to special while it is shown
    CHECK_EQ (f.wm.getWindow (s)->workspace, kSpecialWorkspace);
    CHECK (f.visible (s));
    CHECK_EQ (f.wm.getFocusedWindow(), s);
    CHECK_GE (f.place (s).zOrder, 2000);

    f.run ("togglespecialworkspace");
    CHECK (! f.wm.isSpecialVisible());
    CHECK (! f.visible (s));
    CHECK (f.visible (a));
    CHECK_EQ (f.wm.getFocusedWindow(), a);

    f.run ("togglespecialworkspace");
    CHECK_EQ (f.wm.getFocusedWindow(), s);

    f.run ("workspace", "1");                   // workspace N hides special
    CHECK (! f.wm.isSpecialVisible());
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    CHECK_EQ (f.wm.getFocusedWindow(), a);
}

TEST_CASE ("wm/workspaces/movetoworkspace special")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    f.run ("movetoworkspace", "special");
    CHECK_EQ (f.wm.getWindow (b)->workspace, kSpecialWorkspace);
    CHECK (f.wm.isSpecialVisible());
    CHECK_EQ (f.wm.getFocusedWindow(), b);

    f.run ("togglespecialworkspace");
    f.wm.focusWindow (a);
    f.run ("movetoworkspacesilent", "special");
    CHECK (! f.wm.isSpecialVisible());
    CHECK_EQ (f.wm.getWindow (a)->workspace, kSpecialWorkspace);
    CHECK_EQ (f.wm.getFocusedWindow(), kNoWindow);

    // Focusing a special window shows the special workspace.
    f.wm.focusWindow (b);
    CHECK (f.wm.isSpecialVisible());
    CHECK (f.visible (b));
    CHECK (f.visible (a));

    // Moving out of special to a regular workspace (non-silent) hides special.
    f.run ("movetoworkspace", "4");
    CHECK (! f.wm.isSpecialVisible());
    CHECK_EQ (f.wm.getActiveWorkspace(), 4);
    CHECK_EQ (f.wm.getFocusedWindow(), b);
}

TEST_CASE ("wm/workspaces/focusWindow switches workspace")
{
    Fixture f;
    const auto a = f.add();
    f.run ("workspace", "2");
    const auto b = f.add();
    f.wm.focusWindow (a);
    CHECK_EQ (f.wm.getActiveWorkspace(), 1);
    CHECK_EQ (f.wm.getPreviousWorkspace(), 2);
    CHECK (f.visible (a));
    CHECK (! f.visible (b));
}

TEST_CASE ("wm/workspaces/each workspace has its own layout")
{
    Fixture f;
    f.add();
    f.run ("setlayout", "master");
    CHECK (f.wm.getLayout (1) == LayoutKind::master);
    CHECK (f.wm.getLayout (2) == LayoutKind::dwindle);
    f.run ("workspace", "2");
    f.run ("setlayout", "toggle");
    CHECK (f.wm.getLayout (2) == LayoutKind::master);
    f.run ("setlayout", "dwindle");
    CHECK (f.wm.getLayout (2) == LayoutKind::dwindle);
    CHECK (f.run ("setlayout", "spiral").error.isNotEmpty());

    auto s = defaultSettings();
    s.layout = LayoutKind::master;
    f.wm.setSettings (s);
    CHECK (f.wm.getLayout (5) == LayoutKind::master);
}
