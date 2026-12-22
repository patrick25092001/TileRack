// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "unit/session/SessionTestUtils.h"
#include "unit/session/LegacyStates.h"
#include "unit/engine/EngineTestUtils.h"
#include "PluginProcessor.h"

// TileRackProcessor (the fx variant: the test runners define TILERACK_INSTRUMENT=0): host bypass, garbage state,
// processing mode, play head of oversized blocks. Only TileRackTests compiles this folder.

using namespace tr::test;

namespace
{
    using tr::test::enginetest::hostFake;
    using tr::test::enginetest::makeNoise;
    using Spec = FakePlugin::Spec;

    constexpr double kRate = 48000.0;

    /** A processor on a temp data directory (the user's config and catalog stay untouched; an empty catalog cache
        keeps the catalog from scanning). */
    struct ProcessorRig
    {
        ProcessorRig()
        {
            sessiontest::writeCatalogCache (dir.dir.getChildFile ("plugins.xml"), {});
            processor = std::make_unique<TileRackProcessor>();
        }

        ~ProcessorRig()
        {
            processor.reset();
        }

        /** Adds a fake straight to the engine (no window needed for audio tests). */
        FakePlugin* add (tr::wm::WindowId id, const Spec& spec)
        {
            FakePlugin* raw = nullptr;
            processor->getSession().getEngine().addPlugin (id, hostFake (spec, &raw));
            return raw;
        }

        juce::AudioParameterFloat* parameter (const juce::String& name) const
        {
            for (auto* p : processor->getParameters())
                if (p->getName (64) == name)
                    return dynamic_cast<juce::AudioParameterFloat*> (p);

            return nullptr;
        }

        /** Runs 'input' (channel count = the processor's buffer layout) through the processor in blocks. */
        juce::AudioBuffer<float> run (const juce::AudioBuffer<float>& input, int blockSize, bool bypassed)
        {
            juce::AudioBuffer<float> out (input.getNumChannels(), input.getNumSamples());
            juce::AudioBuffer<float> block (input.getNumChannels(), blockSize);
            juce::MidiBuffer midi;

            for (int start = 0; start < input.getNumSamples(); start += blockSize)
            {
                const auto len = juce::jmin (blockSize, input.getNumSamples() - start);
                block.setSize (input.getNumChannels(), len, false, false, true);

                for (int ch = 0; ch < input.getNumChannels(); ++ch)
                    block.copyFrom (ch, 0, input, ch, start, len);

                midi.clear();

                if (bypassed)
                    processor->processBlockBypassed (block, midi);
                else
                    processor->processBlock (block, midi);

                for (int ch = 0; ch < input.getNumChannels(); ++ch)
                    out.copyFrom (ch, start, block, ch, 0, len);
            }

            return out;
        }

        sessiontest::TempDataDir dir;
        std::unique_ptr<TileRackProcessor> processor;
    };

    struct MovingPlayHead final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (playing);
            info.setBpm (120.0);
            info.setTimeInSamples (timeInSamples);
            info.setTimeInSeconds ((double) timeInSamples / kRate);
            info.setPpqPosition (ppq);
            return info;
        }

        bool playing = true;
        juce::int64 timeInSamples = 48000;
        double ppq = 2.0;
    };
}

//==============================================================================
TEST_CASE ("processor/host bypass outputs the input delayed by the reported latency")
{
    ProcessorRig rig;
    auto& proc = *rig.processor;
    proc.prepareToPlay (kRate, 256);
    rig.add (1, { .name = "Latent Half", .latency = 64, .gain = 0.5f });
    REQUIRE (proc.getLatencySamples() == 64);

    const auto input = makeNoise (256 * 16, 21);

    // Normal processing: the rack's output.
    const auto wet = rig.run (input, 256, false);
    CHECK_NEAR (enginetest::maxDeviationFromDelayed (wet, input, 64, 0.5f, 64), 0.0, 1.0e-6);

    // Bypassed by the host: after the 10 ms crossfade exactly the input, still delayed by the 64 samples the host
    // keeps compensating (JUCE's default would pass it through undelayed).
    juce::AudioBuffer<float> more (2, 256 * 16);
    juce::Random random (77);
    fillNoise (more, random, 0.5f);

    juce::AudioBuffer<float> stream (2, input.getNumSamples() + more.getNumSamples());

    for (int ch = 0; ch < 2; ++ch)
    {
        stream.copyFrom (ch, 0, input, ch, 0, input.getNumSamples());
        stream.copyFrom (ch, input.getNumSamples(), more, ch, 0, more.getNumSamples());
    }

    const auto bypassed = rig.run (more, 256, true);
    const auto fade = (int) (0.010 * kRate) + 1;
    double worst = 0.0;

    for (int ch = 0; ch < 2; ++ch)
        for (int n = fade; n < bypassed.getNumSamples(); ++n)
            worst = juce::jmax (worst, (double) std::abs (bypassed.getSample (ch, n)
                                                           - stream.getSample (ch, input.getNumSamples() + n - 64)));

    CHECK_NEAR (worst, 0.0, 1.0e-7);
    CHECK_EQ (proc.getLatencySamples(), 64);

    // And back: the rack kept running while bypassed, so its output is right again after the fade.
    const auto again = rig.run (input, 256, false);
    double worstWet = 0.0;

    for (int n = fade + 64; n < again.getNumSamples(); ++n)
        worstWet = juce::jmax (worstWet, (double) std::abs (again.getSample (0, n) - 0.5f * input.getSample (0, n - 64)));

    CHECK_NEAR (worstWet, 0.0, 1.0e-6);
    proc.releaseResources();
}

