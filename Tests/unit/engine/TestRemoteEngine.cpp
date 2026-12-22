// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EngineTestUtils.h"

#include <thread>

// Wires from other racks and taps for them (docs/SPEC.md 5.2). The other racks are faked by a
// RemoteSource that plays a buffer and a TapSink that records.

using namespace tr::engine;
using namespace tr::test;
using namespace tr::test::enginetest;
using tr::link::InstanceId;

namespace
{
    constexpr InstanceId kDrums = 0x0123456789abcdefull;
    constexpr InstanceId kBass = 0xfedcba9876543210ull;

    NodeRef id (tr::wm::WindowId w)                    { return NodeRef::plugin (w); }
    NodeRef far (InstanceId rack, NodeRef n)           { return NodeRef::remote (rack, n); }
    Wire audio (NodeRef from, NodeRef to)              { return { from, to, WireType::audio }; }
    Wire side (NodeRef from, NodeRef to)               { return { from, to, WireType::sidechain }; }
    Wire midi (NodeRef from, NodeRef to)               { return { from, to, WireType::midi }; }

    const auto rackIn = NodeRef::in();
    const auto rackSc = NodeRef::sidechain();
    const auto rackOut = NodeRef::out();
    const auto kick = far (kDrums, NodeRef::plugin (3));

    std::atomic<int> alive { 0 }, releasedElsewhere { 0 };

    /** Counts itself and notices when it goes away on another thread than the message thread, or while in use. */
    struct Tracked
    {
        Tracked()   { ++alive; }

        ~Tracked()
        {
            --alive;

            if (busy.load() || ! juce::MessageManager::existsAndIsCurrentThread())
                ++releasedElsewhere;
        }

        std::atomic<bool> busy { false };
    };

    /** Another rack's node playing 'signal' and 'events', which are on the same timeline as the block counter. */
    struct FakeSource final : RemoteSource
    {
        explicit FakeSource (int samples, juce::AudioBuffer<float> audioToPlay = {}) : latency (samples), signal (std::move (audioToPlay)) {}

        int getLatency() const noexcept override   { return latency.load(); }

        void read (juce::AudioBuffer<float>& out, juce::MidiBuffer& midiOut, int numSamples, const BlockTime& time) noexcept override
        {
            tracked.busy = true;
            ++reads;
            wellFormed = wellFormed && out.getNumChannels() == 2 && out.getNumSamples() == numSamples && midiOut.isEmpty()
                         && numSamples <= 256 && (expectedCounter < 0 || expectedCounter == time.counter);
            expectedCounter = time.counter + numSamples;
            const auto start = (int) time.counter - latency.load();

            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < numSamples; ++i)
                    out.setSample (ch, i, start + i >= 0 && start + i < signal.getNumSamples() ? signal.getSample (ch, start + i) : 0.0f);

            for (const auto meta : events)
                if (meta.samplePosition >= start && meta.samplePosition < start + numSamples)
                    midiOut.addEvent (meta.data, meta.numBytes, meta.samplePosition - start);

            tracked.busy = false;
        }

