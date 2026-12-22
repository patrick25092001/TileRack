// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionLinkUtils.h"

// Audio, sidechain and MIDI from one session to another through shared memory, processed like a DAW does it.

using namespace tr;
using namespace tr::test;
using namespace tr::test::sessiontest;
using namespace tr::engine;

namespace
{
    std::vector<Spec> specs()
    {
        return {
            { .name = "Late", .latency = 100, .acceptsMidi = false },
            { .name = "Half", .gain = 0.5f, .acceptsMidi = false },
            { .name = "Later", .latency = 37, .acceptsMidi = false },
            { .name = "Arp", .midiOut = true },
            { .name = "Synth", .instrument = true },
            { .name = "Ducker", .sidechain = true, .acceptsMidi = false },
        };
    }

    constexpr int kLength = kBlock * 200;
    constexpr int kSettled = kBlock * 60;       // aligned and faded in by then

    using Expected = std::function<float (int sample, int channel)>;

    /** The largest deviation of a rack's output from what it should be, each sample 'latency' late. */
    double deviation (const Rack& r, int from, int to, const Expected& expected, int latency)
    {
        double worst = 0.0;

        for (int ch = 0; ch < 2; ++ch)
            for (int i = from; i < to; ++i)
                worst = juce::jmax (worst, (double) std::abs (r.output.getSample (ch, i) - expected (i - latency, ch)));

        return worst;
    }

    float in (const Rack& r, int sample, int channel)   { return r.input.getSample (channel, sample); }
}

TEST_CASE ("session/link audio: a wire between two racks is exactly aligned, whoever is processed first")
{
    for (const auto senderFirst : { true, false })
    {
        Project project (specs());
        auto& a = project.add();
        auto& b = project.add();
        project.load (a, "Late");
        project.load (a, "Later");
        project.load (b, "Half");
        project.prepare();
        REQUIRE (project.settle());
        CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " out"));
        REQUIRE (project.settle());

        // b = its own chain + what a has after its first plugin, both as late as the wire makes them.
        const auto latency = 100 + kBlock;
        CHECK_EQ (a.latency(), 137);
        CHECK_EQ (b.latency(), latency);
        CHECK_EQ (b.self().incoming[0].latency, latency);

        project.makeInputs (kLength);
        const auto order = senderFirst ? std::vector<Rack*> { &a, &b } : std::vector<Rack*> { &b, &a };
        project.play (kLength / 2, order);
        CHECK (waitUntil ([&] { return b.wireState() == CrossWireState::active; }));
        CHECK (waitUntil ([&] { return a.sees (b.id())->incoming[0].state == CrossWireState::active; }));
        project.play (kLength, order);

        CHECK_NEAR (deviation (b, kSettled, kLength, [&] (int i, int ch) { return 0.5f * in (b, i, ch) + in (a, i, ch); }, latency), 0.0, 1.0e-6);
        CHECK_NEAR (deviation (a, 1000, kLength, [&] (int i, int ch) { return in (a, i, ch); }, 137), 0.0, 1.0e-6);     // not touched
    }
}

TEST_CASE ("session/link audio: sidechain into another rack, also from a rack in a classic mode's output")
{
    Project project (specs());
    auto& kick = project.add();
    auto& bass = project.add();
    project.load (kick, "Half");
    project.load (kick, "Late");
    project.load (bass, "Ducker");
    project.prepare();
    REQUIRE (project.settle());
    CHECK (bass.session->dispatchLine ("wire " + kick.ref ("out") + " id:1 sidechain"));
    REQUIRE (project.settle());

    const auto latency = 100 + kBlock;
    CHECK (kick.session->getEngine().getRouting() == Routing::serial);
    CHECK_EQ (bass.latency(), latency);
    project.makeInputs (kLength);
    project.play (kLength, { &bass, &kick });

    CHECK_NEAR (deviation (bass, kSettled, kLength, [&] (int i, int ch)
                           { return in (bass, i, ch) + 0.25f * (in (kick, i, 0) + in (kick, i, 1)); }, latency), 0.0, 1.0e-6);

    // The kick's track is frozen: silence instead of a stuck loop, and everything is back afterwards.
    CHECK_EQ (bass.wireState() == CrossWireState::active, true);
    kick.processed = false;
    project.head.position = 0;
    project.play (kLength / 2, { &kick, &bass });
    CHECK_NEAR (deviation (bass, kLength / 4, kLength / 2 - kBlock, [&] (int i, int ch) { return in (bass, i, ch); }, latency), 0.0, 1.0e-6);
    CHECK (waitUntil ([&] { return bass.wireState() == CrossWireState::waiting; }));
    kick.processed = true;
    project.play (kLength, { &kick, &bass });
    CHECK_NEAR (deviation (bass, kLength / 2 + kSettled / 2, kLength, [&] (int i, int ch)
                           { return in (bass, i, ch) + 0.25f * (in (kick, i, 0) + in (kick, i, 1)); }, latency), 0.0, 1.0e-6);
}

