// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EngineTestUtils.h"

#include <thread>

using namespace tr::test;
using namespace tr::test::enginetest;

namespace
{
    struct TestPlayHead final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm (128.0);
            info.setIsPlaying (true);
            return info;
        }
    };
}

//==============================================================================
TEST_CASE ("engine/rack/empty rack passes audio through with zero latency")
{
    RackEngine engine;
    engine.prepare (kRate, 512, 2, 0);

    CHECK (engine.isPrepared());
    CHECK_EQ (engine.getTotalLatency(), 0);
    CHECK_EQ (engine.getSampleRate(), kRate);
    CHECK_EQ (engine.getMaxBlockSize(), 512);
    CHECK (engine.getPluginIds().empty());

    auto input = makeNoise (4096);
    const auto out = runEngine (engine, input, 512);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-9);

    for (auto r : { Routing::parallel, Routing::workspaces })
    {
        engine.setRouting (r);
        const auto out2 = runEngine (engine, input, 300);
        CHECK_NEAR (maxDeviationFromDelayed (out2, input, 0), 0.0, 1.0e-9);
    }
}

TEST_CASE ("engine/rack/serial chain multiplies gains and sums latencies")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 10, .gain = 0.5f }));
    engine.addPlugin (2, hostFake ({ .name = "B", .latency = 20, .gain = 0.5f }));
    engine.prepare (kRate, 256, 2, 0);

    CHECK_EQ (engine.getRouting(), Routing::serial);
    CHECK_EQ (engine.getTotalLatency(), 30);

    auto input = makeImpulse (2048, 100);
    const auto out = runEngine (engine, input, 256);
    CHECK_EQ (peakIndex (out), 130);
    CHECK_NEAR (out.getSample (0, 130), 0.25, 1.0e-7);
    CHECK_NEAR (out.getSample (1, 130), 0.25, 1.0e-7);
    CHECK_NEAR (energyExcept (out, 0, 130), 0.0, 1.0e-7);
}

TEST_CASE ("engine/rack/parallel branches are aligned to the longest latency")
{
    RackEngine engine;
    engine.setRouting (Routing::parallel);
    engine.addPlugin (1, hostFake ({ .name = "Zero" }));
    engine.addPlugin (2, hostFake ({ .name = "Hundred", .latency = 100 }));
    engine.addPlugin (3, hostFake ({ .name = "ThreeHundred", .latency = 300 }));
    engine.prepare (kRate, 512, 2, 0);

    CHECK_EQ (engine.getTotalLatency(), 300);

    auto input = makeImpulse (4096, 50);
    const auto out = runEngine (engine, input, 512);
    CHECK_EQ (peakIndex (out), 350);
    CHECK_NEAR (out.getSample (0, 350), 3.0, 1.0e-6);   // summed, not normalised
    CHECK_NEAR (out.getSample (1, 350), 3.0, 1.0e-6);
    CHECK_NEAR (energyExcept (out, 0, 350), 0.0, 1.0e-6);
    CHECK_NEAR (energyExcept (out, 1, 350), 0.0, 1.0e-6);
}

TEST_CASE ("engine/rack/adding a parallel branch doesn't glitch the others")
{
    RackEngine engine;
    engine.setRouting (Routing::parallel);
    engine.addPlugin (1, hostFake ({ .name = "Dry" }));
    engine.addPlugin (2, hostFake ({ .name = "MutedLookahead", .latency = 100, .gain = 0.0f }));
    engine.prepare (kRate, 256, 2, 0);

    auto input = makeNoise (256 * 40, 23);
    juce::AudioBuffer<float> out (2, input.getNumSamples()), io (2, 256);
    juce::MidiBuffer midi;

    for (int b = 0; b < 40; ++b)
    {
        if (b == 20)
            engine.addPlugin (3, hostFake ({ .name = "MutedShort", .latency = 50, .gain = 0.0f }));

        for (int ch = 0; ch < 2; ++ch)
            io.copyFrom (ch, 0, input, ch, b * 256, 256);

        engine.process (io, nullptr, midi, nullptr, false);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, b * 256, io, ch, 0, 256);
    }

    CHECK_EQ (engine.getTotalLatency(), 100);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 100), 0.0, 1.0e-7);
}

