// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "ui/Animator.h"

using namespace tr::ui;

namespace
{
    anim::Curve linearCurve (double ms)
    {
        anim::Curve c;
        c.enabled = true;
        c.durationMs = ms;
        return c;   // default Bezier = linear
    }

    bool rectNear (juce::Rectangle<float> a, juce::Rectangle<float> b, float tol = 0.01f)
    {
        return std::abs (a.getX() - b.getX()) <= tol && std::abs (a.getY() - b.getY()) <= tol
            && std::abs (a.getWidth() - b.getWidth()) <= tol && std::abs (a.getHeight() - b.getHeight()) <= tol;
    }
}

TEST_CASE ("ui/animator/curve from the default config")
{
    const auto config = tr::cfg::Config::defaults();

    const auto windowsIn = anim::Curve::fromConfig (config, "windowsIn");
    CHECK (windowsIn.enabled);
    CHECK_NEAR (windowsIn.durationMs, 410.0, 0.5);
    CHECK (anim::parseStyleFraction (windowsIn.style, "popin", 0.8f).has_value());
    CHECK_NEAR (*anim::parseStyleFraction (windowsIn.style, "popin", 0.8f), 0.87, 1.0e-4);

    const auto move = anim::Curve::fromConfig (config, "windowsMove");
    CHECK (move.enabled);
    CHECK_NEAR (move.durationMs, 479.0, 0.5);       // inherits "windows 4.79"

    const auto ws = anim::Curve::fromConfig (config, "workspaces");
    CHECK (ws.enabled);
    CHECK (anim::parseWorkspaceSlide (ws.style, false) == anim::Slide::horizontal);

    // easeOutQuint: well past half-way at 30 % of the time.
    CHECK_GT (move.ease (0.3 * move.durationMs), 0.6f);
    CHECK_EQ (move.ease (move.durationMs), 1.0f);
    CHECK_EQ (move.ease (0.0), 0.0f);
}

TEST_CASE ("ui/animator/disabled animations are instant")
{
    auto config = tr::cfg::Config::parse ("animations { enabled = false }");
    const auto c = anim::Curve::fromConfig (config, "windowsMove");
    CHECK (c.isInstant());
    CHECK_EQ (c.progress (0.0), 1.0f);
    CHECK_EQ (c.ease (0.0), 1.0f);

    config = tr::cfg::Config::parse ("animation = windows, 0");
    CHECK (anim::Curve::fromConfig (config, "windowsIn").isInstant());
    CHECK (! anim::Curve::fromConfig (config, "border").isInstant());
}

TEST_CASE ("ui/animator/style fractions")
{
    CHECK_NEAR (*anim::parseStyleFraction ("popin 87%", "popin", 0.8f), 0.87, 1.0e-5);
    CHECK_NEAR (*anim::parseStyleFraction ("POPIN 50", "popin", 0.8f), 0.5, 1.0e-5);
    CHECK_NEAR (*anim::parseStyleFraction ("popin", "popin", 0.8f), 0.8, 1.0e-5);
    CHECK_NEAR (*anim::parseStyleFraction ("popin 250%", "popin", 0.8f), 1.0, 1.0e-5);
    CHECK_NEAR (*anim::parseStyleFraction ("popin abc", "popin", 0.8f), 0.8, 1.0e-5);
    CHECK (! anim::parseStyleFraction ("slide", "popin", 0.8f).has_value());
    CHECK (! anim::parseStyleFraction ("", "popin", 0.8f).has_value());
}