TEST_CASE ("session/link audio: MIDI from one rack plays an instrument in another")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add (true, true);     // the instrument variant
    project.load (a, "Arp");
    project.load (b, "Synth");
    project.prepare();
    REQUIRE (project.settle());
    CHECK (b.session->dispatchLine ("unwire in id:1 midi"));
    CHECK_EQ (a.ask (a.id(), "wire id:1 " + b.ref ("id:1") + " midi"), juce::String());
    REQUIRE (project.settle());
    CHECK_EQ (b.latency(), kBlock);

    project.makeInputs (kLength);
    const auto on = kSettled + 77, off = kSettled + 5000;
    a.notes.emplace (on, juce::MidiMessage::noteOn (1, 60, 0.8f));
    a.notes.emplace (off, juce::MidiMessage::noteOff (1, 60));
    project.play (kLength, { &a, &b });

    REQUIRE (b.fake (1) != nullptr);
    CHECK (b.fake (1)->getNotesSeen() == std::vector<int> { 72 });      // the arp transposes

    auto first = -1, last = -1;

    for (int i = 0; i < kLength; ++i)
        if (std::abs (b.output.getSample (0, i)) > 0.0f)
        {
            first = first < 0 ? i : first;
            last = i;
        }

    CHECK_EQ (first, on + kBlock + 1);      // a sine starts at zero
    CHECK_EQ (last, off + kBlock - 1);
}

TEST_CASE ("session/link audio: a chain over three racks adds up")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    auto& c = project.add();
    project.load (a, "Late");
    project.load (b, "Later");
    project.load (c, "Half");
    project.prepare();
    REQUIRE (project.settle());
    CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " id:1"));
    CHECK (c.session->dispatchLine ("wire " + b.ref ("id:1") + " id:1"));
    REQUIRE (project.settle());

    const auto latencyB = 100 + kBlock + 37;
    CHECK_EQ (b.latency(), latencyB);
    CHECK_EQ (c.latency(), latencyB + kBlock);

    // A change at the far end arrives as well.
    a.fake (1)->setLatency (120);
    REQUIRE (project.settle());
    CHECK_EQ (c.latency(), latencyB + kBlock + 20);
    const auto latency = c.latency();

    project.makeInputs (kLength);
    project.play (kLength, { &c, &a, &b });
    CHECK_NEAR (deviation (c, kSettled, kLength, [&] (int i, int ch)
                           { return 0.5f * (in (c, i, ch) + in (b, i, ch) + in (a, i, ch)); }, latency), 0.0, 1.0e-6);
}

TEST_CASE ("session/link audio: the host changes the block size, also on another thread")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Late");
    project.prepare();
    REQUIRE (project.settle());
    CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " out"));
    REQUIRE (project.settle());
    CHECK_EQ (b.latency(), 100 + kBlock);

    std::thread host ([&] { project.prepare (512); });
    host.join();
    CHECK_EQ (b.latency(), 100 + 512);          // reported at once
    REQUIRE (project.settle());
    CHECK_EQ (b.latency(), 100 + 512);

    project.makeInputs (kLength);
    project.play (kLength, { &a, &b }, 512);
    CHECK_NEAR (deviation (b, kSettled, kLength, [&] (int i, int ch) { return in (b, i, ch) + in (a, i, ch); }, 100 + 512), 0.0, 1.0e-6);

    // Only the sender's.
    a.session->prepare (kRate, 1024, 2, 0);
    REQUIRE (project.settle());
    CHECK_EQ (b.latency(), 100 + 1024);
    CHECK (b.session->hasIncomingCrossWires());
}

TEST_CASE ("session/link audio: wires come and go while the audio thread runs")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Late");
    project.load (b, "Ducker");
    project.prepare();
    REQUIRE (project.settle());
    project.makeInputs (kBlock);

    std::atomic<bool> stop { false }, finite { true };
    std::thread audio ([&]
    {
        Project::PlayHead head;

        while (! stop)
        {
            for (auto* r : { &a, &b })
            {
                juce::AudioBuffer<float> io;
                io.makeCopyOf (r->input);
                juce::MidiBuffer midi;
                r->session->process (io, nullptr, midi, &head, false);
                finite = finite && allFinite (io) && io.getMagnitude (0, kBlock) < 4.0f;
            }

            head.position += kBlock;
            juce::Thread::sleep (1);
        }
    });

    for (int i = 0; i < 8; ++i)
    {
        CHECK_EQ (a.ask (b.id(), "wire " + a.ref (i % 2 == 0 ? "id:1" : "in") + " id:1 sidechain"), juce::String());
        pumpMessages (i * 40);
        CHECK_EQ (a.ask (b.id(), "unwire " + a.ref (i % 2 == 0 ? "id:1" : "in") + " id:1"), juce::String());
    }

    CHECK_EQ (a.ask (b.id(), "wire " + a.ref ("out") + " id:1 sidechain"), juce::String());
    CHECK (waitUntil ([&] { return b.wireState() == CrossWireState::active; }));
    project.config->save ("rack:link = false");
    project.config->save ("");
    CHECK (waitUntil ([&] { return b.wireState() == CrossWireState::active; }));
    stop = true;
    audio.join();
    CHECK (finite.load());
}