TEST_CASE ("processor/host bypass toggles without a click")
{
    ProcessorRig rig;
    auto& proc = *rig.processor;
    proc.prepareToPlay (kRate, 256);
    rig.add (1, { .name = "Half", .gain = 0.5f });

    juce::AudioBuffer<float> dc (2, 256 * 8);

    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (dc.getWritePointer (ch), 1.0f, dc.getNumSamples());

    const auto wet = rig.run (dc, 256, false);
    CHECK_NEAR (wet.getSample (0, wet.getNumSamples() - 1), 0.5, 1.0e-6);

    const auto bypassed = rig.run (dc, 256, true);
    float previous = 0.5f, biggestStep = 0.0f;

    for (int n = 0; n < bypassed.getNumSamples(); ++n)
    {
        biggestStep = juce::jmax (biggestStep, std::abs (bypassed.getSample (0, n) - previous));
        previous = bypassed.getSample (0, n);
    }

    CHECK_LT (biggestStep, 0.5f / 400.0f);   // 0.5 -> 1.0 over 480 samples
    CHECK_NEAR (previous, 1.0, 1.0e-6);

    const auto back = rig.run (dc, 256, false);
    biggestStep = 0.0f;

    for (int n = 0; n < back.getNumSamples(); ++n)
    {
        biggestStep = juce::jmax (biggestStep, std::abs (back.getSample (0, n) - previous));
        previous = back.getSample (0, n);
    }

    CHECK_LT (biggestStep, 0.5f / 400.0f);
    CHECK_NEAR (previous, 0.5, 1.0e-6);
    proc.releaseResources();
}

TEST_CASE ("processor/host bypass with mono in and stereo out feeds both channels")
{
    ProcessorRig rig;
    auto& proc = *rig.processor;

    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::mono());
    layout.inputBuses.add (juce::AudioChannelSet::disabled());
    layout.outputBuses.add (juce::AudioChannelSet::stereo());
    REQUIRE (proc.setBusesLayout (layout));

    proc.prepareToPlay (kRate, 256);

    juce::AudioBuffer<float> input (2, 256 * 8);
    input.clear();
    juce::FloatVectorOperations::fill (input.getWritePointer (0), 0.25f, input.getNumSamples());   // channel 0 = the mono input

    const auto out = rig.run (input, 256, true);
    const auto last = out.getNumSamples() - 1;
    CHECK_NEAR (out.getSample (0, last), 0.25, 1.0e-6);
    CHECK_NEAR (out.getSample (1, last), 0.25, 1.0e-6);   // the default implementation cleared this channel
    proc.releaseResources();
}

//==============================================================================
TEST_CASE ("processor/state with NaN mix and output falls back to the defaults")
{
    ProcessorRig rig;
    auto& proc = *rig.processor;
    proc.prepareToPlay (kRate, 256);

    auto* mix = rig.parameter ("Mix");
    auto* output = rig.parameter ("Output");
    REQUIRE (mix != nullptr && output != nullptr);

    *mix = 40.0f;
    *output = -6.0f;

    juce::XmlElement xml ("TILERACKPLUGIN");
    xml.setAttribute ("version", 1);
    xml.setAttribute ("mix", "nan");
    xml.setAttribute ("output", "-nan");

    juce::MemoryBlock state;
    juce::AudioProcessor::copyXmlToBinary (xml, state);
    proc.setStateInformation (state.getData(), (int) state.getSize());

    CHECK (std::isfinite (mix->get()));
    CHECK (std::isfinite (output->get()));
    CHECK_NEAR (mix->get(), 100.0, 1.0e-4);
    CHECK_NEAR (output->get(), 0.0, 1.0e-4);

    xml.setAttribute ("mix", "inf");
    xml.setAttribute ("output", "1e999");
    state.reset();
    juce::AudioProcessor::copyXmlToBinary (xml, state);
    proc.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (std::isfinite (mix->get()));
    CHECK (std::isfinite (output->get()));

    const auto out = rig.run (makeNoise (1024, 4), 256, false);
    CHECK (allFinite (out));
    CHECK_GT (out.getMagnitude (0, 1024), 0.1f);
    proc.releaseResources();
}

