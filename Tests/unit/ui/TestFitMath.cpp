// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "ui/FitMath.h"

using namespace tr::ui;

namespace
{
    const juce::Rectangle<int> area { 10, 30, 800, 500 };

    bool inside (juce::Rectangle<int> outer, juce::Rectangle<int> inner)
    {
        return outer.contains (inner);
    }
}

TEST_CASE ("ui/fit/parseMode")
{
    CHECK (fit::parseMode ("auto") == fit::Mode::automatic);
    CHECK (fit::parseMode ("") == fit::Mode::automatic);
    CHECK (fit::parseMode ("bogus") == fit::Mode::automatic);
    CHECK (fit::parseMode ("resize") == fit::Mode::resize);
    CHECK (fit::parseMode (" Resize ") == fit::Mode::resize);
    CHECK (fit::parseMode ("center") == fit::Mode::center);
    CHECK (fit::parseMode ("centre") == fit::Mode::center);
    CHECK (fit::parseMode ("SCALE") == fit::Mode::scale);
}

TEST_CASE ("ui/fit/placeInArea centres what fits and top-left-aligns overflow per axis")
{
    CHECK (fit::placeInArea (area, { 400, 300 }) == juce::Rectangle<int> (210, 130, 400, 300));
    CHECK (fit::placeInArea (area, { 800, 500 }) == area);

    // Too wide only: left-aligned horizontally, still centred vertically.
    CHECK (fit::placeInArea (area, { 1000, 300 }) == juce::Rectangle<int> (10, 130, 1000, 300));
    // Too tall only.
    CHECK (fit::placeInArea (area, { 400, 900 }) == juce::Rectangle<int> (210, 30, 400, 900));
    // Negative sizes are clamped.
    CHECK (fit::placeInArea (area, { -5, -5 }).isEmpty());
}

TEST_CASE ("ui/fit/scaleToFit floors to 1/100 and never exceeds the area")
{
    CHECK_NEAR (fit::scaleToFit ({ 0, 0, 500, 500 }, { 1000, 1000 }), 0.5, 1e-6);
    CHECK_NEAR (fit::scaleToFit ({ 0, 0, 1000, 400 }, { 1000, 1000 }), 0.4, 1e-6);
    CHECK_NEAR (fit::scaleToFit ({ 0, 0, 2000, 2000 }, { 1000, 1000 }), 2.0, 1e-6);
    CHECK_NEAR (fit::scaleToFit ({ 0, 0, 0, 100 }, { 1000, 1000 }), 1.0, 1e-6);
    CHECK_NEAR (fit::scaleToFit ({ 0, 0, 100, 100 }, { 0, 1000 }), 1.0, 1e-6);

    // Awkward ratios: the scaled size must stay inside the area.
    for (int w = 101; w < 1600; w += 97)
    {
        for (int h = 77; h < 1200; h += 89)
        {
            const juce::Point<int> natural { 1123, 777 };
            const juce::Rectangle<int> a { 0, 0, w, h };
            const auto s = fit::scaleToFit (a, natural);
            const auto sz = fit::scaledSize (natural, s);
            CHECK_LE (sz.x, w);
            CHECK_LE (sz.y, h);
        }
    }
}

TEST_CASE ("ui/fit/resizable editors fill the area (except center mode)")
{
    for (auto mode : { fit::Mode::automatic, fit::Mode::resize, fit::Mode::scale })
    {
        const auto r = fit::computeFit (area, { 300, 200 }, true, mode);
        CHECK (r.resize);
        CHECK (r.bounds == area);
        CHECK_EQ (r.scale, 1.0f);
        CHECK (! r.clipped);
    }

    const auto c = fit::computeFit (area, { 300, 200 }, true, fit::Mode::center);
    CHECK (! c.resize);
    CHECK (c.bounds == juce::Rectangle<int> (260, 180, 300, 200));
    CHECK_EQ (c.scale, 1.0f);
}

TEST_CASE ("ui/fit/fixed editors that fit are centred at scale 1 (auto, resize, center)")
{
    for (auto mode : { fit::Mode::automatic, fit::Mode::resize, fit::Mode::center })
    {
        const auto r = fit::computeFit (area, { 600, 400 }, false, mode);
        CHECK (! r.resize);
        CHECK_EQ (r.scale, 1.0f);
        CHECK (r.bounds == juce::Rectangle<int> (110, 80, 600, 400));
        CHECK (! r.clipped);
    }
}

