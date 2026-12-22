// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WiringLayout.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tr::ui::wiring
{

namespace
{
    // How far below the node's top edge the ports are.
    constexpr float kAudioY = 28.0f, kSidechainY = 50.0f, kMidiY = 72.0f;
    constexpr float kEndHeight = 56.0f;         // an end with one kind of port

    constexpr float kStub = 26.0f;              // room a wire takes to turn next to a port
    constexpr float kLaneGap = 15.0f;           // between a node and the wire passing it
    constexpr float kLaneSpacing = 7.0f;        // between two wires passing side by side
    constexpr float kClearance = 5.0f;

    Point sizeOf (NodeRef ref, const NodeCaps& caps) noexcept
    {
        if (ref.isPlugin())
            return { kNodeWidth, kNodeHeight };

        // IN with audio and MIDI is as high as a plugin, so that both wires run straight.
        return { kEndWidth, caps.audioOut && caps.midiOut ? kNodeHeight : kEndHeight };
    }

    /** Builds the path and its polyline together. */
    struct CurveBuilder
    {
        explicit CurveBuilder (Point start) : last (start)
        {
            path.startNewSubPath (start);
            points.push_back (start);
        }

        void line (Point to)
        {
            path.lineTo (to);
            points.push_back (to);
            last = to;
        }

        void cubic (Point c1, Point c2, Point to)
        {
            path.cubicTo (c1, c2, to);
            constexpr int steps = 20;

            for (int i = 1; i <= steps; ++i)
            {
                const auto t = (float) i / (float) steps, u = 1.0f - t;
                points.push_back (last * (u * u * u) + c1 * (3.0f * u * u * t) + c2 * (3.0f * u * t * t) + to * (t * t * t));
            }

            last = to;
        }

        juce::Path path;
        std::vector<Point> points;
        Point last;
    };

    CurveBuilder directCurve (Point a, Point b)
    {
        const auto handle = juce::jlimit (24.0f, 170.0f, b.x > a.x ? (b.x - a.x) * 0.5f : 40.0f + (a.x - b.x) * 0.35f);
        CurveBuilder curve (a);
        curve.cubic (a.translated (handle, 0.0f), b.translated (-handle, 0.0f), b);
        return curve;
    }

    /** From a to b along the horizontal line at laneY. */
    CurveBuilder laneCurve (Point a, Point b, float laneY)
    {
        CurveBuilder curve (a);

        if (b.x > a.x)
        {
            const auto stub = juce::jmin (kStub, (b.x - a.x) * 0.25f);
            curve.cubic ({ a.x + stub, a.y }, { a.x + stub, laneY }, { a.x + 2.0f * stub, laneY });
            curve.line ({ b.x - 2.0f * stub, laneY });
            curve.cubic ({ b.x - stub, laneY }, { b.x - stub, b.y }, b);
        }
        else
        {
            const auto bulge = kStub * 1.4f;
            curve.cubic ({ a.x + bulge, a.y }, { a.x + bulge, laneY }, { a.x, laneY });
            curve.line ({ b.x, laneY });
            curve.cubic ({ b.x - bulge, laneY }, { b.x - bulge, b.y }, b);
        }

        return curve;
    }

    bool isClear (const std::vector<Point>& points, const std::vector<Box>& boxes, NodeRef from, NodeRef to)
    {
        for (auto& box : boxes)
        {
            if (box.ref == from || box.ref == to)
                continue;

            const auto area = box.getBounds().expanded (kClearance);

            for (auto p : points)
                if (area.contains (p))
                    return false;
        }

        return true;
    }

    float distanceToSegment (Point p, Point a, Point b) noexcept
    {
        const auto d = b - a;
        const auto lengthSquared = d.x * d.x + d.y * d.y;
        const auto t = lengthSquared > 0.0f ? juce::jlimit (0.0f, 1.0f, ((p.x - a.x) * d.x + (p.y - a.y) * d.y) / lengthSquared)
                                            : 0.0f;
        return p.getDistanceFrom (a + d * t);
    }
}

//==============================================================================
juce::String describe (Port p)
{
    switch (p)
    {
        case Port::audioIn:     return "audio input";
        case Port::sidechainIn: return "sidechain input";
        case Port::midiIn:      return "MIDI input";
        case Port::audioOut:    return "audio output";
        case Port::midiOut:     return "MIDI output";
    }

    return {};
}

std::optional<Wire> makeWire (PortRef a, PortRef b, juce::String& whyNot)
{
    whyNot = {};

    if (isOutput (a.port) == isOutput (b.port))
    {
        whyNot = isOutput (a.port) ? "Connect this output to an input" : "Connect this input to an output";
        return std::nullopt;
    }

    const auto& out = isOutput (a.port) ? a : b;
    const auto& in = isOutput (a.port) ? b : a;

    if ((out.port == Port::midiOut) != (in.port == Port::midiIn))
    {
        whyNot = out.port == Port::midiOut ? "MIDI only goes into a MIDI input" : "Audio doesn't go into a MIDI input";
        return std::nullopt;
    }

    const auto type = in.port == Port::midiIn ? WireType::midi
                                              : (in.port == Port::sidechainIn ? WireType::sidechain : WireType::audio);
    return Wire { out.node, in.node, type };
}

//==============================================================================
Rect Box::getBounds() const noexcept
{
    const auto extent = size.isOrigin() ? sizeOf (ref, caps) : size;
    return { position.x, position.y, extent.x, extent.y };
}

bool Box::has (Port p) const noexcept
{
    switch (p)
    {
        case Port::audioIn:     return caps.audioIn;
        case Port::sidechainIn: return caps.sidechainIn;
        case Port::midiIn:      return caps.midiIn;
        case Port::audioOut:    return caps.audioOut;
        case Port::midiOut:     return caps.midiOut;
    }

    return false;
}

std::vector<Port> Box::getPorts() const
{
    std::vector<Port> ports;

    for (auto p : { Port::audioIn, Port::sidechainIn, Port::midiIn, Port::audioOut, Port::midiOut })
        if (has (p))
            ports.push_back (p);

    return ports;
}

Point Box::getPortPosition (Port p) const noexcept
{
    const auto area = getBounds();
    auto y = p == Port::sidechainIn ? kSidechainY : (p == Port::midiIn || p == Port::midiOut ? kMidiY : kAudioY);

    if (area.getHeight() < kNodeHeight)
        y = area.getHeight() * (p == Port::midiOut && caps.audioOut ? 0.75f : (p == Port::audioOut && caps.midiOut ? 0.27f : 0.5f));

    return { isOutput (p) ? area.getRight() : area.getX(), area.getY() + y };
}

const Box* findBox (const std::vector<Box>& boxes, NodeRef ref) noexcept
{
    for (auto& box : boxes)
        if (box.ref == ref)
            return &box;

    return nullptr;
}

//==============================================================================
float Route::distanceTo (Point p) const noexcept
{
    auto best = std::numeric_limits<float>::max();

    for (size_t i = 1; i < points.size(); ++i)
        best = juce::jmin (best, distanceToSegment (p, points[i - 1], points[i]));

    return best;
}

Point Route::getMidpoint() const noexcept
{
    auto total = 0.0f;

    for (size_t i = 1; i < points.size(); ++i)
        total += points[i].getDistanceFrom (points[i - 1]);

    auto left = total * 0.5f;

    for (size_t i = 1; i < points.size(); ++i)
    {
        const auto step = points[i].getDistanceFrom (points[i - 1]);

        if (step >= left && step > 0.0f)
            return points[i - 1] + (points[i] - points[i - 1]) * (left / step);

        left -= step;
    }

    return points.empty() ? Point() : points.front();
}

std::vector<Route> routeWires (const std::vector<Box>& nodes, const std::vector<Wire>& wires, std::optional<NodeRef> floating)
{
    // The obstacles; the floating one is only looked up for its own wires.
    auto boxes = nodes;
    std::erase_if (boxes, [floating] (const Box& b) { return floating == b.ref; });

    struct Lane
    {
        PortRef source;
        float y, left, right;
    };

    std::vector<Route> routes;
    std::vector<Lane> lanes;
    routes.reserve (wires.size());

    for (auto& wire : wires)
    {
        const auto* from = findBox (nodes, wire.from);
        const auto* to = findBox (nodes, wire.to);

        if (from == nullptr || to == nullptr)
            continue;

        const PortRef source { wire.from, sourcePort (wire.type) };
        const auto a = from->getPortPosition (source.port);
        const auto b = to->getPortPosition (destinationPort (wire.type));

        if (b.x - a.x >= kStub)
        {
            if (auto curve = directCurve (a, b); isClear (curve.points, boxes, wire.from, wire.to))
            {
                routes.push_back ({ wire, std::move (curve.path), std::move (curve.points) });
                continue;
            }
        }

        // The horizontal part has to miss every node; next to one node's top or bottom edge is always such a place.
        const auto forward = b.x > a.x;
        const auto left = forward ? a.x + kStub : b.x - kStub;
        const auto right = forward ? juce::jmax (left, b.x - kStub) : a.x + kStub;

        const auto blocked = [&] (float y)
        {
            return std::any_of (boxes.begin(), boxes.end(), [&] (const Box& box)
            {
                const auto r = box.getBounds().expanded (kClearance);
                return y > r.getY() && y < r.getBottom() && right > r.getX() && left < r.getRight();
            });
        };

        const auto takenByOther = [&] (float y)
        {
            return std::any_of (lanes.begin(), lanes.end(), [&] (const Lane& lane)
            {
                return ! (lane.source == source) && std::abs (lane.y - y) < kLaneSpacing - 0.5f
                         && lane.right > left && lane.left < right;
            });
        };

        const auto legHits = [&] (float x, float y1, float y2)
        {
            const Rect leg = Rect::leftTopRightBottom (x - 1.0f, juce::jmin (y1, y2), x + 1.0f, juce::jmax (y1, y2));

            return std::any_of (boxes.begin(), boxes.end(), [&] (const Box& box)
            {
                return box.ref != wire.from && box.ref != wire.to && box.getBounds().intersects (leg);
            });
        };

        auto bestY = 0.0f, bestCost = std::numeric_limits<float>::max();

        for (auto& box : boxes)
        {
            for (const auto direction : { -1.0f, 1.0f })
            {
                const auto r = box.getBounds();
                auto y = direction < 0.0f ? r.getY() - kLaneGap : r.getBottom() + kLaneGap;

                for (int i = 0; i < 12 && takenByOther (y); ++i)
                    y += direction * kLaneSpacing;

                if (blocked (y))
                    continue;

                auto cost = std::abs (a.y - y) + std::abs (b.y - y);

                if (legHits (forward ? left : right, a.y, y))   cost += 400.0f;
                if (legHits (forward ? right : left, y, b.y))   cost += 400.0f;

                if (cost < bestCost - 0.5f)
                {
                    bestCost = cost;
                    bestY = y;
                }
            }
        }

        auto curve = bestCost < std::numeric_limits<float>::max() ? laneCurve (a, b, bestY) : directCurve (a, b);

        if (bestCost < std::numeric_limits<float>::max())
            lanes.push_back ({ source, bestY, left, right });

        routes.push_back ({ wire, std::move (curve.path), std::move (curve.points) });
    }

    return routes;
}

//==============================================================================
namespace
{
    constexpr float kTrackSpacing = 9.0f, kMinGap = 34.0f, kCorner = 11.0f;

    /** Which gap (the one above the lane with that number) a wire uses next to each of its ends. */
    std::pair<int, int> gapsOf (const CrossSpec& s)
    {
        return s.from.lane < s.to.lane ? std::pair (s.from.lane + 1, s.to.lane) : std::pair (s.from.lane, s.to.lane + 1);
    }

    /** The tracks in every gap: one per source. */
    std::vector<std::vector<int>> assignTracks (int numLanes, const std::vector<CrossSpec>& specs)
    {
        std::vector<std::vector<int>> tracks ((size_t) numLanes + 1);

        for (auto& s : specs)
        {
            const auto [first, last] = gapsOf (s);

            for (auto gap : { first, last })
                if (auto& t = tracks[(size_t) gap]; std::find (t.begin(), t.end(), s.source) == t.end())
                    t.push_back (s.source);
        }

        return tracks;
    }

    /** Straight pieces with rounded corners. */
    CurveBuilder roundedLine (const std::vector<Point>& corners)
    {
        std::vector<Point> points;

        for (auto p : corners)
            if (points.empty() || points.back().getDistanceFrom (p) > 0.5f)
                points.push_back (p);

        CurveBuilder curve (points.front());

        for (size_t i = 1; i + 1 < points.size(); ++i)
        {
            const auto before = points[i] - points[i - 1], after = points[i + 1] - points[i];
            const auto lengthBefore = before.getDistanceFromOrigin(), lengthAfter = after.getDistanceFromOrigin();
            const auto r = juce::jmin (kCorner, lengthBefore * 0.5f, lengthAfter * 0.5f);
            const auto in = before / lengthBefore, out = after / lengthAfter;
            curve.line (points[i] - in * r);
            curve.cubic (points[i] - in * r * 0.45f, points[i] + out * r * 0.45f, points[i] + out * r);
        }

        if (points.size() > 1)
            curve.line (points.back());

        return curve;
    }
}

std::vector<float> getLaneGaps (int numLanes, const std::vector<CrossSpec>& specs)
{
    std::vector<float> gaps;

    for (auto& tracks : assignTracks (numLanes, specs))
        gaps.push_back (juce::jmax (kMinGap, 16.0f + (float) tracks.size() * kTrackSpacing));

    return gaps;
}

float CrossRoute::distanceTo (Point p) const noexcept
{
    auto best = std::numeric_limits<float>::max();

    for (size_t i = 1; i < points.size(); ++i)
        best = juce::jmin (best, distanceToSegment (p, points[i - 1], points[i]));

    return best;
}

Rect CrossRoute::getBounds() const
{
    return points.empty() ? Rect() : Rect::findAreaContainingPoints (points.data(), (int) points.size());
}

std::vector<CrossRoute> routeBetweenLanes (const std::vector<juce::Range<float>>& lanes, const std::vector<std::vector<Rect>>& nodes,
                                           const std::vector<CrossSpec>& specs)
{
    struct Leg
    {
        int source;
        float x, top, bottom;
    };

    std::vector<Leg> legs;
    std::vector<CrossRoute> routes;
    const auto tracks = assignTracks ((int) lanes.size(), specs);

    const auto trackY = [&] (int gap, int source)
    {
        const auto top = gap > 0 ? lanes[(size_t) gap - 1].getEnd() : lanes[0].getStart() - kMinGap;
        const auto bottom = gap < (int) lanes.size() ? lanes[(size_t) gap].getStart() : top + kMinGap;
        const auto& t = tracks[(size_t) gap];
        const auto index = std::find (t.begin(), t.end(), source) - t.begin();
        return (top + bottom) * 0.5f + ((float) index - (float) (t.size() - 1) * 0.5f) * juce::jmin (kTrackSpacing, (bottom - top) / (float) (t.size() + 1));
    };

    /** The first place from x on where no other wire runs side by side with this one. */
    const auto freeX = [&] (float x, float y1, float y2, int source, float step)
    {
        const auto top = juce::jmin (y1, y2), bottom = juce::jmax (y1, y2);

        for (int i = 0; i < 7; ++i)
        {
            if (std::none_of (legs.begin(), legs.end(), [&] (const Leg& leg)
                              { return leg.source != source && std::abs (leg.x - x) < 5.0f && leg.top < bottom && leg.bottom > top; }))
                break;

            x += step;
        }

        legs.push_back ({ source, x, top, bottom });
        return x;
    };

    for (auto& s : specs)
    {
        const auto [firstGap, lastGap] = gapsOf (s);
        const auto a = s.from.port, b = s.to.port;
        const auto y1 = trackY (firstGap, s.source), y2 = trackY (lastGap, s.source);
        const auto x1 = s.from.vertical ? a.x : freeX (a.x + kStub, a.y, y1, s.source, 6.0f);
        const auto x3 = s.to.vertical ? b.x : freeX (b.x - kStub, y2, b.y, s.source, -6.0f);

        std::vector<Point> corners { a, { x1, a.y }, { x1, y1 } };

        // Across the lanes in between: straight down if nothing is in the way, else past the nodes.
        if (firstGap != lastGap)
        {
            const auto between = [&] (auto&& fn)
            {
                for (auto i = juce::jmin (s.from.lane, s.to.lane) + 1; i < juce::jmax (s.from.lane, s.to.lane); ++i)
                    for (auto& r : nodes[(size_t) i])
                        fn (r);
            };

            std::vector<float> candidates { x1, x3 };
            between ([&] (Rect r) { candidates.push_back (r.getX() - kStub); candidates.push_back (r.getRight() + kStub); });
            auto best = x1, bestCost = std::numeric_limits<float>::max();

            for (auto x : candidates)
            {
                auto cost = std::abs (x1 - x) + std::abs (x - x3);
                between ([&] (Rect r) { cost += x > r.getX() - 8.0f && x < r.getRight() + 8.0f ? 900.0f : 0.0f; });

                if (cost < bestCost - 0.5f)
                {
                    bestCost = cost;
                    best = x;
                }
            }

            const auto x2 = freeX (best, y1, y2, s.source, 6.0f);
            corners.push_back ({ x2, y1 });
            corners.push_back ({ x2, y2 });
        }

        corners.push_back ({ x3, y2 });
        corners.push_back ({ x3, b.y });
        corners.push_back (b);

        auto curve = roundedLine (corners);
        CrossRoute route { std::move (curve.path), std::move (curve.points), {} };

        // The longest piece in a gap, else whatever is in the middle.
        auto longest = 24.0f;
        route.middle = Route { {}, {}, route.points }.getMidpoint();

        for (size_t i = 1; i < corners.size(); ++i)
        {
            const auto isInGap = corners[i].y == corners[i - 1].y && (corners[i].y == y1 || corners[i].y == y2) && i > 1 && i + 1 < corners.size();

            if (const auto length = std::abs (corners[i].x - corners[i - 1].x); isInGap && length > longest)
            {
                longest = length;
                route.middle = (corners[i] + corners[i - 1]) * 0.5f;
            }
        }

        routes.push_back (std::move (route));
    }

    return routes;
}

juce::Path looseWire (Point outputEnd, Point inputEnd)
{
    return directCurve (outputEnd, inputEnd).path;
}

//==============================================================================
namespace
{
    struct Link
    {
        size_t other = 0;
        float weight = 1.0f;
    };

    struct Item
    {
        const Box* box = nullptr;
        int column = -1;                // -1 = an unwired plugin
        float width = 0.0f, height = 0.0f;
        float weight = 1.0f;            // how much it matters that this one is level with its neighbours
        Point position;
        std::vector<Link> in, out;
    };

    /** Tops for the items of one column (in this order) as near as possible to the desired ones, without overlaps:
        weighted isotonic regression (pool adjacent violators). */
    void stack (std::vector<Item>& items, const std::vector<size_t>& column, const std::vector<float>& desired)
    {
        struct Block
        {
            float sum, weight;
            size_t count;
            float mean() const   { return sum / weight; }
        };

        std::vector<float> offsets;
        std::vector<Block> blocks;
        auto offset = 0.0f;

        for (size_t i = 0; i < column.size(); ++i)
        {
            const auto& item = items[column[i]];
            offsets.push_back (offset);
            blocks.push_back ({ (desired[i] - offset) * item.weight, item.weight, 1 });
            offset += item.height + kRowGap;

            while (blocks.size() > 1 && blocks[blocks.size() - 2].mean() > blocks.back().mean())
            {
                const auto last = blocks.back();
                blocks.pop_back();
                blocks.back().sum += last.sum;
                blocks.back().weight += last.weight;
                blocks.back().count += last.count;
            }
        }

        size_t i = 0;

        for (auto& block : blocks)
            for (size_t n = 0; n < block.count; ++n, ++i)
                items[column[i]].position.y = block.mean() + offsets[i];
    }

    /** Places the wired items, their columns folded into this many bands. Returns their bounds. */
    Rect placeColumns (std::vector<Item>& items, int numColumns, int numBands)
    {
        std::vector<std::vector<size_t>> columns ((size_t) numColumns);
        const auto bandOf = [&] (int column) { return column * numBands / numColumns; };

        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].column >= 0)
                columns[(size_t) items[i].column].push_back (i);

        for (auto& column : columns)
            stack (items, column, std::vector<float> (column.size(), 0.0f));

        constexpr int numSweeps = 10;

        for (int sweep = 0; sweep < numSweeps; ++sweep)
        {
            const auto forwards = sweep % 2 == 0;

            for (int n = 0; n < numColumns; ++n)
            {
                const auto c = forwards ? n : numColumns - 1 - n;
                auto& column = columns[(size_t) c];
                std::vector<std::pair<float, size_t>> wanted;

                for (auto i : column)
                {
                    auto sum = 0.0f, weight = 0.0f;

                    for (auto& link : forwards ? items[i].in : items[i].out)
                    {
                        const auto& other = items[link.other];

                        if (other.column >= 0 && bandOf (other.column) == bandOf (c))
                        {
                            sum += other.position.y * link.weight;
                            weight += link.weight;
                        }
                    }

                    wanted.push_back ({ weight > 0.0f ? sum / weight : items[i].position.y, i });
                }

                // The ends (first column) keep their order, and the last sweeps only straighten the wires.
                if (c > 0 && sweep < numSweeps - 4)
                    std::stable_sort (wanted.begin(), wanted.end(), [] (const auto& x, const auto& y)
                                      { return std::round (x.first) < std::round (y.first); });

                std::vector<float> desired;

                for (size_t i = 0; i < wanted.size(); ++i)
                {
                    column[i] = wanted[i].second;
                    desired.push_back (wanted[i].first);
                }

                stack (items, column, desired);
            }
        }

        Rect all;
        auto bandTop = 0.0f;

        for (int band = 0; band < numBands; ++band)
        {
            auto x = 0.0f, top = std::numeric_limits<float>::max(), bottom = -top;

            for (int c = 0; c < numColumns; ++c)
            {
                if (bandOf (c) != band)
                    continue;

                auto width = 0.0f;

                for (auto i : columns[(size_t) c])
                {
                    auto& item = items[i];
                    item.position.x = x;
                    width = juce::jmax (width, item.width);
                    top = juce::jmin (top, item.position.y);
                    bottom = juce::jmax (bottom, item.position.y + item.height);
                }

                // Compact nodes sit next to their neighbours, whatever else is in the column.
                for (auto i : columns[(size_t) c])
                    if (c == 0)
                        items[i].position.x = x + width - items[i].width;

                if (width > 0.0f)
                    x += width + kColumnGap;
            }

            for (auto& item : items)
            {
                if (item.column >= 0 && bandOf (item.column) == band)
                {
                    item.position.y += bandTop - top;
                    all = all.getUnion ({ item.position.x, item.position.y, item.width, item.height });
                }
            }

            bandTop += bottom - top + kRowGap * 1.5f;
        }

        return all;
    }
}