        Tracked tracked;
        std::atomic<int> latency, reads { 0 };
        juce::AudioBuffer<float> signal;
        juce::MidiBuffer events;
        bool wellFormed = true;
        std::int64_t expectedCounter = -1;
    };

    struct Recorder final : TapSink
    {
        explicit Recorder (int capacity = 20000) : recorded (2, capacity)   { recorded.clear(); }

        void write (const juce::AudioBuffer<float>& in, const juce::MidiBuffer& midiIn, int numSamples, const BlockTime& time) noexcept override
        {
            tracked.busy = true;
            wellFormed = wellFormed && in.getNumChannels() == 2 && in.getNumSamples() == numSamples && numSamples <= 256;

            if (time.counter + numSamples <= recorded.getNumSamples())
            {
                for (int ch = 0; ch < 2; ++ch)
                    recorded.copyFrom (ch, (int) time.counter, in, ch, 0, numSamples);

                midi.addEvents (midiIn, 0, numSamples, (int) time.counter);
                times.push_back (time);
                sizes.push_back (numSamples);
            }

            ++writes;
            tracked.busy = false;
        }

        /** Note-ons (positive) and note-offs (negative) with their times. */
        std::vector<std::pair<int, int>> notes() const
        {
            std::vector<std::pair<int, int>> result;

            for (const auto meta : midi)
                if (const auto m = meta.getMessage(); m.isNoteOnOrOff())
                    result.emplace_back (m.isNoteOn() ? m.getNoteNumber() : -m.getNoteNumber(), meta.samplePosition);

            return result;
        }

        Tracked tracked;
        std::atomic<int> writes { 0 };
        juce::AudioBuffer<float> recorded;
        juce::MidiBuffer midi;
        std::vector<BlockTime> times;
        std::vector<int> sizes;
        bool wellFormed = true;
    };

    using Notes = std::vector<std::pair<int, int>>;

    void wire (RackEngine& engine, const std::vector<Wire>& wires)
    {
        Wiring w;

        for (auto& wire : wires)
        {
            juce::String why;
            CHECK_MSG (w.connect (wire, [&engine] (NodeRef n) { return engine.getNodeCaps (n); }, &why),
                       toString (wire.from) + " > " + toString (wire.to) + ": " + why);
        }

        CHECK (engine.setWiring (w));
        engine.setRouting (Routing::wired);
    }

    juce::AudioBuffer<float> silence (int numSamples)
    {
        juce::AudioBuffer<float> b (2, numSamples);
        b.clear();
        return b;
    }

    void addNote (juce::MidiBuffer& m, int note, int on, int off = -1)
    {
        m.addEvent (juce::MidiMessage::noteOn (1, note, 1.0f), on);

        if (off >= 0)
            m.addEvent (juce::MidiMessage::noteOff (1, note), off);
    }

    /** max |out[n] - a[n - delay] * gainA - b[n - delay] * gainB| */
    double deviationFromSum (const juce::AudioBuffer<float>& out, const juce::AudioBuffer<float>& a, float gainA,
                             const juce::AudioBuffer<float>& b, float gainB, int delay)
    {
        juce::AudioBuffer<float> sum (2, out.getNumSamples());
        sum.clear();

        for (int ch = 0; ch < 2; ++ch)
        {
            sum.addFrom (ch, 0, a, ch, 0, juce::jmin (a.getNumSamples(), sum.getNumSamples()), gainA);
            sum.addFrom (ch, 0, b, ch, 0, juce::jmin (b.getNumSamples(), sum.getNumSamples()), gainB);
        }

        return maxDeviationFromDelayed (out, sum, delay);
    }

    /** Every kind of effect, one bypassed, one mixed, one trimmed; only those in 'which'. */
    void addEffects (RackEngine& engine, const std::vector<tr::wm::WindowId>& which = { 1, 2, 3, 4, 5, 6 })
    {
        const Spec specs[] = { { .name = "Ducker", .latency = 13, .gain = 0.7f, .sidechain = true, .scGain = 0.3f },
                               { .name = "Mixed", .latency = 100, .gain = 0.9f },
                               { .name = "Trimmed", .latency = 7, .gain = 1.3f, .mono = true },
                               { .name = "MidiTool", .midiOut = true, .fixedInputChannels = 0, .noOutputBus = true },
                               { .name = "Analyser", .latency = 50, .noOutputBus = true },
                               { .name = "Bypassed", .latency = 20, .gain = 0.1f } };

        for (auto w : which)
        {
            engine.addPlugin (w, hostFake (specs[w - 1]));
            engine.setPluginWorkspace (w, w == 1 || w == 3 ? 2 : (w == 4 ? 3 : 1));

            if (w == 2) engine.getPlugin (w)->setMix (0.6f);
            if (w == 3) engine.getPlugin (w)->setGainDb (-3.0f);
            if (w == 6) engine.getPlugin (w)->setBypassed (true);
        }
    }

    constexpr Routing allModes[] = { Routing::serial, Routing::parallel, Routing::workspaces, Routing::wired };
}

//==============================================================================
TEST_CASE ("engine/remote/names and XML")
{
    CHECK_EQ (toString (far (kDrums, id (3))), juce::String ("@0123456789abcdef/id:3"));
    CHECK_EQ (toString (far (1, rackOut)), juce::String ("@0000000000000001/out"));

    for (auto n : { rackIn, rackSc, rackOut, id (1), id (4294967295u) })
    {
        const auto remote = far (kBass, n);
        CHECK (parseNodeRef (toString (remote)) == remote);
        CHECK (remote.isRemote());
        CHECK (! remote.isPlugin());
        CHECK (remote != n);
        CHECK (remote.withoutInstance() == n);
        CHECK (! n.isRemote());
    }

    CHECK (parseNodeRef (" @FEDCBA9876543210/ID:7 ") == far (kBass, id (7)));

    for (auto* bad : { "@", "@/in", "@0123456789abcdef", "@0123456789abcdef/", "@0123456789abcdef/id:0", "@123/in", "@0123456789abcdeg/in",
                       "@0000000000000000/in", "@0123456789abcdef0/in", "0123456789abcdef/in", "@0123456789abcdef/@0123456789abcdef/in" })
        CHECK_MSG (! parseNodeRef (bad).has_value(), bad);

    Wiring w;
    const auto caps = [] (NodeRef) { return NodeCaps { true, true, true, true, true }; };
    CHECK (w.connect (audio (kick, id (1)), caps));
    CHECK (w.connect (side (far (kBass, rackOut), id (1)), caps));
    CHECK (w.connect (midi (far (kBass, rackIn), id (1)), caps));
    CHECK (w.connect (audio (id (3), id (1)), caps));       // the same id in this rack is something else
    const auto xml = w.toXml();
    CHECK_EQ (xml->getChildElement (0)->getStringAttribute ("from"), juce::String ("@0123456789abcdef/id:3"));
    CHECK (Wiring::fromXml (*juce::parseXML (xml->toString())) == w);
}

TEST_CASE ("engine/remote/a wiring saved before there were other racks")
{
    const juce::String text = "<WIRING><WIRE from=\"in\" to=\"id:3\" type=\"audio\"/><WIRE from=\"sc\" to=\"id:3\" type=\"sidechain\"/>"
                              "<WIRE from=\"in\" to=\"id:3\" type=\"midi\"/><WIRE from=\"id:3\" to=\"out\" type=\"audio\"/></WIRING>";
    const auto wiring = Wiring::fromXml (*juce::parseXML (text));
    CHECK (wiring.getWires() == std::vector<Wire> ({ audio (rackIn, id (3)), side (rackSc, id (3)), midi (rackIn, id (3)), audio (id (3), rackOut) }));
    CHECK (wiring.toXml()->isEquivalentTo (juce::parseXML (text).get(), false));
}

