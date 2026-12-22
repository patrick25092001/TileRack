// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "LinkedRacks.h"

#include <algorithm>
#include <cmath>

namespace tr
{

using engine::NodeCaps;
using engine::NodeKind;
using engine::NodeRef;
using engine::Wire;
using engine::WireType;
using engine::Wiring;

namespace
{
    constexpr int kSnapshotVersion = 1;

    constexpr CrossWireState kStates[] { CrossWireState::active, CrossWireState::waiting, CrossWireState::late,
                                         CrossWireState::missing, CrossWireState::loop, CrossWireState::off };

    CrossWireState parseState (const juce::String& text)
    {
        for (auto s : kStates)
            if (text == toString (s))
                return s;

        return CrossWireState::waiting;
    }

    NodeCaps allPorts (NodeRef)     { return { true, true, true, true, true }; }

    /** "asmio": which of audio in, sidechain in, MIDI in, MIDI out, audio out. */
    juce::String toText (NodeCaps c)
    {
        juce::String t;

        if (c.audioIn)      t << 'a';
        if (c.sidechainIn)  t << 's';
        if (c.midiIn)       t << 'm';
        if (c.midiOut)      t << 'M';
        if (c.audioOut)     t << 'A';

        return t;
    }

    NodeCaps capsFrom (const juce::String& t)
    {
        NodeCaps c;
        c.audioIn = t.containsChar ('a');
        c.sidechainIn = t.containsChar ('s');
        c.midiIn = t.containsChar ('m');
        c.midiOut = t.containsChar ('M');
        c.audioOut = t.containsChar ('A');
        return c;
    }

    void setFlag (juce::XmlElement& e, const char* name, bool on)
    {
        if (on)
            e.setAttribute (name, 1);
    }

    void setNumber (juce::XmlElement& e, const char* name, int value)
    {
        if (value != 0)
            e.setAttribute (name, value);
    }