Positions autoLayout (const std::vector<Box>& boxes, const Wiring& wiring, Point viewport)
{
    std::vector<Item> items;
    std::map<NodeRef, size_t> indexOf;

    for (auto& box : boxes)
    {
        const auto size = box.getBounds();
        indexOf[box.ref] = items.size();
        items.push_back ({ .box = &box, .width = size.getWidth(), .height = size.getHeight() });
    }

    for (auto& wire : wiring.getWires())
    {
        const auto from = indexOf.find (wire.from), to = indexOf.find (wire.to);

        if (from == indexOf.end() || to == indexOf.end())
            continue;

        const auto weight = wire.type == WireType::audio ? 1.0f : 0.02f;
        items[from->second].out.push_back ({ to->second, weight });
        items[to->second].in.push_back ({ from->second, weight });
    }

    const auto isWired = [] (const Item& item) { return ! item.in.empty() || ! item.out.empty(); };
    const auto isPlugin = [] (const Item& item) { return item.box->ref.isPlugin(); };

    // Columns: the longest way from the input. Without any wired plugin they stand in a row between the ends.
    const auto anyWired = std::any_of (items.begin(), items.end(), [&] (const Item& i) { return isPlugin (i) && isWired (i); });
    auto lastColumn = 0;

    for (auto& item : items)
    {
        if (! isPlugin (item))
            item.column = 0;
        else if (! anyWired)
            item.column = ++lastColumn;
        else if (isWired (item))
            item.column = 1;

        const auto hasAudio = [] (const std::vector<Link>& links)
        {
            return std::any_of (links.begin(), links.end(), [] (const Link& l) { return l.weight >= 1.0f; });
        };

        item.weight = hasAudio (item.in) || hasAudio (item.out) ? 1.0f : 0.0001f;
    }

    if (anyWired)
    {
        const auto order = wiring.topologicalOrder();

        for (auto& ref : order)
        {
            if (const auto it = indexOf.find (ref); it != indexOf.end() && ref.isPlugin())
            {
                auto& item = items[it->second];

                for (auto& link : item.in)
                    item.column = juce::jmax (item.column, items[link.other].column + 1);

                lastColumn = juce::jmax (lastColumn, item.column);
            }
        }

        // What isn't fed by another node's audio (synths, MIDI tools) stands right before what it feeds.
        for (auto ref = order.rbegin(); ref != order.rend(); ++ref)
        {
            const auto it = indexOf.find (*ref);

            if (it == indexOf.end() || ! ref->isPlugin())
                continue;

            auto& item = items[it->second];
            const auto fed = std::any_of (item.in.begin(), item.in.end(), [&] (const Link& l)
                                          { return l.weight >= 1.0f || isPlugin (items[l.other]); });
            auto next = std::numeric_limits<int>::max();

            for (auto& link : item.out)
                next = juce::jmin (next, isPlugin (items[link.other]) ? items[link.other].column : lastColumn + 1);

            if (! fed && ! item.out.empty())
                item.column = juce::jmax (item.column, next - 1);
        }
    }

    for (auto& item : items)
        if (item.box->ref == NodeRef::out())
            item.column = lastColumn + 1;

    // Fold only as much as it takes to stay readable.
    const auto numColumns = lastColumn + 2;
    auto best = items;
    Rect bestBounds;
    auto bestZoom = -1.0f;

    for (int bands = 1; bands <= juce::jlimit (1, 5, numColumns / 3); ++bands)
    {
        auto candidate = items;
        const auto bounds = placeColumns (candidate, numColumns, bands);
        const auto zoom = juce::jmin (1.0f, viewport.x * 0.95f / juce::jmax (1.0f, bounds.getWidth()),
                                      viewport.y * 0.84f / juce::jmax (1.0f, bounds.getHeight()));

        if (zoom > bestZoom * 1.12f)
        {
            best = std::move (candidate);
            bestBounds = bounds;
            bestZoom = zoom;
        }

        if (bestZoom >= 0.8f)
            break;
    }

    // Unwired plugins: below, side by side.
    const auto startX = kEndWidth + kColumnGap;
    const auto rowWidth = juce::jmax (bestBounds.getRight(), startX + 3.0f * (kNodeWidth + kRowGap));
    Point next (startX, bestBounds.getBottom() + kRowGap * 1.5f);

    for (auto& item : best)
    {
        if (item.column >= 0)
            continue;

        if (next.x > startX && next.x + item.width > rowWidth)
            next = { startX, next.y + kNodeHeight + kRowGap };

        item.position = next;
        next.x += item.width + kRowGap;
    }

    Positions result;

    for (auto& item : best)
        result[item.box->ref] = { std::round (item.position.x), std::round (item.position.y) };

    return result;
}