TEST_CASE ("ui/fit/auto scales too-big fixed editors down")
{
    const auto r = fit::computeFit (area, { 1600, 1000 }, false, fit::Mode::automatic);
    CHECK (! r.resize);
    CHECK_NEAR (r.scale, 0.5, 1e-6);
    CHECK (r.bounds == juce::Rectangle<int> (10, 30, 800, 500));
    CHECK (! r.clipped);

    // Only one axis too big.
    const auto r2 = fit::computeFit (area, { 1000, 300 }, false, fit::Mode::automatic);
    CHECK_NEAR (r2.scale, 0.8, 1e-6);
    CHECK (inside (area, r2.bounds));
    CHECK_EQ (r2.bounds.getWidth(), 800);
    CHECK_EQ (r2.bounds.getHeight(), 240);
    CHECK_EQ (r2.bounds.getCentreY(), area.getCentreY());
}

TEST_CASE ("ui/fit/auto never scales up and respects canScale")
{
    const auto up = fit::computeFit (area, { 200, 100 }, false, fit::Mode::automatic);
    CHECK_EQ (up.scale, 1.0f);

    const auto noScale = fit::computeFit (area, { 1600, 1000 }, false, fit::Mode::automatic, false);
    CHECK_EQ (noScale.scale, 1.0f);
    CHECK (noScale.clipped);
    CHECK (noScale.bounds == juce::Rectangle<int> (10, 30, 1600, 1000));
}

TEST_CASE ("ui/fit/resize mode clips too-big fixed editors top-left")
{
    const auto r = fit::computeFit (area, { 1600, 1000 }, false, fit::Mode::resize);
    CHECK_EQ (r.scale, 1.0f);
    CHECK (r.clipped);
    CHECK_EQ (r.bounds.getPosition(), area.getPosition());
    CHECK_EQ (r.bounds.getWidth(), 1600);
}

TEST_CASE ("ui/fit/center mode never resizes or scales")
{
    const auto big = fit::computeFit (area, { 1600, 1000 }, false, fit::Mode::center);
    CHECK_EQ (big.scale, 1.0f);
    CHECK (big.clipped);
    CHECK (! big.resize);

    const auto resizableBig = fit::computeFit (area, { 1600, 1000 }, true, fit::Mode::center);
    CHECK (! resizableBig.resize);
    CHECK_EQ (resizableBig.scale, 1.0f);
    CHECK (resizableBig.clipped);
}

TEST_CASE ("ui/fit/scale mode scales fixed editors up to 2x and down to the minimum")
{
    const auto up = fit::computeFit (area, { 200, 100 }, false, fit::Mode::scale);
    CHECK_NEAR (up.scale, fit::kMaxScale, 1e-6);
    CHECK (inside (area, up.bounds));
    CHECK_EQ (up.bounds.getWidth(), 400);
    CHECK_EQ (up.bounds.getHeight(), 200);

    const auto mid = fit::computeFit (area, { 500, 400 }, false, fit::Mode::scale);
    CHECK_NEAR (mid.scale, 1.25, 1e-6);
    CHECK (inside (area, mid.bounds));

    const auto tiny = fit::computeFit ({ 0, 0, 50, 50 }, { 1000, 1000 }, false, fit::Mode::scale);
    CHECK_NEAR (tiny.scale, fit::kMinScale, 1e-6);
    CHECK (tiny.clipped);
}

TEST_CASE ("ui/fit/resizable editors with a minimum size are scaled until the minimum fits")
{
    // Unknown minimum / minimum that fits: no scale.
    CHECK_EQ (fit::scaleForMinimum (area, { 0, 0 }, fit::Mode::automatic), 1.0f);
    CHECK_EQ (fit::scaleForMinimum (area, { 800, 500 }, fit::Mode::automatic), 1.0f);

    // Too tall (a FabFilter editor in a short tile): height decides.
    CHECK_NEAR (fit::scaleForMinimum (area, { 600, 625 }, fit::Mode::automatic), 0.8, 1e-6);
    // Too wide and too tall: the tighter axis wins, floored to 1/100 so the minimum fits.
    const auto s = fit::scaleForMinimum (area, { 1123, 777 }, fit::Mode::scale);
    CHECK_LE (fit::scaledSize ({ 1123, 777 }, s).x, area.getWidth());
    CHECK_LE (fit::scaledSize ({ 1123, 777 }, s).y, area.getHeight());
    // Only one axis known.
    CHECK_NEAR (fit::scaleForMinimum (area, { 0, 1000 }, fit::Mode::automatic), 0.5, 1e-6);

    // Floor, modes without scaling, plugins without content scale, degenerate areas.
    CHECK_NEAR (fit::scaleForMinimum ({ 0, 0, 50, 50 }, { 1000, 1000 }, fit::Mode::automatic), fit::kMinScale, 1e-6);
    CHECK_EQ (fit::scaleForMinimum (area, { 600, 1000 }, fit::Mode::resize), 1.0f);
    CHECK_EQ (fit::scaleForMinimum (area, { 600, 1000 }, fit::Mode::center), 1.0f);
    CHECK_EQ (fit::scaleForMinimum (area, { 600, 1000 }, fit::Mode::automatic, false), 1.0f);
    CHECK_EQ (fit::scaleForMinimum ({ 0, 0, 0, 0 }, { 600, 1000 }, fit::Mode::automatic), 1.0f);
}