    /** A node as seen from outside: with the rack it belongs to. */
    NodeRef globalRef (link::InstanceId rack, NodeRef n)
    {
        return n.isRemote() ? n : NodeRef::remote (rack, n);
    }
}

const char* toString (CrossWireState s) noexcept
{
    switch (s)
    {
        case CrossWireState::active:   return "active";
        case CrossWireState::waiting:  return "waiting";
        case CrossWireState::late:     return "late";
        case CrossWireState::missing:  return "missing";
        case CrossWireState::loop:     return "loop";
        case CrossWireState::off:      return "off";
    }

    return "waiting";
}

//==============================================================================
const RackNode* RackInfo::findNode (NodeRef ref) const noexcept
{
    const auto it = std::find_if (nodes.begin(), nodes.end(), [ref] (const RackNode& n) { return n.ref == ref; });
    return it != nodes.end() ? &*it : nullptr;
}

int RackInfo::getNumPlugins() const noexcept
{
    return (int) std::count_if (nodes.begin(), nodes.end(), [] (const RackNode& n) { return n.ref.isPlugin(); });
}

juce::String RackInfo::getRestoreCommand() const
{
    return "wiring restore " + juce::String (engine::toString (routing)) + (custom.has_value() ? " " + wiringToText (*custom) : juce::String());
}

juce::String RackInfo::toXml() const
{
    juce::XmlElement xml ("RACK");
    xml.setAttribute ("version", kSnapshotVersion);
    xml.setAttribute ("id", link::toString (id));
    xml.setAttribute ("name", name);
    setFlag (xml, "ownName", ownName);
    xml.setAttribute ("variant", instrument ? "instrument" : "fx");
    xml.setAttribute ("routing", engine::toString (routing));
    xml.setAttribute ("rate", sampleRate);
    xml.setAttribute ("block", maxBlockSize);
    setNumber (xml, "latency", totalLatency);

    if (! colour.isTransparent())
        xml.setAttribute ("colour", colour.toString());

    if (lane >= 0)
        xml.setAttribute ("lane", lane);

    if (! formerIds.empty())
    {
        juce::StringArray former;

        for (auto f : formerIds)
            former.add (link::toString (f));

        xml.setAttribute ("former", former.joinIntoString (" "));
    }

    for (auto& n : nodes)
    {
        auto* e = xml.createNewChildElement ("NODE");
        e->setAttribute ("ref", engine::toString (n.ref));
        e->setAttribute ("ports", toText (n.caps));

        if (n.name.isNotEmpty())
            e->setAttribute ("name", n.name);

        if (n.manufacturer.isNotEmpty())
            e->setAttribute ("maker", n.manufacturer);

        setFlag (*e, "bypassed", n.bypassed);
        setFlag (*e, "missing", n.missing);
        setFlag (*e, "crashed", n.crashed);
        setNumber (*e, "latency", n.latency);
        setNumber (*e, "arrival", n.arrival);
        setNumber (*e, "out", n.outLatency);

        if (n.position.has_value())
        {
            e->setAttribute ("x", (double) n.position->x);
            e->setAttribute ("y", (double) n.position->y);
        }
    }

    xml.addChildElement (wiring.toXml().release());

    if (custom.has_value())
    {
        auto* e = xml.createNewChildElement ("CUSTOM");

        if (*custom == wiring)
            e->setAttribute ("same", 1);
        else
            e->addChildElement (custom->toXml().release());
    }

    for (auto& c : incoming)
    {
        auto* e = xml.createNewChildElement ("INCOMING");
        e->setAttribute ("from", engine::toString (c.wire.from));
        e->setAttribute ("to", engine::toString (c.wire.to));
        e->setAttribute ("type", engine::toString (c.wire.type));
        e->setAttribute ("state", toString (c.state));
        setNumber (*e, "latency", c.latency);
    }

    for (auto& [from, to] : renamed)
    {
        auto* e = xml.createNewChildElement ("RENAMED");
        e->setAttribute ("from", engine::toString (from));
        e->setAttribute ("to", engine::toString (to));
    }

    return xml.toString (juce::XmlElement::TextFormat().singleLine().withoutHeader());
}

std::optional<RackInfo> RackInfo::fromXml (const juce::String& text)
{
    if (text.isEmpty())
        return std::nullopt;

    const auto xml = juce::parseXML (text);

    if (xml == nullptr || ! xml->hasTagName ("RACK"))
        return std::nullopt;

    const auto id = link::parseInstanceId (xml->getStringAttribute ("id"));

    if (! id.has_value())
        return std::nullopt;

    RackInfo r;
    r.id = *id;
    r.name = xml->getStringAttribute ("name");
    r.ownName = xml->getBoolAttribute ("ownName");
    r.instrument = xml->getStringAttribute ("variant") == "instrument";
    r.routing = engine::parseRouting (xml->getStringAttribute ("routing")).value_or (engine::Routing::serial);
    r.sampleRate = xml->getDoubleAttribute ("rate");
    r.maxBlockSize = juce::jmax (0, xml->getIntAttribute ("block"));
    r.totalLatency = xml->getIntAttribute ("latency");
    r.lane = juce::jmax (-1, xml->getIntAttribute ("lane", -1));

    if (xml->hasAttribute ("colour"))
        r.colour = juce::Colour::fromString (xml->getStringAttribute ("colour"));

    for (auto& f : juce::StringArray::fromTokens (xml->getStringAttribute ("former"), " ", {}))
        if (const auto former = link::parseInstanceId (f))
            r.formerIds.push_back (*former);

    for (auto* e : xml->getChildWithTagNameIterator ("NODE"))
    {
        const auto ref = engine::parseNodeRef (e->getStringAttribute ("ref"));

        if (! ref.has_value() || ref->isRemote() || r.hasNode (*ref))
            continue;

        RackNode n;
        n.ref = *ref;
        n.name = e->getStringAttribute ("name");
        n.manufacturer = e->getStringAttribute ("maker");
        n.bypassed = e->getBoolAttribute ("bypassed");
        n.missing = e->getBoolAttribute ("missing");
        n.crashed = e->getBoolAttribute ("crashed");
        n.caps = capsFrom (e->getStringAttribute ("ports"));
        n.latency = e->getIntAttribute ("latency");
        n.arrival = e->getIntAttribute ("arrival");
        n.outLatency = juce::jmax (0, e->getIntAttribute ("out"));

        if (e->hasAttribute ("x") && e->hasAttribute ("y"))
            if (const juce::Point<float> p ((float) e->getDoubleAttribute ("x"), (float) e->getDoubleAttribute ("y")); p.isFinite())
                n.position = p;

        r.nodes.push_back (std::move (n));
    }

    if (const auto* e = xml->getChildByName ("WIRING"))
        r.wiring = Wiring::fromXml (*e);

    if (const auto* e = xml->getChildByName ("CUSTOM"))
    {
        if (e->getBoolAttribute ("same"))
            r.custom = r.wiring;
        else if (const auto* w = e->getChildByName ("WIRING"))
            r.custom = Wiring::fromXml (*w);
    }

    for (auto* e : xml->getChildWithTagNameIterator ("INCOMING"))
    {
        const auto from = engine::parseNodeRef (e->getStringAttribute ("from"));
        const auto to = engine::parseNodeRef (e->getStringAttribute ("to"));
        const auto type = engine::parseWireType (e->getStringAttribute ("type"));

        if (from.has_value() && to.has_value() && type.has_value())
            r.incoming.push_back ({ { *from, *to, *type }, parseState (e->getStringAttribute ("state")), e->getIntAttribute ("latency") });
    }

    for (auto* e : xml->getChildWithTagNameIterator ("RENAMED"))
    {
        const auto from = engine::parseNodeRef (e->getStringAttribute ("from"));
        const auto to = engine::parseNodeRef (e->getStringAttribute ("to"));

        if (from.has_value() && to.has_value())
            r.renamed.emplace_back (*from, *to);
    }

    return r;
}

//==============================================================================
juce::String wiringToText (const Wiring& wiring)
{
    if (wiring.isEmpty())
        return "none";

    juce::StringArray wires;

    for (auto& w : wiring.getWires())
        wires.add (engine::toString (w.from) + ">" + engine::toString (w.to) + ":" + engine::toString (w.type));

    return wires.joinIntoString (" ");
}

std::optional<Wiring> wiringFromText (const juce::String& text, juce::String& error)
{
    Wiring result;
    error = {};

    if (text.trim().equalsIgnoreCase ("none"))
        return result;

    auto tokens = juce::StringArray::fromTokens (text, " \t\r\n,", {});
    tokens.removeEmptyStrings();

    if (tokens.isEmpty())
    {
        error = "expected wires like in>id:1:audio, or none";
        return std::nullopt;
    }

    for (auto& token : tokens)
    {
        auto end = token.fromFirstOccurrenceOf (">", false, false);
        const auto type = engine::parseWireType (end.fromLastOccurrenceOf (":", false, false));

        if (type.has_value())
            end = end.upToLastOccurrenceOf (":", false, false);

        const auto from = engine::parseNodeRef (token.upToFirstOccurrenceOf (">", false, false));
        const auto to = engine::parseNodeRef (end);

        if (! token.containsChar ('>') || ! from.has_value() || ! to.has_value())
        {
            error = "'" + token + "' is not a wire (expected e.g. in>id:1:audio)";
            return std::nullopt;
        }

        const Wire wire { *from, *to, type.value_or (WireType::audio) };
        juce::String whyNot;

        if (! result.contains (wire) && ! result.connect (wire, allPorts, &whyNot))
        {
            error = "'" + token + "': " + whyNot;
            return std::nullopt;
        }
    }

    return result;
}

//==============================================================================
LinkGraph::LinkGraph (const std::vector<RackInfo>& infos)
{
    for (auto& info : infos)
    {
        auto& rack = racks[info.id];
        rack.wiring = info.wiring;

        for (auto& n : info.nodes)
            rack.caps[n.ref] = n.caps;

        for (auto& w : info.wiring.getWires())
            edges[globalRef (info.id, w.from)].push_back (NodeRef::remote (info.id, w.to));
    }
}

bool LinkGraph::reaches (const Edges& edges, NodeRef from, NodeRef to)
{
    std::set<NodeRef> seen { from };
    std::vector<NodeRef> pending { from };

    while (! pending.empty())
    {
        const auto n = pending.back();
        pending.pop_back();

        if (n == to)
            return true;

        if (const auto it = edges.find (n); it != edges.end())
            for (auto next : it->second)
                if (seen.insert (next).second)
                    pending.push_back (next);
    }

    return false;
}

bool LinkGraph::reaches (NodeRef from, NodeRef to) const
{
    return reaches (edges, from, to);
}

bool LinkGraph::hasLoop (const Edges& edges)
{
    std::map<NodeRef, int> incoming;

    for (auto& [from, tos] : edges)
    {
        incoming.try_emplace (from, 0);

        for (auto to : tos)
            ++incoming[to];
    }

    std::vector<NodeRef> ready;

    for (auto& [node, count] : incoming)
        if (count == 0)
            ready.push_back (node);

    size_t placed = 0;

    while (! ready.empty())
    {
        const auto node = ready.back();
        ready.pop_back();
        ++placed;

        if (const auto it = edges.find (node); it != edges.end())
            for (auto to : it->second)
                if (--incoming[to] == 0)
                    ready.push_back (to);
    }

    return placed < incoming.size();
}

bool LinkGraph::canConnect (link::InstanceId rackId, const Wire& wireIn, juce::String& whyNot) const
{
    const auto no = [&whyNot] (const char* reason)
    {
        whyNot = reason;
        return false;
    };

    auto wire = wireIn;

    for (auto* n : { &wire.from, &wire.to })
        if (n->instance == rackId)
            *n = n->withoutInstance();

    const auto rack = racks.find (rackId);

    if (rack == racks.end())
        return no ("That rack is not in the project any more");

    auto sourceCaps = NodeCaps {};

    if (wire.from.isRemote())
    {
        const auto source = racks.find (wire.from.instance);

        if (source == racks.end())
            return no ("That rack is not in the project any more");

        const auto it = source->second.caps.find (wire.from.withoutInstance());

        if (it == source->second.caps.end())
            return no (wire.from.kind == NodeKind::plugin ? "That plugin is not in the other rack any more"
                                                          : "There is no audio output here");

        sourceCaps = it->second;

        if (wire.from.kind == NodeKind::output)
            sourceCaps.audioOut = true;     // what the rack sends to its track is there for other racks only
    }

    const auto capsOf = [&] (NodeRef n)
    {
        if (n.isRemote())
            return sourceCaps;

        const auto it = rack->second.caps.find (n);
        return it != rack->second.caps.end() ? it->second : NodeCaps {};
    };

    if (! rack->second.wiring.canConnect (wire, capsOf, whyNot))
        return false;

    if (reaches (globalRef (rackId, wire.to), globalRef (rackId, wire.from)))
        return no ("That would create a feedback loop through another rack");

    return true;
}

std::set<LinkGraph::Victim> LinkGraph::findVictims() const
{
    std::set<Victim> victims, candidates;

    for (auto& [id, rack] : racks)
        for (auto& w : rack.wiring.getWires())
            if (w.from.isRemote())
                candidates.insert ({ id, w.from });

    // A rack that listens to itself (possible with a wiring from elsewhere) always waits for its own output.
    auto rest = edges;

    const auto silence = [&] (const Victim& v)
    {
        victims.insert (v);
        std::erase_if (rest[v.source], [&v] (NodeRef to) { return to.instance == v.receiver; });
    };

    for (auto& c : candidates)
        if (c.source.instance == c.receiver)
            silence (c);

    while (hasLoop (rest))
    {
        const auto isInLoop = [&] (const Victim& c)
        {
            if (victims.count (c) > 0)
                return false;

            const auto it = rest.find (c.source);

            return it != rest.end()
                && std::any_of (it->second.begin(), it->second.end(), [&] (NodeRef to)
                                { return to.instance == c.receiver && reaches (rest, to, c.source); });
        };

        const auto victim = std::find_if (candidates.rbegin(), candidates.rend(), isInLoop);

        if (victim == candidates.rend())
            break;      // a loop within one rack: that rack doesn't play it

        silence (*victim);
    }

    return victims;
}

} // namespace tr