TEST_CASE ("engine/rack/parallel sums branch outputs")
{
    RackEngine engine;
    engine.setRouting (Routing::parallel);
    engine.addPlugin (1, hostFake ({ .name = "Full" }));
    engine.addPlugin (2, hostFake ({ .name = "Half", .gain = 0.5f }));
    engine.prepare (kRate, 256, 2, 0);

    auto input = makeNoise (4096, 21);
    const auto out = runEngine (engine, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0, 1.5f), 0.0, 1.0e-6);
}

TEST_CASE ("engine/rack/workspaces routing: serial per workspace, summed and aligned")
{
    RackEngine engine;
    engine.setRouting (Routing::workspaces);
    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 10, .gain = 0.5f }));
    engine.addPlugin (2, hostFake ({ .name = "B", .latency = 10, .gain = 0.5f }));
    engine.addPlugin (3, hostFake ({ .name = "C", .latency = 50 }));
    engine.setPluginWorkspace (1, 1);
    engine.setPluginWorkspace (2, 1);
    engine.setPluginWorkspace (3, 2);
    engine.prepare (kRate, 256, 2, 0);

    CHECK_EQ (engine.getTotalLatency(), 50);   // max (10 + 10, 50)

    auto input = makeImpulse (2048, 0);
    const auto out = runEngine (engine, input, 256);
    CHECK_EQ (peakIndex (out), 50);
    CHECK_NEAR (out.getSample (0, 50), 1.25, 1.0e-6);
    CHECK_NEAR (energyExcept (out, 0, 50), 0.0, 1.0e-6);

    // moving C into workspace 1 makes one serial chain of all three
    engine.setPluginWorkspace (3, 1);
    CHECK_EQ (engine.getTotalLatency(), 70);
    const auto out2 = runEngine (engine, makeImpulse (2048, 0), 256);
    CHECK_EQ (peakIndex (out2), 70);
    CHECK_NEAR (out2.getSample (0, 70), 0.25, 1.0e-6);

    // unknown workspaces default to 1; the special workspace (-98) sorts first and still sums
    engine.setPluginWorkspace (2, tr::wm::kSpecialWorkspace);
    CHECK_EQ (engine.getTotalLatency(), 60);
}

TEST_CASE ("engine/rack/routing changes update the latency and notify")
{
    RackEngine engine;
    juce::Array<int> reported;
    engine.onLatencyChanged = [&reported] (int l) { reported.add (l); };

    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 100 }));
    engine.addPlugin (2, hostFake ({ .name = "B", .latency = 40 }));
    engine.prepare (kRate, 256, 2, 0);
    CHECK_EQ (engine.getTotalLatency(), 140);

    engine.setRouting (Routing::parallel);
    CHECK_EQ (engine.getRouting(), Routing::parallel);
    CHECK_EQ (engine.getTotalLatency(), 100);

    engine.setRouting (Routing::workspaces);   // both in workspace 1
    CHECK_EQ (engine.getTotalLatency(), 140);

    auto removed = engine.removePlugin (1);
    CHECK (removed != nullptr);
    CHECK_EQ (engine.getTotalLatency(), 40);

    REQUIRE (reported.size() >= 4);
    CHECK_EQ (reported.getLast(), 40);
    CHECK (reported.contains (140));
    CHECK (reported.contains (100));
    CHECK (reported.contains (40));

    CHECK_EQ (juce::String (tr::engine::toString (Routing::workspaces)), juce::String ("workspaces"));
    CHECK (tr::engine::parseRouting (" Parallel ") == Routing::parallel);
    CHECK (! tr::engine::parseRouting ("diagonal").has_value());
}

