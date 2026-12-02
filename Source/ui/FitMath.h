// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Pure geometry for fitting a hosted plugin editor into a frame's content area (docs/SPEC.md 8.3, rack:fit).
// Header-only and free of components so it is unit-testable (Tests/unit/ui/TestFitMath.cpp).

#include <juce_graphics/juce_graphics.h>

namespace tr::ui::fit
{

/** rack:fit
    automatic - resizable editors fill the area; fixed ones are centred, too-big fixed ones are scaled down (VST3
                content scale) when the plugin supports it, else clipped
    resize    - resizable editors fill the area; fixed ones are centred / clipped (never scaled)
    center    - nothing is resized or scaled: the natural size is centred / clipped
    scale     - resizable editors fill the area; fixed ones are scaled (down or up, max 2x) to fit the area */
enum class Mode { automatic, resize, center, scale };

inline Mode parseMode (const juce::String& text)
{
    const auto t = text.trim().toLowerCase();

    if (t == "resize")                      return Mode::resize;
    if (t == "center" || t == "centre")     return Mode::center;
    if (t == "scale")                       return Mode::scale;
    return Mode::automatic;
}

constexpr float kMinScale = 0.25f;
constexpr float kMaxScale = 2.0f;

struct Result
{
    juce::Rectangle<int> bounds;    // editor bounds (same coordinate space as 'area')
    float scale = 1.0f;             // content scale to apply (1 = none)
    bool resize = false;            // true: set the editor to bounds' size (resizable editor)
    bool clipped = false;           // the editor is larger than the area on at least one axis
};

/** Places a rectangle of 'size' inside 'area': centred on each axis where it fits, aligned to the area's start
    (left / top) on an axis where it is too large (the frame clips the rest). */
inline juce::Rectangle<int> placeInArea (juce::Rectangle<int> area, juce::Point<int> size)
{
    const auto w = juce::jmax (0, size.x);
    const auto h = juce::jmax (0, size.y);
    const auto x = w <= area.getWidth()  ? area.getX() + (area.getWidth()  - w) / 2 : area.getX();
    const auto y = h <= area.getHeight() ? area.getY() + (area.getHeight() - h) / 2 : area.getY();
    return { x, y, w, h };
}

/** Largest scale (floored to 1/100 so the scaled size never exceeds the area) at which 'natural' fits 'area'. */
inline float scaleToFit (juce::Rectangle<int> area, juce::Point<int> natural)
{
    if (natural.x <= 0 || natural.y <= 0 || area.getWidth() <= 0 || area.getHeight() <= 0)
        return 1.0f;

    const auto s = juce::jmin ((double) area.getWidth() / natural.x, (double) area.getHeight() / natural.y);
    return (float) (std::floor (s * 100.0 + 1.0e-6) / 100.0);
}

inline juce::Point<int> scaledSize (juce::Point<int> natural, float scale)
{
    return { juce::roundToInt ((double) natural.x * scale), juce::roundToInt ((double) natural.y * scale) };
}

/** The smallest box that holds 'natural' at 'scale' (rounded UP, unlike scaledSize), so that fitting 'natural' into
    it again (scaleToFit) gives back the same scale. Used to shrink a pseudotiled frame around its scaled-down editor
    without the fit then choosing a slightly smaller scale. */
inline juce::Point<int> wrapScaled (juce::Point<int> natural, float scale)
{
    return { (int) std::ceil ((double) natural.x * scale - 1.0e-6), (int) std::ceil ((double) natural.y * scale - 1.0e-6) };
}

/** Content scale for a RESIZABLE editor that cannot shrink below 'minimum' (its smallest size at scale 1, learned
    from the sizes it snapped to; 0 on an axis = unknown / no limit seen). Resizable editors normally fill the area,
    but many plugins (FabFilter, iZotope ...) stop at a minimum size, so in a small tile the bottom/right part of the
    UI would be cut off. Instead the plugin is scaled down (VST3 content scale) until its minimum fits:
      automatic / scale - min (1, largest scale at which the minimum fits), floored at kMinScale
      resize / center   - always 1 (the editor is clipped, like a fixed-size one)
    canScale = false (plugin without content-scale support) also gives 1. */
inline float scaleForMinimum (juce::Rectangle<int> area, juce::Point<int> minimum, Mode mode, bool canScale = true)
{
    if (! canScale || (mode != Mode::automatic && mode != Mode::scale)
        || area.getWidth() <= 0 || area.getHeight() <= 0)
        return 1.0f;

    auto s = 1.0;

    if (minimum.x > area.getWidth())
        s = juce::jmin (s, (double) area.getWidth() / minimum.x);

    if (minimum.y > area.getHeight())
        s = juce::jmin (s, (double) area.getHeight() / minimum.y);

    if (s >= 1.0)
        return 1.0f;

    return juce::jlimit (kMinScale, 1.0f, (float) (std::floor (s * 100.0 + 1.0e-6) / 100.0));
}

/** The fit for an editor with natural (unscaled) size 'natural' in 'area'. canScale = false when the plugin is known
    not to support content scaling (the result then never asks for a scale != 1). */
inline Result computeFit (juce::Rectangle<int> area, juce::Point<int> natural, bool resizable, Mode mode,
                          bool canScale = true)
{
    Result r;
    area = area.withWidth (juce::jmax (0, area.getWidth())).withHeight (juce::jmax (0, area.getHeight()));
    natural = { juce::jmax (1, natural.x), juce::jmax (1, natural.y) };

    if (resizable && mode != Mode::center)
    {
        r.bounds = area;
        r.resize = true;
        return r;
    }

    const auto fitsW = natural.x <= area.getWidth();
    const auto fitsH = natural.y <= area.getHeight();
    const auto tooBig = ! (fitsW && fitsH);

    auto scale = 1.0f;

    if (canScale && ! resizable && area.getWidth() > 0 && area.getHeight() > 0)
    {
        if (mode == Mode::automatic && tooBig)
            scale = juce::jlimit (kMinScale, 1.0f, scaleToFit (area, natural));
        else if (mode == Mode::scale)
            scale = juce::jlimit (kMinScale, kMaxScale, scaleToFit (area, natural));
    }

    const auto size = scale == 1.0f ? natural : scaledSize (natural, scale);
    r.scale = scale;
    r.bounds = placeInArea (area, size);
    r.clipped = size.x > area.getWidth() || size.y > area.getHeight();
    return r;
}

} // namespace tr::ui::fit