Point findFreeSpot (const std::vector<Box>& others, Point size, Point ideal)
{
    constexpr float step = 22.0f, margin = 20.0f;
    constexpr int reach = 36;

    const auto isFree = [&] (Point p)
    {
        const Rect r (p.x - margin, p.y - margin, size.x + 2.0f * margin, size.y + 2.0f * margin);
        return std::none_of (others.begin(), others.end(), [&] (const Box& box) { return box.getBounds().intersects (r); });
    };

    auto best = ideal;
    auto bestDistance = std::numeric_limits<float>::max();
    auto bottom = ideal.y;

    for (int y = -reach; y <= reach; ++y)
    {
        for (int x = -reach; x <= reach; ++x)
        {
            const Point offset ((float) x * step, (float) y * step);
            const auto distance = offset.getDistanceFromOrigin();

            if (distance < bestDistance && isFree (ideal + offset))
            {
                best = ideal + offset;
                bestDistance = distance;
            }
        }
    }

    if (bestDistance < std::numeric_limits<float>::max())
        return best;

    for (auto& box : others)
        bottom = juce::jmax (bottom, box.getBounds().getBottom());

    return { ideal.x, bottom + margin * 2.0f };
}

Rect getContentBounds (const std::vector<Box>& boxes, const std::vector<Route>& routes)
{
    Rect all;

    for (auto& box : boxes)
        all = all.isEmpty() ? box.getBounds() : all.getUnion (box.getBounds());

    for (auto& route : routes)
        if (! route.points.empty())
            all = all.getUnion (Rect::findAreaContainingPoints (route.points.data(), (int) route.points.size()));

    return all;
}