TEST_CASE ("engine/rack/chain order operations")
{
    RackEngine engine;
    for (tr::wm::WindowId id = 1; id <= 4; ++id)
        engine.addPlugin (id, hostFake ({ .name = "P" + juce::String ((int) id) }));

    engine.addPlugin (9, hostFake ({ .name = "Front" }), 0);
    engine.addPlugin (8, hostFake ({ .name = "Middle" }), 2);

    using Ids = std::vector<tr::wm::WindowId>;
    CHECK (engine.getChainOrder() == Ids ({ 9, 1, 8, 2, 3, 4 }));
    CHECK (engine.getPluginIds() == engine.getChainOrder());
    CHECK_EQ (engine.getChainIndex (8), 2);
    CHECK_EQ (engine.getChainIndex (77), -1);
    CHECK (engine.getPlugin (8) != nullptr);
    CHECK (engine.getPlugin (77) == nullptr);
    CHECK_EQ (engine.getPlugin (8)->getName(), juce::String ("Middle"));

    CHECK (! engine.setChainOrder ({ 1, 2, 3 }));                 // wrong size
    CHECK (! engine.setChainOrder ({ 1, 2, 3, 4, 8, 8 }));        // duplicate
    CHECK (! engine.setChainOrder ({ 1, 2, 3, 4, 8, 77 }));       // unknown
    CHECK (engine.getChainOrder() == Ids ({ 9, 1, 8, 2, 3, 4 }));

    CHECK (engine.setChainOrder ({ 4, 3, 2, 1, 8, 9 }));
    CHECK (engine.getChainOrder() == Ids ({ 4, 3, 2, 1, 8, 9 }));

    CHECK (engine.moveInChain (4, 1));
    CHECK (engine.getChainOrder() == Ids ({ 3, 4, 2, 1, 8, 9 }));
    CHECK (engine.moveInChain (1, -10));
    CHECK (engine.getChainOrder() == Ids ({ 1, 3, 4, 2, 8, 9 }));
    CHECK (! engine.moveInChain (9, 1));                           // already last
    CHECK (! engine.moveInChain (77, 1));

    CHECK (engine.removePlugin (77) == nullptr);
    auto p = engine.removePlugin (4);
    REQUIRE (p != nullptr);
    CHECK_EQ (p->getName(), juce::String ("P4"));
    CHECK (engine.getChainOrder() == Ids ({ 1, 3, 2, 8, 9 }));
}

TEST_CASE ("engine/rack/MIDI flows down a serial chain; parallel branches get the original")
{
    juce::MidiBuffer notes;
    notes.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 3);

    FakePlugin* recorder = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Transposer", .midiOut = true }));
    engine.addPlugin (2, hostFake ({ .name = "Recorder" }, &recorder));
    engine.prepare (kRate, 256, 2, 0);

    juce::MidiBuffer out;
    runEngine (engine, makeNoise (256), 256, nullptr, &notes, &out);
    CHECK (recorder->getNotesSeen() == std::vector<int> ({ 72 }));
    REQUIRE (out.getNumEvents() == 1);
    CHECK_EQ ((*out.begin()).getMessage().getNoteNumber(), 72);
    CHECK_EQ ((*out.begin()).samplePosition, 3);

    recorder->clearNotesSeen();
    engine.setChainOrder ({ 2, 1 });
    runEngine (engine, makeNoise (256), 256, nullptr, &notes);
    CHECK (recorder->getNotesSeen() == std::vector<int> ({ 60 }));

    recorder->clearNotesSeen();
    engine.setChainOrder ({ 1, 2 });
    engine.setRouting (Routing::parallel);
    juce::MidiBuffer parallelOut;
    runEngine (engine, makeNoise (256), 256, nullptr, &notes, &parallelOut);
    CHECK (recorder->getNotesSeen() == std::vector<int> ({ 60 }));
    REQUIRE (parallelOut.getNumEvents() == 1);
    CHECK_EQ ((*parallelOut.begin()).getMessage().getNoteNumber(), 60);
}

