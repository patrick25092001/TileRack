// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Hyprland's dwindle layout as a plain binary tree (docs/SPEC.md 3.2). One tree per workspace, owned by the
// WindowManager. Leaves hold window ids; split nodes hold the direction, the ratio of child 0 and the lock flag.

#include "WmTypes.h"

#include <functional>
#include <memory>

namespace tr::wm
{

/** Clamps a split ratio / mfact to 0.05..0.95 and rounds it to 1e-6 so it survives XML text round trips exactly. */
inline double clampRatio (double r) noexcept
{
    if (! std::isfinite (r))
        r = 0.5;

    r = juce::jlimit (0.05, 0.95, r);
    return std::round (r * 1.0e6) / 1.0e6;
}

/** Rounds to 1e-6 (same reason as clampRatio). */
inline double quantise (double v) noexcept
{
    return std::isfinite (v) ? std::round (v * 1.0e6) / 1.0e6 : 0.0;
}

struct DwindleNode
{
    int id = 0;
    WindowId window = kNoWindow;                // leaf when children[0] == nullptr
    bool splitTop = false;                      // children stacked top/bottom
    double ratio = 0.5;                         // fraction of the box given to child 0
    bool locked = false;                        // direction fixed (no aspect-ratio recompute)
    DwindleNode* parent = nullptr;
    std::unique_ptr<DwindleNode> children[2];

    bool isLeaf() const noexcept                { return children[0] == nullptr; }
    int indexInParent() const noexcept          { return parent != nullptr && parent->children[1].get() == this ? 1 : 0; }
};

struct DwindleParams
{
    bool preserveSplit = false;
    double splitWidthMultiplier = 1.0;
};

class DwindleTree
{
public:
    DwindleTree() = default;
    DwindleTree (DwindleTree&&) noexcept = default;
    DwindleTree& operator= (DwindleTree&&) noexcept = default;

    bool isEmpty() const noexcept               { return root == nullptr; }
    DwindleNode* getRoot() const noexcept       { return root.get(); }
    DwindleNode* findLeaf (WindowId) const;
    DwindleNode* findNode (int nodeId) const;
    bool contains (WindowId w) const            { return findLeaf (w) != nullptr; }
    /** Leaves in order (child 0 before child 1). */
    std::vector<WindowId> getWindows() const;
    int size() const                            { return (int) getWindows().size(); }
    int getNextNodeId() const noexcept          { return nextNodeId; }

    /** Hyprland: split top/bottom when box.h * multiplier > box.w. */
    static bool formulaSplitTop (Rect box, double multiplier) noexcept;
    static bool effectiveSplitTop (const DwindleNode&, Rect box, const DwindleParams&) noexcept;
    static std::pair<Rect, Rect> splitBox (Rect box, bool splitTop, double ratio) noexcept;

    using Visitor = std::function<void (DwindleNode&, Rect box, bool effectiveSplitTop)>;
    /** Pre-order walk with each node's box; effectiveSplitTop is meaningful for split nodes only. */
    void visit (Rect area, const DwindleParams&, const Visitor&) const;
    std::vector<std::pair<WindowId, Rect>> computeBoxes (Rect area, const DwindleParams&) const;
    /** Box of one node (nullopt if the node is not in this tree). */
    std::optional<Rect> getNodeBox (const DwindleNode*, Rect area, const DwindleParams&) const;

    //== mutation
    void setSingle (WindowId);
    /** Replaces target's leaf by a split holding target and w (w is child 0 when newFirst). */
    bool splitLeaf (WindowId target, WindowId w, bool newFirst, bool splitTop, bool locked, double ratio);
    /** Makes w a child of a new root split, on the given edge of the whole area. */
    void addAtEdge (WindowId w, Direction edge, double ratio);
    /** Removes w's leaf; its sibling subtree replaces the parent. */
    bool remove (WindowId);
    bool replaceWindow (WindowId oldId, WindowId newId);
    bool swapWindows (WindowId a, WindowId b);
    void clear()                                { root.reset(); }

    //== state
    juce::ValueTree toValueTree() const;
    /** accept(w) decides whether a leaf survives (unknown / duplicate windows are dropped, splits collapse). */
    void fromValueTree (const juce::ValueTree&, const std::function<bool (WindowId)>& accept);

private:
    std::unique_ptr<DwindleNode> makeLeaf (WindowId);

    std::unique_ptr<DwindleNode> root;
    int nextNodeId = 1;
};

} // namespace tr::wm
