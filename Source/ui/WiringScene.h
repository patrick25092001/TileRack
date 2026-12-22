// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// What the wiring editor shows, without drawing it: the racks of the project (RackSession::getLinkedRacks) as lanes, or
// this rack alone, with the place of every node and the course of every wire. Copies only: plugins and racks may go
// away at any time. Message thread, no components.
//
// "Canonical" node names, used where the lane isn't given: nodes of this rack without an instance, those of other racks
// as NodeRef::remote.

#include "WiringLayout.h"

#include "../session/LinkedRacks.h"

#include <set>

namespace tr::ui::wiring
{

/** A lane's rack: its id, but kThisRack for the own one (whose id may change, or not exist without a link). */
using RackKey = link::InstanceId;
constexpr RackKey kThisRack = link::kNoInstance;

/** Something with ports on the canvas: a node of the lane's rack, named as that rack does, or (with an instance) the
    chip in the lane that stands for a node of another rack. */
struct Spot
{
    RackKey rack = kThisRack;
    NodeRef node;

    bool isChip() const noexcept        { return node.isRemote(); }
    bool isPlugin() const noexcept      { return node.isPlugin(); }
    auto operator<=> (const Spot&) const = default;
};

struct SpotPort
{
    Spot spot;
    Port port = Port::audioIn;

    bool operator== (const SpotPort&) const = default;
};

/** A wire as the rack it ends in (its owner) writes it. */
struct RackWire
{
    RackKey rack = kThisRack;
    Wire wire;

    auto operator<=> (const RackWire&) const = default;
};

/** What the editor shows of a node besides its ports. */
struct NodeInfo
{
    NodeRef ref;
    juce::String name, maker;
    bool focused = false, bypassed = false, crashed = false, missing = false;
    int latency = 0;
    int arrival = 0;                        // by how much its input lags the rack's

    bool operator== (const NodeInfo&) const = default;
};

struct Lane
{
    RackKey key = kThisRack;
    RackInfo info;
    juce::Colour colour;                    // see Scene::colourFor
    bool collapsed = false;

    std::vector<NodeInfo> nodes;
    std::vector<Box> boxes;                 // same order, in the lane's own coordinates (those the rack saves)
    std::vector<Box> pills;                 // the same nodes while collapsed
    std::vector<Route> routes;              // the wires inside the lane, and those from chips

    Positions positions;                    // of the rack's own nodes
    bool arrangedByHand = false;            // the user edited here: don't arrange anew because the view is resized

    float top = 0.0f, height = 0.0f;        // on the canvas
    Point origin;                           // where the lane's coordinates start on the canvas

    bool hasSavedPositions() const;
    Rect getBounds (float left, float width) const noexcept     { return { left, top, width, height }; }
};

/** A wire from one lane into another. */
struct CrossWireView
{
    RackWire wire;
    CrossRoute route;
    juce::Colour colour;                    // of the lane it comes from
};

class Scene
{
public:
    //== contents ===============================================================================================
    /** One lane per rack, or only the own one. */
    void setAllTracks (bool shouldShowAll);
    bool showsAllTracks() const noexcept    { return allTracks; }

    /** Takes over what the racks are now. keepPlaces: the change was made in the editor, so nothing is arranged anew.
        Returns false if there is nothing new to see. Racks whose plugins are others than before (or that are gone) are
        added to 'replaced'. */
    bool setRacks (std::vector<RackInfo>, wm::WindowId focused, bool keepPlaces, std::set<RackKey>& replaced);

    /** The size the canvas is shown at, for the automatic arrangement. */
    void setViewport (Point);

    void setCollapsed (RackKey, bool);
    void setAccent (juce::Colour);          // the colours of racks whose track has none are derived from it

    /** Shows the lanes in this order until the racks say the same. */
    void overrideOrder (std::map<RackKey, int> lanes);
    const std::map<RackKey, int>& getOrderOverride() const noexcept     { return wantedOrder; }

    //== places =================================================================================================
    /** Where the nodes are, or an automatic arrangement; then the wires. */
    void place (Lane&);
    void applyPositions (Lane&);
    /** The nodes of a lane have moved: wires, height, everything below. floating: being dragged. */
    void updateLane (Lane&, std::optional<NodeRef> floating = std::nullopt);
    /** Stacks the lanes and routes the wires between them. */
    void updateLanes();

    //== lookup =================================================================================================
    const std::vector<Lane>& getLanes() const noexcept      { return lanes; }
    std::vector<Lane>& getLanes() noexcept                  { return lanes; }
    const std::vector<CrossWireView>& getCrossWires() const noexcept    { return crossWires; }
    /** All racks, also in the view that only shows the own one. */
    const std::vector<RackInfo>& getRacks() const noexcept  { return racks; }

    const Lane* findLane (RackKey) const noexcept;
    Lane* findLane (RackKey) noexcept;
    const RackInfo* findRack (link::InstanceId) const noexcept;     // kThisRack = the own one
    link::InstanceId idOf (RackKey) const noexcept;
    RackKey keyOf (link::InstanceId) const noexcept;
    int indexOf (RackKey) const noexcept;                   // -1 = no such lane

    /** The box on the canvas: in a collapsed lane the pill. */
    std::optional<Box> getBox (Spot) const;
    const NodeInfo* findInfo (Spot) const;

    Spot toSpot (NodeRef canonical) const;
    NodeRef toCanonical (Spot) const;
    RackWire toRackWire (const Wire& canonical) const;
    Wire toCanonical (const RackWire&) const;

    /** What the wire comes from: a node of a lane or a chip. */
    Spot getSource (const RackWire&) const;
    Spot getDestination (const RackWire& w) const           { return { w.rack, w.wire.to }; }
    bool contains (const RackWire&) const;
    /** Wires that come from another rack, whether that is shown as a lane or not. */
    bool isCross (const RackWire& w) const noexcept         { return w.wire.from.isRemote(); }
    std::optional<CrossWire> getCrossState (const RackWire&) const;

    /** The wires at a port or node of the canvas. */
    std::vector<RackWire> wiresAt (SpotPort) const;
    std::vector<RackWire> wiresAt (Spot) const;
    /** Wires that start here and end in a rack that isn't shown. */
    std::vector<RackWire> hiddenWiresFrom (Spot) const;

    /** The wire between two ports on the canvas (see makeWire). */
    std::optional<RackWire> connectPorts (SpotPort, SpotPort, juce::String& whyNot) const;

    /** Everything there is to see. */
    Rect getContentBounds() const;

    int getNumPlugins() const noexcept;
    /** The track's, or one that tells it apart; bright enough for the dark theme. */
    juce::Colour colourFor (const RackInfo&) const;

private:
    std::vector<NodeRef> chipsOf (const RackInfo&) const;
    Lane makeLane (const RackInfo&, wm::WindowId focused) const;
    void placeChips (Lane&) const;
    void placePills (Lane&) const;

    std::vector<RackInfo> racks;
    std::vector<Lane> lanes;
    std::vector<CrossWireView> crossWires;
    std::set<RackKey> collapsedRacks;
    std::map<RackKey, int> wantedOrder;
    Point viewport;
    juce::Colour accent { 0xff33ccff };
    bool allTracks = false;
};

} // namespace tr::ui::wiring