TEST_CASE ("engine/rack/instrument variant starts from silence")
{
    RackEngine engine;
    engine.prepare (kRate, 512, 0, 0);

    auto noise = makeNoise (2048, 31);
    const auto empty = runEngine (engine, noise, 512);
    // (channel, start, num): the two-argument overload is (start, num) over all channels
    CHECK_NEAR (empty.getMagnitude (0, 0, 2048), 0.0, 1.0e-9);
    CHECK_NEAR (empty.getMagnitude (1, 0, 2048), 0.0, 1.0e-9);

    engine.addPlugin (1, hostFake ({ .name = "Synth", .instrument = true }));
    engine.addPlugin (2, hostFake ({ .name = "Fx", .gain = 0.5f }));

    const auto quiet = runEngine (engine, noise, 512);
    CHECK_NEAR (quiet.getMagnitude (0, 2048), 0.0, 1.0e-9);

    juce::MidiBuffer notes;
    notes.addEvent (juce::MidiMessage::noteOn (1, 57, 1.0f), 0);
    const auto played = runEngine (engine, noise, 512, nullptr, &notes);
    CHECK_NEAR (played.getMagnitude (0, 2048), 0.125, 0.01);
    CHECK (allFinite (played));
}

TEST_CASE ("engine/rack/mono input is duplicated to both channels")
{
    RackEngine engine;
    engine.prepare (kRate, 256, 1, 0);

    juce::AudioBuffer<float> io (2, 256);
    io.clear();
    juce::FloatVectorOperations::fill (io.getWritePointer (0), 0.3f, 256);
    juce::MidiBuffer midi;
    engine.process (io, nullptr, midi, nullptr, false);
    CHECK_NEAR (io.getSample (1, 100), 0.3, 1.0e-7);
}

TEST_CASE ("engine/rack/any block size 1..3000, also above maxBlockSize, with MIDI split")
{
    const int sizes[] = { 1, 2, 3, 7, 64, 255, 256, 257, 511, 512, 513, 1000, 2048, 3000 };

    for (auto size : sizes)
    {
        FakePlugin* a = nullptr;
        RackEngine engine;
        engine.addPlugin (1, hostFake ({ .name = "Delay7", .latency = 7 }, &a));
        engine.addPlugin (2, hostFake ({ .name = "Unity" }));
        engine.prepare (kRate, 512, 2, 0);

        auto input = makeNoise (9000, size);
        const auto out = runEngine (engine, input, size);
        const auto deviation = maxDeviationFromDelayed (out, input, 7);
        CHECK_MSG (deviation < 1.0e-7, "block size " + juce::String (size) + ": deviation " + juce::String (deviation));
        CHECK_LE (a->getMaxBlockSizeSeen(), 512);
    }

    // MIDI split by sample position inside a 3000-sample block
    RackEngine engine;
    FakePlugin* recorder = nullptr;
    engine.addPlugin (1, hostFake ({ .name = "Transposer", .midiOut = true }));
    engine.addPlugin (2, hostFake ({ .name = "Recorder" }, &recorder));
    engine.prepare (kRate, 512, 2, 0);

    juce::MidiBuffer in, out;
    in.addEvent (juce::MidiMessage::noteOn (1, 50, 1.0f), 0);
    in.addEvent (juce::MidiMessage::noteOn (1, 51, 1.0f), 511);
    in.addEvent (juce::MidiMessage::noteOn (1, 52, 1.0f), 512);
    in.addEvent (juce::MidiMessage::noteOn (1, 53, 1.0f), 2000);
    in.addEvent (juce::MidiMessage::noteOn (1, 54, 1.0f), 2999);
    runEngine (engine, makeNoise (3000), 3000, nullptr, &in, &out);

    std::vector<std::pair<int, int>> events;
    for (const auto meta : out)
        events.emplace_back (meta.samplePosition, meta.getMessage().getNoteNumber());

    using Events = std::vector<std::pair<int, int>>;
    CHECK (events == Events ({ { 0, 62 }, { 511, 63 }, { 512, 64 }, { 2000, 65 }, { 2999, 66 } }));
    CHECK (recorder->getNotesSeen() == std::vector<int> ({ 62, 63, 64, 65, 66 }));
    CHECK_LE (recorder->getMaxBlockSizeSeen(), 512);
}

