// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Window-manager settings, filled from the hyprland-style config (cfg::Config::toWmSettings) and handed to
// WindowManager::setSettings. Header-only so cfg/ can produce it without linking wm/.

#include "WmTypes.h"

namespace tr::wm
{

/** A Hyprland window rule ("windowrule = float, class:^(FabFilter)$"). Regexes are ECMAScript (std::regex), matched
    with regex_search against Window::klass (plugin manufacturer) and Window::title (plugin name). Empty = any. */
struct WindowRule
{
    juce::String effect;      // float | tile | workspace | size | center | pseudo | fullscreen | maximize | group | nofocus
    juce::String args;        // e.g. "2", "2 silent", "900 600"
    juce::String classRegex;
    juce::String titleRegex;
};

struct WmSettings
{
    //== general
    int gapsIn = 5;                     // added on every side of a tiled window that faces another window
    int gapsOut = 20;                   // added on every side that faces the desktop edge
    int borderSize = 2;                 // drawn OUTSIDE each frame; frames are shrunk so borders stay inside cells
    LayoutKind layout = LayoutKind::dwindle;   // default layout of every workspace (setlayout overrides per workspace)
    int workspaceCount = 9;             // regular workspaces 1..workspaceCount (max kMaxWorkspaces)
    bool noGapsWhenOnly = false;        // a lone tiled window fills the desktop area without gaps/border

    //== dwindle
    bool pseudotile = true;             // allow the "pseudo" dispatcher
    bool preserveSplit = false;         // false: split direction follows each node's aspect ratio on every layout
    int forceSplit = 0;                 // 0 = side from cursor (fallback right/bottom), 1 = always left/top, 2 = always right/bottom
    float defaultSplitRatio = 1.0f;     // Hyprland scale 0.1..1.9, 1.0 = even (first child gets ratio/2 of the box)
    float splitWidthMultiplier = 1.0f;  // split side-by-side when box.w > box.h * multiplier
    bool smartSplit = false;            // split edge chosen from the cursor position relative to the target's diagonals

    //== master
    float mfact = 0.55f;                // master area fraction (0.05..0.95)
    juce::String newStatus = "slave";   // master | slave | inherit
    bool newOnTop = false;              // new slaves go to the top of the stack
    juce::String orientation = "left";  // left | right | top | bottom | center

    //== group
    bool autoGroup = true;              // a new tiled window joins the focused window's group as a tab (Hyprland's auto_group)

    //== floating
    Point defaultFloatingSize { 800, 520 };   // used when a window has no preferred size

    std::vector<WindowRule> rules;
};

} // namespace tr::wm
