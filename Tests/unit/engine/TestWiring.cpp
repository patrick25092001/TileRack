// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "engine/Wiring.h"

// The wiring model on its own: ports are faked by a table of NodeCaps.

using namespace tr::engine;
using tr::wm::WindowId;

namespace
{
    constexpr NodeCaps effect      { true, true, false, true, false };
    constexpr NodeCaps ducker      { true, true, true, true, false };
    constexpr NodeCaps synth       { false, true, false, true, false };
    constexpr NodeCaps arpeggiator { false, false, false, true, true };     // no audio ports
    constexpr NodeCaps deaf        { true, true, false, false, false };     // an effect without MIDI

    struct Table
    {
        std::map<WindowId, NodeCaps> plugins;
        bool rackInput = true;

        Wiring::CapsOf caps() const
        {
            return [*this] (NodeRef n) -> NodeCaps
            {
                switch (n.kind)
                {
                    case NodeKind::input:     return { false, rackInput, false, false, true };
                    case NodeKind::sidechain: return { false, rackInput, false, false, false };
                    case NodeKind::output:    return { true, false, false, false, false };
                    case NodeKind::plugin:    break;
                }

                const auto it = plugins.find (n.id);
                return it != plugins.end() ? it->second : NodeCaps {};
            };
        }
    };

    NodeRef id (WindowId w)                       { return NodeRef::plugin (w); }
    Wire audio (NodeRef from, NodeRef to)         { return { from, to, WireType::audio }; }
    Wire side (NodeRef from, NodeRef to)          { return { from, to, WireType::sidechain }; }
    Wire midi (NodeRef from, NodeRef to)          { return { from, to, WireType::midi }; }

    const auto kIn = NodeRef::in();
    const auto kSc = NodeRef::sidechain();
    const auto kOut = NodeRef::out();

    Wiring make (const std::vector<Wire>& wires, const Table& t)
    {
        Wiring w;

        for (auto& wire : wires)
            CHECK (w.connect (wire, t.caps()));

        return w;
    }

    juce::String describe (const Wiring& wiring)
    {
        juce::StringArray lines;

        for (auto& w : wiring.getWires())
            lines.add (toString (w.from) + ">" + toString (w.to) + ":" + toString (w.type));

        return lines.joinIntoString (" ");
    }
}

#define CHECK_WIRING(actual, expected) CHECK_MSG ((actual) == (expected), describe (actual) + "  expected  " + describe (expected))

//==============================================================================
TEST_CASE ("engine/wiring/names of nodes, wire types and routings")
{
    for (auto n : { kIn, kSc, kOut, id (1), id (4294967295u) })
        CHECK (parseNodeRef (toString (n)) == n);

    CHECK_EQ (toString (id (12)), juce::String ("id:12"));
    CHECK (parseNodeRef (" IN ") == kIn);

    for (auto* bad : { "", "id:", "id:0", "id:-3", "id:1x", "id:4294967296", "id:99999999999999999999", "input", "3" })
        CHECK_MSG (! parseNodeRef (bad).has_value(), bad);

    for (auto t : { WireType::audio, WireType::sidechain, WireType::midi })
        CHECK (parseWireType (toString (t)) == t);

    CHECK (! parseWireType ("cv").has_value());
    CHECK (parseRouting (" Wired ") == Routing::wired);
    CHECK_EQ (juce::String (toString (Routing::wired)), juce::String ("wired"));
}

TEST_CASE ("engine/wiring/connect rules")
{
    const Table t { { { 1, effect }, { 2, ducker }, { 3, synth }, { 4, arpeggiator }, { 5, deaf } } };
    Wiring w;
    juce::String why;

    CHECK (w.connect (audio (kIn, id (1)), t.caps(), &why));
    CHECK (why.isEmpty());
    CHECK (w.connect (audio (id (1), id (2)), t.caps()));
    CHECK (w.connect (side (id (1), id (2)), t.caps()));       // the same source into both inputs
    CHECK (w.connect (side (kSc, id (2)), t.caps()));           // summed with the wire above
    CHECK (w.connect (audio (id (2), kOut), t.caps()));
    CHECK (w.connect (audio (id (1), kOut), t.caps()));         // fan-out
    CHECK (w.connect (midi (kIn, id (4)), t.caps()));
    CHECK (w.connect (midi (id (4), id (3)), t.caps()));
    const auto before = w;

    const Wire illegal[] = {
        audio (kIn, id (1)),             // duplicate
        audio (id (1), kIn), audio (id (1), kSc), audio (kOut, id (1)),
        audio (id (1), id (1)),         // itself
        audio (kIn, id (3)),             // a synth has no audio input
        audio (id (4), kOut),            // no audio output
        side (id (3), id (1)),          // no sidechain input
        side (kIn, kOut),
        midi (id (1), id (3)),          // no MIDI output
        midi (id (4), id (5)),          // no MIDI input
        midi (id (4), kOut), midi (kSc, id (1)),
        audio (kIn, id (77)),            // no such plugin (no ports)
    };

    for (auto& wire : illegal)
    {
        CHECK_MSG (! w.canConnect (wire, t.caps(), why), toString (wire.from) + ">" + toString (wire.to));
        CHECK (why.isNotEmpty());
        CHECK (! w.connect (wire, t.caps()));
    }

    CHECK (w == before);
    CHECK_EQ (w.wiresInto (id (2)).size(), (size_t) 3);
    CHECK_EQ (w.wiresFrom (id (1)).size(), (size_t) 3);

    CHECK (w.disconnect (side (kSc, id (2))));
    CHECK (! w.disconnect (side (kSc, id (2))));
    CHECK (w.disconnectNode (id (1)));
    CHECK (! w.disconnectNode (id (1)));
    CHECK (! w.contains (id (1)));
    CHECK_EQ (w.getWires().size(), (size_t) 3);
}