TEST_CASE ("engine/rack/latency change of a hosted plugin reaches onLatencyChanged")
{
    FakePlugin* a = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 10 }, &a));
    engine.addPlugin (2, hostFake ({ .name = "B", .latency = 5 }));
    engine.prepare (kRate, 256, 2, 0);

    int last = -1, calls = 0;
    engine.onLatencyChanged = [&] (int l) { last = l; ++calls; };

    a->setLatency (256);
    pumpMessages (50);

    CHECK_EQ (calls, 1);
    CHECK_EQ (last, 261);
    CHECK_EQ (engine.getTotalLatency(), 261);
    CHECK_EQ (engine.getPlugin (1)->getLatencySamples(), 256);

    // the new compensation is exact
    auto input = makeImpulse (4096, 100);
    runEngine (engine, makeNoise (2048, 1, 0.0f), 256);
    const auto out = runEngine (engine, input, 256);
    CHECK_EQ (peakIndex (out), 361);

    // explicit refresh without a change does not notify again
    engine.refreshLatencies();
    CHECK_EQ (calls, 1);

    // a removed plugin no longer drives the engine
    FakePlugin* b = nullptr;
    engine.addPlugin (3, hostFake ({ .name = "C" }, &b));
    auto removed = engine.removePlugin (3);
    b->setLatency (999);
    pumpMessages (30);
    CHECK_EQ (engine.getTotalLatency(), 261);
}

TEST_CASE ("engine/rack/removed plugins are no longer processed")
{
    FakePlugin* a = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A" }, &a));
    engine.prepare (kRate, 256, 2, 0);

    runEngine (engine, makeNoise (1024), 256);
    CHECK_EQ (a->getProcessCount(), 4);

    auto removed = engine.removePlugin (1);
    runEngine (engine, makeNoise (1024), 256);
    CHECK_EQ (a->getProcessCount(), 4);
    CHECK (removed->isPrepared());
}

TEST_CASE ("engine/rack/addPlugin prepares, prepare re-prepares, release releases")
{
    FakePlugin* a = nullptr;
    FakePlugin* b = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Early" }, &a));
    CHECK_EQ (a->getPrepareCount(), 0);
    CHECK (! engine.getPlugin (1)->isPrepared());

    engine.prepare (44100.0, 128, 2, 2);
    CHECK_EQ (a->getPrepareCount(), 1);

    engine.addPlugin (2, hostFake ({ .name = "Late", .sidechain = true }, &b));
    CHECK_EQ (b->getPrepareCount(), 1);
    CHECK_EQ (b->getPreparedSampleRate(), 44100.0);
    CHECK (engine.getPlugin (2)->hasSidechainInput());

    engine.prepare (96000.0, 64, 2, 0);
    CHECK_EQ (a->getPreparedSampleRate(), 96000.0);
    CHECK (! engine.getPlugin (2)->hasSidechainInput());

    engine.release();
    CHECK (! engine.isPrepared());
    CHECK (! engine.getPlugin (1)->isPrepared());

    auto input = makeNoise (256);
    const auto out = runEngine (engine, input, 256);   // unprepared: pass-through
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-9);
}

TEST_CASE ("engine/rack/sidechain is forwarded to plugins")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Ducker", .gain = 0.0f, .sidechain = true }));
    engine.prepare (kRate, 256, 2, 2);

    auto input = makeNoise (1024, 3);
    auto sc = makeNoise (1024, 4);
    const auto out = runEngine (engine, input, 256, &sc);
    // gain 0 on the main signal: the output is the sidechain mean on both channels
    CHECK_NEAR (out.getSample (0, 500), 0.5 * (sc.getSample (0, 500) + sc.getSample (1, 500)), 1.0e-6);
    CHECK_NEAR (out.getSample (1, 500), out.getSample (0, 500), 1.0e-9);

    // block larger than maxBlockSize: the sidechain is split too
    const auto out2 = runEngine (engine, input, 1024, &sc);
    CHECK_NEAR (out2.getSample (0, 900), 0.5 * (sc.getSample (0, 900) + sc.getSample (1, 900)), 1.0e-6);
}

