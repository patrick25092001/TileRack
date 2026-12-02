// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EngineTestUtils.h"

using namespace tr::test;
using namespace tr::test::enginetest;

//==============================================================================
// Bus negotiation

TEST_CASE ("engine/buses/stereo effect gets stereo in and out, no sidechain")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Stereo" }, &fake);
    p->prepare (kRate, 512, 0);

    CHECK (p->isPrepared());
    CHECK_EQ (p->getMainInputChannels(), 2);
    CHECK_EQ (p->getMainOutputChannels(), 2);
    CHECK_EQ (p->getSidechainChannels(), 0);
    CHECK (! p->hasSidechainInput());
    CHECK (! p->isInstrument());
    CHECK_EQ (fake->getPrepareCount(), 1);
    CHECK_EQ (fake->getPreparedSampleRate(), kRate);

    auto input = makeNoise (2048);
    const auto out = runHosted (*p, input, 512);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-7);
}

TEST_CASE ("engine/buses/mono-only plugin gets (L+R)/2 and feeds both outputs")
{
    auto p = hostFake ({ .name = "Mono", .mono = true });
    p->prepare (kRate, 256, 0);

    CHECK_EQ (p->getMainInputChannels(), 1);
    CHECK_EQ (p->getMainOutputChannels(), 1);

    juce::AudioBuffer<float> io (2, 256);
    io.clear();
    juce::FloatVectorOperations::fill (io.getWritePointer (0), 0.2f, 256);
    juce::FloatVectorOperations::fill (io.getWritePointer (1), 0.6f, 256);
    juce::MidiBuffer midi;
    p->process (io, nullptr, midi, false);

    CHECK_NEAR (io.getSample (0, 100), 0.4, 1.0e-6);
    CHECK_NEAR (io.getSample (1, 100), 0.4, 1.0e-6);
}

TEST_CASE ("engine/buses/mono in stereo out")
{
    auto p = hostFake ({ .name = "MonoInStereoOut", .fixedInputChannels = 1, .fixedOutputChannels = 2 });
    p->prepare (kRate, 256, 0);

    CHECK_EQ (p->getMainInputChannels(), 1);
    CHECK_EQ (p->getMainOutputChannels(), 2);

    juce::AudioBuffer<float> io (2, 64);
    juce::FloatVectorOperations::fill (io.getWritePointer (0), 1.0f, 64);
    juce::FloatVectorOperations::fill (io.getWritePointer (1), 0.0f, 64);
    juce::MidiBuffer midi;
    p->process (io, nullptr, midi, false);

    CHECK_NEAR (io.getSample (0, 10), 0.5, 1.0e-6);
    CHECK_NEAR (io.getSample (1, 10), 0.5, 1.0e-6);
}

TEST_CASE ("engine/buses/instrument has no input and accepts MIDI")
{
    auto p = hostFake ({ .name = "Synth", .instrument = true });
    p->prepare (kRate, 512, 0);

    CHECK_EQ (p->getMainInputChannels(), 0);
    CHECK_EQ (p->getMainOutputChannels(), 2);
    CHECK (p->isInstrument());
    CHECK (p->acceptsMidi());
    CHECK (! p->producesMidi());
    CHECK (p->getDescription().isInstrument);
}

TEST_CASE ("engine/buses/sidechain enabled only when the rack has one")
{
    {
        auto p = hostFake ({ .name = "Ducker", .sidechain = true });
        p->prepare (kRate, 256, 0);
        CHECK_EQ (p->getSidechainChannels(), 0);
        CHECK (! p->hasSidechainInput());
        CHECK (p->getInstance().getBusesLayout().getChannelSet (true, 1).isDisabled());
    }

    {
        auto p = hostFake ({ .name = "Ducker", .sidechain = true, .scGain = 0.5f });
        p->prepare (kRate, 256, 2);
        CHECK_EQ (p->getSidechainChannels(), 2);
        CHECK (p->hasSidechainInput());
        CHECK_EQ (p->getMainInputChannels(), 2);

        juce::AudioBuffer<float> io (2, 128), sc (2, 128);
        io.clear();
        juce::FloatVectorOperations::fill (sc.getWritePointer (0), 0.4f, 128);
        juce::FloatVectorOperations::fill (sc.getWritePointer (1), 0.8f, 128);
        juce::MidiBuffer midi;
        p->process (io, &sc, midi, false);

        // output = input (0) + mean (sc) * 0.5 = 0.3
        CHECK_NEAR (io.getSample (0, 50), 0.3, 1.0e-6);
        CHECK_NEAR (io.getSample (1, 50), 0.3, 1.0e-6);

        // no sidechain buffer -> silence on the sidechain bus
        io.clear();
        p->process (io, nullptr, midi, false);
        CHECK_NEAR (io.getMagnitude (0, 128), 0.0, 1.0e-9);
    }
}