TEST_CASE ("engine/wiring/loops are rejected, whatever the wires carry")
{
    const NodeCaps all { true, true, true, true, true };
    const Table t { { { 1, all }, { 2, all }, { 3, all } } };
    auto w = make ({ audio (id (1), id (2)), midi (id (2), id (3)) }, t);
    juce::String why;

    for (auto type : { WireType::audio, WireType::sidechain, WireType::midi })
    {
        CHECK (! w.canConnect ({ id (3), id (1), type }, t.caps(), why));
        CHECK_EQ (why, juce::String ("That would create a feedback loop"));
        CHECK (! w.canConnect ({ id (2), id (1), type }, t.caps(), why));
        CHECK (w.canConnect ({ id (1), id (3), type }, t.caps(), why));
    }
}

TEST_CASE ("engine/wiring/topological order and arrival latencies")
{
    const NodeCaps all { true, true, true, true, true };
    const Table t { { { 1, all }, { 2, all }, { 3, all }, { 4, all }, { 5, all } } };

    // 4 -> 1 by sidechain, 3 -> 4 by MIDI: ids don't tell the order
    const auto w = make ({ audio (id (1), kOut), side (id (4), id (1)), midi (id (3), id (4)), audio (kIn, id (1)),
                           audio (kIn, id (4)), audio (kIn, id (3)), audio (id (3), id (5)) }, t);
    const auto order = w.topologicalOrder();
    CHECK_EQ (order.size(), (size_t) 6);

    const auto position = [&order] (NodeRef n) { return std::find (order.begin(), order.end(), n) - order.begin(); };

    for (auto& wire : w.getWires())
        CHECK_LT (position (wire.from), position (wire.to));

    const auto arrival = w.arrivalLatencies ([] (NodeRef n) { return (int) n.id * 10; });
    CHECK_EQ (arrival.at (id (4)), 0);      // MIDI doesn't count
    CHECK_EQ (arrival.at (id (1)), 40);     // the sidechain does
    CHECK_EQ (arrival.at (kOut), 50);
    CHECK_EQ (arrival.at (id (5)), 30);     // a dead end is not part of the total
}

//==============================================================================
TEST_CASE ("engine/wiring/implied serial")
{
    const Table t { { { 1, effect }, { 2, arpeggiator }, { 3, synth }, { 4, ducker }, { 5, effect } } };
    using Chain = std::vector<Wiring::ChainItem>;

    CHECK_WIRING (Wiring::implied (Routing::serial, {}, t.caps(), true), make ({ audio (kIn, kOut) }, t));

    CHECK_WIRING (Wiring::implied (Routing::serial, Chain { { 1 }, { 5 } }, t.caps(), false),
                  make ({ audio (kIn, id (1)), audio (id (1), id (5)), audio (id (5), kOut),
                          midi (kIn, id (1)), midi (kIn, id (5)) }, t));

    // The synth replaces what came before it; the MIDI tool is skipped by the audio and feeds the MIDI after it.
    CHECK_WIRING (Wiring::implied (Routing::serial, Chain { { 1 }, { 2 }, { 3 }, { 4 } }, t.caps(), true),
                  make ({ audio (kIn, id (1)), audio (id (3), id (4)), audio (id (4), kOut), side (kSc, id (4)),
                          midi (kIn, id (1)), midi (kIn, id (2)), midi (id (2), id (3)), midi (id (2), id (4)) }, t));

    // without a main input (instrument variant) nothing comes from "in" but MIDI
    auto instrumentRack = t;
    instrumentRack.rackInput = false;
    CHECK (Wiring::implied (Routing::serial, {}, instrumentRack.caps(), true).isEmpty());
    CHECK_WIRING (Wiring::implied (Routing::serial, Chain { { 5 }, { 1 } }, instrumentRack.caps(), true),
                  make ({ audio (id (5), id (1)), audio (id (1), kOut), midi (kIn, id (5)), midi (kIn, id (1)) }, t));
}

