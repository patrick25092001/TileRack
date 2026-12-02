// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "DwindleTree.h"

#include <set>

namespace tr::wm
{

namespace
{
    template <typename Fn>
    DwindleNode* findIf (DwindleNode* node, Fn&& pred)
    {
        if (node == nullptr)
            return nullptr;

        if (pred (*node))
            return node;

        if (! node->isLeaf())
            for (auto& c : node->children)
                if (auto* found = findIf (c.get(), pred))
                    return found;

        return nullptr;
    }

    void collectLeaves (const DwindleNode* node, std::vector<WindowId>& out)
    {
        if (node == nullptr)
            return;

        if (node->isLeaf())
        {
            out.push_back (node->window);
            return;
        }

        collectLeaves (node->children[0].get(), out);
        collectLeaves (node->children[1].get(), out);
    }

    const juce::Identifier idNode ("NODE"), idId ("id"), idWindow ("window"), idSplitTop ("splitTop"),
                           idRatio ("ratio"), idLocked ("locked"), idDwindle ("DWINDLE"), idNextNode ("nextNode");
}

//==============================================================================
DwindleNode* DwindleTree::findLeaf (WindowId w) const
{
    if (w == kNoWindow)
        return nullptr;

    return findIf (root.get(), [w] (const DwindleNode& n) { return n.isLeaf() && n.window == w; });
}

DwindleNode* DwindleTree::findNode (int nodeId) const
{
    return findIf (root.get(), [nodeId] (const DwindleNode& n) { return n.id == nodeId; });
}

std::vector<WindowId> DwindleTree::getWindows() const
{
    std::vector<WindowId> out;
    collectLeaves (root.get(), out);
    return out;
}

bool DwindleTree::formulaSplitTop (Rect box, double multiplier) noexcept
{
    return (double) box.getHeight() * multiplier > (double) box.getWidth();
}

bool DwindleTree::effectiveSplitTop (const DwindleNode& node, Rect box, const DwindleParams& params) noexcept
{
    if (node.locked || params.preserveSplit)
        return node.splitTop;

    return formulaSplitTop (box, params.splitWidthMultiplier);
}

std::pair<Rect, Rect> DwindleTree::splitBox (Rect box, bool splitTop, double ratio) noexcept
{
    if (splitTop)
    {
        const auto h0 = juce::jlimit (0, box.getHeight(), juce::roundToInt (box.getHeight() * ratio));
        return { box.withHeight (h0), box.withTrimmedTop (h0) };
    }

    const auto w0 = juce::jlimit (0, box.getWidth(), juce::roundToInt (box.getWidth() * ratio));
    return { box.withWidth (w0), box.withTrimmedLeft (w0) };
}

void DwindleTree::visit (Rect area, const DwindleParams& params, const Visitor& fn) const
{
    std::function<void (DwindleNode*, Rect)> walk = [&] (DwindleNode* node, Rect box)
    {
        if (node == nullptr)
            return;

        if (node->isLeaf())
        {
            fn (*node, box, false);
            return;
        }

        const auto top = effectiveSplitTop (*node, box, params);
        fn (*node, box, top);

        const auto [a, b] = splitBox (box, top, node->ratio);
        walk (node->children[0].get(), a);
        walk (node->children[1].get(), b);
    };

    walk (root.get(), area);
}

std::vector<std::pair<WindowId, Rect>> DwindleTree::computeBoxes (Rect area, const DwindleParams& params) const
{
    std::vector<std::pair<WindowId, Rect>> out;

    visit (area, params, [&] (DwindleNode& n, Rect box, bool)
    {
        if (n.isLeaf())
            out.emplace_back (n.window, box);
    });

    return out;
}

std::optional<Rect> DwindleTree::getNodeBox (const DwindleNode* target, Rect area, const DwindleParams& params) const
{
    std::optional<Rect> result;

    visit (area, params, [&] (DwindleNode& n, Rect box, bool)
    {
        if (&n == target)
            result = box;
    });

    return result;
}

//==============================================================================
std::unique_ptr<DwindleNode> DwindleTree::makeLeaf (WindowId w)
{
    auto leaf = std::make_unique<DwindleNode>();
    leaf->id = nextNodeId++;
    leaf->window = w;
    return leaf;
}

void DwindleTree::setSingle (WindowId w)
{
    root = makeLeaf (w);
}

bool DwindleTree::splitLeaf (WindowId target, WindowId w, bool newFirst, bool splitTop, bool locked, double ratio)
{
    auto* leaf = findLeaf (target);

    if (leaf == nullptr)
        return false;

    // The leaf node turns into the split; its window moves into a fresh leaf.
    auto oldLeaf = makeLeaf (target);
    auto newLeaf = makeLeaf (w);

    leaf->window = kNoWindow;
    leaf->splitTop = splitTop;
    leaf->locked = locked;
    leaf->ratio = clampRatio (ratio);

    oldLeaf->parent = leaf;
    newLeaf->parent = leaf;

    if (newFirst)
    {
        leaf->children[0] = std::move (newLeaf);
        leaf->children[1] = std::move (oldLeaf);
    }
    else
    {
        leaf->children[0] = std::move (oldLeaf);
        leaf->children[1] = std::move (newLeaf);
    }

    return true;
}

void DwindleTree::addAtEdge (WindowId w, Direction edge, double ratio)
{
    if (root == nullptr)
    {
        setSingle (w);
        return;
    }

    auto split = std::make_unique<DwindleNode>();
    split->id = nextNodeId++;
    split->splitTop = ! isHorizontal (edge);
    split->locked = true;
    split->ratio = clampRatio (ratio);

    auto leaf = makeLeaf (w);
    auto old = std::move (root);
    leaf->parent = split.get();
    old->parent = split.get();

    const bool newFirst = edge == Direction::left || edge == Direction::up;
    split->children[newFirst ? 0 : 1] = std::move (leaf);
    split->children[newFirst ? 1 : 0] = std::move (old);

    root = std::move (split);
}

bool DwindleTree::remove (WindowId w)
{
    auto* leaf = findLeaf (w);

    if (leaf == nullptr)
        return false;

    auto* parent = leaf->parent;

    if (parent == nullptr)
    {
        root.reset();
        return true;
    }

    auto sibling = std::move (parent->children[1 - leaf->indexInParent()]);
    auto* grand = parent->parent;
    const auto parentIndex = parent->indexInParent();
    sibling->parent = grand;

    // Either assignment destroys the old parent (and the removed leaf with it).
    if (grand == nullptr)
        root = std::move (sibling);
    else
        grand->children[parentIndex] = std::move (sibling);

    return true;
}

bool DwindleTree::replaceWindow (WindowId oldId, WindowId newId)
{
    if (auto* leaf = findLeaf (oldId))
    {
        leaf->window = newId;
        return true;
    }

    return false;
}

bool DwindleTree::swapWindows (WindowId a, WindowId b)
{
    auto* la = findLeaf (a);
    auto* lb = findLeaf (b);

    if (la == nullptr || lb == nullptr || la == lb)
        return false;

    std::swap (la->window, lb->window);
    return true;
}

//==============================================================================
juce::ValueTree DwindleTree::toValueTree() const
{
    std::function<juce::ValueTree (const DwindleNode&)> write = [&] (const DwindleNode& n)
    {
        juce::ValueTree v (idNode);
        v.setProperty (idId, n.id, nullptr);

        if (n.isLeaf())
        {
            v.setProperty (idWindow, (juce::int64) n.window, nullptr);
        }
        else
        {
            v.setProperty (idSplitTop, n.splitTop, nullptr);
            v.setProperty (idRatio, n.ratio, nullptr);
            v.setProperty (idLocked, n.locked, nullptr);
            v.appendChild (write (*n.children[0]), nullptr);
            v.appendChild (write (*n.children[1]), nullptr);
        }

        return v;
    };

    juce::ValueTree v (idDwindle);
    v.setProperty (idNextNode, nextNodeId, nullptr);

    if (root != nullptr)
        v.appendChild (write (*root), nullptr);

    return v;
}

void DwindleTree::fromValueTree (const juce::ValueTree& v, const std::function<bool (WindowId)>& accept)
{
    root.reset();
    nextNodeId = juce::jmax (1, (int) v.getProperty (idNextNode, 1));

    int maxId = 0;

    std::function<std::unique_ptr<DwindleNode> (const juce::ValueTree&, int)> read
        = [&] (const juce::ValueTree& t, int depth) -> std::unique_ptr<DwindleNode>
    {
        if (! t.hasType (idNode) || depth > 256)
            return nullptr;

        auto node = std::make_unique<DwindleNode>();
        node->id = (int) t.getProperty (idId, 0);

        if (node->id <= 0)
            node->id = nextNodeId++;

        maxId = juce::jmax (maxId, node->id);

        if (t.getNumChildren() == 0)
        {
            const auto w = (WindowId) (juce::int64) t.getProperty (idWindow, 0);

            if (w == kNoWindow || ! accept (w))
                return nullptr;

            node->window = w;
            return node;
        }

        auto a = read (t.getChild (0), depth + 1);
        auto b = t.getNumChildren() > 1 ? read (t.getChild (1), depth + 1) : nullptr;

        if (a == nullptr) return b;
        if (b == nullptr) return a;

        node->splitTop = (bool) t.getProperty (idSplitTop, false);
        node->locked = (bool) t.getProperty (idLocked, false);
        node->ratio = clampRatio ((double) t.getProperty (idRatio, 0.5));
        a->parent = node.get();
        b->parent = node.get();
        node->children[0] = std::move (a);
        node->children[1] = std::move (b);
        return node;
    };

    if (v.getNumChildren() > 0)
        root = read (v.getChild (0), 0);

    if (root != nullptr)
        root->parent = nullptr;

    nextNodeId = juce::jmax (nextNodeId, maxId + 1);

    // Node ids must be unique (SplitHandle refers to them); renumber duplicates from garbage input.
    std::set<int> seen;
    std::function<void (DwindleNode*)> fix = [&] (DwindleNode* n)
    {
        if (n == nullptr)
            return;

        if (! seen.insert (n->id).second)
            n->id = nextNodeId++;

        if (! n->isLeaf())
        {
            fix (n->children[0].get());
            fix (n->children[1].get());
        }
    };

    fix (root.get());
}

} // namespace tr::wm