TEST_CASE ("engine/remote/connect rules")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Fx" }));
    engine.addPlugin (2, hostFake ({ .name = "Deaf", .acceptsMidi = false }));
    engine.prepare (kRate, 256, 2, 0);
    const auto caps = [&engine] (NodeRef n) { return engine.getNodeCaps (n); };

    Wiring w;
    CHECK (w.connect (audio (kick, id (1)), caps));
    CHECK (w.connect (audio (far (kDrums, rackOut), id (1)), caps));        // what that rack sends to its track
    CHECK (w.connect (audio (far (kDrums, rackIn), rackOut), caps));
    CHECK (w.connect (audio (far (kDrums, rackSc), rackOut), caps));
    CHECK (w.connect (audio (far (kDrums, id (1)), id (1)), caps));         // the same id, but not the same plugin
    CHECK (w.connect (midi (kick, id (1)), caps));
    CHECK (w.connect (midi (far (kDrums, rackIn), id (1)), caps));
    CHECK (w.connect (audio (id (1), rackOut), caps));

    const Wire illegal[] = { audio (id (1), kick), audio (id (1), far (kDrums, rackOut)), audio (kick, far (kBass, id (1))),
                             audio (kick, id (1)), side (kick, id (1)), midi (kick, id (2)), midi (kick, rackOut), audio (kick, rackIn),
                             midi (far (kDrums, rackOut), id (1)), midi (far (kDrums, rackSc), id (1)), audio (rackOut, id (2)) };

    for (auto& wire : illegal)
    {
        juce::String why;
        CHECK_MSG (! w.canConnect (wire, caps, why), toString (wire.from) + " > " + toString (wire.to));
        CHECK (why.isNotEmpty());
    }

    // closing the plugin between them connects the other rack to what comes next
    const auto bridges = w.removeNodeHealing (1);
    CHECK (std::find (bridges.begin(), bridges.end(), audio (kick, rackOut)) != bridges.end());
}

TEST_CASE ("engine/remote/latencies of the model")
{
    const std::map<NodeRef, int> own { { id (1), 100 }, { id (2), 10 }, { id (3), 1 }, { kick, 700 } };
    const auto latencyOf = [&own] (NodeRef n) { const auto it = own.find (n); return it != own.end() ? it->second : 0; };
    const auto caps = [] (NodeRef) { return NodeCaps { true, true, true, true, true }; };

    Wiring w;
    for (auto& wire : { audio (rackIn, id (1)), midi (rackIn, id (2)), audio (id (1), id (2)), midi (id (2), id (3)), audio (id (2), rackOut), audio (id (3), rackOut) })
        CHECK (w.connect (wire, caps));

    auto l = w.latencies (latencyOf);
    CHECK (l.midi.empty());
    CHECK_EQ (l.arrival[id (2)], 100);
    CHECK_EQ (l.arrival[id (3)], 0);            // local MIDI doesn't count

    CHECK (w.connect (midi (kick, id (2)), caps));
    l = w.latencies (latencyOf);
    CHECK_EQ (l.arrival[id (2)], 700);
    CHECK_EQ (l.arrival[id (3)], 700);          // MIDI from the other rack arrives here through 2
    CHECK_EQ (l.arrival[rackOut], 710);
    CHECK_EQ (l.midi[kick], 700);
    CHECK_EQ (l.midi[id (2)], 700);
    CHECK_EQ (l.midi.count (rackIn), (size_t) 0);
}

//==============================================================================
TEST_CASE ("engine/remote/audio lines up with the local branches")
{
    const auto input = makeNoise (8000, 5), other = makeNoise (8000, 6);

    for (auto latency : { 0, 60, 700 })
    {
        for (auto blockSize : { 1, 100, 256, 700, 3000 })       // also above maxBlockSize
        {
            RackEngine engine;
            engine.addPlugin (1, hostFake ({ .name = "Lookahead", .latency = 100, .gain = 0.5f }));
            engine.addPlugin (2, hostFake ({ .name = "Join", .latency = 20 }));
            const auto source = std::make_shared<FakeSource> (latency, other);
            engine.setRemoteSources ({ { kick, source } });
            wire (engine, { audio (rackIn, id (1)), audio (id (1), id (2)), audio (kick, id (2)), audio (id (2), rackOut), audio (kick, rackOut) });
            engine.prepare (kRate, 256, 2, 0);

            const auto arrival = juce::jmax (100, latency);
            CHECK_EQ (engine.getNodeLatency (kick), latency);
            CHECK_EQ (engine.getArrivalLatency (id (2)), arrival);
            CHECK_EQ (engine.getNodeLatency (id (2)), arrival + 20);
            CHECK_EQ (engine.getNodeLatency (id (1)), 100);
            CHECK_EQ (engine.getTotalLatency(), arrival + 20);
            CHECK_EQ (engine.getNodeLatency (rackOut), arrival + 20);

            const auto out = runEngine (engine, input, blockSize);
            const auto deviation = deviationFromSum (out, input, 0.5f, other, 2.0f, arrival + 20);
            CHECK_MSG (deviation < 1.0e-6, "latency " + juce::String (latency) + ", blocks of " + juce::String (blockSize) + ": " + juce::String (deviation));
            CHECK (source->wellFormed);
        }
    }
}