TEST_CASE ("engine/wiring/implied parallel and workspaces")
{
    const Table t { { { 1, effect }, { 2, ducker }, { 3, synth }, { 4, deaf }, { 5, arpeggiator } } };
    using Chain = std::vector<Wiring::ChainItem>;

    CHECK_WIRING (Wiring::implied (Routing::parallel, Chain { { 1 }, { 2 }, { 3 } }, t.caps(), true),
                  make ({ audio (kIn, id (1)), audio (id (1), kOut), audio (kIn, id (2)), audio (id (2), kOut), audio (id (3), kOut),
                          midi (kIn, id (1)), midi (kIn, id (2)), midi (kIn, id (3)), side (kSc, id (2)) }, t));

    CHECK_WIRING (Wiring::implied (Routing::workspaces, Chain { { 5, 3 }, { 1, 1 }, { 3, 3 }, { 4, 1 } }, t.caps(), false),
                  make ({ audio (kIn, id (1)), audio (id (1), id (4)), audio (id (4), kOut), midi (kIn, id (1)),
                          midi (kIn, id (5)), midi (id (5), id (3)), audio (id (3), kOut) }, t));

    // branches are summed in the order of the chain (parallel) or of the workspaces, as the classic modes do
    const auto w = Wiring::implied (Routing::workspaces, Chain { { 1, 2 }, { 4, 1 } }, t.caps(), false);
    const auto sum = w.wiresInto (kOut);
    REQUIRE (sum.size() == 2);
    CHECK (sum[0].from == id (4));
    CHECK (sum[1].from == id (1));

    CHECK_WIRING (Wiring::implied (Routing::parallel, {}, t.caps(), false), make ({ audio (kIn, kOut) }, t));
}

//==============================================================================
TEST_CASE ("engine/wiring/insertNode")
{
    const Table t { { { 1, effect }, { 2, effect }, { 3, synth }, { 4, arpeggiator }, { 5, ducker }, { 6, deaf }, { 7, ducker } } };
    const auto serial = make ({ audio (kIn, id (1)), audio (id (1), id (2)), audio (id (2), kOut) }, t);

    // after a plugin: takes over its audio wires, not the ones to a sidechain
    auto w = make ({ audio (kIn, id (1)), side (id (1), id (5)), audio (id (1), id (2)), audio (id (1), kOut), audio (id (2), kOut) }, t);
    CHECK (w.insertNode (6, 1, t.caps(), true));
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), side (id (1), id (5)), audio (id (1), id (6)), audio (id (6), id (2)),
                             audio (id (6), kOut), audio (id (2), kOut) }, t));

    // no predecessor: in front of the output, behind everything that fed it
    w = make ({ audio (kIn, id (1)), audio (id (1), kOut), audio (id (3), kOut) }, t);
    CHECK (w.insertNode (6, tr::wm::kNoWindow, t.caps(), true));
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), audio (id (1), id (6)), audio (id (3), id (6)), audio (id (6), kOut) }, t));

    // a predecessor without audio wires counts as none
    w = serial;
    CHECK (w.insertNode (6, 5, t.caps(), false));
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), audio (id (1), id (2)), audio (id (2), id (6)), audio (id (6), kOut) }, t));

    // an instrument is only added
    w = serial;
    CHECK (w.insertNode (3, 1, t.caps(), false));
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), audio (id (1), id (2)), audio (id (2), kOut), audio (id (3), kOut), midi (kIn, id (3)) }, t));

    // MIDI from a predecessor that produces it; a MIDI tool leaves the audio alone
    w = serial;
    CHECK (w.insertNode (4, 2, t.caps(), false));
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), audio (id (1), id (2)), audio (id (2), kOut), midi (kIn, id (4)) }, t));
    CHECK (w.insertNode (3, 4, t.caps(), false));
    CHECK (w.contains (midi (id (4), id (3))));
    CHECK (! w.contains (midi (kIn, id (3))));

    // the host's sidechain
    w = serial;
    CHECK (w.insertNode (5, 2, t.caps(), true));
    CHECK (w.contains (side (kSc, id (5))));
    CHECK (w.insertNode (7, 5, t.caps(), false));
    CHECK (w.wiresInto (id (7)).size() == 2);   // audio and MIDI only

    // already wired
    const auto before = w;
    CHECK (! w.insertNode (5, 1, t.caps(), true));
    CHECK (w == before);

    // nothing fed the output: the plugin does now
    w.clear();
    CHECK (w.insertNode (6, tr::wm::kNoWindow, t.caps(), true));
    CHECK_WIRING (w, make ({ audio (id (6), kOut) }, t));
}

