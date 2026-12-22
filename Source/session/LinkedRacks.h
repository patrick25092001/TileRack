// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// What the TileRack instances (racks) of a project know about each other (docs/SPEC.md 7.5): the
// snapshot every rack publishes, and the graph all of them make up together. Pure data, message thread.

#include "../engine/Wiring.h"

#include <juce_graphics/juce_graphics.h>

#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace tr
{

/** How a wire that comes from another rack is doing. */
enum class CrossWireState
{
    active,
    waiting,        // no signal: the other track is frozen, stopped, still loading or runs at another sample rate
    late,           // the signal comes too late again and again: raise rack:link_latency
    missing,        // the other rack or its plugin isn't there
    loop,           // silenced, because it closes a feedback loop through several racks
    off             // the link is switched off (rack:link)
};

const char* toString (CrossWireState) noexcept;

struct CrossWire
{
    engine::Wire wire;                      // from another rack's node (NodeRef::remote) to one of this rack
    CrossWireState state = CrossWireState::waiting;
    int latency = 0;                        // samples by which the signal lags that rack's input when it gets here
};

struct RackNode
{
    engine::NodeRef ref;                    // as its own rack calls it
    juce::String name, manufacturer;        // plugins only
    bool bypassed = false, missing = false, crashed = false;
    engine::NodeCaps caps;
    int latency = 0;                        // of the plugin itself
    int arrival = 0;                        // by how much the node's input lags the rack's input
    int outLatency = 0;                     // by how much its output does
    std::optional<juce::Point<float>> position;     // in the wiring editor, if the user has placed it
};

/** One rack, this one or another. Everything but isSelf comes from the rack's snapshot. */
struct RackInfo
{
    link::InstanceId id = link::kNoInstance;
    std::vector<link::InstanceId> formerIds;            // it also answers to these, see SessionLink
    int number = 1;                                     // small and stable, for "Rack 3"
    bool isSelf = false;

    juce::String name;                                  // for display, never empty
    bool ownName = false;                               // given by the user (rackname), not the track's
    juce::Colour colour;                                // of the track; transparent = unknown
    bool instrument = false;
    int lane = -1;                                      // place in the "All tracks" view, -1 = none given

    engine::Routing routing = engine::Routing::serial;
    engine::Wiring wiring;                              // what is heard
    std::optional<engine::Wiring> custom;               // the stored wiring, also while another routing mode is heard
    int totalLatency = 0;
    double sampleRate = 0.0;                            // 0 = the host hasn't prepared it
    int maxBlockSize = 0;

    std::vector<RackNode> nodes;                        // in, sc (not in instruments), the plugins in chain order, out
    std::vector<CrossWire> incoming;                    // the wires of 'wiring' that come from other racks
    std::vector<std::pair<engine::NodeRef, engine::NodeRef>> renamed;   // reopened plugins: old and new node

    const RackNode* findNode (engine::NodeRef) const noexcept;
    int getNumPlugins() const noexcept;
    bool hasNode (engine::NodeRef n) const noexcept     { return findNode (n) != nullptr; }

    /** The dispatcher line that brings routing and wiring back to what they are now (for undo). */
    juce::String getRestoreCommand() const;

    juce::String toXml() const;
    /** nullopt if it isn't a snapshot. */
    static std::optional<RackInfo> fromXml (const juce::String&);
};

//==============================================================================
/** "in>id:3:audio @0123456789abcdef/id:2>id:3:sidechain", an empty wiring is "none". */
juce::String wiringToText (const engine::Wiring&);
/** The type may be left out (audio). nullopt and a sentence for the user if it can't be read or has a loop. */
std::optional<engine::Wiring> wiringFromText (const juce::String&, juce::String& error);

//==============================================================================
/** The nodes and wires of all racks as one graph. A snapshot itself: make a new one when a rack has changed. */
class LinkGraph
{
public:
    explicit LinkGraph (const std::vector<RackInfo>&);

    /** Whether this wire could be added to the wiring of 'rack', written as that rack does: to is one of its own nodes,
        from is too or names another rack. Checks the ports on both ends and feedback through any number of racks.
        Otherwise whyNot is a short sentence for the user. */
    bool canConnect (link::InstanceId rack, const engine::Wire&, juce::String& whyNot) const;

    /** Along the wires, both nodes with their rack (NodeRef::remote). */
    bool reaches (engine::NodeRef from, engine::NodeRef to) const;

    /** A node of another rack that 'receiver' must not listen to. */
    struct Victim
    {
        link::InstanceId receiver = link::kNoInstance;
        engine::NodeRef source;

        auto operator<=> (const Victim&) const = default;
    };

    /** Usually empty. If there are loops through several racks after all (edited in two racks at once, loaded like that):
        what has to be silenced to break them, the same whichever rack works it out. Of each loop it is the wire whose
        receiver has the highest id. */
    std::set<Victim> findVictims() const;

private:
    using Edges = std::map<engine::NodeRef, std::vector<engine::NodeRef>>;
    static bool reaches (const Edges&, engine::NodeRef from, engine::NodeRef to);
    static bool hasLoop (const Edges&);

    struct Rack
    {
        engine::Wiring wiring;
        std::map<engine::NodeRef, engine::NodeCaps> caps;
    };

    std::map<link::InstanceId, Rack> racks;
    Edges edges;
};

} // namespace tr
