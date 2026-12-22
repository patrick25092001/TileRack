// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EngineTestUtils.h"

#include <thread>

// The wired routing mode: RackEngine rendering a Wiring (the model has its own tests in TestWiring.cpp).

using namespace tr::engine;
using namespace tr::test;
using namespace tr::test::enginetest;

namespace
{
    NodeRef id (tr::wm::WindowId w)               { return NodeRef::plugin (w); }
    Wire audio (NodeRef from, NodeRef to)         { return { from, to, WireType::audio }; }
    Wire side (NodeRef from, NodeRef to)          { return { from, to, WireType::sidechain }; }
    Wire midi (NodeRef from, NodeRef to)          { return { from, to, WireType::midi }; }

    const auto rackIn = NodeRef::in();
    const auto rackSc = NodeRef::sidechain();
    const auto rackOut = NodeRef::out();

    /** The wires, or as many of them as the engine's plugins allow (checked). */
    Wiring wiringFor (const RackEngine& engine, const std::vector<Wire>& wires)
    {
        Wiring w;

        for (auto& wire : wires)
        {
            juce::String why;
            CHECK_MSG (w.connect (wire, [&engine] (NodeRef n) { return engine.getNodeCaps (n); }, &why),
                       toString (wire.from) + " > " + toString (wire.to) + ": " + why);
        }

        return w;
    }

    void wire (RackEngine& engine, const std::vector<Wire>& wires)
    {
        CHECK (engine.setWiring (wiringFor (engine, wires)));
        engine.setRouting (Routing::wired);
    }

    double maxDifference (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        return maxDeviationFromDelayed (a, b, 0);
    }

    juce::MidiBuffer noteOn (int note, int position = 0)
    {
        juce::MidiBuffer m;
        m.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), position);
        return m;
    }

    /** Effects of every kind; the plugin with the sidechain comes first, where classic and wired feed it alike (behind
        a latency the wired mode delays the sidechain, the classic modes don't). */
    void addEffects (RackEngine& engine)
    {
        engine.addPlugin (1, hostFake ({ .name = "Ducker", .latency = 13, .gain = 0.7f, .sidechain = true, .scGain = 0.3f }));
        engine.addPlugin (2, hostFake ({ .name = "Lookahead", .latency = 100, .gain = 0.9f }));
        engine.addPlugin (3, hostFake ({ .name = "Mono", .latency = 7, .gain = 1.3f, .mono = true }));
        engine.addPlugin (4, hostFake ({ .name = "MidiTool", .midiOut = true, .fixedInputChannels = 0, .noOutputBus = true }));
        engine.addPlugin (5, hostFake ({ .name = "Analyser", .latency = 50, .noOutputBus = true }));
        engine.addPlugin (6, hostFake ({ .name = "Unity" }));
        engine.setPluginWorkspace (1, 2);
        engine.setPluginWorkspace (3, 2);
        engine.setPluginWorkspace (4, 3);
        engine.setPluginWorkspace (6, 1);
        engine.getPlugin (2)->setMix (0.6f);
        engine.getPlugin (3)->setGainDb (-3.0f);
        engine.getPlugin (6)->setBypassed (true);
    }

    constexpr Routing classicModes[] = { Routing::serial, Routing::parallel, Routing::workspaces };
}

//==============================================================================
TEST_CASE ("engine/wired/the implied wiring sounds exactly like the classic mode")
{
    const auto input = makeNoise (12000, 5);
    const auto sidechain = makeNoise (12000, 6);

    for (auto mode : classicModes)
    {
        for (auto blockSize : { 256, 100, 700 })    // 700 > maxBlockSize
        {
            RackEngine classic, wired;

            for (auto* e : { &classic, &wired })
            {
                addEffects (*e);
                e->setRouting (mode);
                e->prepare (kRate, 256, 2, 2);
            }

            wired.setRouting (Routing::wired);
            wired.prepare (kRate, 256, 2, 2);
            classic.prepare (kRate, 256, 2, 2);

            CHECK_EQ (wired.getTotalLatency(), classic.getTotalLatency());
            CHECK_EQ (wired.getArrivalLatency (rackOut), classic.getArrivalLatency (rackOut));
            CHECK (wired.getEffectiveWiring() == classic.getEffectiveWiring());

            const auto a = runEngine (classic, input, blockSize, &sidechain);
            const auto b = runEngine (wired, input, blockSize, &sidechain);
            CHECK_MSG (maxDifference (a, b) == 0.0, juce::String (toString (mode)) + ", blocks of " + juce::String (blockSize)
                                                        + ": " + juce::String (maxDifference (a, b)));
            CHECK_GT (a.getMagnitude (0, a.getNumSamples()), 0.1f);
        }
    }
}

