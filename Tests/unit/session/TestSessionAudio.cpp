// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionTestUtils.h"

using namespace tr::test;
using namespace tr::test::sessiontest;

namespace
{
    struct FakePlayHead : public juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            if (! hasPosition)
                return {};

            PositionInfo info;
            info.setIsPlaying (playing);
            info.setBpm (bpm);
            info.setPpqPosition (ppq);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { numerator, denominator });
            return info;
        }

        bool hasPosition = true, playing = true;
        double bpm = 128.0, ppq = 4.5;
        int numerator = 3, denominator = 4;
    };

    float lastSample (const juce::AudioBuffer<float>& b, int channel = 0)
    {
        return b.getSample (channel, b.getNumSamples() - 1);
    }
}

//==============================================================================
TEST_CASE ("session/audio: serial, parallel and workspaces routing through process()")
{
    Rig rig ({ .specs = { { .name = "Half A", .gain = 0.5f }, { .name = "Half B", .gain = 0.5f } } });
    rig.session->prepare (kRate, kBlock, 2, 0);

    // Empty rack passes audio through.
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 2)), 0.5, 1.0e-6);

    const auto a = rig.load ("Half A");
    const auto b = rig.load ("Half B");

    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 20)), 0.125, 1.0e-4);   // 0.5 * 0.5 * 0.5

    CHECK (rig.session->dispatch ("routing", "parallel"));
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 20)), 0.5, 1.0e-4);     // 0.25 + 0.25

    // Workspaces: both on workspace 1 = one serial chain; moving one to workspace 2 = two summed chains.
    CHECK (rig.session->dispatch ("routing", "workspaces"));
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 20)), 0.125, 1.0e-4);

    CHECK (rig.session->dispatch ("movetoworkspacesilent", "2 id:" + juce::String ((int) b)));
    CHECK_EQ (rig.wm().getWindow (b)->workspace, 2);
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 20)), 0.5, 1.0e-4);

    CHECK (rig.session->dispatch ("movetoworkspacesilent", "2 id:" + juce::String ((int) a)));
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 20)), 0.125, 1.0e-4);

    // Bypass + mix through dispatchers.
    CHECK (rig.session->dispatch ("routing", "serial"));
    CHECK (rig.session->dispatch ("bypass", "all"));
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 20)), 0.5, 1.0e-4);
    CHECK (rig.session->dispatch ("bypass", "none"));
    CHECK (rig.session->dispatch ("mix", "0 id:" + juce::String ((int) a)));
    CHECK_NEAR (lastSample (runDc (*rig.session, 0.5f, 40)), 0.25, 1.0e-3);

    rig.session->release();
}

TEST_CASE ("session/latency: totals per routing and onLatencyChanged")
{
    Rig rig ({ .specs = { { .name = "Lat 64", .latency = 64 }, { .name = "Lat 100", .latency = 100 } } });
    juce::Array<int> reported;
    rig.session->onLatencyChanged = [&reported] (int samples) { reported.add (samples); };
    rig.session->prepare (kRate, kBlock, 2, 0);

    CHECK_EQ (rig.session->getLatencySamples(), 0);

    rig.load ("Lat 64");
    pumpMessages (20);
    CHECK_EQ (rig.session->getLatencySamples(), 64);
    CHECK (reported.contains (64));

    rig.rec.clear();
    rig.load ("Lat 100");
    pumpMessages (20);
    CHECK_EQ (rig.session->getLatencySamples(), 164);
    CHECK_EQ (reported.getLast(), 164);
    CHECK_GE (rig.rec.count ("chain"), 1);

    CHECK (rig.session->dispatch ("routing", "parallel"));
    pumpMessages (20);
    CHECK_EQ (rig.session->getLatencySamples(), 100);
    CHECK_EQ (reported.getLast(), 100);

    // A plugin changing its own latency.
    rig.fake (2)->setLatency (300);
    pumpMessages (100);
    CHECK_EQ (rig.session->getLatencySamples(), 300);
    CHECK_EQ (reported.getLast(), 300);

    rig.session->closeWindow (2);
    pumpMessages (20);
    CHECK_EQ (rig.session->getLatencySamples(), 64);
    CHECK_EQ (reported.getLast(), 64);

    rig.session->release();
}

TEST_CASE ("session/audio: instrument variant plays MIDI")
{
    Rig rig ({ .specs = { { .name = "Synth", .instrument = true } }, .instrument = true });
    rig.session->prepare (kRate, kBlock, 0, 0);
    rig.load ("Synth");

    juce::AudioBuffer<float> io (2, kBlock);
    juce::MidiBuffer midi;
    float peak = 0.0f;

    for (int block = 0; block < 8; ++block)
    {
        io.clear();
        midi.clear();

        if (block == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, 69, (juce::uint8) 100), 0);

        rig.session->process (io, nullptr, midi, nullptr, false);
        peak = juce::jmax (peak, io.getMagnitude (0, 0, kBlock));
    }

    CHECK_GT (peak, 0.05f);
    rig.session->release();
}