TEST_CASE ("ui/animator/workspace slide style, direction and offset")
{
    using anim::Slide;
    CHECK (anim::parseWorkspaceSlide ("slide", false) == Slide::horizontal);
    CHECK (anim::parseWorkspaceSlide ("", false) == Slide::horizontal);
    CHECK (anim::parseWorkspaceSlide ("slidefade 20%", false) == Slide::horizontal);
    CHECK (anim::parseWorkspaceSlide ("slidevert", false) == Slide::vertical);
    CHECK (anim::parseWorkspaceSlide ("slidefadevert", false) == Slide::vertical);
    CHECK (anim::parseWorkspaceSlide ("fade", false) == Slide::none);
    CHECK (anim::parseWorkspaceSlide ("bogus", false) == Slide::none);
    CHECK (anim::parseWorkspaceSlide ("slide", true) == Slide::vertical);
    CHECK (anim::parseWorkspaceSlide ("fade", true) == Slide::none);

    CHECK_EQ (anim::slideDirection (1, 2), 1);
    CHECK_EQ (anim::slideDirection (3, 1), -1);
    CHECK_EQ (anim::slideDirection (2, tr::wm::kSpecialWorkspace), -1);
    CHECK_EQ (anim::slideDirection (tr::wm::kSpecialWorkspace, 2), 1);

    const juce::Rectangle<int> monitor (0, 0, 1600, 900);
    CHECK (anim::slideOffset (Slide::horizontal, 1, monitor) == juce::Point<int> (1600, 0));
    CHECK (anim::slideOffset (Slide::horizontal, -1, monitor) == juce::Point<int> (-1600, 0));
    CHECK (anim::slideOffset (Slide::vertical, -1, monitor) == juce::Point<int> (0, -900));
    CHECK (anim::slideOffset (Slide::none, 1, monitor) == juce::Point<int>());
}

TEST_CASE ("ui/animator/rect animation runs, finishes and retargets from the current value")
{
    const auto curve = linearCurve (100.0);
    const juce::Rectangle<float> a (0, 0, 100, 100), b (100, 0, 200, 100), c (0, 200, 100, 100);

    anim::RectAnimation r;
    CHECK (! r.hasValue());
    r.animateTo (a, 0.0, curve);            // first value: no animation
    CHECK (r.hasValue());
    CHECK (! r.isRunning (0.0));
    CHECK (r.valueAt (0.0) == a);

    r.animateTo (b, 1000.0, curve);
    CHECK (r.isRunning (1000.0));
    CHECK (rectNear (r.valueAt (1050.0), { 50, 0, 150, 100 }));
    CHECK (r.isRunning (1099.0));
    CHECK (! r.isRunning (1100.0));
    CHECK (r.valueAt (1200.0) == b);

    // Retarget mid-way: starts from where it is.
    r.animateTo (a, 2000.0, curve);
    const auto mid = r.valueAt (2050.0);
    r.animateTo (c, 2050.0, curve);
    CHECK (rectNear (r.valueAt (2050.0), mid));
    CHECK (r.getTarget() == c);
    CHECK (r.valueAt (2150.0) == c);

    // Same target while running: not restarted.
    r.animateTo (a, 3000.0, curve);
    r.animateTo (a, 3050.0, curve);
    CHECK (rectNear (r.valueAt (3050.0), anim::lerp (c, a, 0.5f)));

    // Instant curve jumps.
    r.animateTo (b, 4000.0, anim::Curve());
    CHECK (! r.isRunning (4000.0));
    CHECK (r.valueAt (4000.0) == b);

    // Explicit from -> to (popin).
    r.animate (anim::scaledAboutCentre (b, 0.5f), b, 5000.0, curve);
    CHECK (rectNear (r.valueAt (5000.0), { 150, 25, 100, 50 }));
    CHECK (r.valueAt (5100.0) == b);
}

TEST_CASE ("ui/animator/value animation")
{
    anim::ValueAnimation v (0.0f);
    CHECK_EQ (v.valueAt (0.0), 0.0f);
    v.animateTo (1.0f, 0.0, linearCurve (200.0));
    CHECK_NEAR (v.valueAt (100.0), 0.5, 1.0e-4);
    CHECK (v.isRunning (150.0));
    CHECK_EQ (v.valueAt (300.0), 1.0f);
    CHECK (! v.isRunning (300.0));

    v.animateTo (0.0f, 300.0, linearCurve (200.0));
    v.animateTo (1.0f, 400.0, linearCurve (200.0));   // from 0.5 back up
    CHECK_NEAR (v.valueAt (400.0), 0.5, 1.0e-4);
    CHECK_NEAR (v.valueAt (500.0), 0.75, 1.0e-4);

    v.animateTo (0.25f, 1000.0, anim::Curve());
    CHECK_EQ (v.valueAt (1000.0), 0.25f);
}