TEST_CASE ("engine/wired/switching to wired while playing doesn't change a sample")
{
    for (auto mode : classicModes)
    {
        RackEngine classic, wired;

        for (auto* e : { &classic, &wired })
        {
            addEffects (*e);
            e->setRouting (mode);
            e->prepare (kRate, 256, 2, 0);
        }

        const auto first = makeNoise (2048, 8), second = makeNoise (2048, 9);
        runEngine (classic, first, 256);
        runEngine (wired, first, 256);

        int notified = 0;
        wired.onLatencyChanged = [&notified] (int) { ++notified; };
        wired.setRouting (Routing::wired);
        CHECK_EQ (notified, 0);
        CHECK_EQ (wired.getTotalLatency(), classic.getTotalLatency());

        const auto a = runEngine (classic, second, 256);
        const auto b = runEngine (wired, second, 256);
        CHECK_MSG (maxDifference (a, b) == 0.0, juce::String (toString (mode)) + ": " + juce::String (maxDifference (a, b)));
    }
}

TEST_CASE ("engine/wired/custom wiring and routing mode are separate")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A", .acceptsMidi = false }));
    engine.addPlugin (2, hostFake ({ .name = "B", .acceptsMidi = false }));
    engine.setRouting (Routing::parallel);
    engine.prepare (kRate, 256, 2, 0);

    CHECK (! engine.getCustomWiring().has_value());
    const auto parallel = wiringFor (engine, { audio (rackIn, id (1)), audio (rackIn, id (2)), audio (id (1), rackOut), audio (id (2), rackOut) });
    const auto serial = wiringFor (engine, { audio (rackIn, id (1)), audio (id (1), id (2)), audio (id (2), rackOut) });
    CHECK (engine.getEffectiveWiring() == parallel);
    CHECK (engine.getImpliedWiring (Routing::serial) == serial);

    engine.setRouting (Routing::wired);
    REQUIRE (engine.getCustomWiring().has_value());
    CHECK (*engine.getCustomWiring() == parallel);

    // stored while another mode plays, and still there afterwards
    engine.setRouting (Routing::serial);
    const auto own = wiringFor (engine, { audio (rackIn, id (2)), audio (id (2), rackOut) });
    CHECK (engine.setWiring (own));
    CHECK (engine.getEffectiveWiring() == serial);
    engine.setRouting (Routing::wired);
    CHECK (engine.getEffectiveWiring() == own);

    // adding and removing plugins leaves it alone
    engine.addPlugin (3, hostFake ({ .name = "C" }));
    engine.removePlugin (2);
    CHECK (*engine.getCustomWiring() == own);

    engine.clearCustomWiring();
    CHECK (! engine.getCustomWiring().has_value());
    CHECK (engine.getRouting() == Routing::wired);
    CHECK (engine.getEffectiveWiring() == engine.getImpliedWiring (Routing::serial));

    // impossible wires are dropped and reported
    juce::XmlElement xml ("WIRING");
    for (auto [from, to] : { std::pair ("in", "id:1"), { "id:1", "id:3" }, { "id:3", "id:1" }, { "id:3", "out" } })
    {
        auto* e = xml.createNewChildElement ("WIRE");
        e->setAttribute ("from", from);
        e->setAttribute ("to", to);
        e->setAttribute ("type", "audio");
    }
    CHECK (! engine.setWiring (Wiring::fromXml (xml)));
    CHECK (*engine.getCustomWiring() == wiringFor (engine, { audio (rackIn, id (1)), audio (id (1), id (3)), audio (id (3), rackOut) }));
}

TEST_CASE ("engine/wired/node ports")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Fx", .acceptsMidi = false }));
    engine.addPlugin (2, hostFake ({ .name = "Synth", .instrument = true }));
    engine.addPlugin (3, hostFake ({ .name = "Ducker", .sidechain = true }));
    engine.addPlugin (4, hostFake ({ .name = "MidiTool", .midiOut = true, .fixedInputChannels = 0, .noOutputBus = true }));
    engine.addPlugin (5, hostFake ({ .name = "Analyser", .noOutputBus = true }));

    // the same before (a guess) and after prepare, except for the disabled input of 4
    for (int pass = 0; pass < 2; ++pass)
    {
        CHECK (engine.getNodeCaps (id (1)) == NodeCaps ({ true, true, false, false, false }));
        CHECK (engine.getNodeCaps (id (2)) == NodeCaps ({ false, true, false, true, false }));
        CHECK (engine.getNodeCaps (id (3)) == NodeCaps ({ true, true, true, true, false }));
        CHECK (engine.getNodeCaps (id (5)) == NodeCaps ({ true, true, false, true, false }));
        CHECK (engine.getNodeCaps (id (9)) == NodeCaps ({ true, true, true, true, true }));     // missing plugin
        CHECK (engine.getNodeCaps (rackIn) == NodeCaps ({ false, true, false, false, true }));
        CHECK (engine.getNodeCaps (rackSc) == NodeCaps ({ false, true, false, false, false }));
        CHECK (engine.getNodeCaps (rackOut) == NodeCaps ({ true, false, false, false, false }));
        CHECK (! engine.hasHostSidechain());
        engine.prepare (kRate, 256, 2, 0);
    }

    CHECK (engine.getNodeCaps (id (4)) == NodeCaps ({ false, false, false, true, true }));

    engine.prepare (kRate, 256, 0, 0);      // the instrument variant
    CHECK (engine.getNodeCaps (rackIn) == NodeCaps ({ false, false, false, false, true }));
    CHECK (engine.getNodeCaps (rackSc) == NodeCaps {});
}