TEST_CASE ("engine/remote/a sidechain from another rack")
{
    juce::AudioBuffer<float> key (2, 6000);     // equal channels: the fake's sidechain is their mean
    const auto noise = makeNoise (6000, 3, 0.5f, 1);
    key.copyFrom (0, 0, noise, 0, 0, 6000);
    key.copyFrom (1, 0, noise, 0, 0, 6000);
    const auto input = makeNoise (6000, 4);

    for (auto mainInputs : { 2, 0 })
    {
        FakePlugin* ducker = nullptr;
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Ducker", .sidechain = true, .scGain = 0.5f }, &ducker));
        engine.prepare (kRate, 256, mainInputs, 0);
        CHECK (! engine.getPlugin (1)->hasSidechainInput());

        // enabled on demand, although the host has no sidechain for the rack
        const auto source = std::make_shared<FakeSource> (400, key);
        engine.setRemoteSources ({ { far (kDrums, rackOut), source } });
        std::vector<Wire> wires { side (far (kDrums, rackOut), id (1)), audio (id (1), rackOut) };

        if (mainInputs > 0)
            wires.push_back (audio (rackIn, id (1)));

        wire (engine, wires);
        CHECK (engine.getPlugin (1)->hasSidechainInput());
        CHECK_EQ (ducker->getPrepareCount(), 2);
        CHECK_EQ (engine.getTotalLatency(), 400);

        engine.prepare (kRate, 256, mainInputs, 0);     // (without the fade of the new wires)
        CHECK (engine.getPlugin (1)->hasSidechainInput());
        const auto out = runEngine (engine, input, 256);
        CHECK_LT (deviationFromSum (out, input, mainInputs > 0 ? 1.0f : 0.0f, key, 0.5f, 400), 1.0e-6);
    }
}

TEST_CASE ("engine/remote/MIDI from another rack and local MIDI into the same plugin arrive together")
{
    for (auto blockSize : { 64, 256, 1000 })
    {
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Lookahead", .latency = 500 }));
        engine.addPlugin (2, hostFake ({ .name = "Both" }));
        engine.addPlugin (3, hostFake ({ .name = "Transposer", .midiOut = true }));
        engine.addPlugin (4, hostFake ({ .name = "Next" }));
        engine.addPlugin (5, hostFake ({ .name = "LocalOnly" }));
        const auto source = std::make_shared<FakeSource> (300);
        addNote (source->events, 50, 40, 2000);
        engine.setRemoteSources ({ { kick, source } });

        std::map<NodeRef, std::shared_ptr<Recorder>> taps;
        for (auto w : { 2, 3, 4, 5 })
            taps[id ((tr::wm::WindowId) w)] = std::make_shared<Recorder>();
        engine.setTaps ({ taps.begin(), taps.end() });

        wire (engine, { audio (rackIn, id (1)), audio (id (1), id (2)), midi (rackIn, id (2)), midi (kick, id (2)),     // 500: with the audio
                        midi (rackIn, id (3)), midi (kick, id (3)),                                                        // 300
                        midi (id (3), id (4)), midi (rackIn, id (4)),                                                     // 300: through 3
                        midi (rackIn, id (5)),                                                                             // not delayed
                        audio (id (2), rackOut), audio (id (4), rackOut) });
        engine.prepare (kRate, 256, 2, 0);

        CHECK_EQ (engine.getArrivalLatency (id (2)), 500);
        CHECK_EQ (engine.getArrivalLatency (id (3)), 300);
        CHECK_EQ (engine.getArrivalLatency (id (4)), 300);
        CHECK_EQ (engine.getArrivalLatency (id (5)), 0);
        CHECK_EQ (engine.getTotalLatency(), 500);

        juce::MidiBuffer notes;
        addNote (notes, 60, 40, 2000);
        runEngine (engine, silence (4000), blockSize, nullptr, &notes);

        CHECK (taps[id (2)]->notes() == Notes ({ { 60, 540 }, { 50, 540 }, { -60, 2500 }, { -50, 2500 } }));
        CHECK (taps[id (3)]->notes() == Notes ({ { 72, 340 }, { 62, 340 }, { -72, 2300 }, { -62, 2300 } }));
        CHECK (taps[id (4)]->notes() == Notes ({ { 72, 340 }, { 62, 340 }, { 60, 340 }, { -72, 2300 }, { -62, 2300 }, { -60, 2300 } }));
        CHECK (taps[id (5)]->notes() == Notes ({ { 60, 40 }, { -60, 2000 } }));
    }
}