TEST_CASE ("ui/fit/scaleForMinimum returns to 1 when the tile grows again and is monotonic")
{
    const juce::Point<int> minimum { 800, 450 };    // FabFilter Saturn 2 / Timeless 3 at scale 1

    // Small tile: scaled down; the same tile grown until the minimum fits: back to exactly 1.
    const auto small = fit::scaleForMinimum ({ 0, 0, 371, 379 }, minimum, fit::Mode::automatic);
    CHECK (small < 1.0f);
    CHECK_LE (fit::scaledSize (minimum, small).x, 371);
    CHECK_EQ (fit::scaleForMinimum ({ 0, 0, 800, 450 }, minimum, fit::Mode::automatic), 1.0f);
    CHECK_EQ (fit::scaleForMinimum ({ 0, 0, 1556, 798 }, minimum, fit::Mode::automatic), 1.0f);

    // Growing the tile never asks for a smaller scale (no fit/plugin size fight while a split is dragged).
    auto previous = 0.0f;

    for (int w = 100; w <= 1000; w += 7)
    {
        const auto s = fit::scaleForMinimum ({ 0, 0, w, 300 + w / 3 }, minimum, fit::Mode::automatic);
        CHECK (s >= previous);
        CHECK (s >= fit::kMinScale);
        CHECK (s <= 1.0f);
        previous = s;
    }
}

TEST_CASE ("ui/fit/wrapScaled holds the scaled editor and gives the same scale back (pseudotile shrink)")
{
    const fit::Mode modes[] = { fit::Mode::automatic, fit::Mode::scale };

    for (auto mode : modes)
    {
        for (int nw = 150; nw <= 2000; nw += 173)
        {
            for (int nh = 120; nh <= 1400; nh += 151)
            {
                const juce::Point<int> natural { nw, nh };

                for (int aw = 60; aw <= 1600; aw += 211)
                {
                    for (int ah = 60; ah <= 1000; ah += 157)
                    {
                        const juce::Rectangle<int> a { 0, 0, aw, ah };
                        const auto r = fit::computeFit (a, natural, false, mode);

                        if (r.clipped || r.scale >= 1.0f)
                            continue;

                        // Never larger than the area it was fitted in (the frame only ever shrinks)...
                        const auto wrap = fit::wrapScaled (natural, r.scale);
                        CHECK_LE (wrap.x, aw);
                        CHECK_LE (wrap.y, ah);

                        // ... at least as large as what the editor gets ...
                        CHECK_LE (r.bounds.getWidth(), wrap.x);
                        CHECK_LE (r.bounds.getHeight(), wrap.y);

                        // ... and fitting into the wrapped box is stable: same scale, nothing clipped.
                        const auto again = fit::computeFit ({ 0, 0, wrap.x, wrap.y }, natural, false, mode);
                        CHECK_NEAR (again.scale, r.scale, 1e-6);
                        CHECK (! again.clipped);
                    }
                }
            }
        }
    }

    // Serum 2 (1190x740, fixed) in a 771 px wide pseudotile: 64 %, wrapped to 762x474 (no empty bands).
    const auto serum = fit::computeFit ({ 0, 0, 771, 740 }, { 1190, 740 }, false, fit::Mode::automatic);
    CHECK_NEAR (serum.scale, 0.64, 1e-6);
    CHECK_EQ (fit::wrapScaled ({ 1190, 740 }, serum.scale), juce::Point<int> (762, 474));
}

TEST_CASE ("ui/fit/degenerate areas and sizes are safe")
{
    const auto empty = fit::computeFit ({ 5, 5, 0, 0 }, { 400, 300 }, false, fit::Mode::automatic);
    CHECK_EQ (empty.scale, 1.0f);
    CHECK (empty.clipped);
    CHECK_EQ (empty.bounds.getPosition(), juce::Point<int> (5, 5));

    const auto negative = fit::computeFit ({ 5, 5, -20, -20 }, { 400, 300 }, true, fit::Mode::automatic);
    CHECK (negative.resize);
    CHECK_EQ (negative.bounds.getWidth(), 0);
    CHECK_EQ (negative.bounds.getHeight(), 0);

    const auto zeroNatural = fit::computeFit (area, { 0, 0 }, false, fit::Mode::scale);
    CHECK (zeroNatural.scale >= fit::kMinScale);
    CHECK (zeroNatural.scale <= fit::kMaxScale);
    CHECK (inside (area, zeroNatural.bounds) || zeroNatural.bounds.getWidth() <= 2);
}