TEST_CASE ("engine/wired/wires stored before the first prepare survive a wrong guess")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
    engine.addPlugin (2, hostFake ({ .name = "MidiTool", .midiOut = true, .fixedInputChannels = 0, .noOutputBus = true }));

    juce::XmlElement xml ("WIRING");
    auto* e = xml.createNewChildElement ("WIRE");
    e->setAttribute ("from", "in");
    e->setAttribute ("to", "id:1");
    e->setAttribute ("type", "audio");
    CHECK (engine.setWiring (Wiring::fromXml (xml)));
    engine.setRouting (Routing::wired);
    CHECK_EQ (engine.getCustomWiring()->getWires().size(), (size_t) 1);

    engine.prepare (kRate, 256, 2, 0);
    CHECK (engine.getEffectiveWiring().isEmpty());      // the synth really has no input: not played
    const auto out = runEngine (engine, makeNoise (1024), 256);
    CHECK_EQ (out.getMagnitude (0, 1024), 0.0f);
    CHECK (! engine.setWiring (*engine.getCustomWiring()));
}

//==============================================================================
TEST_CASE ("engine/wired/a diamond with unequal branches is aligned")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Short", .latency = 100 }));
    engine.addPlugin (2, hostFake ({ .name = "Long", .latency = 300 }));
    engine.addPlugin (3, hostFake ({ .name = "Join", .latency = 20 }));
    engine.addPlugin (4, hostFake ({ .name = "DeadEnd", .latency = 5000 }));
    engine.prepare (kRate, 256, 2, 0);
    wire (engine, { audio (rackIn, id (1)), audio (rackIn, id (2)), audio (id (1), id (3)), audio (id (2), id (3)),
                    audio (id (3), rackOut), audio (id (1), rackOut), audio (rackIn, rackOut), audio (id (3), id (4)) });

    CHECK_EQ (engine.getTotalLatency(), 320);
    CHECK_EQ (engine.getArrivalLatency (id (1)), 0);
    CHECK_EQ (engine.getArrivalLatency (id (3)), 300);
    CHECK_EQ (engine.getArrivalLatency (id (4)), 320);
    CHECK_EQ (engine.getArrivalLatency (rackOut), 320);
    CHECK_EQ (engine.getArrivalLatency (id (77)), 0);

    engine.prepare (kRate, 256, 2, 0);
    const auto out = runEngine (engine, makeImpulse (4096, 50), 256);

    for (int ch = 0; ch < 2; ++ch)
    {
        CHECK_EQ (peakIndex (out, ch), 370);
        CHECK_NEAR (out.getSample (ch, 370), 4.0, 1.0e-6);
        CHECK_NEAR (energyExcept (out, ch, 370), 0.0, 1.0e-6);
    }
}

TEST_CASE ("engine/wired/latency changes are followed")
{
    FakePlugin* a = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 10 }, &a));
    engine.prepare (kRate, 256, 2, 0);
    wire (engine, { audio (rackIn, id (1)), audio (id (1), rackOut), audio (rackIn, rackOut) });

    int reported = -1;
    engine.onLatencyChanged = [&reported] (int l) { reported = l; };
    a->setLatency (9000);
    pumpMessages (50);
    CHECK_EQ (reported, 9000);

    runEngine (engine, makeNoise (4096, 1, 0.0f), 256);
    const auto out = runEngine (engine, makeImpulse (12000, 100), 256);
    CHECK_EQ (peakIndex (out), 9100);
    CHECK_NEAR (out.getSample (0, 9100), 2.0, 1.0e-6);
}

TEST_CASE ("engine/wired/inputs are summed and outputs fan out")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Half", .gain = 0.5f }));
    engine.addPlugin (2, hostFake ({ .name = "Quarter", .gain = 0.25f }));
    engine.addPlugin (3, hostFake ({ .name = "Double", .gain = 2.0f }));
    wire (engine, { audio (rackIn, id (1)), audio (id (1), id (2)), audio (id (1), id (3)), audio (id (2), id (3)), audio (id (3), rackOut),
                    audio (id (1), rackOut) });
    engine.prepare (kRate, 256, 2, 0);

    const auto input = makeNoise (4096, 12);
    const auto out = runEngine (engine, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0, 2.0f * (0.5f + 0.125f) + 0.5f), 0.0, 1.0e-6);
}