TEST_CASE ("engine/remote/no note hangs when the latency shrinks or the other rack goes away")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
    const auto source = std::make_shared<FakeSource> (3000);
    const auto tap = std::make_shared<Recorder> (40000);
    engine.setTaps ({ { id (1), tap } });
    engine.setRemoteSources ({ { kick, source } });
    wire (engine, { midi (rackIn, id (1)), midi (kick, id (1)), audio (id (1), rackOut) });
    engine.prepare (kRate, 256, 2, 0);

    // The local note-on waits for 3000 samples; then its note-off isn't delayed any more.
    juce::MidiBuffer on, off;
    on.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), 10);
    off.addEvent (juce::MidiMessage::noteOff (1, 69), 5);
    runEngine (engine, silence (1024), 256, nullptr, &on);
    source->latency = 0;
    engine.remoteLatencyChanged();
    CHECK_EQ (engine.getTotalLatency(), 0);
    runEngine (engine, silence (4096), 256, nullptr, &off);
    CHECK (tap->notes() == Notes ({ { 69, 3010 }, { -69, 3010 } }));

    // A note of the other rack sounds when that rack disappears, or its wire is pulled.
    for (auto pullWire : { false, true })
    {
        const auto player = std::make_shared<FakeSource> (0);
        player->events.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), (int) (pullWire ? 5120 + 8192 : 5120) + 100);
        engine.setRemoteSources ({ { kick, player } });
        CHECK_NEAR (runEngine (engine, silence (4096), 256).getMagnitude (0, 2048, 2048), 0.25, 0.01);

        if (pullWire)
            wire (engine, { midi (rackIn, id (1)), audio (id (1), rackOut) });
        else
            engine.setRemoteSources ({});

        CHECK_EQ (runEngine (engine, silence (4096), 256).getMagnitude (0, 4096), 0.0f);
    }
}

TEST_CASE ("engine/remote/no note hangs when the wired mode is left")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
    engine.prepare (kRate, 256, 2, 0);

    // Played by the other rack.
    const auto player = std::make_shared<FakeSource> (0);
    player->events.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), 100);
    engine.setRemoteSources ({ { kick, player } });
    wire (engine, { midi (kick, id (1)), audio (id (1), rackOut) });
    CHECK_NEAR (runEngine (engine, silence (4096), 256).getMagnitude (0, 2048, 2048), 0.25, 0.01);
    engine.setRouting (Routing::serial);
    CHECK_EQ (runEngine (engine, silence (4096), 256).getMagnitude (0, 4096), 0.0f);

    // Played by this rack, but the note-off still waits for the other rack's latency.
    engine.setRemoteSources ({ { kick, std::make_shared<FakeSource> (3000) } });
    wire (engine, { midi (rackIn, id (1)), midi (kick, id (1)), audio (id (1), rackOut) });
    juce::MidiBuffer notes;
    addNote (notes, 69, 10, 4000);
    CHECK_NEAR (runEngine (engine, silence (4096), 256, nullptr, &notes).getMagnitude (0, 3500, 500), 0.25, 0.01);
    engine.setRouting (Routing::serial);
    CHECK_EQ (runEngine (engine, silence (8192), 256).getMagnitude (0, 8192), 0.0f);
}

//==============================================================================
TEST_CASE ("engine/remote/a rack that isn't there is silent, and fades in when it comes")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Unity", .latency = 40 }));
    engine.prepare (kRate, 256, 2, 0);
    std::vector<int> reported;
    engine.onLatencyChanged = [&reported] (int l) { reported.push_back (l); };
    wire (engine, { audio (rackIn, id (1)), audio (id (1), rackOut), audio (kick, rackOut) });
    CHECK_EQ (engine.getTotalLatency(), 40);
    CHECK_EQ (engine.getNodeLatency (kick), 0);

    const auto input = makeNoise (2048, 2);
    runEngine (engine, silence (2048), 256);
    CHECK_EQ (maxDeviationFromDelayed (runEngine (engine, input, 256), input, 40), 0.0);
    runEngine (engine, silence (512), 256);

    juce::AudioBuffer<float> dc (2, 30000);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (dc.getWritePointer (ch), 1.0f, 30000);

    engine.setRemoteSources ({ { kick, std::make_shared<FakeSource> (640, dc) } });
    CHECK (reported == std::vector<int> ({ 640 }));
    CHECK_EQ (engine.getTotalLatency(), 640);
    const auto out = runEngine (engine, silence (4096), 256);
    float step = 0.0f;

    for (int n = 1; n < 4096; ++n)
        step = juce::jmax (step, std::abs (out.getSample (0, n) - out.getSample (0, n - 1)));

    CHECK_LT (out.getSample (0, 0), 0.01f);
    CHECK_LT (step, 1.0f / 400.0f);
    CHECK_EQ (out.getSample (0, 4095), 1.0f);

    // another object is another signal: it fades in as well
    engine.setRemoteSources ({ { kick, std::make_shared<FakeSource> (640, dc) } });
    CHECK_LT (runEngine (engine, silence (256), 256).getSample (0, 0), 0.01f);
}