TEST_CASE ("engine/buses/mono sidechain request and mono-only sidechain")
{
    {
        auto p = hostFake ({ .name = "ScMono", .sidechain = true });
        p->prepare (kRate, 256, 1);
        CHECK_EQ (p->getSidechainChannels(), 1);

        juce::AudioBuffer<float> io (2, 64), sc (2, 64);
        io.clear();
        juce::FloatVectorOperations::fill (sc.getWritePointer (0), 0.2f, 64);
        juce::FloatVectorOperations::fill (sc.getWritePointer (1), 0.6f, 64);
        juce::MidiBuffer midi;
        p->process (io, &sc, midi, false);
        CHECK_NEAR (io.getSample (0, 10), 0.4, 1.0e-6);   // (0.2 + 0.6) / 2 downmixed into the mono sidechain
    }

    {
        // the plugin only takes a mono sidechain even though the rack offers stereo
        auto p = hostFake ({ .name = "AllMono", .sidechain = true, .mono = true });
        p->prepare (kRate, 256, 2);
        CHECK_EQ (p->getMainInputChannels(), 1);
        CHECK_EQ (p->getSidechainChannels(), 1);
    }
}

TEST_CASE ("engine/buses/aux output buses are disabled")
{
    auto p = hostFake ({ .name = "Multi", .auxOutputBuses = 2 });
    p->prepare (kRate, 256, 0);

    const auto layout = p->getInstance().getBusesLayout();
    REQUIRE (layout.outputBuses.size() == 3);
    CHECK_EQ (layout.outputBuses[0].size(), 2);
    CHECK (layout.outputBuses[1].isDisabled());
    CHECK (layout.outputBuses[2].isDisabled());
    CHECK_EQ (p->getInstance().getTotalNumOutputChannels(), 2);
}

TEST_CASE ("engine/buses/locked surround layout falls back to what the plugin has")
{
    auto p = hostFake ({ .name = "Surround", .fixedInputChannels = 6, .fixedOutputChannels = 6, .layoutLocked = true });
    p->prepare (kRate, 256, 2);

    CHECK_EQ (p->getMainInputChannels(), 6);
    CHECK_EQ (p->getMainOutputChannels(), 6);

    auto input = makeNoise (1024, 3);
    const auto out = runHosted (*p, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-7);   // L/R go to channels 0/1 and come back
}

TEST_CASE ("engine/buses/effect with only a disabled main input counts as an instrument")
{
    auto p = hostFake ({ .name = "Generator", .fixedInputChannels = 0 });
    p->prepare (kRate, 256, 0);

    CHECK_EQ (p->getMainInputChannels(), 0);
    CHECK_EQ (p->getMainOutputChannels(), 2);
    CHECK (p->isInstrument());

    auto input = makeNoise (256);
    const auto out = runHosted (*p, input, 256);
    CHECK_NEAR (out.getMagnitude (0, 256), 0.0, 1.0e-9);   // the fake outputs its (silent) input
}

TEST_CASE ("engine/buses/prepare again with another rate and block size")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Again", .latency = 20 }, &fake);
    p->prepare (44100.0, 128, 0);
    p->prepare (96000.0, 1024, 2);

    CHECK_EQ (fake->getPrepareCount(), 2);
    CHECK_EQ (fake->getPreparedSampleRate(), 96000.0);
    CHECK_EQ (p->getLatencySamples(), 20);

    auto input = makeImpulse (4096, 100);
    const auto out = runHosted (*p, input, 1024);
    CHECK_EQ (peakIndex (out), 120);
}

//==============================================================================
// Processing

TEST_CASE ("engine/hosted/gain and latency of the plugin come through")
{
    auto p = hostFake ({ .name = "GainDelay", .latency = 32, .gain = 0.5f });
    p->prepare (kRate, 256, 0);
    CHECK_EQ (p->getLatencySamples(), 32);

    auto input = makeImpulse (1024, 10);
    const auto out = runHosted (*p, input, 256);
    CHECK_EQ (peakIndex (out), 42);
    CHECK_NEAR (out.getSample (0, 42), 0.5, 1.0e-7);
    CHECK_NEAR (out.getSample (1, 42), 0.5, 1.0e-7);
    CHECK_NEAR (energyExcept (out, 0, 42), 0.0, 1.0e-7);
}