//==============================================================================
TEST_CASE ("engine/wired/a plugin feeds another one's sidechain, aligned, without a host sidechain")
{
    for (auto mainInputs : { 2, 0 })
    {
        FakePlugin* key = nullptr;
        FakePlugin* ducker = nullptr;
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Key", .latency = 100, .gain = 0.5f }, &key));
        engine.addPlugin (2, hostFake ({ .name = "Ducker", .sidechain = true }, &ducker));
        engine.addPlugin (3, hostFake ({ .name = "Synth", .instrument = true }));
        engine.prepare (kRate, 256, mainInputs, 0);
        CHECK (! engine.getPlugin (2)->hasSidechainInput());
        CHECK (engine.getPlugin (2)->supportsSidechain());
        CHECK_EQ (ducker->getPrepareCount(), 1);

        const auto source = mainInputs > 0 ? rackIn : id (3);
        wire (engine, { audio (source, id (1)), audio (source, id (2)), side (id (1), id (2)), audio (id (2), rackOut) });

        // only the plugin that needed the bus was prepared again
        CHECK (engine.getPlugin (2)->hasSidechainInput());
        CHECK_EQ (ducker->getPrepareCount(), 2);
        CHECK_EQ (key->getPrepareCount(), 1);
        CHECK (engine.findLivePlugin (2) != nullptr);
        CHECK_EQ (engine.getTotalLatency(), 100);
        CHECK_EQ (engine.getArrivalLatency (id (2)), 100);

        if (mainInputs > 0)
        {
            runEngine (engine, makeNoise (1024, 1, 0.0f), 256);     // past the fade of the new wires
            const auto out = runEngine (engine, makeImpulse (2048, 10), 256);
            CHECK_EQ (peakIndex (out), 110);
            CHECK_NEAR (out.getSample (0, 110), 1.5, 1.0e-6);
            CHECK_NEAR (energyExcept (out, 0, 110), 0.0, 1.0e-6);
        }
        else
        {
            const auto note = noteOn (69);
            CHECK (engine.setWiring (wiringFor (engine, { audio (source, id (1)), side (id (1), id (2)), audio (id (2), rackOut), midi (rackIn, id (3)) })));
            const auto out = runEngine (engine, makeNoise (4096), 256, nullptr, &note);     // (the input is ignored)
            CHECK_NEAR (out.getMagnitude (0, 2048, 2048), 0.125, 0.005);
        }

        // Unplugged: the bus stays until the next full prepare.
        const auto count = ducker->getPrepareCount();
        CHECK (engine.setWiring (wiringFor (engine, { audio (source, id (2)), audio (id (2), rackOut) })));
        CHECK (engine.getPlugin (2)->hasSidechainInput());
        CHECK_EQ (ducker->getPrepareCount(), count);
        engine.prepare (kRate, 256, mainInputs, 0);
        CHECK (! engine.getPlugin (2)->hasSidechainInput());

        // A full prepare with the wire in place enables it right away; so does adding the plugin later.
        CHECK (engine.setWiring (wiringFor (engine, { side (id (1), id (2)), side (id (1), id (4)) })));
        engine.prepare (kRate, 256, mainInputs, 0);
        CHECK (engine.getPlugin (2)->hasSidechainInput());
        FakePlugin* late = nullptr;
        engine.addPlugin (4, hostFake ({ .name = "Late", .sidechain = true }, &late));
        CHECK (engine.getPlugin (4)->hasSidechainInput());
        CHECK_EQ (late->getPrepareCount(), 1);
    }
}

