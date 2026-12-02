// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Hyprland's master layout (docs/SPEC.md 3.3): an ordered window list per workspace; the first nMasters windows form
// the master column/row, the rest the stack. Per-window weights size the windows inside their column.

#include "DwindleTree.h"

#include <map>

namespace tr::wm
{

enum class MasterOrientation { left, right, top, bottom, center };

std::optional<MasterOrientation> parseMasterOrientation (const juce::String&);
const char* toString (MasterOrientation);

struct MasterCell
{
    WindowId id = kNoWindow;
    Rect box;
    bool master = false;
    int column = 0;                             // 0 = masters, 1 = stack (center: right stack), 2 = center: left stack
};

/** A boundary between two areas of the master layout (for split dragging). */
struct MasterBoundary
{
    int nodeId = -1;                            // -1 = master/stack boundary (mfact), else list index of the window before it
    bool horizontal = false;                    // true: horizontal line (dragging changes y)
    Rect box;                                   // area the drag ratio applies to
    Rect line;                                  // zero-thickness line along the boundary
};

class MasterLayout
{
public:
    std::vector<WindowId> windows;              // order: masters first
    std::map<WindowId, double> weights;         // size weight inside the window's column (default 1)
    int nMasters = 1;
    std::optional<double> mfact;                // nullopt = settings default
    std::optional<MasterOrientation> orientation;

    int size() const noexcept                   { return (int) windows.size(); }
    int indexOf (WindowId) const;
    bool contains (WindowId w) const            { return indexOf (w) >= 0; }
    int getNumMasters() const noexcept          { return windows.empty() ? 0 : juce::jlimit (1, size(), nMasters); }
    bool isMaster (WindowId w) const            { const auto i = indexOf (w); return i >= 0 && i < getNumMasters(); }

    void insert (WindowId, int index);
    bool remove (WindowId);
    bool replaceWindow (WindowId oldId, WindowId newId);
    bool swapWindows (WindowId a, WindowId b);
    double getWeight (WindowId) const;
    void setWeight (WindowId, double);

    /** center with fewer than 2 stack windows behaves like left. */
    static MasterOrientation effectiveOrientation (MasterOrientation, int numStack) noexcept;
    static bool stacksVertically (MasterOrientation) noexcept;

    std::vector<MasterCell> layout (Rect area, double mfact, MasterOrientation) const;
    std::vector<MasterBoundary> boundaries (Rect area, double mfact, MasterOrientation) const;

    juce::ValueTree toValueTree() const;
    void fromValueTree (const juce::ValueTree&, const std::function<bool (WindowId)>& accept);
};

} // namespace tr::wm