TEST_CASE ("engine/rack/play head and non-realtime flag are forwarded")
{
    FakePlugin* a = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A" }, &a));
    engine.prepare (kRate, 256, 2, 0);

    TestPlayHead playHead;
    runEngine (engine, makeNoise (256), 256, nullptr, nullptr, nullptr, &playHead, true);
    CHECK (a->getPlayHeadSeen() == &playHead);
    CHECK (a->isNonRealtimeSeen());
}

TEST_CASE ("engine/rack/bypass in a chain keeps the total latency constant")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 40, .gain = 0.5f }));
    engine.addPlugin (2, hostFake ({ .name = "B", .latency = 60, .gain = 0.5f }));
    engine.prepare (kRate, 256, 2, 0);

    engine.getPlugin (1)->setBypassed (true);
    CHECK_EQ (engine.getTotalLatency(), 100);
    runEngine (engine, makeNoise (4800, 1, 0.0f), 256);

    const auto out = runEngine (engine, makeImpulse (2048, 10), 256);
    CHECK_EQ (peakIndex (out), 110);
    CHECK_NEAR (out.getSample (0, 110), 0.5, 1.0e-6);
}

TEST_CASE ("engine/rack/a crashing plugin is isolated and the rack keeps running")
{
    FakePlugin* crashy = nullptr;
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Gain", .gain = 0.5f }));
    engine.addPlugin (2, hostFake ({ .name = "Crashy", .latency = 8, .crashOnProcess = true }, &crashy));
    engine.addPlugin (3, hostFake ({ .name = "Gain2", .gain = 0.5f }));
    engine.prepare (kRate, 256, 2, 0);

    auto input = makeNoise (4096, 41);
    const auto out = runEngine (engine, input, 256);

    CHECK (engine.getPlugin (2)->hasCrashed());
    CHECK (! engine.getPlugin (1)->hasCrashed());
    CHECK_EQ (engine.getTotalLatency(), 8);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 8, 0.25f), 0.0, 1.0e-6);
    CHECK (allFinite (out));
}

TEST_CASE ("engine/rack/busy plan lock passes the input through")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "Mute", .gain = 0.0f }));
    engine.prepare (kRate, 256, 2, 0);

    struct Context
    {
        RackEngine* engine;
        juce::AudioBuffer<float>* io;
        bool sawPlugin;
    };

    juce::AudioBuffer<float> io = makeNoise (256, 5);
    const auto copy = io;
    Context ctx { &engine, &io, false };

    const auto ran = engine.callWithPlanLocked ([] (void* c, RackEngine& e)
    {
        auto& context = *static_cast<Context*> (c);
        context.sawPlugin = e.findLivePlugin (1) != nullptr && e.findLivePlugin (2) == nullptr;
        juce::MidiBuffer midi;
        e.process (*context.io, nullptr, midi, nullptr, false);   // try-lock fails: unchanged
    }, &ctx);

    CHECK (ran);
    CHECK (ctx.sawPlugin);
    CHECK_NEAR (maxDeviationFromDelayed (io, copy, 0), 0.0, 1.0e-9);

    juce::MidiBuffer midi;
    engine.process (io, nullptr, midi, nullptr, false);   // not busy: the muting plugin runs
    CHECK_NEAR (io.getMagnitude (0, 256), 0.0, 1.0e-9);
}

TEST_CASE ("engine/rack/load meter is sane")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "A", .latency = 100 }));
    engine.addPlugin (2, hostFake ({ .name = "B" }));
    engine.prepare (kRate, 512, 2, 0);

    CHECK_NEAR (engine.getLoad(), 0.0, 1.0e-9);
    runEngine (engine, makeNoise (48000), 512);
    const auto load = engine.getLoad();
    TEST_INFO ("load after 1 s of audio: " + juce::String (load, 5));
    CHECK (std::isfinite (load));
    CHECK_GE (load, 0.0f);
    CHECK_LT (load, 0.5f);
}

