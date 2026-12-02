// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EngineTestUtils.h"

// Regression tests for the engine findings of the pre-release code review: processing mode at prepare,
// MIDI of a bypassed MIDI-producing plugin, plugins without an audio output, MIDI of a block skipped by a busy plan
// lock, the state of a crashed plugin.

using namespace tr::test;
using namespace tr::test::enginetest;

namespace
{
    int countNoteOns (const juce::MidiBuffer& midi, int note)
    {
        int n = 0;

        for (const auto meta : midi)
            if (const auto m = meta.getMessage(); m.isNoteOn() && m.getNoteNumber() == note)
                ++n;

        return n;
    }

    int countAllNotesOff (const juce::MidiBuffer& midi)
    {
        int n = 0;

        for (const auto meta : midi)
            if (meta.getMessage().isAllNotesOff())
                ++n;

        return n;
    }

    juce::MidiBuffer oneNote (int note)
    {
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), 5);
        midi.addEvent (juce::MidiMessage::noteOff (1, note), 50);
        return midi;
    }
}

//==============================================================================
TEST_CASE ("engine/hosted/prepare sets the processing mode before prepareToPlay")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Renderer" }, &fake);

    p->prepare (kRate, 128, 0, true);
    CHECK (fake->wasNonRealtimeAtPrepare());
    CHECK (fake->isNonRealtime());

    // An offline render ran; the host goes back to realtime and prepares again: the flag must not be left over.
    runHosted (*p, makeNoise (256), 128, nullptr, nullptr, nullptr, true);
    CHECK (fake->isNonRealtimeSeen());

    p->prepare (kRate, 128, 0, false);
    CHECK (! fake->wasNonRealtimeAtPrepare());
    CHECK (! fake->isNonRealtime());

    // The per-block flag still follows a host that switches without preparing again.
    runHosted (*p, makeNoise (128), 128, nullptr, nullptr, nullptr, true);
    CHECK (fake->isNonRealtimeSeen());
}

TEST_CASE ("engine/rack/prepare passes the processing mode to current and later plugins")
{
    RackEngine engine;
    FakePlugin* first = nullptr;
    FakePlugin* second = nullptr;
    engine.addPlugin (1, hostFake ({ .name = "First" }, &first));

    engine.prepare (kRate, 128, 2, 0, true);
    CHECK (first->wasNonRealtimeAtPrepare());

    engine.addPlugin (2, hostFake ({ .name = "Second" }, &second));
    CHECK_EQ (second->getPrepareCount(), 1);
    CHECK (second->wasNonRealtimeAtPrepare());

    engine.prepare (kRate, 128, 2, 0);
    CHECK (! first->wasNonRealtimeAtPrepare());
    CHECK (! second->wasNonRealtimeAtPrepare());
}

//==============================================================================
TEST_CASE ("engine/hosted/bypassing a MIDI-producing plugin bypasses its MIDI output")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Transposer", .midiOut = true }, &fake);
    p->prepare (kRate, 128, 0);

    const auto in = oneNote (60);
    const auto noise = makeNoise (128);

    {
        juce::MidiBuffer out;
        runHosted (*p, noise, 128, nullptr, &in, &out);
        CHECK_EQ (countNoteOns (out, 72), 1);
        CHECK_EQ (countNoteOns (out, 60), 0);
        CHECK_EQ (countAllNotesOff (out), 0);
    }

    p->setBypassed (true);

    {
        juce::MidiBuffer out;
        runHosted (*p, noise, 128, nullptr, &in, &out);
        CHECK_EQ (countNoteOns (out, 60), 1);          // the input, untouched
        CHECK_EQ (countNoteOns (out, 72), 0);
        CHECK_EQ (countAllNotesOff (out), 16);         // releases what the plugin left sounding downstream
        CHECK_EQ ((*out.begin()).samplePosition, 0);
        CHECK_EQ (fake->getNotesSeen().size(), (size_t) 2);   // the plugin keeps running on a copy
    }

    {
        juce::MidiBuffer out;
        runHosted (*p, noise, 128, nullptr, &in, &out);
        CHECK_EQ (out.getNumEvents(), 2);              // steady bypass: exactly the input
        CHECK_EQ (countNoteOns (out, 60), 1);
    }

    p->setBypassed (false);

    {
        juce::MidiBuffer out;
        runHosted (*p, noise, 128, nullptr, &in, &out);
        CHECK_EQ (countNoteOns (out, 72), 1);
        CHECK_EQ (countNoteOns (out, 60), 0);
        CHECK_EQ (countAllNotesOff (out), 16);
    }

    // Restored as bypassed (bypass set before prepare): transparent from the first block, no all-notes-off burst.
    auto restored = hostFake ({ .name = "Transposer 2", .midiOut = true });
    restored->setBypassed (true);
    restored->prepare (kRate, 128, 0);

    juce::MidiBuffer out;
    runHosted (*restored, noise, 128, nullptr, &in, &out);
    CHECK_EQ (out.getNumEvents(), 2);
    CHECK_EQ (countNoteOns (out, 60), 1);
}

TEST_CASE ("engine/rack/a bypassed MIDI plugin no longer changes the notes of the next plugin")
{
    RackEngine engine;
    FakePlugin* synth = nullptr;
    engine.addPlugin (1, hostFake ({ .name = "Transposer", .midiOut = true }));
    engine.addPlugin (2, hostFake ({ .name = "Synth", .instrument = true }, &synth));
    engine.prepare (kRate, 128, 0, 0);

    const auto in = oneNote (60);
    runEngine (engine, makeNoise (128), 128, nullptr, &in);
    CHECK (synth->getNotesSeen() == std::vector<int> { 72 });

    engine.getPlugin (1)->setBypassed (true);
    synth->clearNotesSeen();
    runEngine (engine, makeNoise (128), 128, nullptr, &in);
    CHECK (synth->getNotesSeen() == std::vector<int> { 60 });
}

