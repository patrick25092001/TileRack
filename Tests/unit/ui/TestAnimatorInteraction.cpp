// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "ui/Animator.h"

using namespace tr::ui;

namespace
{
    const juce::Rectangle<int> frame (100, 100, 400, 300);   // right = 500, bottom = 400
}

TEST_CASE ("ui/desktop/border edges for resize_on_border")
{
    using namespace anim;

    // Inside the frame or too far away: nothing.
    CHECK_EQ (borderEdgesAt (frame, { 300, 250 }, 17), (int) edgeNone);
    CHECK_EQ (borderEdgesAt (frame, { 300, 60 }, 17), (int) edgeNone);
    CHECK_EQ (borderEdgesAt (frame, { 80, 250 }, 17), (int) edgeNone);

    // Sides.
    CHECK_EQ (borderEdgesAt (frame, { 90, 250 }, 17), (int) edgeLeft);
    CHECK_EQ (borderEdgesAt (frame, { 505, 250 }, 17), (int) edgeRight);
    CHECK_EQ (borderEdgesAt (frame, { 300, 95 }, 17), (int) edgeTop);
    CHECK_EQ (borderEdgesAt (frame, { 300, 410 }, 17), (int) edgeBottom);

    // Corners (outside both, or outside one side near its end).
    CHECK_EQ (borderEdgesAt (frame, { 90, 90 }, 17), edgeLeft | edgeTop);
    CHECK_EQ (borderEdgesAt (frame, { 510, 410 }, 17), edgeRight | edgeBottom);
    CHECK_EQ (borderEdgesAt (frame, { 90, 105 }, 17), edgeLeft | edgeTop);
    CHECK_EQ (borderEdgesAt (frame, { 495, 395 + 10 }, 17), edgeRight | edgeBottom);
    CHECK_EQ (borderEdgesAt (frame, { 105, 405 }, 17), edgeLeft | edgeBottom);

    // Empty frame never grabs.
    CHECK_EQ (borderEdgesAt ({}, { 0, 0 }, 17), (int) edgeNone);
}

TEST_CASE ("ui/desktop/nearest corner and edge resizing")
{
    using namespace anim;

    CHECK_EQ (nearestCornerEdges (frame, { 120, 120 }), edgeLeft | edgeTop);
    CHECK_EQ (nearestCornerEdges (frame, { 480, 120 }), edgeRight | edgeTop);
    CHECK_EQ (nearestCornerEdges (frame, { 120, 380 }), edgeLeft | edgeBottom);
    CHECK_EQ (nearestCornerEdges (frame, { 480, 380 }), edgeRight | edgeBottom);

    const juce::Point<int> minSize (120, 80);

    // Right/bottom grow; left/top keep the opposite edge fixed.
    CHECK (resizeFromEdges (frame, edgeRight | edgeBottom, { 50, 20 }, minSize) == juce::Rectangle<int> (100, 100, 450, 320));
    CHECK (resizeFromEdges (frame, edgeLeft, { -40, 99 }, minSize) == juce::Rectangle<int> (60, 100, 440, 300));
    CHECK (resizeFromEdges (frame, edgeTop, { 0, 30 }, minSize) == juce::Rectangle<int> (100, 130, 400, 270));

    // Minimum size holds, opposite edge stays.
    CHECK (resizeFromEdges (frame, edgeLeft | edgeTop, { 1000, 1000 }, minSize) == juce::Rectangle<int> (380, 320, 120, 80));
    CHECK (resizeFromEdges (frame, edgeRight | edgeBottom, { -1000, -1000 }, minSize) == juce::Rectangle<int> (100, 100, 120, 80));

    // No edges: unchanged.
    CHECK (resizeFromEdges (frame, edgeNone, { 10, 10 }, minSize) == frame);
}

TEST_CASE ("ui/desktop/throttle")
{
    anim::Throttle t (100.0);
    CHECK (t.tryRun (0.0));
    CHECK (! t.tryRun (50.0));
    CHECK (! t.tryRun (99.0));
    CHECK (t.tryRun (100.0));
    CHECK (! t.tryRun (150.0));
    t.reset();
    CHECK (t.tryRun (151.0));
}

TEST_CASE ("ui/desktop/splash hints come from the actual binds")
{
    const auto config = tr::cfg::Config::defaults();
    const auto hints = anim::splashHints (config.binds);
    REQUIRE (hints.size() == 2);
    CHECK_EQ (hints[0].combo, juce::String ("ALT + RETURN"));
    CHECK_EQ (hints[0].text, juce::String ("open the launcher"));
    // ALT + H and ALT + F1 both open the help; the first one in the config is shown.
    CHECK_EQ (hints[1].combo, juce::String ("ALT + H"));
    CHECK_EQ (hints[1].text, juce::String ("keybinds"));

    // Re-bound launcher.
    const auto custom = tr::cfg::Config::parse ("$m = CTRL SHIFT\nbind = $m, P, exec, launcher\nbind = , F2, exec, help");
    const auto h2 = anim::splashHints (custom.binds);
    REQUIRE (h2.size() == 2);
    TEST_INFO (h2[0].combo);
    CHECK (h2[0].combo.containsIgnoreCase ("CTRL"));
    CHECK (h2[0].combo.containsIgnoreCase ("SHIFT"));
    CHECK (h2[0].combo.endsWith ("P"));
    CHECK_EQ (h2[1].combo, juce::String ("F2"));

    // Nothing bound: point at the bar buttons.
    const auto none = anim::splashHints ({});
    REQUIRE (none.size() == 2);
    CHECK_EQ (none[0].combo, juce::String ("+"));
    CHECK_EQ (none[1].combo, juce::String ("?"));
}