TEST_CASE ("engine/remote/what stays connected plays on without a gap")
{
    const auto other = makeNoise (30000, 9);
    const auto source = std::make_shared<FakeSource> (300, other);
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Silent", .latency = 500, .gain = 0.0f }));
    engine.setRemoteSources ({ { kick, source } });
    wire (engine, { audio (rackIn, id (1)), audio (id (1), rackOut), audio (kick, rackOut) });
    engine.prepare (kRate, 256, 2, 0);
    CHECK_EQ (engine.getTotalLatency(), 500);

    juce::AudioBuffer<float> out (2, 8 * 1024);
    const auto far2 = far (kBass, rackOut);

    for (int part = 0; part < 8; ++part)
    {
        if (part == 1) engine.setRemoteSources ({ { kick, source }, { far2, std::make_shared<FakeSource> (450) } });
        if (part == 2) wire (engine, { audio (rackIn, id (1)), audio (id (1), rackOut), audio (kick, rackOut), audio (far2, rackOut) });
        if (part == 3) engine.setTaps ({ { rackOut, std::make_shared<Recorder>() }, { id (1), std::make_shared<Recorder>() } });
        if (part == 4) engine.setRemoteSources ({ { kick, source } });
        if (part == 5) engine.setTaps ({});
        if (part == 6) engine.remoteLatencyChanged();

        const auto block = runEngine (engine, silence (1024), 256);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, part * 1024, block, ch, 0, 1024);
    }

    CHECK_EQ (maxDeviationFromDelayed (out, other, 500), 0.0);
    CHECK (source->wellFormed);
}

TEST_CASE ("engine/remote/latency changes are followed")
{
    const auto other = makeImpulse (30000, 9000);
    const auto source = std::make_shared<FakeSource> (300, other);
    RackEngine engine;
    engine.setRemoteSources ({ { kick, source } });
    wire (engine, { audio (rackIn, rackOut), audio (kick, rackOut) });
    engine.prepare (kRate, 256, 2, 0);
    CHECK_EQ (engine.getTotalLatency(), 300);

    std::vector<int> reported;
    engine.onLatencyChanged = [&reported] (int l) { reported.push_back (l); };
    engine.remoteLatencyChanged();
    CHECK (reported.empty());
    source->latency = 1500;
    CHECK_EQ (engine.getNodeLatency (kick), 300);       // consistent with what plays until it is told
    engine.remoteLatencyChanged();
    CHECK (reported == std::vector<int> ({ 1500 }));
    CHECK_EQ (engine.getNodeLatency (kick), 1500);

    const auto out = runEngine (engine, makeImpulse (14000, 9000), 256);
    CHECK_EQ (peakIndex (out), 10500);
    CHECK_NEAR (out.getSample (0, 10500), 2.0, 1.0e-6);
    CHECK_NEAR (energyExcept (out, 0, 10500), 0.0, 1.0e-6);

    // nonsense from the other side does no harm; the classic modes don't listen
    source->latency = -5;
    engine.remoteLatencyChanged();
    CHECK_EQ (engine.getTotalLatency(), 0);
    engine.setRouting (Routing::serial);
    const auto reads = source->reads.load();
    source->latency = 900;
    engine.remoteLatencyChanged();
    runEngine (engine, makeNoise (1024), 256);
    CHECK_EQ (engine.getTotalLatency(), 0);
    CHECK_EQ (source->reads.load(), reads);
    engine.setRouting (Routing::wired);
    CHECK_EQ (engine.getTotalLatency(), 900);
}

//==============================================================================
TEST_CASE ("engine/remote/taps record every node in every routing mode and change nothing")
{
    const auto input = makeNoise (9000, 5), sidechain = makeNoise (9000, 6);

    for (auto mode : allModes)
    {
        for (auto blockSize : { 256, 100, 700 })
        {
            const auto what = juce::String (toString (mode)) + ", blocks of " + juce::String (blockSize);
            RackEngine plain, tapped;

            for (auto* e : { &plain, &tapped })
            {
                addEffects (*e);
                e->prepare (kRate, 256, 2, 2);      // the ports are known now
                e->setRouting (mode);
                e->prepare (kRate, 256, 2, 2);
            }

            std::map<NodeRef, std::shared_ptr<Recorder>> taps;
            for (auto n : { rackIn, rackSc, rackOut, id (1), id (2), id (3), id (4), id (5), id (6), id (99) })
                taps[n] = std::make_shared<Recorder>();
            tapped.setTaps ({ taps.begin(), taps.end() });

            juce::MidiBuffer notes, hostOutPlain, hostOutTapped;
            addNote (notes, 60, 40, 5000);
            const auto a = runEngine (plain, input, blockSize, &sidechain, &notes, &hostOutPlain);
            const auto b = runEngine (tapped, input, blockSize, &sidechain, &notes, &hostOutTapped);
            CHECK_MSG (maxDeviationFromDelayed (a, b, 0) == 0.0, what);
            CHECK (hostOutPlain.data == hostOutTapped.data);
            CHECK_EQ (plain.getTotalLatency(), tapped.getTotalLatency());

            const auto matches = [&] (NodeRef n, const juce::AudioBuffer<float>& expected)
            {
                auto recorded = taps[n]->recorded;
                recorded.setSize (2, expected.getNumSamples(), true);
                CHECK_MSG (maxDeviationFromDelayed (recorded, expected, 0) == 0.0, what + ", " + toString (n));
                CHECK (taps[n]->wellFormed);
            };

            matches (rackIn, input);
            matches (rackSc, sidechain);
            matches (rackOut, b);
            CHECK (taps[rackIn]->notes() == Notes ({ { 60, 40 }, { -60, 5000 } }));
            CHECK (taps[rackSc]->midi.isEmpty());
            CHECK (taps[rackOut]->midi.isEmpty());
            CHECK_EQ (taps[id (99)]->writes.load(), 0);

            // A plugin's output is that of a serial rack that ends with it.
            for (tr::wm::WindowId w = 1; w <= 6; ++w)
            {
                std::vector<tr::wm::WindowId> before;

                for (tr::wm::WindowId other = 1; other <= w; ++other)
                    if (other == w || mode == Routing::serial || mode == Routing::wired
                        || (mode == Routing::workspaces && (other == 1 || other == 3) == (w == 1 || w == 3) && other != 4 && w != 4))
                        before.push_back (other);

                if (w == 4 && mode == Routing::wired)
                {
                    matches (id (w), silence (9000));       // no audio ports, no audio
                    continue;
                }

                RackEngine reference;
                addEffects (reference, before);
                reference.prepare (kRate, 256, 2, 2);
                matches (id (w), runEngine (reference, input, blockSize, &sidechain));

                if (w != 4)     // (has no audio, so the audio that passes it isn't what its latency is about)
                    CHECK_EQ (tapped.getNodeLatency (id (w)), reference.getTotalLatency());
            }

            // MIDI lines up with the audio of the same tap
            const auto note = mode == Routing::serial || mode == Routing::wired ? 72 : 60;      // behind the MIDI tool
            CHECK (taps[id (1)]->notes() == Notes ({ { 60, 40 + 13 }, { -60, 5000 + 13 } }));
            CHECK (taps[id (4)]->notes() == Notes ({ { 72, 40 }, { -72, 5000 } }));
            const auto lag6 = tapped.getNodeLatency (id (6));
            CHECK_MSG (taps[id (6)]->notes() == Notes ({ { note, 40 + lag6 }, { -note, 5000 + lag6 } }), what);
        }
    }
}

