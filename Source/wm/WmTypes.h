// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Basic types of the window-manager model (docs/SPEC.md section 3). Pure model code: juce_core + juce_graphics
// geometry only, no components, no threads. Everything in tr::wm runs on the message thread.

#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <juce_graphics/juce_graphics.h>

#include <cstdint>
#include <optional>
#include <vector>

namespace tr::wm
{

/** One "window" = one hosted plugin. Ids are never reused within a session (state keeps them stable). */
using WindowId = std::uint32_t;
using WorkspaceId = int;
using GroupId = std::uint32_t;

constexpr WindowId kNoWindow = 0;
constexpr GroupId kNoGroup = 0;

/** Regular workspaces are 1..WmSettings::workspaceCount. The special (scratchpad) workspace uses Hyprland's id. */
constexpr WorkspaceId kSpecialWorkspace = -98;
constexpr int kMaxWorkspaces = 10;

using Rect = juce::Rectangle<int>;
using Point = juce::Point<int>;

enum class Direction { left, right, up, down };

enum class LayoutKind { dwindle, master };

/** Hyprland "fullscreen, 0" covers the whole monitor (no gaps, over the bar); "fullscreen, 1" maximises inside the
    desktop area (gaps and bar stay). */
enum class FullscreenMode { none = -1, fullscreen = 0, maximize = 1 };

/** Where a dragged tiled window lands relative to the target window. */
enum class DropZone { none, center, left, right, top, bottom };

//==============================================================================
inline std::optional<Direction> parseDirection (const juce::String& text)
{
    const auto t = text.trim().toLowerCase();

    if (t == "l" || t == "left")                 return Direction::left;
    if (t == "r" || t == "right")                return Direction::right;
    if (t == "u" || t == "up" || t == "t" || t == "top")       return Direction::up;
    if (t == "d" || t == "down" || t == "b" || t == "bottom")  return Direction::down;
    return std::nullopt;
}

inline const char* toString (Direction d)
{
    switch (d)
    {
        case Direction::left:  return "l";
        case Direction::right: return "r";
        case Direction::up:    return "u";
        case Direction::down:  return "d";
    }
    return "?";
}

inline std::optional<LayoutKind> parseLayoutKind (const juce::String& text)
{
    const auto t = text.trim().toLowerCase();
    if (t == "dwindle") return LayoutKind::dwindle;
    if (t == "master")  return LayoutKind::master;
    return std::nullopt;
}

inline const char* toString (LayoutKind k)  { return k == LayoutKind::dwindle ? "dwindle" : "master"; }

inline bool isHorizontal (Direction d)      { return d == Direction::left || d == Direction::right; }

} // namespace tr::wm
