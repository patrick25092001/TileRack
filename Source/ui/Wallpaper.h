// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The desktop wallpaper (docs/SPEC.md 8.2): misc:wallpaper image (cover fit) or a procedural one (background colour,
// soft radial glows in the two accent colours, faint vignette, dithered against banding). Rendered once per
// size/scale/theme into a cached image.

#include "Theme.h"

namespace tr::ui
{

class Wallpaper
{
public:
    /** Colours from the theme, image from misc:wallpaper (empty = procedural). Invalidates the cache on changes; a
        changed image file on disk is re-read here too (called on every config reload). */
    void setSource (const Theme&, const juce::String& imagePath);

    /** Draws the wallpaper into area (logical px), rendering it at 'scale' (physical px per logical px) first if the
        cache doesn't match. */
    void draw (juce::Graphics&, juce::Rectangle<int> area, float scale);

    void invalidate()                       { cached = {}; }
    /** True if misc:wallpaper named a file that could not be loaded (the procedural wallpaper is used instead). */
    bool hasImageError() const noexcept     { return imageError; }

    //== pure rendering (unit-testable) ==========================================================================
    static juce::Image renderProcedural (juce::Point<int> pixelSize, juce::Colour background, juce::Colour accent,
                                         juce::Colour accent2);
    static juce::Image renderCover (const juce::Image& source, juce::Point<int> pixelSize, juce::Colour background);
    /** "~/Pictures/a.png" (home), relative paths (to the config folder), quotes stripped. */
    static juce::File resolvePath (const juce::String&);

private:
    juce::Colour background { 0xff11111b }, accent { 0xff33ccff }, accent2 { 0xff00ff99 };
    juce::File imageFile;
    juce::Time imageTime;
    juce::Image source;
    bool imageError = false;

    juce::Image cached;
    juce::Point<int> cachedSize;
};

} // namespace tr::ui