TEST_CASE ("engine/rack/structure changes while the audio thread runs (stress, ~2 s)")
{
    RackEngine engine;
    engine.prepare (kRate, 256, 2, 2);

    std::atomic<bool> stop { false }, nonFinite { false };
    std::atomic<int> blocks { 0 };

    std::thread audio ([&]
    {
        juce::AudioBuffer<float> io (2, 256), sc (2, 256);
        juce::MidiBuffer midi;
        midi.ensureSize (4096);
        juce::Random random (99);
        int n = 0;

        while (! stop.load())
        {
            const auto size = (n++ % 5 == 0) ? 700 : 256;   // sometimes larger than maxBlockSize
            io.setSize (2, size, false, false, true);
            sc.setSize (2, size, false, false, true);
            fillNoise (io, random, 0.1f);
            fillNoise (sc, random, 0.1f);
            midi.clear();
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.5f), 0);
            midi.addEvent (juce::MidiMessage::noteOff (1, 60), size - 1);
            engine.process (io, &sc, midi, nullptr, false);

            if (! allFinite (io))
                nonFinite = true;

            ++blocks;
        }
    });

    juce::Random random (7);
    tr::wm::WindowId nextId = 1;
    std::vector<std::pair<tr::wm::WindowId, FakePlugin*>> live;
    int operations = 0;
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 2000.0;

    while (juce::Time::getMillisecondCounterHiRes() < deadline)
    {
        const auto op = random.nextInt (10);

        if (op <= 2 && live.size() < 8)
        {
            Spec spec;
            spec.name = "S" + juce::String ((int) nextId);
            spec.latency = random.nextInt (400);
            spec.gain = 0.5f + random.nextFloat() * 0.5f;
            spec.midiOut = random.nextInt (4) == 0;
            spec.instrument = random.nextInt (6) == 0;
            spec.sidechain = random.nextBool();
            spec.mono = random.nextInt (5) == 0;
            FakePlugin* raw = nullptr;
            engine.addPlugin (nextId, hostFake (spec, &raw), random.nextInt ((int) live.size() + 2) - 1);
            live.emplace_back (nextId++, raw);
        }
        else if (op == 3 && ! live.empty())
        {
            const auto index = (size_t) random.nextInt ((int) live.size());
            auto removed = engine.removePlugin (live[index].first);
            live.erase (live.begin() + (long) index);
            removed.reset();   // destroyed on this thread while audio keeps running
        }
        else if (op == 4 && ! live.empty())
        {
            engine.moveInChain (live[(size_t) random.nextInt ((int) live.size())].first, random.nextInt (5) - 2);
        }
        else if (op == 5)
        {
            const Routing routings[] = { Routing::serial, Routing::parallel, Routing::workspaces };
            engine.setRouting (routings[random.nextInt (3)]);
        }
        else if (op == 6 && ! live.empty())
        {
            engine.setPluginWorkspace (live[(size_t) random.nextInt ((int) live.size())].first, 1 + random.nextInt (3));
        }
        else if (op == 7 && ! live.empty())
        {
            auto* p = engine.getPlugin (live[(size_t) random.nextInt ((int) live.size())].first);
            p->setBypassed (random.nextBool());
            p->setMix (random.nextFloat());
            p->setGainDb (random.nextFloat() * 12.0f - 6.0f);
        }
        else if (op == 8 && ! live.empty())
        {
            live[(size_t) random.nextInt ((int) live.size())].second->setLatency (random.nextInt (12000));
            engine.refreshLatencies();
        }
        else
        {
            auto order = engine.getChainOrder();
            std::reverse (order.begin(), order.end());
            engine.setChainOrder (order);
            pumpMessages (1);
        }

        ++operations;
    }

    stop = true;
    audio.join();

    TEST_INFO (juce::String (operations) + " structure changes, " + juce::String (blocks.load()) + " blocks processed");
    CHECK (! nonFinite.load());
    CHECK_GT (blocks.load(), 100);
    CHECK_GT (operations, 100);

    int expected = 0;   // engine totals still match the plugins
    for (auto id : engine.getChainOrder())
        expected += engine.getRouting() == Routing::serial ? engine.getPlugin (id)->getLatencySamples() : 0;

    if (engine.getRouting() == Routing::serial)
        CHECK_EQ (engine.getTotalLatency(), expected);
}