TEST_CASE ("engine/wired/enabling a sidechain is not noticed elsewhere")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Dry" }));
    engine.addPlugin (2, hostFake ({ .name = "MutedLookahead", .latency = 100, .gain = 0.0f }));
    engine.addPlugin (3, hostFake ({ .name = "Ducker", .latency = 40, .gain = 0.0f, .sidechain = true }));
    engine.prepare (kRate, 256, 2, 0);
    std::vector<Wire> wires { audio (rackIn, id (1)), audio (rackIn, id (2)), audio (rackIn, id (3)),
                              audio (id (1), rackOut), audio (id (2), rackOut) };
    wire (engine, wires);
    engine.prepare (kRate, 256, 2, 0);

    int notified = 0;
    engine.onLatencyChanged = [&notified] (int) { ++notified; };

    const auto input = makeNoise (4096, 3);
    juce::AudioBuffer<float> firstHalf (2, 2048), secondHalf (2, 2048);

    for (int ch = 0; ch < 2; ++ch)
    {
        firstHalf.copyFrom (ch, 0, input, ch, 0, 2048);
        secondHalf.copyFrom (ch, 0, input, ch, 2048, 2048);
    }

    const auto before = runEngine (engine, firstHalf, 256);
    wires.push_back (side (id (2), id (3)));
    CHECK (engine.setWiring (wiringFor (engine, wires)));
    CHECK (engine.getPlugin (3)->hasSidechainInput());
    const auto after = runEngine (engine, secondHalf, 256);

    juce::AudioBuffer<float> all (2, 4096);

    for (int ch = 0; ch < 2; ++ch)
    {
        all.copyFrom (ch, 0, before, ch, 0, 2048);
        all.copyFrom (ch, 2048, after, ch, 0, 2048);
    }

    CHECK_EQ (maxDeviationFromDelayed (all, input, 100), 0.0);
    CHECK_EQ (notified, 0);
}

TEST_CASE ("engine/wired/a plugin that refuses its sidechain loses the port")
{
    FakePlugin* stubborn = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Key" }));
    engine.addPlugin (2, hostFake ({ .name = "Stubborn", .sidechain = true, .layoutLocked = true }, &stubborn));
    engine.prepare (kRate, 256, 2, 0);
    CHECK (engine.getNodeCaps (id (2)).sidechainIn);
    wire (engine, { side (id (1), id (2)), audio (rackIn, id (2)), audio (id (2), rackOut) });
    CHECK (! engine.getNodeCaps (id (2)).sidechainIn);
    CHECK_EQ (stubborn->getPrepareCount(), 2);

    engine.setChainOrder ({ 2, 1 });    // not tried again
    CHECK_EQ (stubborn->getPrepareCount(), 2);
    CHECK_EQ (engine.getEffectiveWiring().getWires().size(), (size_t) 2);

    runEngine (engine, makeNoise (1024), 256);
    const auto input = makeNoise (1024, 2);
    CHECK_EQ (maxDeviationFromDelayed (runEngine (engine, input, 256), input, 0), 0.0);
}

TEST_CASE ("engine/wired/the host's sidechain is delayed like the main signal")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Lookahead", .latency = 200 }));
    engine.addPlugin (2, hostFake ({ .name = "Ducker", .sidechain = true, .scGain = 0.5f }));
    engine.prepare (kRate, 256, 2, 2);
    CHECK (engine.hasHostSidechain());
    CHECK (engine.getImpliedWiring (Routing::serial).contains (side (rackSc, id (2))));
    engine.setRouting (Routing::wired);
    engine.prepare (kRate, 256, 2, 2);

    const auto impulse = makeImpulse (2048, 30);
    const auto out = runEngine (engine, impulse, 256, &impulse);
    CHECK_EQ (peakIndex (out), 230);
    CHECK_NEAR (out.getSample (0, 230), 1.5, 1.0e-6);

    // the host stops sending: silence, not garbage
    runEngine (engine, makeNoise (1024, 1, 0.0f), 256);
    CHECK_NEAR (runEngine (engine, impulse, 256).getSample (0, 230), 1.0, 1.0e-6);
}

//==============================================================================
TEST_CASE ("engine/wired/MIDI follows its wires")
{
    FakePlugin* direct = nullptr;
    FakePlugin* both = nullptr;
    FakePlugin* deaf = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Transposer", .midiOut = true }));
    engine.addPlugin (2, hostFake ({ .name = "Direct" }, &direct));
    engine.addPlugin (3, hostFake ({ .name = "Both" }, &both));
    engine.addPlugin (4, hostFake ({ .name = "NotWired" }, &deaf));
    wire (engine, { midi (rackIn, id (1)), midi (rackIn, id (2)), midi (rackIn, id (3)), midi (id (1), id (3)), midi (id (1), id (9)),
                    audio (rackIn, rackOut) });
    engine.prepare (kRate, 256, 2, 0);

    const auto notes = noteOn (60, 700);
    juce::MidiBuffer hostOut;
    runEngine (engine, makeNoise (1000), 1000, nullptr, &notes, &hostOut);      // split into blocks of 256
    CHECK (direct->getNotesSeen() == std::vector<int> ({ 60 }));
    CHECK (both->getNotesSeen() == std::vector<int> ({ 60, 72 }));
    CHECK (deaf->getNotesSeen().empty());
    CHECK (deaf->getProcessCount() > 0);
}

