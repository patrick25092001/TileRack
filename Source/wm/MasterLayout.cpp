// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "MasterLayout.h"

namespace tr::wm
{

namespace
{
    const juce::Identifier idMaster ("MASTER"), idWin ("WIN"), idId ("id"), idWeight ("weight"),
                           idNMasters ("nMasters"), idMfact ("mfact"), idOrientation ("orientation");

    // Rectangle::getUnion ignores empty rectangles; boxes here may legitimately have zero size.
    Rect unionOf (Rect a, Rect b)
    {
        return Rect::leftTopRightBottom (juce::jmin (a.getX(), b.getX()), juce::jmin (a.getY(), b.getY()),
                                         juce::jmax (a.getRight(), b.getRight()), juce::jmax (a.getBottom(), b.getBottom()));
    }
}

std::optional<MasterOrientation> parseMasterOrientation (const juce::String& text)
{
    const auto t = text.trim().toLowerCase();

    if (t == "left")    return MasterOrientation::left;
    if (t == "right")   return MasterOrientation::right;
    if (t == "top")     return MasterOrientation::top;
    if (t == "bottom")  return MasterOrientation::bottom;
    if (t == "center" || t == "centre")  return MasterOrientation::center;
    return std::nullopt;
}

const char* toString (MasterOrientation o)
{
    switch (o)
    {
        case MasterOrientation::left:   return "left";
        case MasterOrientation::right:  return "right";
        case MasterOrientation::top:    return "top";
        case MasterOrientation::bottom: return "bottom";
        case MasterOrientation::center: return "center";
    }
    return "left";
}

//==============================================================================
int MasterLayout::indexOf (WindowId w) const
{
    for (int i = 0; i < size(); ++i)
        if (windows[(size_t) i] == w)
            return i;

    return -1;
}

void MasterLayout::insert (WindowId w, int index)
{
    if (w == kNoWindow || contains (w))
        return;

    index = juce::jlimit (0, size(), index);
    windows.insert (windows.begin() + index, w);
    weights[w] = 1.0;
}

bool MasterLayout::remove (WindowId w)
{
    const auto i = indexOf (w);

    if (i < 0)
        return false;

    windows.erase (windows.begin() + i);
    weights.erase (w);
    return true;
}

bool MasterLayout::replaceWindow (WindowId oldId, WindowId newId)
{
    const auto i = indexOf (oldId);

    if (i < 0 || contains (newId))
        return false;

    windows[(size_t) i] = newId;
    weights[newId] = getWeight (oldId);
    weights.erase (oldId);
    return true;
}

bool MasterLayout::swapWindows (WindowId a, WindowId b)
{
    const auto ia = indexOf (a), ib = indexOf (b);

    if (ia < 0 || ib < 0 || ia == ib)
        return false;

    std::swap (windows[(size_t) ia], windows[(size_t) ib]);
    return true;
}

double MasterLayout::getWeight (WindowId w) const
{
    const auto it = weights.find (w);
    return it != weights.end() ? it->second : 1.0;
}

void MasterLayout::setWeight (WindowId w, double weight)
{
    if (contains (w))
        weights[w] = quantise (juce::jlimit (0.1, 10.0, std::isfinite (weight) ? weight : 1.0));
}

MasterOrientation MasterLayout::effectiveOrientation (MasterOrientation o, int numStack) noexcept
{
    return o == MasterOrientation::center && numStack < 2 ? MasterOrientation::left : o;
}

bool MasterLayout::stacksVertically (MasterOrientation o) noexcept
{
    return o != MasterOrientation::top && o != MasterOrientation::bottom;
}

//==============================================================================
std::vector<MasterCell> MasterLayout::layout (Rect area, double mf, MasterOrientation orient) const
{
    std::vector<MasterCell> out;

    const auto n = size();

    if (n == 0)
        return out;

    const auto m = getNumMasters();
    const auto s = n - m;
    const auto o = effectiveOrientation (orient, s);
    mf = clampRatio (mf);

    const auto w = area.getWidth(), h = area.getHeight();
    const auto mw = juce::jlimit (0, w, juce::roundToInt (w * mf));
    const auto mh = juce::jlimit (0, h, juce::roundToInt (h * mf));

    Rect masterArea = area, stackArea, leftStackArea;

    if (s > 0)
    {
        switch (o)
        {
            case MasterOrientation::left:   masterArea = area.withWidth (mw);  stackArea = area.withTrimmedLeft (mw); break;
            case MasterOrientation::right:  stackArea = area.withWidth (w - mw); masterArea = area.withTrimmedLeft (w - mw); break;
            case MasterOrientation::top:    masterArea = area.withHeight (mh); stackArea = area.withTrimmedTop (mh); break;
            case MasterOrientation::bottom: stackArea = area.withHeight (h - mh); masterArea = area.withTrimmedTop (h - mh); break;
            case MasterOrientation::center:
            {
                const auto side = w - mw;
                const auto lw = side / 2;
                leftStackArea = area.withWidth (lw);
                masterArea = area.withTrimmedLeft (lw).withWidth (mw);
                stackArea = area.withTrimmedLeft (lw + mw);
                break;
            }
        }
    }

    const bool vertical = stacksVertically (o);

    auto stack = [&] (const std::vector<WindowId>& ids, Rect box, bool master, int column)
    {
        double total = 0;

        for (auto id : ids)
            total += getWeight (id);

        const auto len = vertical ? box.getHeight() : box.getWidth();
        double cum = 0;
        int start = 0;

        for (size_t i = 0; i < ids.size(); ++i)
        {
            cum += getWeight (ids[i]);
            const auto end = i + 1 == ids.size() ? len : juce::jlimit (start, len, juce::roundToInt (len * cum / total));

            const auto cell = vertical ? Rect (box.getX(), box.getY() + start, box.getWidth(), end - start)
                                       : Rect (box.getX() + start, box.getY(), end - start, box.getHeight());
            out.push_back ({ ids[i], cell, master, column });
            start = end;
        }
    };

    std::vector<WindowId> masters (windows.begin(), windows.begin() + m);
    stack (masters, masterArea, true, 0);

    if (o == MasterOrientation::center)
    {
        std::vector<WindowId> right, left;

        for (int i = 0; i < s; ++i)
            (i % 2 == 0 ? right : left).push_back (windows[(size_t) (m + i)]);

        stack (right, stackArea, false, 1);
        stack (left, leftStackArea, false, 2);
    }
    else if (s > 0)
    {
        std::vector<WindowId> slaves (windows.begin() + m, windows.end());
        stack (slaves, stackArea, false, 1);
    }

    return out;
}

std::vector<MasterBoundary> MasterLayout::boundaries (Rect area, double mf, MasterOrientation orient) const
{
    std::vector<MasterBoundary> out;
    const auto cells = layout (area, mf, orient);

    if (cells.empty())
        return out;

    const auto m = getNumMasters();
    const auto s = size() - m;
    const auto o = effectiveOrientation (orient, s);

    std::optional<Rect> masterUnion;

    for (auto& c : cells)
        if (c.master)
            masterUnion = masterUnion.has_value() ? unionOf (*masterUnion, c.box) : c.box;

    const auto masterArea = masterUnion.value_or (area);

    if (s > 0)
    {
        auto vline = [&] (int x) { out.push_back ({ -1, false, area, Rect (x, area.getY(), 0, area.getHeight()) }); };
        auto hline = [&] (int y) { out.push_back ({ -1, true,  area, Rect (area.getX(), y, area.getWidth(), 0) }); };

        switch (o)
        {
            case MasterOrientation::left:   vline (masterArea.getRight()); break;
            case MasterOrientation::right:  vline (masterArea.getX()); break;
            case MasterOrientation::top:    hline (masterArea.getBottom()); break;
            case MasterOrientation::bottom: hline (masterArea.getY()); break;
            case MasterOrientation::center: vline (masterArea.getX()); vline (masterArea.getRight()); break;
        }
    }

    const bool vertical = stacksVertically (o);

    for (int column = 0; column < 3; ++column)
    {
        const MasterCell* prev = nullptr;

        for (auto& c : cells)
        {
            if (c.column != column)
                continue;

            if (prev != nullptr)
            {
                MasterBoundary b;
                b.nodeId = indexOf (prev->id);
                b.horizontal = vertical;
                b.box = unionOf (prev->box, c.box);
                b.line = vertical ? Rect (c.box.getX(), c.box.getY(), c.box.getWidth(), 0)
                                  : Rect (c.box.getX(), c.box.getY(), 0, c.box.getHeight());
                out.push_back (b);
            }

            prev = &c;
        }
    }

    return out;
}

//==============================================================================
juce::ValueTree MasterLayout::toValueTree() const
{
    juce::ValueTree v (idMaster);
    v.setProperty (idNMasters, nMasters, nullptr);

    if (mfact.has_value())
        v.setProperty (idMfact, *mfact, nullptr);

    if (orientation.has_value())
        v.setProperty (idOrientation, juce::String (toString (*orientation)), nullptr);

    for (auto w : windows)
    {
        juce::ValueTree c (idWin);
        c.setProperty (idId, (juce::int64) w, nullptr);
        c.setProperty (idWeight, getWeight (w), nullptr);
        v.appendChild (c, nullptr);
    }

    return v;
}

void MasterLayout::fromValueTree (const juce::ValueTree& v, const std::function<bool (WindowId)>& accept)
{
    windows.clear();
    weights.clear();
    nMasters = juce::jlimit (1, 1000, (int) v.getProperty (idNMasters, 1));
    mfact.reset();
    orientation.reset();

    if (v.hasProperty (idMfact))
        mfact = clampRatio ((double) v.getProperty (idMfact));

    if (v.hasProperty (idOrientation))
        orientation = parseMasterOrientation (v.getProperty (idOrientation).toString());

    for (const auto& c : v)
    {
        if (! c.hasType (idWin))
            continue;

        const auto w = (WindowId) (juce::int64) c.getProperty (idId, 0);

        if (w == kNoWindow || contains (w) || ! accept (w))
            continue;

        windows.push_back (w);
        weights[w] = quantise (juce::jlimit (0.1, 10.0, (double) c.getProperty (idWeight, 1.0)));
    }
}

} // namespace tr::wm