TEST_CASE ("engine/remote/taps of an empty rack and of the instrument variant")
{
    for (auto mode : allModes)
    {
        RackEngine empty;
        empty.setRouting (mode);
        empty.prepare (kRate, 256, 2, 0);
        const auto in = std::make_shared<Recorder>(), sc = std::make_shared<Recorder>(), out = std::make_shared<Recorder>();
        empty.setTaps ({ { rackIn, in }, { rackSc, sc }, { rackOut, out } });
        const auto input = makeNoise (1000, 7);
        runEngine (empty, input, 1000);

        for (auto& tap : { in, out })
        {
            tap->recorded.setSize (2, 1000, true);
            CHECK_EQ (maxDeviationFromDelayed (tap->recorded, input, 0), 0.0);
        }

        CHECK_EQ (sc->writes.load(), 4);        // the host sends no sidechain: silence
        CHECK_EQ (sc->recorded.getMagnitude (0, 1000), 0.0f);

        RackEngine synth;
        synth.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
        synth.setRouting (mode);
        synth.prepare (kRate, 256, 0, 0);
        const auto keys = std::make_shared<Recorder>(), voice = std::make_shared<Recorder>();
        synth.setTaps ({ { rackIn, keys }, { id (1), voice } });
        juce::MidiBuffer notes;
        addNote (notes, 69, 100);
        const auto played = runEngine (synth, input, 256, nullptr, &notes);     // (the input is ignored)
        CHECK_EQ (keys->recorded.getMagnitude (0, 1000), 0.0f);
        CHECK (keys->notes() == Notes ({ { 69, 100 } }));
        voice->recorded.setSize (2, 1000, true);
        CHECK_EQ (maxDeviationFromDelayed (voice->recorded, played, 0), 0.0);
        CHECK_NEAR (played.getMagnitude (0, 1000), 0.25, 0.01);
    }
}

TEST_CASE ("engine/remote/the block time")
{
    struct Transport final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (playing);

            if (position >= 0)
                info.setTimeInSamples (position);

            return info;
        }

        juce::int64 position = -1;
        bool playing = false;
    };

    for (auto mode : { Routing::serial, Routing::wired })
    {
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Unity" }));
        engine.setRouting (mode);
        engine.prepare (kRate, 256, 2, 0);
        Transport transport;
        juce::AudioBuffer<float> io (2, 700);
        juce::MidiBuffer midiBuffer;
        io.clear();
        engine.process (io, nullptr, midiBuffer, nullptr, false);       // counted before anybody listens

        const auto tap = std::make_shared<Recorder>();
        engine.setTaps ({ { id (1), tap } });
        engine.process (io, nullptr, midiBuffer, nullptr, false);
        transport.position = 10000;
        engine.process (io, nullptr, midiBuffer, &transport, false);
        transport.playing = true;
        engine.process (io, nullptr, midiBuffer, &transport, true);

        engine.release();
        engine.process (io, nullptr, midiBuffer, &transport, true);     // not rendered, but counted
        engine.prepare (kRate, 256, 2, 0);
        engine.process (io, nullptr, midiBuffer, &transport, false);

        CHECK (tap->sizes == std::vector<int> ({ 256, 256, 188, 256, 256, 188, 256, 256, 188, 256, 256, 188 }));
        REQUIRE (tap->times.size() == 12);

        for (size_t i = 0; i < 12; ++i)
        {
            const auto& t = tap->times[i];
            const auto block = i / 3;
            const auto offset = (std::int64_t) (i % 3) * 256;
            CHECK_EQ (t.counter, (std::int64_t) (block == 3 ? 5 : block + 1) * 700 + offset);
            CHECK_EQ (t.hasPosition, block > 0);
            CHECK_EQ (t.playing, block > 1);
            CHECK_EQ (t.offline, block == 2);
            CHECK_EQ (t.hostPosition, block == 0 ? 0 : 10000 + (block > 1 ? offset : 0));
        }
    }
}