TEST_CASE ("engine/wired/pulling a MIDI wire doesn't leave a note hanging")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
    engine.prepare (kRate, 256, 2, 0);
    wire (engine, { midi (rackIn, id (1)), audio (id (1), rackOut) });

    const auto note = noteOn (69);
    const auto silence = makeNoise (2048, 1, 0.0f);
    CHECK_NEAR (runEngine (engine, silence, 256, nullptr, &note).getMagnitude (0, 1024, 1024), 0.25, 0.01);

    CHECK (engine.setWiring (wiringFor (engine, { audio (id (1), rackOut) })));
    engine.setChainOrder ({ 1 });
    engine.setPluginWorkspace (1, 2);
    engine.addPlugin (2, hostFake ({ .name = "Another" }));     // replaces the plan before a block has run
    CHECK_EQ (runEngine (engine, silence, 256).getMagnitude (0, 2048), 0.0f);
}

TEST_CASE ("engine/wired/switching to a classic mode doesn't leave a note hanging")
{
    const auto silence = makeNoise (2048, 1, 0.0f);
    const auto note = noteOn (57);

    for (auto mode : { Routing::serial, Routing::parallel, Routing::workspaces })
    {
        for (auto blockRunsInBetween : { true, false })
        {
            // Wired, the synth is played by the plugin behind it; in the classic modes only by the rack's input.
            RackEngine engine;
            engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
            engine.addPlugin (2, hostFake ({ .name = "Octaver", .midiOut = true }));
            engine.prepare (kRate, 256, 2, 0);
            wire (engine, { midi (rackIn, id (2)), midi (id (2), id (1)), audio (id (1), rackOut) });
            CHECK_NEAR (runEngine (engine, silence, 256, nullptr, &note).getMagnitude (0, 1024, 1024), 0.25, 0.01);

            if (! blockRunsInBetween)       // the wire goes first, and the mode before the plugin was told
                CHECK (engine.setWiring (wiringFor (engine, { midi (rackIn, id (2)), audio (id (1), rackOut) })));

            engine.setRouting (mode);
            CHECK_EQ (runEngine (engine, silence, 256).getMagnitude (0, 2048), 0.0f);
            CHECK_NEAR (runEngine (engine, silence, 256, nullptr, &note).getMagnitude (0, 1024, 1024), 0.25, 0.01);
        }

        // A wire the classic mode has too: the note goes on.
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
        engine.prepare (kRate, 256, 2, 0);
        wire (engine, { midi (rackIn, id (1)), audio (id (1), rackOut) });
        runEngine (engine, silence, 256, nullptr, &note);
        engine.setRouting (mode);
        CHECK_NEAR (runEngine (engine, silence, 256).getMagnitude (0, 1024, 1024), 0.25, 0.01);
    }
}

//==============================================================================
TEST_CASE ("engine/wired/ids without a plugin pass audio and MIDI through")
{
    FakePlugin* recorder = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Half", .latency = 10, .gain = 0.5f }));
    engine.addPlugin (2, hostFake ({ .name = "Recorder" }, &recorder));
    wire (engine, { audio (rackIn, id (50)), audio (id (1), id (50)), audio (rackIn, id (1)), audio (id (50), rackOut),
                    midi (rackIn, id (50)), midi (id (50), id (2)) });
    engine.prepare (kRate, 256, 2, 0);
    CHECK_EQ (engine.getTotalLatency(), 10);
    CHECK_EQ (engine.getArrivalLatency (id (50)), 10);

    const auto input = makeNoise (2048, 4);
    const auto notes = noteOn (64, 9);
    const auto out = runEngine (engine, input, 256, nullptr, &notes);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 10, 1.5f), 0.0, 1.0e-6);
    CHECK (recorder->getNotesSeen() == std::vector<int> ({ 64 }));

    // a plugin that leaves becomes one of them, and the other way round
    engine.removePlugin (1);
    CHECK_EQ (engine.getTotalLatency(), 0);
    runEngine (engine, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (runEngine (engine, input, 256), input, 0, 2.0f), 0.0, 1.0e-6);

    engine.addPlugin (50, hostFake ({ .name = "Found", .gain = 0.25f }));
    runEngine (engine, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (runEngine (engine, input, 256), input, 0, 0.5f), 0.0, 1.0e-6);
}

TEST_CASE ("engine/wired/nothing wired to the output is silence, unwired plugins keep running")
{
    FakePlugin* a = nullptr;
    FakePlugin* b = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "DeadEnd", .latency = 64 }, &a));
    engine.addPlugin (2, hostFake ({ .name = "Unwired", .latency = 64 }, &b));
    engine.prepare (kRate, 256, 2, 0);
    wire (engine, { audio (rackIn, id (1)) });

    const auto input = makeNoise (2048);
    CHECK_EQ (runEngine (engine, input, 256).getMagnitude (0, 2048), 0.0f);
    CHECK_EQ (a->getProcessCount(), 8);
    CHECK_EQ (b->getProcessCount(), 8);
    CHECK_EQ (engine.getTotalLatency(), 0);

    CHECK (engine.setWiring ({}));
    CHECK_EQ (runEngine (engine, input, 1024).getMagnitude (0, 2048), 0.0f);
    CHECK_EQ (a->getProcessCount(), 16);
    CHECK_LE (a->getMaxBlockSizeSeen(), 256);

    RackEngine empty;       // no plugins: a wire is still a wire
    empty.prepare (kRate, 256, 2, 0);
    empty.setRouting (Routing::wired);
    CHECK_EQ (maxDeviationFromDelayed (runEngine (empty, input, 256), input, 0), 0.0);
    CHECK (empty.setWiring ({}));
    CHECK_EQ (runEngine (empty, input, 256).getMagnitude (0, 2048), 0.0f);
}