TEST_CASE ("engine/hosted/mix 50% with a pure delay equals the delayed input (no comb filtering)")
{
    auto p = hostFake ({ .name = "PureDelay", .latency = 100 });
    p->setMix (0.5f);
    p->prepare (kRate, 512, 0);

    auto input = makeNoise (8192, 7);
    const auto out = runHosted (*p, input, 512);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 100), 0.0, 1.0e-6);

    // a live change from 100% to 30% stays exact once the mix smoothing has settled (and is exact during it too,
    // because both signals are identical)
    p->setMix (1.0f);
    auto input2 = makeNoise (8192, 8);
    p->setMix (0.3f);
    const auto out2 = runHosted (*p, input2, 512);
    CHECK_NEAR (maxDeviationFromDelayed (out2, input2, 100, 1.0f, 200), 0.0, 1.0e-6);
}

TEST_CASE ("engine/hosted/mix 0 gives the latency-aligned dry signal")
{
    auto p = hostFake ({ .name = "Quiet", .latency = 64, .gain = 0.25f });
    p->setMix (0.0f);
    p->prepare (kRate, 256, 0);

    auto input = makeNoise (4096, 2);
    const auto out = runHosted (*p, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 64), 0.0, 1.0e-7);
    CHECK_NEAR (p->getMix(), 0.0, 1.0e-9);
}

TEST_CASE ("engine/hosted/mix blends wet and delayed dry")
{
    auto p = hostFake ({ .name = "Half", .latency = 16, .gain = 0.0f });
    p->setMix (0.25f);
    p->prepare (kRate, 256, 0);

    auto input = makeNoise (2048, 4);
    const auto out = runHosted (*p, input, 256);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 16, 0.75f), 0.0, 1.0e-6);   // wet is silent: 75% dry remains
}

TEST_CASE ("engine/hosted/gain trim is smoothed, then exact, and clamped")
{
    auto p = hostFake ({ .name = "Trim" });
    p->prepare (kRate, 256, 0);

    p->setGainDb (-6.0f);
    auto input = makeNoise (48000, 5);
    const auto out = runHosted (*p, input, 256);
    const auto g = juce::Decibels::decibelsToGain (-6.0f);

    // no jump at the start (smoothed over ~20 ms) ...
    CHECK_NEAR (out.getSample (0, 0), input.getSample (0, 0), 0.01);
    // ... and exact afterwards
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0, g, 4800), 0.0, 1.0e-6);

    p->setGainDb (100.0f);
    CHECK_NEAR (p->getGainDb(), 24.0, 1.0e-6);
    p->setGainDb (-100.0f);
    CHECK_NEAR (p->getGainDb(), -48.0, 1.0e-6);
}

TEST_CASE ("engine/hosted/bypass crossfade is click-free and keeps the latency")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Bypassable", .latency = 64, .gain = 0.5f }, &fake);
    p->prepare (kRate, 256, 0);

    constexpr int blocks = 60, block = 256, toggleBlock = 30;
    juce::AudioBuffer<float> out (2, blocks * block), io (2, block);
    juce::MidiBuffer midi;
    double phase = 0.0;

    for (int b = 0; b < blocks; ++b)
    {
        if (b == toggleBlock)
            p->setBypassed (true);

        fillSine (io, 1000.0, kRate, phase, 0.5f);
        p->process (io, nullptr, midi, false);
        out.copyFrom (0, b * block, io, 0, 0, block);
    }

    CHECK (p->isBypassed());

    const auto maxStep = [&out] (int from, int to)
    {
        float m = 0.0f;

        for (int n = juce::jmax (1, from); n < to; ++n)
            m = juce::jmax (m, std::abs (out.getSample (0, n) - out.getSample (0, n - 1)));

        return m;
    };

    const auto toggleAt = toggleBlock * block;
    const auto steadyWet = maxStep (1000, toggleAt - 10);
    const auto steadyDry = maxStep (toggleAt + 2000, blocks * block);
    const auto transition = maxStep (toggleAt - 10, toggleAt + 2000);
    const auto clickRatio = transition / juce::jmax (steadyWet, steadyDry);

    TEST_INFO ("bypass clickRatio = " + juce::String (clickRatio, 3));
    CHECK_LT (clickRatio, 1.1f);
    CHECK_GT (steadyDry, steadyWet * 1.8f);   // the dry is twice as loud as the 0.5x wet

    // fully bypassed: delayed dry exactly, plugin still processed (warm, constant latency)
    const auto before = fake->getProcessCount();
    auto impulse = makeImpulse (1024, 100);
    const auto bypassedOut = runHosted (*p, impulse, 256);
    CHECK_EQ (peakIndex (bypassedOut), 164);
    CHECK_NEAR (bypassedOut.getSample (0, 164), 1.0, 1.0e-6);
    CHECK_GT (fake->getProcessCount(), before);

    p->setBypassed (false);
    runHosted (*p, makeNoise (4800, 9, 0.0f), 256);   // let the fade finish on silence
    const auto activeOut = runHosted (*p, impulse, 256);
    CHECK_EQ (peakIndex (activeOut), 164);
    CHECK_NEAR (activeOut.getSample (0, 164), 0.5, 1.0e-6);
}

