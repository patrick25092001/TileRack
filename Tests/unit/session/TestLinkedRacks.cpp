// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "session/LinkedRacks.h"

// Snapshots, wirings as text and the graph of all racks (no sessions involved).

using namespace tr;
using namespace tr::engine;

namespace
{
    constexpr link::InstanceId rackA = 0xa1, rackB = 0xb2, rackC = 0xc3;

    juce::String at (link::InstanceId rack, const juce::String& node)    { return "@" + link::toString (rack) + "/" + node; }

    Wiring wiring (const juce::String& text)
    {
        juce::String error;
        const auto w = wiringFromText (text, error);
        CHECK_MSG (w.has_value(), error);
        return w.value_or (Wiring());
    }

    Wire wire (const juce::String& text)    { return wiring (text).getWires().front(); }

    /** in, sc, three effects with all ports, out. */
    RackInfo rack (link::InstanceId id, const juce::String& wires)
    {
        RackInfo r;
        r.id = id;
        r.name = link::toString (id);
        r.nodes.push_back ({ .ref = NodeRef::in(), .caps = { .audioOut = true, .midiOut = true } });
        r.nodes.push_back ({ .ref = NodeRef::sidechain(), .caps = { .audioOut = true } });

        for (wm::WindowId w = 1; w <= 3; ++w)
            r.nodes.push_back ({ .ref = NodeRef::plugin (w), .name = "P", .caps = { true, true, true, true, true } });

        r.nodes.push_back ({ .ref = NodeRef::out(), .caps = { .audioIn = true } });
        r.wiring = wiring (wires);
        return r;
    }

    juce::String whyNot (const std::vector<RackInfo>& racks, link::InstanceId id, const juce::String& wireText)
    {
        juce::String why;
        const auto ok = LinkGraph (racks).canConnect (id, wire (wireText), why);
        CHECK_EQ (ok, why.isEmpty());
        return why;
    }
}

TEST_CASE ("session/link snapshot: round trip")
{
    auto r = rack (rackA, "in>id:1 id:1>out " + at (rackB, "id:2") + ">id:1:sidechain " + at (rackB, "out") + ">id:3");
    r.formerIds = { rackB, rackC };
    r.name = juce::String::fromUTF8 ("Dr\xc3\xbcms & <Bass> \"x\"");
    r.ownName = true;
    r.colour = juce::Colour (0xff336699);
    r.instrument = true;
    r.lane = 4;
    r.routing = Routing::wired;
    r.custom = r.wiring;
    r.totalLatency = 612;
    r.sampleRate = 44100.0;
    r.maxBlockSize = 512;
    r.nodes[2] = { .ref = NodeRef::plugin (1), .name = "Pro-Q 4", .manufacturer = "FabFilter", .bypassed = true, .missing = true,
                   .crashed = true, .caps = { true, false, true, false, true }, .latency = 100, .arrival = 512, .outLatency = 612,
                   .position = juce::Point<float> (-12.5f, 40.0f) };
    r.incoming.push_back ({ wire (at (rackB, "id:2") + ">id:1:sidechain"), CrossWireState::late, 512 });
    r.renamed.emplace_back (NodeRef::plugin (3), NodeRef::plugin (9));

    const auto text = r.toXml();
    const auto back = RackInfo::fromXml (text);
    REQUIRE (back.has_value());
    CHECK_EQ (back->toXml(), text);
    CHECK (back->id == rackA);
    CHECK (back->formerIds == r.formerIds);
    CHECK_EQ (back->name, r.name);
    CHECK (back->ownName && back->instrument);
    CHECK (back->colour == r.colour);
    CHECK_EQ (back->lane, 4);
    CHECK (back->wiring == r.wiring && back->custom == r.wiring);
    CHECK_EQ (back->getNumPlugins(), 3);
    REQUIRE (back->hasNode (NodeRef::plugin (1)));
    const auto& n = *back->findNode (NodeRef::plugin (1));
    CHECK_EQ (n.name + "|" + n.manufacturer, juce::String ("Pro-Q 4|FabFilter"));
    CHECK (n.bypassed && n.missing && n.crashed && n.caps == r.nodes[2].caps && n.position == r.nodes[2].position);
    CHECK_EQ (n.latency + n.arrival + n.outLatency, 1224);
    REQUIRE (back->incoming.size() == 1);
    CHECK (back->incoming[0].state == CrossWireState::late && back->incoming[0].latency == 512);
    CHECK (back->renamed == r.renamed);

    // Another stored wiring than the one that is heard, and none.
    r.custom = wiring ("in>out");
    CHECK (RackInfo::fromXml (r.toXml())->custom == r.custom);
    CHECK_EQ (r.getRestoreCommand(), juce::String ("wiring restore wired in>out:audio"));
    r.custom.reset();
    r.routing = Routing::serial;
    CHECK (! RackInfo::fromXml (r.toXml())->custom.has_value());
    CHECK_EQ (r.getRestoreCommand(), juce::String ("wiring restore serial"));

    for (auto* garbage : { "", "x", "<RACK/>", "<OTHER id=\"00000000000000a1\"/>", "<RACK id=\"0000000000000000\"/>" })
        CHECK (! RackInfo::fromXml (garbage).has_value());

    CHECK (RackInfo::fromXml ("<RACK id=\"00000000000000a1\"><NODE/><NODE ref=\"id:x\"/><WIRING><WIRE/></WIRING></RACK>").has_value());
}