TEST_CASE ("ui/animator/lerp, scale and pixels")
{
    CHECK_NEAR (anim::lerp (2.0f, 4.0f, 0.25f), 2.5, 1.0e-6);
    // Overshooting beziers must not produce negative sizes.
    const auto r = anim::lerp ({ 0, 0, 10, 10 }, { 0, 0, 0, 0 }, 1.5f);
    CHECK_GE (r.getWidth(), 0.0f);

    const auto s = anim::scaledAboutCentre ({ 100, 100, 200, 100 }, 0.87f);
    CHECK (rectNear (s, { 113, 106.5f, 174, 87 }));
    CHECK (s.getCentre() == juce::Point<float> (200, 150));

    CHECK (anim::toPixels ({ 10.4f, 20.6f, 99.5f, 50.2f }) == juce::Rectangle<int> (10, 21, 100, 50));
    CHECK (anim::toPixels ({ 0, 0, -3, -3 }).isEmpty());
}

TEST_CASE ("ui/animator/gradients blend, sample and dim")
{
    tr::cfg::Gradient active { { juce::Colour (0xff33ccff), juce::Colour (0xff00ff99) }, 45.0f };
    tr::cfg::Gradient inactive { { juce::Colour (0xff595959) }, 0.0f };

    CHECK (anim::sampleGradient (active, 0.0f) == juce::Colour (0xff33ccff));
    CHECK (anim::sampleGradient (active, 1.0f) == juce::Colour (0xff00ff99));
    CHECK (anim::sampleGradient (inactive, 0.7f) == juce::Colour (0xff595959));
    CHECK (anim::sampleGradient ({ {}, 0.0f }, 0.5f) == juce::Colours::grey);

    CHECK (anim::blendGradients (inactive, active, 0.0f) == inactive);
    CHECK (anim::blendGradients (inactive, active, 1.0f) == active);

    const auto half = anim::blendGradients (inactive, active, 0.5f);
    REQUIRE (half.colours.size() == 2);
    CHECK (half.colours[0] == juce::Colour (0xff595959).interpolatedWith (juce::Colour (0xff33ccff), 0.5f));
    CHECK_NEAR (half.angleDegrees, 22.5, 1.0e-4);

    // Angles interpolate the short way round (350 -> 10 passes 0).
    const auto wrap = anim::blendGradients ({ { juce::Colours::red }, 350.0f }, { { juce::Colours::red }, 10.0f }, 0.5f);
    CHECK_NEAR (std::fmod (wrap.angleDegrees + 360.0f, 360.0f), 0.0, 1.0e-3);

    const auto d = anim::dimmed (active, 1.0f);
    CHECK_LT (d.colours[0].getBrightness(), active.colours[0].getBrightness() * 0.5f);
    CHECK_EQ (d.colours[0].getAlpha(), active.colours[0].getAlpha());
    CHECK (anim::dimmed (active, 0.0f) == active);
}

TEST_CASE ("ui/animator/loop angle")
{
    CHECK_NEAR (anim::loopAngle (0.0, 1000.0), 0.0, 1.0e-4);
    CHECK_NEAR (anim::loopAngle (250.0, 1000.0), 90.0, 1.0e-3);
    CHECK_NEAR (anim::loopAngle (1750.0, 1000.0), 270.0, 1.0e-3);
    CHECK_NEAR (anim::loopAngle (-250.0, 1000.0), 270.0, 1.0e-3);
    CHECK_EQ (anim::loopAngle (500.0, 0.0), 0.0f);
}

TEST_CASE ("ui/animator/clip a sliding frame to the monitor")
{
    const juce::Rectangle<int> monitor (0, 0, 1600, 900);

    // Fully inside: surface = frame, virtual frame = local bounds.
    auto c = anim::clipToMonitor ({ 20, 52, 800, 500 }, monitor);
    CHECK (c.visible);
    CHECK (c.surface == juce::Rectangle<int> (20, 52, 800, 500));
    CHECK (c.virtualFrame == juce::Rectangle<int> (0, 0, 800, 500));

    // 30 px off the left edge.
    c = anim::clipToMonitor ({ -30, 52, 800, 500 }, monitor);
    CHECK (c.surface == juce::Rectangle<int> (0, 52, 770, 500));
    CHECK (c.virtualFrame == juce::Rectangle<int> (-30, 0, 800, 500));

    // Off the right / bottom edges.
    c = anim::clipToMonitor ({ 1400, 800, 400, 300 }, monitor);
    CHECK (c.surface == juce::Rectangle<int> (1400, 800, 200, 100));
    CHECK (c.virtualFrame == juce::Rectangle<int> (0, 0, 400, 300));

    // Completely outside.
    c = anim::clipToMonitor ({ 1700, 52, 800, 500 }, monitor);
    CHECK (! c.visible);
    CHECK (c.surface.isEmpty());
}