TEST_CASE ("session/transport info is captured from the play head")
{
    Rig rig;
    rig.session->prepare (kRate, kBlock, 2, 0);
    const auto a = rig.load ("Alpha");

    CHECK (! rig.session->getTransport().valid);

    FakePlayHead head;
    runDc (*rig.session, 0.1f, 1, &head);

    auto t = rig.session->getTransport();
    CHECK (t.valid);
    CHECK (t.playing);
    CHECK_NEAR (t.bpm, 128.0, 1.0e-9);
    CHECK_NEAR (t.ppqPosition, 4.5, 1.0e-9);
    CHECK_EQ (t.timeSigNumerator, 3);
    CHECK_EQ (t.timeSigDenominator, 4);
    CHECK (rig.fake (a)->getPlayHeadSeen() == &head);

    head.playing = false;
    head.bpm = 90.0;
    runDc (*rig.session, 0.1f, 1, &head);
    t = rig.session->getTransport();
    CHECK (! t.playing);
    CHECK_NEAR (t.bpm, 90.0, 1.0e-9);

    head.hasPosition = false;
    runDc (*rig.session, 0.1f, 1, &head);
    CHECK (! rig.session->getTransport().valid);

    runDc (*rig.session, 0.1f, 1, nullptr);
    CHECK (! rig.session->getTransport().valid);
    rig.session->release();
}

TEST_CASE ("session/macros are pushed to hosted parameters in process()")
{
    Rig rig ({ .withMacros = true });
    rig.session->prepare (kRate, kBlock, 2, 0);
    const auto a = rig.load ("Alpha");
    REQUIRE (rig.bank->map (4, a, 1));

    rig.bank->getParameter (4)->setValueNotifyingHost (0.8f);
    runDc (*rig.session, 0.1f, 1);
    CHECK_NEAR (rig.fake (a)->getParameters()[1]->getValue(), 0.8, 1.0e-5);
    rig.session->release();
}

TEST_CASE ("session/crash notification once per crashed plugin")
{
    Rig rig ({ .specs = { { .name = "Crasher", .crashOnProcess = true }, { .name = "Fine" } } });
    rig.session->prepare (kRate, kBlock, 2, 0);
    const auto c = rig.load ("Crasher");
    const auto f = rig.load ("Fine");
    rig.rec.clear();

    runDc (*rig.session, 0.5f, 4);
    REQUIRE (rig.session->getPlugin (c)->hasCrashed());
    CHECK (! rig.session->getPlugin (f)->hasCrashed());

    pumpMessages (700);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "crashed and was disabled"), 1);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "Crasher crashed"), 1);
    CHECK_GE (rig.rec.count ("chain"), 1);

    runDc (*rig.session, 0.5f, 4);
    pumpMessages (600);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "crashed and was disabled"), 1);

    // A new instance of the same plugin crashing is reported again.
    const auto c2 = rig.load ("Crasher");
    runDc (*rig.session, 0.5f, 2);
    REQUIRE (rig.session->getPlugin (c2)->hasCrashed());
    pumpMessages (600);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "crashed and was disabled"), 2);
    rig.session->release();
}

TEST_CASE ("session/config reload updates WM settings and notifies")
{
    Rig rig;
    rig.load ("Alpha");
    CHECK_EQ (rig.wm().getSettings().gapsIn, 5);

    rig.config->setTextForTesting ("general {\n    gaps_in = 11\n    layout = master\n}\n");
    rig.rec.clear();
    rig.config->reload();

    CHECK_EQ (rig.wm().getSettings().gapsIn, 11);
    CHECK (rig.wm().getSettings().layout == tr::wm::LayoutKind::master);
    CHECK_EQ (rig.session->getConfig().gapsIn, 11);
    CHECK_EQ (rig.rec.count ("config"), 1);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success, "Config reloaded"), 1);

    rig.config->setTextForTesting ("general:gaps_in = banana\ngeneral:gaps_out = sideways\n");
    rig.rec.clear();
    CHECK (rig.session->dispatch ("reload", ""));
    CHECK_EQ (rig.rec.count ("config"), 1);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "Config: 2 errors"), 1);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success), 0);
}

TEST_CASE ("session/exec-once: a line that reloads the config doesn't break the remaining lines")
{
    // "reload" replaces the Config (and its exec-once list) while the list is being run.
    Rig rig ({ .configText = "exec-once = load Alpha\nexec-once = reload\nexec-once = load Beta\nexec-once = workspace 2\n" });
    rig.session->runExecOnceIfNeeded();

    CHECK_EQ (rig.wm().getNumWindows(), 2);
    CHECK_EQ (rig.wm().getActiveWorkspace(), 2);
    CHECK_EQ (rig.rec.count ("config"), 1);
}

TEST_CASE ("session/exec-once runs once, only for fresh empty sessions")
{
    const juce::String conf = "exec-once = load Alpha\nexec-once = workspace 2\n";

    {
        Rig rig ({ .configText = conf });
        CHECK_EQ (rig.session->getConfig().execOnce.size(), 2);
        rig.session->runExecOnceIfNeeded();
        CHECK_EQ (rig.wm().getNumWindows(), 1);
        CHECK_EQ (rig.wm().getActiveWorkspace(), 2);

        rig.session->closeAllWindows();
        rig.session->runExecOnceIfNeeded();
        CHECK_EQ (rig.wm().getNumWindows(), 0);
    }

    {
        juce::MemoryBlock emptyState;
        {
            Rig other;
            emptyState = other.state();
        }

        Rig rig ({ .configText = conf });
        rig.setState (emptyState);
        rig.session->runExecOnceIfNeeded();
        CHECK_EQ (rig.wm().getNumWindows(), 0);
    }

    {
        Rig rig ({ .configText = conf });
        rig.load ("Beta");
        rig.session->runExecOnceIfNeeded();
        CHECK_EQ (rig.wm().getNumWindows(), 1);
        CHECK_EQ (rig.session->getWindowTitle (1), juce::String ("Beta"));
    }
}
