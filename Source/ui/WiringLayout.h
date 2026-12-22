// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Geometry of the wiring editor (WiringPanel.cpp): where a node's ports are, how the wires run, which node goes where
// and the zoomable view. Pure functions in canvas units (1 unit = 1 logical px at 100 %), no components, unit-tested.

#include "../engine/Wiring.h"

#include <juce_graphics/juce_graphics.h>

namespace tr::ui::wiring
{

using engine::NodeCaps;
using engine::NodeKind;
using engine::NodeRef;
using engine::Wire;
using engine::WireType;
using engine::Wiring;

using Point = juce::Point<float>;
using Rect = juce::Rectangle<float>;
using Positions = std::map<NodeRef, Point>;

//== ports ======================================================================================================
enum class Port { audioIn, sidechainIn, midiIn, audioOut, midiOut };

constexpr bool isOutput (Port p) noexcept       { return p == Port::audioOut || p == Port::midiOut; }
constexpr Port sourcePort (WireType t) noexcept { return t == WireType::midi ? Port::midiOut : Port::audioOut; }

constexpr Port destinationPort (WireType t) noexcept
{
    return t == WireType::midi ? Port::midiIn : (t == WireType::sidechain ? Port::sidechainIn : Port::audioIn);
}

/** "audio input", "MIDI output" ... */
juce::String describe (Port);

struct PortRef
{
    NodeRef node;
    Port port = Port::audioIn;

    bool operator== (const PortRef&) const = default;
};

/** The wire between two ports, whichever end was grabbed first; nullopt (and why) if the ports don't go together. Says
    nothing about whether the wiring allows it (Wiring::canConnect). */
std::optional<Wire> makeWire (PortRef a, PortRef b, juce::String& whyNot);

//== nodes ======================================================================================================
constexpr float kNodeWidth = 190.0f, kNodeHeight = 88.0f;
constexpr float kEndWidth = 96.0f;          // IN, SIDECHAIN, OUT
constexpr float kColumnGap = 76.0f, kRowGap = 44.0f;

/** A node on the canvas. */
struct Box
{
    NodeRef ref;
    NodeCaps caps;
    Point position;                         // top left
    Point size = {};                        // zero: what is usual for this node

    Rect getBounds() const noexcept;
    bool has (Port) const noexcept;
    std::vector<Port> getPorts() const;
    /** On the left edge (inputs) or the right edge (outputs). Audio ports are equally far down in every node, so that a
        chain of nodes side by side gets straight wires. Low boxes (ends, chips, pills) spread them over their height. */
    Point getPortPosition (Port) const noexcept;
};

const Box* findBox (const std::vector<Box>&, NodeRef) noexcept;

//== wires ======================================================================================================
/** The course of a wire. */
struct Route
{
    Wire wire;
    juce::Path path;
    std::vector<Point> points;              // the path as a polyline

    float distanceTo (Point) const noexcept;
    Point getMidpoint() const noexcept;
};

/** Curves from port to port. A wire that would run behind other nodes, or back to the left, takes a lane above or below
    them; wires from the same port share a lane. Wires to nodes that aren't there are left out. The other wires don't
    make way for the node 'floating' (it is being dragged). */
std::vector<Route> routeWires (const std::vector<Box>&, const std::vector<Wire>&, std::optional<NodeRef> floating = std::nullopt);

//== wires between racks ========================================================================================
// In the "All tracks" view every rack is a lane, a horizontal stripe of the canvas, and the lanes are stacked with gaps
// between them. Wires from lane to lane run in those gaps, and across a lane where the fewest nodes are in the way.
constexpr float kLanePadding = 26.0f;           // above and below a lane's nodes
constexpr float kLaneHeight = kNodeHeight + 2.0f * kLanePadding;    // at least
constexpr float kCollapsedLaneHeight = 54.0f;
constexpr float kPillHeight = 28.0f;            // a node of a collapsed lane

struct CrossSpec
{
    struct End
    {
        int lane = 0;
        Point port;
        bool vertical = false;              // the wire arrives from above or below (at a pill), else like at a port
    };

    End from, to;                           // never in the same lane
    int source = 0;                         // wires with the same one share their way
};

/** How high the gap above each lane has to be for the wires that run in it (the last one: below the last lane). */
std::vector<float> getLaneGaps (int numLanes, const std::vector<CrossSpec>&);

struct CrossRoute
{
    juce::Path path;
    std::vector<Point> points;
    Point middle;                           // on the wire, where it has room for a label

    float distanceTo (Point) const noexcept;
    Rect getBounds() const;
};

/** One route per spec. lanes: from top to bottom, nodes: what is in the way in each of them. */
std::vector<CrossRoute> routeBetweenLanes (const std::vector<juce::Range<float>>& lanes, const std::vector<std::vector<Rect>>& nodes,
                                           const std::vector<CrossSpec>&);

/** The wire while it is being dragged; both ends are free. */
juce::Path looseWire (Point outputEnd, Point inputEnd);

//== layout =====================================================================================================
/** Places every node: columns by the depth from the input to the output, rows ordered so that wires cross little,
    unwired plugins in a row of their own at the bottom. A graph much wider than 'viewport' (the size it will be shown
    at) is folded into several bands, like lines of text. Nodes never overlap. */
Positions autoLayout (const std::vector<Box>&, const Wiring&, Point viewport);

/** The free place nearest to 'ideal' (top left) for a node of this size. */
Point findFreeSpot (const std::vector<Box>& others, Point size, Point ideal);

/** Everything there is to see: nodes and wires. */
Rect getContentBounds (const std::vector<Box>&, const std::vector<Route>&);

//== view =======================================================================================================
constexpr float kMinZoom = 0.4f, kMaxZoom = 1.6f;

struct View
{
    float zoom = 1.0f;
    Point offset;                           // where the canvas origin is on screen

    Point toScreen (Point p) const noexcept     { return p * zoom + offset; }
    Point toCanvas (Point p) const noexcept     { return (p - offset) / zoom; }
    Rect toScreen (Rect r) const noexcept       { return { toScreen (r.getPosition()), toScreen (r.getBottomRight()) }; }
    juce::AffineTransform getTransform() const  { return juce::AffineTransform::scale (zoom).translated (offset); }

    /** Zooms while the point under the cursor stays where it is. */
    void zoomAround (Point screenPoint, float newZoom) noexcept;
    /** Moves the content back until at least 'margin' px of it are inside the area. */
    void keepVisible (Rect content, Rect area, float margin) noexcept;

    /** The content centred in the area, as large as it gets up to 100 %. What doesn't fit at the smallest zoom is cut
        off on the right and at the bottom. */
    static View fit (Rect content, Rect area, float padding);
};

} // namespace tr::ui::wiring