TEST_CASE ("engine/wired/any block size, also above maxBlockSize")
{
    for (auto size : { 1, 7, 255, 256, 257, 1000, 3000 })
    {
        FakePlugin* a = nullptr;
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Delay7", .latency = 7 }, &a));
        engine.addPlugin (2, hostFake ({ .name = "Ducker", .sidechain = true }));
        wire (engine, { audio (rackIn, id (1)), audio (rackIn, id (2)), side (id (1), id (2)), audio (id (2), rackOut) });
        engine.prepare (kRate, 256, 2, 0);

        juce::AudioBuffer<float> input (2, 6000);       // equal channels: the fake's sidechain is their mean
        const auto noise = makeNoise (6000, size, 0.5f, 1);
        input.copyFrom (0, 0, noise, 0, 0, 6000);
        input.copyFrom (1, 0, noise, 0, 0, 6000);

        const auto deviation = maxDeviationFromDelayed (runEngine (engine, input, size), input, 7, 2.0f);
        CHECK_MSG (deviation < 1.0e-6, "block size " + juce::String (size) + ": deviation " + juce::String (deviation));
        CHECK_LE (a->getMaxBlockSizeSeen(), 256);
    }
}

//==============================================================================
TEST_CASE ("engine/wired/unchanged wires keep playing across an edit")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Dry" }));
    engine.addPlugin (2, hostFake ({ .name = "MutedLookahead", .latency = 100, .gain = 0.0f }));
    std::vector<Wire> wires { audio (rackIn, id (1)), audio (rackIn, id (2)), audio (id (1), rackOut), audio (id (2), rackOut) };
    wire (engine, wires);
    engine.prepare (kRate, 256, 2, 0);

    const auto input = makeNoise (256 * 40, 23);
    juce::AudioBuffer<float> out (2, input.getNumSamples()), io (2, 256);
    juce::MidiBuffer midiBuffer;

    for (int b = 0; b < 40; ++b)
    {
        if (b == 10)
            engine.addPlugin (3, hostFake ({ .name = "MutedShort", .latency = 50, .gain = 0.0f }));

        if (b == 20)
        {
            wires.push_back (audio (rackIn, id (3)));
            wires.push_back (audio (id (3), rackOut));
            CHECK (engine.setWiring (wiringFor (engine, wires)));
        }

        if (b == 30)
        {
            wires.erase (wires.end() - 2, wires.end());
            CHECK (engine.setWiring (wiringFor (engine, wires)));
        }

        for (int ch = 0; ch < 2; ++ch)
            io.copyFrom (ch, 0, input, ch, b * 256, 256);

        engine.process (io, nullptr, midiBuffer, nullptr, false);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, b * 256, io, ch, 0, 256);
    }

    CHECK_EQ (engine.getTotalLatency(), 100);
    CHECK_EQ (maxDeviationFromDelayed (out, input, 100), 0.0);
}

TEST_CASE ("engine/wired/a new wire fades in")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Unity" }));
    engine.addPlugin (2, hostFake ({ .name = "MutedLookahead", .latency = 100, .gain = 0.0f }));
    engine.prepare (kRate, 256, 2, 0);
    wire (engine, { audio (rackIn, id (1)), audio (rackIn, id (2)), audio (id (2), rackOut) });

    juce::AudioBuffer<float> dc (2, 2048);
    juce::FloatVectorOperations::fill (dc.getWritePointer (0), 1.0f, 2048);
    juce::FloatVectorOperations::fill (dc.getWritePointer (1), 1.0f, 2048);
    runEngine (engine, dc, 256);

    CHECK (engine.setWiring (wiringFor (engine, { audio (rackIn, id (1)), audio (rackIn, id (2)), audio (id (2), rackOut), audio (id (1), rackOut) })));
    const auto out = runEngine (engine, dc, 256);
    CHECK_EQ (out.getSample (0, 99), 0.0f);     // behind its compensation delay
    float step = 0.0f;

    for (int n = 1; n < 2048; ++n)
        step = juce::jmax (step, std::abs (out.getSample (0, n) - out.getSample (0, n - 1)));

    CHECK_LT (step, 1.0f / 400.0f);
    CHECK_NEAR (out.getSample (0, 340), 0.5, 0.01);
    CHECK_EQ (out.getSample (0, 700), 1.0f);
}