//==============================================================================
void View::zoomAround (Point screenPoint, float newZoom) noexcept
{
    const auto anchor = toCanvas (screenPoint);
    zoom = juce::jlimit (kMinZoom, kMaxZoom, newZoom);
    offset = screenPoint - anchor * zoom;
}

void View::keepVisible (Rect content, Rect area, float margin) noexcept
{
    const auto r = toScreen (content);
    const auto mx = juce::jmin (margin, area.getWidth() * 0.5f, r.getWidth());
    const auto my = juce::jmin (margin, area.getHeight() * 0.5f, r.getHeight());

    offset.x += juce::jmax (0.0f, area.getX() + mx - r.getRight()) - juce::jmax (0.0f, r.getX() - (area.getRight() - mx));
    offset.y += juce::jmax (0.0f, area.getY() + my - r.getBottom()) - juce::jmax (0.0f, r.getY() - (area.getBottom() - my));
}

View View::fit (Rect content, Rect area, float padding)
{
    View view;
    const auto space = area.reduced (juce::jmin (padding, area.getWidth() * 0.2f), juce::jmin (padding, area.getHeight() * 0.2f));

    if (content.isEmpty() || space.isEmpty())
        return view;

    view.zoom = juce::jlimit (kMinZoom, 1.0f, juce::jmin (space.getWidth() / content.getWidth(),
                                                          space.getHeight() / content.getHeight()));
    view.offset = space.getCentre() - content.getCentre() * view.zoom;

    if (content.getWidth() * view.zoom > space.getWidth())
        view.offset.x = space.getX() - content.getX() * view.zoom;

    if (content.getHeight() * view.zoom > space.getHeight())
        view.offset.y = space.getY() - content.getY() * view.zoom;

    return view;
}

} // namespace tr::ui::wiring
