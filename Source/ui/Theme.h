// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Visual constants derived from the config (docs/SPEC.md section 10) plus shared drawing helpers and vector icons.

#include "../cfg/Config.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace tr::ui
{

struct Theme
{
    //== palette (dark, Hyprland/catppuccin-like; accent colours come from the config's border gradient)
    juce::Colour background   { 0xff11111b };   // desktop / wallpaper base (misc:background_color)
    juce::Colour surface      { 0xff1e1e2e };   // frame title bars, panels
    juce::Colour surfaceAlt   { 0xff181825 };   // frame body behind non-filling editors
    juce::Colour surfaceHover { 0xff313244 };
    juce::Colour overlay      { 0xf0181825 };   // launcher / help / rack panels
    juce::Colour barBackground{ 0xcc11111b };   // waybar-like bar (translucent over the wallpaper)
    juce::Colour moduleBackground { 0xff1e1e2e };   // bar "islands"
    juce::Colour text         { 0xffcdd6f4 };
    juce::Colour textDim      { 0xffa6adc8 };
    juce::Colour textFaint    { 0xff6c7086 };
    juce::Colour accent       { 0xff33ccff };   // activeBorder colour 1
    juce::Colour accent2      { 0xff00ff99 };   // activeBorder colour 2 (or accent)
    juce::Colour success      { 0xffa6e3a1 };
    juce::Colour warning      { 0xfff9e2af };
    juce::Colour error        { 0xfff38ba8 };
    juce::Colour bypassed     { 0xfffab387 };   // bypass indicator (peach)

    cfg::Gradient activeBorder, inactiveBorder, groupActive, groupInactive;

    //== geometry (logical px)
    float rounding = 10.0f;
    int borderSize = 2;
    int gapsIn = 5, gapsOut = 20;
    bool titlebars = true;
    int titlebarHeight = 26;
    bool groupbar = true;
    int groupbarHeight = 22;
    int barHeight = 32;
    bool barAtTop = true;
    bool barEnabled = true;
    bool shadows = true;
    int shadowRange = 20;
    int shadowPower = 3;
    juce::Colour shadowColour { 0xee1a1a1a };
    float inactiveDim = 0.0f;

    juce::String fontName = "Cascadia Mono";

    /** Monospace UI font from the config (falls back to Consolas / the default monospace). */
    juce::Font font (float height, bool bold = false) const;
    /** Proportional font for longer text (Segoe UI). */
    juce::Font textFont (float height, bool bold = false) const;

    static Theme fromConfig (const cfg::Config&);
};

//==============================================================================
enum class Icon
{
    power, close, floating, fullscreen, maximize, plus, gear, help, rack, search, warning, group, learn,
    chevronLeft, chevronRight, chevronUp, chevronDown, grip, serial, parallel, workspaces, wired, plugin, instrument,
    star, starFilled, tempo, cpu, latency, layoutDwindle, layoutMaster, sidechain, missing
};

constexpr int kNumIcons = (int) Icon::missing + 1;

/** An icon's geometry, normalised to a 0..1 box: 'stroke' is outlined with rounded strokes, 'fill' is filled. */
struct IconShape
{
    juce::Path stroke, fill;
};

IconShape getIconShape (Icon);

/** Draws an icon fitted (square, centred) into area. strokeWidth is in pixels (clean 1.6 px rounded strokes). */
void drawIcon (juce::Graphics&, Icon, juce::Rectangle<float> area, juce::Colour, float strokeWidth = 1.6f);

/** Rounded border ring of 'thickness' drawn OUTSIDE 'frame' (frame = window content rect), Hyprland style: inner
    radius = radius, outer radius = radius + thickness. angle offset rotates the gradient (borderangle animation). */
void drawGradientBorder (juce::Graphics&, juce::Rectangle<float> frame, float radius, float thickness,
                         const cfg::Gradient&, float extraAngleDegrees = 0.0f, float alpha = 1.0f);

/** Soft drop shadow around a rounded rect (range px, power 1..4 sharpens the falloff), drawn outside the rect. */
void drawSoftShadow (juce::Graphics&, juce::Rectangle<float> rect, float radius, int range, int power, juce::Colour);

/** Fills a "pill" (fully rounded rect). */
void fillPill (juce::Graphics&, juce::Rectangle<float>, juce::Colour);

} // namespace tr::ui
