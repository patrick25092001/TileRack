// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Wiring.h"

#include <algorithm>
#include <set>

namespace tr::engine
{

juce::String toString (NodeRef n)
{
    if (n.isRemote())
        return "@" + link::toString (n.instance) + "/" + toString (n.withoutInstance());

    switch (n.kind)
    {
        case NodeKind::input:     return "in";
        case NodeKind::sidechain: return "sc";
        case NodeKind::output:    return "out";
        case NodeKind::plugin:    break;
    }

    return "id:" + juce::String ((juce::int64) n.id);
}

std::optional<NodeRef> parseNodeRef (const juce::String& s)
{
    const auto t = s.trim().toLowerCase();

    if (t.startsWithChar ('@'))
    {
        const auto rack = link::parseInstanceId (t.substring (1).upToFirstOccurrenceOf ("/", false, false));
        const auto name = t.fromFirstOccurrenceOf ("/", false, false);
        const auto node = name.startsWithChar ('@') ? std::nullopt : parseNodeRef (name);

        return rack.has_value() && node.has_value() ? std::optional (NodeRef::remote (*rack, *node)) : std::nullopt;
    }

    if (t == "in")   return NodeRef::in();
    if (t == "sc")   return NodeRef::sidechain();
    if (t == "out")  return NodeRef::out();

    if (t.startsWith ("id:"))
    {
        const auto digits = t.substring (3);

        if (digits.isNotEmpty() && digits.length() <= 10 && digits.containsOnly ("0123456789"))
            if (const auto id = digits.getLargeIntValue(); id > 0 && id <= (juce::int64) 0xffffffff)
                return NodeRef::plugin ((wm::WindowId) id);
    }

    return std::nullopt;
}

const char* toString (WireType t) noexcept
{
    switch (t)
    {
        case WireType::audio:     return "audio";
        case WireType::sidechain: return "sidechain";
        case WireType::midi:      return "midi";
    }

    return "audio";
}

std::optional<WireType> parseWireType (const juce::String& s)
{
    const auto t = s.trim().toLowerCase();

    if (t == "audio")      return WireType::audio;
    if (t == "sidechain")  return WireType::sidechain;
    if (t == "midi")       return WireType::midi;
    return std::nullopt;
}

//==============================================================================
bool Wiring::contains (const Wire& w) const noexcept
{
    return std::find (wires.begin(), wires.end(), w) != wires.end();
}

bool Wiring::contains (NodeRef n) const noexcept
{
    return std::any_of (wires.begin(), wires.end(), [n] (const Wire& w) { return w.from == n || w.to == n; });
}

std::vector<Wire> Wiring::wiresInto (NodeRef n) const
{
    std::vector<Wire> result;
    std::copy_if (wires.begin(), wires.end(), std::back_inserter (result), [n] (const Wire& w) { return w.to == n; });
    return result;
}

std::vector<Wire> Wiring::wiresFrom (NodeRef n) const
{
    std::vector<Wire> result;
    std::copy_if (wires.begin(), wires.end(), std::back_inserter (result), [n] (const Wire& w) { return w.from == n; });
    return result;
}

bool Wiring::reaches (NodeRef from, NodeRef to) const
{
    std::set<NodeRef> seen { from };
    std::vector<NodeRef> pending { from };

    while (! pending.empty())
    {
        const auto n = pending.back();
        pending.pop_back();

        if (n == to)
            return true;

        for (auto& w : wires)
            if (w.from == n && seen.insert (w.to).second)
                pending.push_back (w.to);
    }

    return false;
}

bool Wiring::add (const Wire& w)
{
    if (contains (w))
        return false;

    wires.push_back (w);
    return true;
}

//==============================================================================
bool Wiring::canConnect (const Wire& w, const CapsOf& capsOf, juce::String& whyNot) const
{
    const auto no = [&whyNot] (const char* reason)
    {
        whyNot = reason;
        return false;
    };

    whyNot = {};

    if (w.to.isRemote())
        return no ("A wire into another rack has to be made in that rack");

    if (w.from.kind == NodeKind::output && ! w.from.isRemote())
        return no ("Nothing can be taken from the output");

    if (w.to.kind == NodeKind::input || w.to.kind == NodeKind::sidechain)
        return no ("Nothing can be sent to an input of the rack");

    if (w.from == w.to)
        return no ("A plugin can't be connected to itself");

    const auto from = capsOf (w.from);
    const auto to = capsOf (w.to);

    if (w.type == WireType::midi)
    {
        if (! from.midiOut)  return no ("There is no MIDI output here");
        if (! to.midiIn)     return no (w.to.kind == NodeKind::output ? "The rack has no MIDI output"
                                                                      : "This plugin doesn't take MIDI");
    }
    else
    {
        if (! from.audioOut) return no ("There is no audio output here");

        if (w.type == WireType::audio && ! to.audioIn)
            return no ("This plugin has no audio input");

        if (w.type == WireType::sidechain && ! to.sidechainIn)
            return no (w.to.kind == NodeKind::output ? "The output has no sidechain input"
                                                     : "This plugin has no sidechain input");
    }

    if (contains (w))
        return no ("Already connected");

    if (reaches (w.to, w.from))
        return no ("That would create a feedback loop");

    return true;
}

bool Wiring::connect (const Wire& w, const CapsOf& capsOf, juce::String* whyNot)
{
    juce::String reason;
    const auto ok = canConnect (w, capsOf, reason);

    if (ok)
        wires.push_back (w);

    if (whyNot != nullptr)
        *whyNot = reason;

    return ok;
}

bool Wiring::disconnect (const Wire& w)
{
    return std::erase (wires, w) > 0;
}

bool Wiring::disconnectNode (NodeRef n)
{
    return std::erase_if (wires, [n] (const Wire& w) { return w.from == n || w.to == n; }) > 0;
}

bool Wiring::insertNode (wm::WindowId id, wm::WindowId after, const CapsOf& capsOf, bool hostSidechain)
{
    const auto node = NodeRef::plugin (id);
    const auto previous = NodeRef::plugin (after);

    if (id == wm::kNoWindow || id == after || contains (node))
        return false;

    const auto caps = capsOf (node);

    if (caps.audioIn && caps.audioOut)
    {
        // The rerouted wires keep their place in the list, i.e. their place in the sum at the destination.
        std::vector<Wire> added;

        if (after != wm::kNoWindow)
        {
            for (auto& w : wires)
            {
                if (w.from == previous && w.type == WireType::audio)
                {
                    w.from = node;
                    added = { { previous, node, WireType::audio } };
                }
            }
        }

        if (added.empty())
        {
            for (auto& w : wires)
                if (w.to == NodeRef::out() && w.type == WireType::audio)
                    w.to = node;

            added = { { node, NodeRef::out(), WireType::audio } };
        }

        for (auto& w : added)
            add (w);
    }
    else if (caps.audioOut)
    {
        add ({ node, NodeRef::out(), WireType::audio });
    }

    if (caps.midiIn)
    {
        const auto fromPrevious = after != wm::kNoWindow && capsOf (previous).midiOut;
        const auto source = fromPrevious ? previous : NodeRef::in();

        if (capsOf (source).midiOut)
            add ({ source, node, WireType::midi });
    }

    if (caps.sidechainIn && hostSidechain && capsOf (NodeRef::sidechain()).audioOut)
        add ({ NodeRef::sidechain(), node, WireType::sidechain });

    return true;
}

std::vector<Wire> Wiring::removeNodeHealing (wm::WindowId id)
{
    const auto node = NodeRef::plugin (id);
    const auto sources = wiresInto (node);
    const auto destinations = wiresFrom (node);
    std::vector<Wire> bridges;

    disconnectNode (node);

    for (auto& s : sources)
    {
        if (s.type == WireType::sidechain)
            continue;   // it was only listened to

        for (auto& d : destinations)
        {
            if ((s.type == WireType::midi) != (d.type == WireType::midi))
                continue;

            // There was a path from s to d already, so this can't close a loop.
            if (const Wire bridge { s.from, d.to, d.type }; add (bridge))
                bridges.push_back (bridge);
        }
    }

    return bridges;
}

bool Wiring::sanitise (const CapsOf& capsOf)
{
    const auto old = std::exchange (wires, {});
    juce::String ignored;

    for (auto& w : old)
        if (canConnect (w, capsOf, ignored))
            wires.push_back (w);

    return wires.size() == old.size();
}

//==============================================================================
std::vector<NodeRef> Wiring::topologicalOrder() const
{
    std::map<NodeRef, int> incoming;    // wires from nodes that aren't placed yet

    for (auto& w : wires)
    {
        incoming.try_emplace (w.from, 0);
        ++incoming[w.to];
    }

    std::set<NodeRef> ready;
    std::vector<NodeRef> order;
    order.reserve (incoming.size());

    for (auto& [node, count] : incoming)
        if (count == 0)
            ready.insert (node);

    while (! ready.empty())
    {
        const auto node = *ready.begin();
        ready.erase (ready.begin());
        order.push_back (node);

        for (auto& w : wires)
            if (w.from == node && --incoming[w.to] == 0)
                ready.insert (w.to);
    }

    return order;
}

std::map<NodeRef, int> Wiring::arrivalLatencies (const std::function<int (NodeRef)>& latencyOf) const
{
    return latencies (latencyOf).arrival;
}

Wiring::Latencies Wiring::latencies (const std::function<int (NodeRef)>& latencyOf) const
{
    Latencies result;
    auto& [arrival, midi] = result;

    for (auto node : topologicalOrder())
    {
        const auto own = arrival[node];     // 0 without audio wires
        const auto leaves = own + (node.isPlugin() || node.isRemote() ? latencyOf (node) : 0);

        if (node.isRemote())
            midi[node] = leaves;
        else if (const auto it = midi.find (node); it != midi.end())
            it->second = own;               // everything that could still raise it has been visited

        for (auto& w : wires)
        {
            if (w.from != node)
                continue;

            auto lag = leaves;

            if (w.type == WireType::midi)
            {
                const auto it = midi.find (node);

                if (it == midi.end())
                    continue;

                lag = it->second;
                midi.try_emplace (w.to, 0);
            }

            auto& there = arrival[w.to];
            there = juce::jmax (there, lag);
        }
    }

    return result;
}

//==============================================================================
Wiring Wiring::implied (Routing routing, const std::vector<ChainItem>& chain, const CapsOf& capsOf, bool hostSidechain)
{
    std::vector<std::vector<wm::WindowId>> branches;

    if (routing == Routing::parallel)
    {
        for (auto& item : chain)
            branches.push_back ({ item.id });
    }
    else if (routing == Routing::workspaces)
    {
        std::map<int, std::vector<wm::WindowId>> groups;

        for (auto& item : chain)
            groups[item.workspace].push_back (item.id);

        for (auto& [workspace, ids] : groups)
            branches.push_back (std::move (ids));
    }
    else
    {
        for (auto& item : chain)
        {
            if (branches.empty())
                branches.emplace_back();

            branches.front().push_back (item.id);
        }
    }

    if (branches.empty())
        branches.emplace_back();

    Wiring result;
    const auto rackHasInput = capsOf (NodeRef::in()).audioOut;
    const auto sidechain = hostSidechain && capsOf (NodeRef::sidechain()).audioOut;

    for (auto& branch : branches)
    {
        auto audio = rackHasInput ? std::optional (NodeRef::in()) : std::nullopt;
        auto midi = NodeRef::in();

        for (auto id : branch)
        {
            const auto node = NodeRef::plugin (id);
            const auto caps = capsOf (node);

            if (caps.audioOut)
            {
                if (caps.audioIn && audio.has_value())
                    result.add ({ *audio, node, WireType::audio });

                audio = node;   // an instrument replaces what came before it
            }

            if (caps.midiIn)
                result.add ({ midi, node, WireType::midi });

            if (caps.midiOut)
                midi = node;

            if (caps.sidechainIn && sidechain)
                result.add ({ NodeRef::sidechain(), node, WireType::sidechain });
        }

        if (audio.has_value())
            result.add ({ *audio, NodeRef::out(), WireType::audio });
    }

    return result;
}

//==============================================================================
std::unique_ptr<juce::XmlElement> Wiring::toXml() const
{
    auto xml = std::make_unique<juce::XmlElement> ("WIRING");

    for (auto& w : wires)
    {
        auto* e = xml->createNewChildElement ("WIRE");
        e->setAttribute ("from", toString (w.from));
        e->setAttribute ("to", toString (w.to));
        e->setAttribute ("type", toString (w.type));
    }

    return xml;
}

Wiring Wiring::fromXml (const juce::XmlElement& xml)
{
    Wiring result;

    for (auto* e : xml.getChildWithTagNameIterator ("WIRE"))
    {
        const auto from = parseNodeRef (e->getStringAttribute ("from"));
        const auto to = parseNodeRef (e->getStringAttribute ("to"));
        const auto type = parseWireType (e->getStringAttribute ("type"));

        if (from.has_value() && to.has_value() && type.has_value())
            result.add ({ *from, *to, *type });
    }

    return result;
}

bool operator== (const Wiring& a, const Wiring& b)
{
    if (a.wires.size() != b.wires.size())
        return false;

    auto x = a.wires, y = b.wires;
    std::sort (x.begin(), x.end());
    std::sort (y.begin(), y.end());
    return x == y;
}

} // namespace tr::engine