TEST_CASE ("engine/wiring/removeNodeHealing")
{
    const Table t { { { 1, effect }, { 2, effect }, { 3, synth }, { 4, arpeggiator }, { 5, ducker }, { 6, ducker } } };

    // two sources, two destinations (one of them a sidechain); what it only listened to is not bridged
    auto w = make ({ audio (kIn, id (5)), audio (id (1), id (5)), side (kSc, id (5)), audio (id (5), kOut), side (id (5), id (6)),
                     audio (kIn, id (1)) }, t);
    auto bridges = w.removeNodeHealing (5);
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), audio (kIn, kOut), side (kIn, id (6)), audio (id (1), kOut), side (id (1), id (6)) }, t));
    CHECK_EQ (bridges.size(), (size_t) 4);

    for (auto& b : bridges)
        CHECK (w.contains (b));

    // a wire that exists isn't added (or reported) again
    w = make ({ audio (kIn, id (1)), audio (id (1), kOut), audio (kIn, kOut) }, t);
    CHECK (w.removeNodeHealing (1).empty());
    CHECK_WIRING (w, make ({ audio (kIn, kOut) }, t));

    // MIDI has its own bridges
    w = make ({ midi (kIn, id (4)), midi (id (4), id (3)), audio (id (3), id (2)), audio (id (2), kOut) }, t);
    bridges = w.removeNodeHealing (4);
    CHECK (bridges == std::vector<Wire> ({ midi (kIn, id (3)) }));

    // an instrument has nothing to bridge
    CHECK (w.removeNodeHealing (3).empty());
    CHECK_WIRING (w, make ({ audio (id (2), kOut) }, t));
    CHECK (w.removeNodeHealing (99).empty());
}

//==============================================================================
TEST_CASE ("engine/wiring/XML round trip")
{
    const Table t { { { 1, ducker }, { 40, arpeggiator } } };
    const auto w = make ({ audio (kIn, id (1)), side (kSc, id (1)), midi (kIn, id (40)), midi (id (40), id (1)), audio (id (1), kOut) }, t);

    const auto xml = w.toXml();
    CHECK (xml->hasTagName ("WIRING"));
    const auto parsed = juce::parseXML (xml->toString());
    REQUIRE (parsed != nullptr);
    const auto back = Wiring::fromXml (*parsed);
    CHECK (back.getWires() == w.getWires());        // the order too

    CHECK (Wiring::fromXml (*Wiring().toXml()).isEmpty());

    // equality ignores the order
    auto reordered = w;
    reordered.disconnect (audio (kIn, id (1)));
    CHECK (! (reordered == w));
    reordered.connect (audio (kIn, id (1)), t.caps());
    CHECK (reordered == w);
    CHECK (reordered.getWires() != w.getWires());
}

TEST_CASE ("engine/wiring/garbage from a file is skipped and sanitised")
{
    const auto xml = juce::parseXML (R"(<WIRING junk="1">
        <WIRE from="in" to="id:1" type="audio"/>
        <WIRE from="in" to="id:1" type="audio"/>
        <WIRE from="in" to="id:1" type="telepathy"/>
        <WIRE from="nowhere" to="id:1" type="audio"/>
        <WIRE from="in" to="id:-1" type="audio"/>
        <WIRE/>
        <NOISE from="in" to="out" type="audio"/>
        <WIRE from="id:1" to="id:2" type="audio"/>
        <WIRE from="id:2" to="id:1" type="audio"/>
        <WIRE from="id:2" to="id:2" type="audio"/>
        <WIRE from="out" to="id:2" type="audio"/>
        <WIRE from="id:2" to="in" type="audio"/>
        <WIRE from="id:9" to="out" type="audio"/>
        <WIRE from="id:2" to="out" type="midi"/>
        <WIRE from="id:2" to="out" type="audio"/>
        </WIRING>)");
    REQUIRE (xml != nullptr);

    const Table t { { { 1, effect }, { 2, effect } } };
    auto w = Wiring::fromXml (*xml);
    CHECK_EQ (w.getWires().size(), (size_t) 9);
    CHECK_LE (w.topologicalOrder().size(), (size_t) 4);     // must not hang on the loops

    CHECK (! w.sanitise (t.caps()));
    CHECK_WIRING (w, make ({ audio (kIn, id (1)), audio (id (1), id (2)), audio (id (2), kOut) }, t));
    CHECK (w.sanitise (t.caps()));                          // nothing left to drop
}
