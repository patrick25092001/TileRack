// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The model behind the wired routing mode: a directed acyclic graph of wires between the rack's input, its host
// sidechain, the hosted plugins and the output. Pure data (no audio, no plugins, message thread): what a node can do
// is asked through a CapsOf function. RackEngine renders it, RackSession stores it, the wiring editor edits it.
// A wire can also start at a node of another rack (TileRack instance) of the project; it belongs to the receiving rack.

#include "../link/LinkTypes.h"
#include "../wm/WmTypes.h"

#include <juce_core/juce_core.h>

#include <functional>
#include <map>
#include <optional>
#include <vector>

namespace tr::engine
{

/** How the engine connects the plugins: the three classic modes, or the user's own wiring. */
enum class Routing { serial, parallel, workspaces, wired };

inline const char* toString (Routing r)
{
    switch (r)
    {
        case Routing::serial:     return "serial";
        case Routing::parallel:   return "parallel";
        case Routing::workspaces: return "workspaces";
        case Routing::wired:      return "wired";
    }
    return "serial";
}

inline std::optional<Routing> parseRouting (const juce::String& s)
{
    const auto t = s.trim().toLowerCase();
    if (t == "serial")     return Routing::serial;
    if (t == "parallel")   return Routing::parallel;
    if (t == "workspaces") return Routing::workspaces;
    if (t == "wired")      return Routing::wired;
    return std::nullopt;
}

//==============================================================================
/** input = the rack's main input and the host's MIDI, sidechain = the host's sidechain bus. */
enum class NodeKind { input, sidechain, plugin, output };

/** A node of this rack or, with an instance, of another one. */
struct NodeRef
{
    NodeKind kind = NodeKind::input;
    wm::WindowId id = wm::kNoWindow;    // only for plugins
    link::InstanceId instance = link::kNoInstance;      // the other rack it belongs to, none = this one

    static constexpr NodeRef in() noexcept                       { return { NodeKind::input, wm::kNoWindow }; }
    static constexpr NodeRef sidechain() noexcept                { return { NodeKind::sidechain, wm::kNoWindow }; }
    static constexpr NodeRef out() noexcept                      { return { NodeKind::output, wm::kNoWindow }; }
    static constexpr NodeRef plugin (wm::WindowId w) noexcept    { return { NodeKind::plugin, w }; }
    static constexpr NodeRef remote (link::InstanceId rack, NodeRef n) noexcept    { return { n.kind, n.id, rack }; }

    /** A plugin of THIS rack: false for the plugins of other racks, whose ids mean nothing here. */
    constexpr bool isPlugin() const noexcept                     { return kind == NodeKind::plugin && ! isRemote(); }
    constexpr bool isRemote() const noexcept                     { return instance != link::kNoInstance; }
    /** The node as its own rack calls it. */
    constexpr NodeRef withoutInstance() const noexcept           { return { kind, id }; }

    auto operator<=> (const NodeRef&) const = default;
};

/** audio: audio out -> main in. sidechain: audio out -> sidechain in. midi: MIDI out -> MIDI in. */
enum class WireType { audio, sidechain, midi };

struct Wire
{
    NodeRef from, to;
    WireType type = WireType::audio;

    auto operator<=> (const Wire&) const = default;
};

/** "in", "sc", "out", "id:N", in another rack "@0123456789abcdef/id:N". */
juce::String toString (NodeRef);
std::optional<NodeRef> parseNodeRef (const juce::String&);

/** "audio", "sidechain", "midi". */
const char* toString (WireType) noexcept;
std::optional<WireType> parseWireType (const juce::String&);

/** The ports a node has. */
struct NodeCaps
{
    bool audioIn = false, audioOut = false, sidechainIn = false, midiIn = false, midiOut = false;

    bool operator== (const NodeCaps&) const = default;
};

//==============================================================================
/** A value type. Several wires into one port are summed (MIDI: merged), an output may feed any number of inputs.
    Everything except fromXml keeps the graph free of duplicates and cycles. */
class Wiring
{
public:
    using CapsOf = std::function<NodeCaps (NodeRef)>;