//==============================================================================
TEST_CASE ("processor/state saved by 0.1.0 restores mix, output and the rack")
{
    // The wrapper exactly as 0.1.0 wrote it (format 1). The rack's plugins are test fakes this processor can't
    // instantiate: they come back as missing placeholders that keep their saved description and state.
    for (const auto withVersion : { true, false })
    {
        ProcessorRig rig;
        auto& proc = *rig.processor;

        juce::XmlElement wrapper ("TILERACKPLUGIN");

        if (withVersion)
            wrapper.setAttribute ("version", 1);

        wrapper.setAttribute ("mix", 40.0);
        wrapper.setAttribute ("output", -6.0);
        wrapper.createNewChildElement ("SESSION")->addTextElement (legacy::sessionV1Binary().toBase64Encoding());

        juce::MemoryBlock state;
        juce::AudioProcessor::copyXmlToBinary (wrapper, state);
        proc.setStateInformation (state.getData(), (int) state.getSize());
        sessiontest::pumpMessages (50);

        TEST_INFO (withVersion ? "with version attribute" : "without version attribute");
        CHECK_NEAR (rig.parameter ("Mix")->get(), 40.0, 1.0e-4);
        CHECK_NEAR (rig.parameter ("Output")->get(), -6.0, 1.0e-4);

        auto& session = proc.getSession();
        CHECK (session.wasStateRestored());
        CHECK (session.isMissing (1));
        CHECK (session.isMissing (2));
        CHECK_EQ (session.getEditorSize(), tr::wm::Point (1500, 850));

        // Saved again: current wrapper version, the missing plugins written back unchanged.
        juce::MemoryBlock resaved;
        proc.getStateInformation (resaved);
        const auto xml = juce::AudioProcessor::getXmlFromBinary (resaved.getData(), (int) resaved.getSize());
        REQUIRE (xml != nullptr);
        CHECK_EQ (xml->getIntAttribute ("version"), 1);

        juce::MemoryBlock sessionBlob;
        REQUIRE (xml->getChildByName ("SESSION") != nullptr);
        REQUIRE (sessionBlob.fromBase64Encoding (xml->getChildByName ("SESSION")->getAllSubText().trim()));
        const auto sessionXml = juce::AudioProcessor::getXmlFromBinary (sessionBlob.getData(), (int) sessionBlob.getSize());
        REQUIRE (sessionXml != nullptr);

        const auto* alpha = sessiontest::findPluginElement (*sessionXml, 1);
        REQUIRE (alpha != nullptr);
        REQUIRE (alpha->getChildByName ("STATE") != nullptr);
        CHECK (alpha->getChildByName ("STATE")->getAllSubText().startsWith ("121.FEzREMEUAQUQ"));
        REQUIRE (alpha->getChildByName ("PLUGIN") != nullptr);
        CHECK_EQ (alpha->getChildByName ("PLUGIN")->getStringAttribute ("name"), juce::String ("Alpha"));
    }
}

//==============================================================================
TEST_CASE ("processor/hosted plugins are prepared in the host's processing mode")
{
    ProcessorRig rig;
    auto& proc = *rig.processor;
    auto* fake = rig.add (1, { .name = "Renderer" });

    proc.setNonRealtime (true);              // what the VST3 wrapper does in setupProcessing (kOffline)
    proc.prepareToPlay (kRate, 256);
    CHECK (fake->wasNonRealtimeAtPrepare());

    rig.run (makeNoise (512, 2), 256, false);
    proc.releaseResources();

    proc.setNonRealtime (false);             // back to live playback
    proc.prepareToPlay (kRate, 256);
    CHECK (! fake->wasNonRealtimeAtPrepare());
    CHECK (! fake->isNonRealtime());
    proc.releaseResources();
}