TEST_CASE ("session/link wiring as text")
{
    const auto text = "in>id:1:audio id:1>out:audio in>id:1:midi " + at (rackA, "sc") + ">id:1:sidechain";
    CHECK_EQ (wiringToText (wiring (text)), text);
    CHECK_EQ (wiringToText (wiring ("in>id:1, id:1>out:AUDIO")), juce::String ("in>id:1:audio id:1>out:audio"));
    CHECK_EQ (wiringToText (Wiring()), juce::String ("none"));
    CHECK (wiring ("none").isEmpty());

    juce::String error;

    for (auto* bad : { "", "  ", "in", "in>", ">out", "in>id:0", "in>id:1:video", "id:1>id:2 id:2>id:1", "out>id:1", "id:1>in" })
    {
        CHECK_MSG (! wiringFromText (bad, error).has_value(), bad);
        CHECK (error.isNotEmpty());
    }
}

TEST_CASE ("session/link graph: ports of other racks and loops through them")
{
    // a: in > 1 > out, 2 and 3 free. b listens to a's 1; c listens to b's output.
    const std::vector<RackInfo> racks { rack (rackA, "in>id:1 id:1>out"), rack (rackB, "in>id:1 id:1>out " + at (rackA, "id:1") + ">id:1:sidechain"),
                                        rack (rackC, "in>id:1 id:1>out " + at (rackB, "out") + ">id:2") };

    CHECK_EQ (whyNot (racks, rackC, at (rackA, "id:1") + ">id:1"), juce::String());
    CHECK_EQ (whyNot (racks, rackC, at (rackA, "out") + ">id:1:sidechain"), juce::String());
    CHECK_EQ (whyNot (racks, rackC, at (rackA, "sc") + ">out"), juce::String());
    CHECK_EQ (whyNot (racks, rackC, at (rackA, "in") + ">id:1:midi"), juce::String());
    CHECK_EQ (whyNot (racks, rackC, at (rackC, "in") + ">id:3"), juce::String());       // itself by its full name
    CHECK (whyNot (racks, rackC, at (rackB, "out") + ">id:2").contains ("Already"));
    CHECK (whyNot (racks, rackC, at (rackA, "out") + ">id:1:midi").contains ("no MIDI output"));
    CHECK (whyNot (racks, rackC, at (rackA, "id:7") + ">id:1").contains ("not in the other rack"));
    CHECK (whyNot (racks, rackC, at (0xdd, "id:1") + ">id:1").contains ("not in the project"));
    CHECK (whyNot (racks, 0xdd, "in>out").contains ("not in the project"));

    // a > b > c > a, directly and through a wire within a.
    CHECK (whyNot (racks, rackA, at (rackC, "id:2") + ">id:3") == juce::String());
    CHECK (whyNot (racks, rackA, at (rackC, "id:2") + ">id:1").contains ("feedback loop"));
    CHECK (whyNot (racks, rackA, at (rackB, "id:1") + ">id:1").contains ("feedback loop"));

    auto prepared = racks;
    prepared[0].wiring = wiring ("in>id:1 id:1>out " + at (rackC, "id:2") + ">id:3");
    CHECK (LinkGraph (prepared).findVictims().empty());
    CHECK (whyNot (prepared, rackA, "id:3>id:1").contains ("feedback loop"));
    CHECK_EQ (whyNot (prepared, rackA, "id:3>out"), juce::String());
    CHECK_EQ (whyNot (prepared, rackA, "id:3>id:2"), juce::String());
}

TEST_CASE ("session/link graph: the victim of a loop")
{
    const auto loop = std::vector<RackInfo> { rack (rackA, at (rackC, "id:1") + ">id:1"), rack (rackC, at (rackB, "id:1") + ">id:1"),
                                              rack (rackB, at (rackA, "id:1") + ">id:1 " + at (rackA, "id:2") + ">id:3") };
    auto victims = LinkGraph (loop).findVictims();
    REQUIRE (victims.size() == 1);
    CHECK (victims.begin()->receiver == rackC);
    CHECK (victims.begin()->source == NodeRef::remote (rackB, NodeRef::plugin (1)));

    // The order the racks are seen in doesn't matter, and two loops need two victims.
    const std::vector<RackInfo> reversed (loop.rbegin(), loop.rend());
    CHECK (LinkGraph (reversed).findVictims() == victims);

    const std::vector<RackInfo> two { rack (rackA, at (rackB, "id:1") + ">id:1 " + at (rackC, "id:2") + ">id:2"),
                                      rack (rackB, at (rackA, "id:1") + ">id:1"), rack (rackC, at (rackA, "id:2") + ">id:2") };
    victims = LinkGraph (two).findVictims();
    REQUIRE (victims.size() == 2);
    CHECK (victims.begin()->receiver == rackB && std::next (victims.begin())->receiver == rackC);

    // A rack that listens to itself.
    const std::vector<RackInfo> self { rack (rackA, at (rackA, "id:1") + ">id:2") };
    CHECK_EQ (LinkGraph (self).findVictims().size(), (size_t) 1);
}