//==============================================================================
TEST_CASE ("engine/hosted/a plugin without an audio output passes the audio through")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Analyser", .latency = 32, .noOutputBus = true }, &fake);
    p->prepare (kRate, 256, 0);

    CHECK_EQ (p->getMainOutputChannels(), 0);
    CHECK_EQ (p->getLatencySamples(), 0);   // the audio doesn't go through it: nothing to compensate

    const auto input = makeNoise (2048, 3);
    const auto out = runHosted (*p, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-9);
    CHECK_EQ (fake->getProcessCount(), 8);   // it still runs (it analyses / produces MIDI)

    fake->setLatency (100);
    p->refreshLatency();
    CHECK_EQ (p->getLatencySamples(), 0);
}

TEST_CASE ("engine/rack/a plugin without an audio output doesn't silence the serial chain")
{
    RackEngine engine;
    engine.addPlugin (1, hostFake ({ .name = "MIDI Fx", .latency = 64, .noOutputBus = true }));
    engine.addPlugin (2, hostFake ({ .name = "Half", .gain = 0.5f }));
    engine.prepare (kRate, 256, 2, 0);

    CHECK_EQ (engine.getTotalLatency(), 0);

    const auto input = makeNoise (2048, 9);
    const auto out = runEngine (engine, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0, 0.5f), 0.0, 1.0e-6);
}

//==============================================================================
TEST_CASE ("engine/rack/MIDI of a block skipped by a busy plan lock is delivered with the next block")
{
    RackEngine engine;
    FakePlugin* fake = nullptr;
    engine.addPlugin (1, hostFake ({ .name = "Listener" }, &fake));
    engine.prepare (kRate, 256, 2, 0);

    juce::AudioBuffer<float> io = makeNoise (256, 5);

    const auto ran = engine.callWithPlanLocked ([] (void* context, RackEngine& e)
    {
        juce::MidiBuffer skipped;
        skipped.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 10);
        skipped.addEvent (juce::MidiMessage::noteOff (1, 60), 100);
        e.process (*static_cast<juce::AudioBuffer<float>*> (context), nullptr, skipped, nullptr, false);   // try-lock fails
    }, &io);

    CHECK (ran);
    CHECK_EQ (fake->getProcessCount(), 0);
    CHECK (fake->getNotesSeen().empty());

    juce::MidiBuffer midi;
    midi.addEvent (juce::MidiMessage::noteOn (1, 64, 0.8f), 0);
    engine.process (io, nullptr, midi, nullptr, false);

    CHECK ((fake->getNotesSeen() == std::vector<int> { 60, 64 }));   // carried events first
    REQUIRE (midi.getNumEvents() == 3);

    int index = 0;

    for (const auto meta : midi)
    {
        const auto m = meta.getMessage();
        CHECK_EQ (meta.samplePosition, 0);

        if (index == 0)  CHECK (m.isNoteOn() && m.getNoteNumber() == 60);
        if (index == 1)  CHECK (m.isNoteOff() && m.getNoteNumber() == 60);   // the note-off wasn't lost
        if (index == 2)  CHECK (m.isNoteOn() && m.getNoteNumber() == 64);

        ++index;
    }

    // Delivered once only.
    juce::MidiBuffer next;
    engine.process (io, nullptr, next, nullptr, false);
    CHECK (next.isEmpty());
    CHECK_EQ (fake->getNotesSeen().size(), (size_t) 2);
}

//==============================================================================
TEST_CASE ("engine/hosted/a crashed plugin is saved with its last good state, without calling into it")
{
    {
        FakePlugin* fake = nullptr;
        auto p = hostFake ({ .name = "Crasher" }, &fake);
        p->prepare (kRate, 128, 0);

        fake->customState = "tuned for hours";
        const auto before = p->getStateBlob();
        CHECK_EQ (fake->getStateRequestCount(), 1);
        CHECK_GT (before.getSize(), (size_t) 0);

        fake->setCrashOnProcess (true);
        runHosted (*p, makeNoise (128), 128);
        REQUIRE (p->hasCrashed());

        fake->customState = "whatever the corrupted instance says";
        const auto after = p->getStateBlob();
        CHECK (after == before);
        CHECK_EQ (fake->getStateRequestCount(), 1);   // not asked again
    }

    {
        // The state it was restored with counts as well.
        FakePlugin* source = nullptr;
        auto sourceHost = hostFake ({ .name = "Crasher" }, &source);
        source->customState = "from the project";
        const auto saved = sourceHost->getStateBlob();

        FakePlugin* fake = nullptr;
        auto p = hostFake ({ .name = "Crasher" }, &fake);
        p->setStateBlob (saved);
        p->prepare (kRate, 128, 0);
        fake->setCrashOnProcess (true);
        runHosted (*p, makeNoise (128), 128);
        REQUIRE (p->hasCrashed());

        CHECK (p->getStateBlob() == saved);
        CHECK_EQ (fake->getStateRequestCount(), 0);
    }

    {
        // Nothing cached: one guarded attempt (better than saving an empty state), then never again.
        FakePlugin* fake = nullptr;
        auto p = hostFake ({ .name = "Crasher", .crashOnProcess = true }, &fake);
        p->prepare (kRate, 128, 0);
        runHosted (*p, makeNoise (128), 128);
        REQUIRE (p->hasCrashed());

        const auto first = p->getStateBlob();
        CHECK_GT (first.getSize(), (size_t) 0);
        CHECK_EQ (fake->getStateRequestCount(), 1);
        CHECK (p->getStateBlob() == first);
        CHECK_EQ (fake->getStateRequestCount(), 1);
    }
}