//==============================================================================
TEST_CASE ("processor/oversized host blocks advance the play head for every chunk")
{
    ProcessorRig rig;
    auto& proc = *rig.processor;
    proc.prepareToPlay (kRate, 128);
    auto* fake = rig.add (1, { .name = "Synced" });

    MovingPlayHead head;
    proc.setPlayHead (&head);

    juce::AudioBuffer<float> block (2, 384);   // three times what prepareToPlay announced
    block.clear();
    juce::MidiBuffer midi;
    proc.processBlock (block, midi);

    auto seen = fake->getBlockPositionsSeen();
    REQUIRE (seen.size() == 3);
    CHECK_EQ (seen[0].first, (juce::int64) 48000);
    CHECK_EQ (seen[1].first, (juce::int64) 48128);
    CHECK_EQ (seen[2].first, (juce::int64) 48256);
    CHECK_NEAR (seen[0].second, 2.0, 1.0e-12);
    CHECK_NEAR (seen[1].second, 2.0 + 128.0 / kRate * 2.0, 1.0e-9);   // 120 bpm = 2 quarter notes per second
    CHECK_NEAR (seen[2].second, 2.0 + 256.0 / kRate * 2.0, 1.0e-9);

    // A stopped transport doesn't move.
    head.playing = false;
    proc.processBlock (block, midi);
    seen = fake->getBlockPositionsSeen();
    REQUIRE (seen.size() == 6);
    CHECK_EQ (seen[4].first, (juce::int64) 48000);
    CHECK_EQ (seen[5].first, (juce::int64) 48000);

    // A normal block gets the host's play head itself.
    head.playing = true;
    juce::AudioBuffer<float> small (2, 128);
    small.clear();
    proc.processBlock (small, midi);
    CHECK (fake->getPlayHeadSeen() == &head);

    proc.setPlayHead (nullptr);
    proc.releaseResources();
}

//==============================================================================
TEST_CASE ("processor/link: racks of one host find each other; track name, tail and 'project changed'")
{
    struct Host final : juce::AudioProcessorListener
    {
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}

        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& details) override
        {
            projectChanged += details.nonParameterStateChanged ? 1 : 0;
        }

        int projectChanged = 0;
    };

    ProcessorRig rig;
    Host host;
    auto& bass = *rig.processor;
    auto drums = std::make_unique<TileRackProcessor>();
    bass.addListener (&host);
    bass.prepareToPlay (kRate, 256);
    drums->prepareToPlay (kRate, 256);

    juce::AudioProcessor::TrackProperties track;
    track.name = "Drums";
    track.colourARGB = 0xff20c040;
    drums->updateTrackProperties (track);

    const auto findDrums = [&]() -> std::optional<tr::RackInfo>
    {
        for (auto& r : bass.getSession().getLinkedRacks())
            if (r.name == "Drums" && ! r.isSelf)
                return r;

        return std::nullopt;
    };

    for (int i = 0; i < 200 && ! findDrums().has_value(); ++i)
        sessiontest::pumpMessages (10);

    const auto seen = findDrums();
    REQUIRE (seen.has_value());
    CHECK (seen->colour == juce::Colour (0xff20c040));
    CHECK (! seen->instrument);
    CHECK_EQ (host.projectChanged, 0);
    CHECK_EQ (bass.getTailLengthSeconds(), 0.0);

    // A wire from there: the host mustn't put this track to sleep, and learns of the change and the latency.
    CHECK (bass.getSession().dispatchLine ("wire @Drums/in out"));
    CHECK (std::isinf (bass.getTailLengthSeconds()));
    sessiontest::pumpMessages (100);
    CHECK_EQ (host.projectChanged, 1);
    CHECK_EQ (bass.getLatencySamples(), 256);

    // An edit made from the other rack.
    auto answered = false;
    drums->getSession().dispatchTo (bass.getSession().getLinkId(), "unwire @" + tr::link::toString (seen->id) + "/in out",
                                    [&] (juce::Result r) { answered = true; CHECK (r.wasOk()); });

    for (int i = 0; i < 200 && ! answered; ++i)
        sessiontest::pumpMessages (10);

    CHECK (answered);
    sessiontest::pumpMessages (50);
    CHECK_EQ (host.projectChanged, 2);
    CHECK_EQ (bass.getTailLengthSeconds(), 0.0);
    CHECK_EQ (bass.getLatencySamples(), 0);

    // Saving and loading keeps who it is.
    const auto id = bass.getSession().getLinkId();
    juce::MemoryBlock state;
    bass.getStateInformation (state);
    bass.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (bass.getSession().getLinkId() == id);
    sessiontest::pumpMessages (50);
    CHECK_EQ (host.projectChanged, 2);

    bass.removeListener (&host);
}