    /** The order wires were added in: only the order in which signals are summed depends on it. */
    const std::vector<Wire>& getWires() const noexcept   { return wires; }
    bool isEmpty() const noexcept                        { return wires.empty(); }
    bool contains (const Wire&) const noexcept;
    bool contains (NodeRef) const noexcept;              // any wire at that node

    std::vector<Wire> wiresInto (NodeRef) const;
    std::vector<Wire> wiresFrom (NodeRef) const;

    //== editing ================================================================================================
    /** Whether the wire could be added; otherwise whyNot is a short sentence for the user. */
    bool canConnect (const Wire&, const CapsOf&, juce::String& whyNot) const;
    bool connect (const Wire&, const CapsOf&, juce::String* whyNot = nullptr);
    bool disconnect (const Wire&);                       // false if there is no such wire
    bool disconnectNode (NodeRef);                       // false if nothing was connected
    void clear() noexcept                                { wires.clear(); }

    /** Splices a new plugin in after the plugin 'after' (kNoWindow = none): it takes over the audio wires that left
        that plugin; without such wires it goes between everything that fed the output and the output. A plugin without
        an audio input is only added to the output. MIDI comes from 'after' if that produces MIDI, else from the
        input; the sidechain from the host's if hostSidechain. False (no change) if the plugin is already wired. */
    bool insertNode (wm::WindowId id, wm::WindowId after, const CapsOf&, bool hostSidechain);

    /** Removes a plugin and closes the gap: what fed its audio (MIDI) input now feeds what its audio (MIDI) output
        fed. Returns the wires added for that. */
    std::vector<Wire> removeNodeHealing (wm::WindowId id);

    /** Drops invalid, duplicate and (the later ones of) cyclic wires. Returns true if nothing had to be dropped. */
    bool sanitise (const CapsOf&);

    //== analysis ===============================================================================================
    /** Every wired node after all the nodes that feed it (nodes on a cycle, possible after fromXml, are left out). */
    std::vector<NodeRef> topologicalOrder() const;

    /** Samples by which the signal at each wired node's input lags the rack's input: the longest path over the audio
        and sidechain wires, latencyOf being what a node adds (of a node in another rack: by how much its signal lags
        altogether). The value of out() is the total latency. */
    std::map<NodeRef, int> arrivalLatencies (const std::function<int (NodeRef)>& latencyOf) const;

    /** MIDI isn't delayed, unless some of it comes from another rack: then it lags like that rack's audio, which counts
        for the arrival latency of the node it goes to, and all MIDI into that node has to be lined up with it. */
    struct Latencies
    {
        std::map<NodeRef, int> arrival;     // see arrivalLatencies
        std::map<NodeRef, int> midi;        // by how much the MIDI output lags, only of the nodes whose MIDI comes
                                            // (also) from another rack, directly or through other plugins
    };

    Latencies latencies (const std::function<int (NodeRef)>& latencyOf) const;

    //== classic modes ==========================================================================================
    struct ChainItem
    {
        wm::WindowId id = wm::kNoWindow;
        int workspace = 1;
    };

    /** The wiring a classic mode amounts to (Routing::wired: like serial). hostSidechain: the rack has one now, and
        it feeds every plugin with a sidechain input. */
    static Wiring implied (Routing, const std::vector<ChainItem>& chain, const CapsOf&, bool hostSidechain);

    //== state ==================================================================================================
    /** <WIRING><WIRE from="in" to="id:3" type="audio"/>...</WIRING> */
    std::unique_ptr<juce::XmlElement> toXml() const;
    /** Skips what it doesn't understand. The result may contain anything a file can: sanitise() it. */
    static Wiring fromXml (const juce::XmlElement&);

    /** The same wires, in any order. */
    friend bool operator== (const Wiring&, const Wiring&);

private:
    bool reaches (NodeRef from, NodeRef to) const;
    bool add (const Wire&);     // unless it exists

    std::vector<Wire> wires;
};

} // namespace tr::engine