TEST_CASE ("engine/hosted/crash guard marks the plugin crashed and passes the delayed dry")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Crashy", .latency = 16, .crashOnProcess = true }, &fake);
    p->prepare (kRate, 256, 0);

    CHECK (! p->hasCrashed());

    auto input = makeNoise (4096, 11);
    const auto out = runHosted (*p, input, 256);

    CHECK (p->hasCrashed());
    CHECK_EQ (fake->getProcessCount(), 0);           // never got past the null write, never called again
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 16), 0.0, 1.0e-7);
    CHECK (allFinite (out));
    CHECK_EQ (p->getLatencySamples(), 16);
}

TEST_CASE ("engine/hosted/crash in the middle of a stream")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "LateCrash", .gain = 0.5f }, &fake);
    p->prepare (kRate, 128, 0);

    auto input = makeNoise (1280, 12);
    runHosted (*p, input, 128);
    CHECK_EQ (fake->getProcessCount(), 10);
    CHECK (! p->hasCrashed());

    fake->setCrashOnProcess (true);
    const auto out = runHosted (*p, input, 128);
    CHECK (p->hasCrashed());
    CHECK_EQ (fake->getProcessCount(), 10);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-7);

    // re-preparing never revives a crashed plugin
    p->prepare (kRate, 256, 0);
    runHosted (*p, input, 256);
    CHECK_EQ (fake->getProcessCount(), 10);
}

TEST_CASE ("engine/hosted/MIDI is left untouched unless the plugin produces MIDI")
{
    juce::MidiBuffer in;
    in.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 5);
    in.addEvent (juce::MidiMessage::noteOff (1, 60), 50);

    {
        FakePlugin* fake = nullptr;
        auto p = hostFake ({ .name = "Listener" }, &fake);
        p->prepare (kRate, 128, 0);

        juce::MidiBuffer out;
        runHosted (*p, makeNoise (128), 128, nullptr, &in, &out);
        CHECK_EQ (fake->getNotesSeen().size(), (size_t) 1);
        REQUIRE (out.getNumEvents() == 2);
        CHECK_EQ ((*out.begin()).getMessage().getNoteNumber(), 60);
    }

    {
        FakePlugin* fake = nullptr;
        auto p = hostFake ({ .name = "Deaf", .acceptsMidi = false }, &fake);
        p->prepare (kRate, 128, 0);

        juce::MidiBuffer out;
        runHosted (*p, makeNoise (128), 128, nullptr, &in, &out);
        CHECK (fake->getNotesSeen().empty());
        CHECK_EQ (out.getNumEvents(), 2);
    }

    {
        auto p = hostFake ({ .name = "Transposer", .midiOut = true });
        p->prepare (kRate, 128, 0);
        CHECK (p->producesMidi());

        juce::MidiBuffer out;
        runHosted (*p, makeNoise (128), 128, nullptr, &in, &out);
        REQUIRE (out.getNumEvents() == 2);
        const auto first = *out.begin();
        CHECK_EQ (first.getMessage().getNoteNumber(), 72);
        CHECK_EQ (first.samplePosition, 5);
    }
}

TEST_CASE ("engine/hosted/instrument plays notes and ignores the input")
{
    auto p = hostFake ({ .name = "Sine", .instrument = true });
    p->prepare (kRate, 512, 0);

    const auto noise = makeNoise (4096, 13);
    const auto silentOut = runHosted (*p, noise, 512);
    CHECK_NEAR (silentOut.getMagnitude (0, 4096), 0.0, 1.0e-9);

    juce::MidiBuffer notes;
    notes.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), 0);
    const auto out = runHosted (*p, noise, 512, nullptr, &notes);
    CHECK_NEAR (out.getMagnitude (0, 4096), 0.25, 0.01);
    CHECK_NEAR (rms (out, 1, 0, 4096), 0.25 / std::sqrt (2.0), 0.01);
}