//==============================================================================
TEST_CASE ("engine/wired/edits while the audio thread runs (stress, ~2 s)")
{
    RackEngine engine;
    engine.prepare (kRate, 256, 2, 0);
    engine.setRouting (Routing::wired);

    std::atomic<bool> stop { false }, nonFinite { false };
    std::atomic<int> blocks { 0 };

    std::thread audioThread ([&]
    {
        juce::AudioBuffer<float> io (2, 700);
        juce::MidiBuffer midiBuffer;
        midiBuffer.ensureSize (4096);
        juce::Random random (99);
        int n = 0;

        while (! stop.load())
        {
            const auto size = (n++ % 5 == 0) ? 700 : 256;
            io.setSize (2, size, false, false, true);
            fillNoise (io, random, 0.01f);
            midiBuffer.clear();
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 60, 0.5f), 0);
            midiBuffer.addEvent (juce::MidiMessage::noteOff (1, 60), size - 1);
            engine.process (io, nullptr, midiBuffer, nullptr, false);

            if (! allFinite (io))
                nonFinite = true;

            ++blocks;
        }
    });

    juce::Random random (17);
    tr::wm::WindowId nextId = 1;
    std::vector<std::pair<tr::wm::WindowId, FakePlugin*>> live;
    int operations = 0, enabledSidechains = 0;
    const auto caps = [&engine] (NodeRef n) { return engine.getNodeCaps (n); };
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;

    const auto anyNode = [&]
    {
        const auto i = random.nextInt ((int) live.size() + 3);
        return i == 0 ? rackIn : i == 1 ? rackSc : i == 2 ? rackOut : id (live[(size_t) i - 3].first);
    };

    while (juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        const auto op = random.nextInt (12);
        auto wiring = engine.getEffectiveWiring();

        if (op <= 1 && live.size() < 8)
        {
            Spec spec;
            spec.name = "S" + juce::String ((int) nextId);
            spec.latency = random.nextInt (400);
            spec.gain = 0.5f;
            spec.midiOut = random.nextInt (4) == 0;
            spec.instrument = random.nextInt (6) == 0;
            spec.sidechain = random.nextBool();
            FakePlugin* raw = nullptr;
            engine.addPlugin (nextId, hostFake (spec, &raw));
            wiring.insertNode (nextId, live.empty() ? tr::wm::kNoWindow : live.back().first, caps, false);
            engine.setWiring (wiring);
            live.emplace_back (nextId++, raw);
        }
        else if (op == 2 && ! live.empty())
        {
            const auto index = (size_t) random.nextInt ((int) live.size());

            if (random.nextBool())
            {
                wiring.removeNodeHealing (live[index].first);
                engine.setWiring (wiring);
            }

            auto removed = engine.removePlugin (live[index].first);
            live.erase (live.begin() + (long) index);
            removed.reset();   // destroyed on this thread while audio keeps running
        }
        else if (op == 3)
        {
            engine.setRouting (random.nextBool() ? Routing::parallel : Routing::serial);
            engine.setRouting (Routing::wired);
        }
        else if (op == 4 && ! live.empty())
        {
            live[(size_t) random.nextInt ((int) live.size())].second->setLatency (random.nextInt (3000));
            engine.refreshLatencies();
        }
        else if (op == 5 && ! wiring.isEmpty())
        {
            wiring.disconnect (wiring.getWires()[(size_t) random.nextInt ((int) wiring.getWires().size())]);
            engine.setWiring (wiring);
        }
        else if (op == 6)
        {
            pumpMessages (1);
        }
        else if (const Wire w { anyNode(), anyNode(), (WireType) random.nextInt (3) }; wiring.connect (w, caps))
        {
            const auto had = engine.getPlugin (w.to.id) != nullptr && engine.getPlugin (w.to.id)->hasSidechainInput();
            engine.setWiring (wiring);

            if (! had && engine.getPlugin (w.to.id) != nullptr && engine.getPlugin (w.to.id)->hasSidechainInput())
                ++enabledSidechains;
        }

        ++operations;
        CHECK_EQ (engine.getTotalLatency(), engine.getArrivalLatency (rackOut));
    }

    stop = true;
    audioThread.join();

    TEST_INFO (juce::String (operations) + " edits, " + juce::String (enabledSidechains) + " sidechains enabled, "
               + juce::String (blocks.load()) + " blocks processed");
    CHECK (! nonFinite.load());
    CHECK_GT (blocks.load(), 100);
    CHECK_GT (operations, 100);
    CHECK_GT (enabledSidechains, 0);
}