//==============================================================================
TEST_CASE ("engine/remote/objects are released on the message thread, also after a prepare elsewhere")
{
    alive = 0;
    releasedElsewhere = 0;

    {
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Unity" }));
        wire (engine, { audio (kick, id (1)), audio (id (1), rackOut) });
        engine.setRemoteSources ({ { kick, std::make_shared<FakeSource> (10) }, { far (kBass, rackIn), nullptr } });
        engine.setTaps ({ { id (1), std::make_shared<Recorder> (16) }, { kick, std::make_shared<Recorder> (16) } });    // the second: not ours
        CHECK_EQ (alive.load(), 2);

        std::thread ([&engine] { engine.prepare (kRate, 256, 2, 0); }).join();
        CHECK_EQ (alive.load(), 2);
        engine.setRemoteSources ({});
        CHECK_EQ (alive.load(), 1);
        engine.setTaps ({});
        CHECK_EQ (alive.load(), 0);
        engine.setRemoteSources ({ { kick, std::make_shared<FakeSource> (10) } });
        engine.setRouting (Routing::serial);
        CHECK_EQ (alive.load(), 1);
        engine.setTaps ({ { rackOut, std::make_shared<Recorder> (16) } });
    }

    CHECK_EQ (alive.load(), 0);
    CHECK_EQ (releasedElsewhere.load(), 0);
}

TEST_CASE ("engine/remote/swapping sources and taps while the audio thread runs (stress, ~2 s)")
{
    alive = 0;
    releasedElsewhere = 0;
    int operations = 0;
    std::atomic<int> blocks { 0 };
    std::atomic<bool> stop { false }, nonFinite { false };

    {
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "A", .latency = 100, .sidechain = true }));
        engine.addPlugin (2, hostFake ({ .name = "B", .midiOut = true }));
        engine.addPlugin (3, hostFake ({ .name = "Synth", .instrument = true }));
        engine.prepare (kRate, 256, 2, 0);
        const auto bass = far (kBass, rackOut);
        const std::vector<Wire> wires { audio (rackIn, id (1)), side (kick, id (1)), audio (bass, id (2)), audio (id (1), id (2)), midi (kick, id (2)),
                                        midi (id (2), id (3)), midi (rackIn, id (3)), audio (id (2), rackOut), audio (id (3), rackOut) };
        wire (engine, wires);

        std::thread audioThread ([&]
        {
            juce::AudioBuffer<float> io (2, 700);
            juce::MidiBuffer midiBuffer;
            midiBuffer.ensureSize (4096);
            juce::Random random (99);

            for (int n = 0; ! stop.load(); ++n)
            {
                const auto size = n % 5 == 0 ? 700 : 256;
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

        juce::Random random (4);
        std::map<NodeRef, std::shared_ptr<RemoteSource>> sources;
        std::map<NodeRef, std::shared_ptr<TapSink>> taps;
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;
        const NodeRef local[] = { rackIn, rackSc, rackOut, id (1), id (2), id (3), id (4) };

        while (juce::Time::getMillisecondCounterHiRes() < deadline)
        {
            switch (random.nextInt (6))
            {
                case 0:
                case 1:
                {
                    auto source = std::make_shared<FakeSource> (random.nextInt (2000));
                    addNote (source->events, 40, random.nextInt (100000));
                    sources[random.nextBool() ? kick : bass] = random.nextInt (4) > 0 ? source : nullptr;
                    engine.setRemoteSources (sources);
                    break;
                }

                case 2:
                    if (const auto it = sources.find (kick); it != sources.end() && it->second != nullptr)
                        static_cast<FakeSource&> (*it->second).latency = random.nextInt (2000);

                    engine.remoteLatencyChanged();
                    break;

                case 3:
                case 4:
                    taps[local[random.nextInt (7)]] = random.nextInt (3) > 0 ? std::make_shared<Recorder> (16) : nullptr;
                    engine.setTaps (taps);
                    break;

                case 5:
                    engine.setRouting (allModes[juce::jmin (3, random.nextInt (8))]);
                    break;
            }

            ++operations;

            if (engine.getRouting() == Routing::wired)
                CHECK_EQ (engine.getTotalLatency(), engine.getArrivalLatency (rackOut));
        }

        stop = true;
        audioThread.join();
    }

    TEST_INFO (juce::String (operations) + " changes, " + juce::String (blocks.load()) + " blocks processed");
    CHECK (! nonFinite.load());
    CHECK_GT (operations, 100);
    CHECK_GT (blocks.load(), 100);
    CHECK_EQ (alive.load(), 0);
    CHECK_EQ (releasedElsewhere.load(), 0);
}