TEST_CASE ("engine/hosted/blocks larger than prepared are chunked with MIDI split")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Chunky", .latency = 3, .midiOut = true }, &fake);
    p->prepare (kRate, 64, 0);

    juce::MidiBuffer in, out;
    in.addEvent (juce::MidiMessage::noteOn (1, 40, 1.0f), 10);
    in.addEvent (juce::MidiMessage::noteOn (1, 41, 1.0f), 700);
    in.addEvent (juce::MidiMessage::noteOff (1, 40), 999);

    auto input = makeNoise (1000, 14);
    const auto output = runHosted (*p, input, 1000, nullptr, &in, &out);

    CHECK_LE (fake->getMaxBlockSizeSeen(), 64);
    CHECK_NEAR (maxDeviationFromDelayed (output, input, 3), 0.0, 1.0e-7);
    REQUIRE (out.getNumEvents() == 3);

    std::vector<std::pair<int, int>> events;
    for (const auto meta : out)
        events.emplace_back (meta.samplePosition, meta.getMessage().getNoteNumber());

    CHECK_EQ (events[0].first, 10);   CHECK_EQ (events[0].second, 52);
    CHECK_EQ (events[1].first, 700);  CHECK_EQ (events[1].second, 53);
    CHECK_EQ (events[2].first, 999);  CHECK_EQ (events[2].second, 52);
}

TEST_CASE ("engine/hosted/refreshLatency follows the plugin and keeps the dry aligned")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Lookahead", .latency = 10 }, &fake);
    p->setMix (0.5f);
    p->prepare (kRate, 256, 0);

    CHECK (! p->refreshLatency());
    fake->setLatency (300);
    CHECK_EQ (p->getLatencySamples(), 10);   // not until refreshed
    CHECK (p->refreshLatency());
    CHECK_EQ (p->getLatencySamples(), 300);

    // beyond the initial dry capacity (8192): the delay line is reallocated
    fake->setLatency (20000);
    CHECK (p->refreshLatency());
    CHECK_EQ (p->getLatencySamples(), 20000);

    runHosted (*p, makeNoise (24000, 1, 0.0f), 512);   // flush both delay lines with silence
    auto input = makeNoise (30000, 15);
    const auto out = runHosted (*p, input, 512);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 20000), 0.0, 1.0e-6);
}

TEST_CASE ("engine/hosted/latency is clamped to 2 seconds")
{
    auto p = hostFake ({ .name = "Huge", .latency = 30000 });
    p->prepare (8000.0, 256, 0);
    CHECK_EQ (p->getLatencySamples(), 16000);
}

TEST_CASE ("engine/hosted/latency change is posted to the message thread")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Poster" }, &fake);
    p->prepare (kRate, 256, 0);

    int calls = 0;
    p->onLatencyMaybeChanged = [&calls] { ++calls; };

    fake->setLatency (128);
    CHECK_EQ (calls, 0);   // asynchronous
    pumpMessages();
    CHECK_GE (calls, 1);
    CHECK (p->refreshLatency());
    CHECK_EQ (p->getLatencySamples(), 128);
}

TEST_CASE ("engine/hosted/state blob round trip and description")
{
    FakePlugin* a = nullptr;
    FakePlugin* b = nullptr;
    auto pa = hostFake ({ .name = "Stateful", .manufacturer = "Acme", .numParameters = 3 }, &a);
    auto pb = hostFake ({ .name = "Stateful", .manufacturer = "Acme", .numParameters = 3 }, &b);

    a->customState = "hello";
    a->setGain (0.125f);
    a->getParameters()[1]->setValue (0.9f);

    pb->setStateBlob (pa->getStateBlob());
    CHECK_EQ (b->customState, juce::String ("hello"));
    CHECK_NEAR (b->getParameters()[1]->getValue(), 0.9, 1.0e-6);

    CHECK_EQ (pa->getName(), juce::String ("Stateful"));
    CHECK_EQ (pa->getDescription().manufacturerName, juce::String ("Acme"));
}

TEST_CASE ("engine/hosted/non-realtime flag is forwarded")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Offline" }, &fake);
    p->prepare (kRate, 256, 0);

    runHosted (*p, makeNoise (256), 256, nullptr, nullptr, nullptr, true);
    CHECK (fake->isNonRealtimeSeen());
    runHosted (*p, makeNoise (256), 256, nullptr, nullptr, nullptr, false);
    CHECK (! fake->isNonRealtimeSeen());
}

TEST_CASE ("engine/hosted/unprepared plugin passes audio through")
{
    FakePlugin* fake = nullptr;
    auto p = hostFake ({ .name = "Cold", .gain = 0.0f }, &fake);

    auto input = makeNoise (512);
    const auto out = runHosted (*p, input, 512);
    CHECK_NEAR (maxDeviationFromDelayed (out, input, 0), 0.0, 1.0e-9);
    CHECK_EQ (fake->getProcessCount(), 0);
}
