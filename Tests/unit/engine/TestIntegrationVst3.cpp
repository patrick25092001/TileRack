// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Real plugins (area "integration"): skipped when the plugin isn't installed. Instances are created on the message
// thread (this test thread), like the catalog does.

#include "EngineTestUtils.h"

using namespace tr::test;
using namespace tr::test::enginetest;

namespace
{
    const char* const kGainPath = "C:\\Program Files\\Common Files\\VST3\\kiloHearts\\kHs Gain.vst3";
    const char* const kProQPath = "C:\\Program Files\\Common Files\\VST3\\FabFilter\\FabFilter Pro-Q 4.vst3";

    std::unique_ptr<juce::AudioPluginInstance> loadVst3 (const juce::String& path, juce::String& error)
    {
        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> types;
        format.findAllTypesForFile (types, path);

        if (types.isEmpty())
        {
            error = "no plugin types found in " + path;
            return nullptr;
        }

        return format.createInstanceFromDescription (*types[0], kRate, 512, error);
    }
}

TEST_CASE ("integration/vst3/kHs Gain + Pro-Q 4 in a serial rack")
{
    if (! juce::File (kGainPath).exists() || ! juce::File (kProQPath).exists())
        SKIP_TEST ("kHs Gain or FabFilter Pro-Q 4 is not installed");

    juce::String error;
    auto gain = loadVst3 (kGainPath, error);
    REQUIRE_MSG (gain != nullptr, error);
    auto proq = loadVst3 (kProQPath, error);
    REQUIRE_MSG (proq != nullptr, error);

    TEST_INFO ("loaded " + gain->getName() + " and " + proq->getName());

    RackEngine engine;
    engine.addPlugin (1, std::make_unique<HostedPlugin> (std::move (gain)));
    engine.addPlugin (2, std::make_unique<HostedPlugin> (std::move (proq)));
    engine.prepare (kRate, 512, 2, 0);

    auto* a = engine.getPlugin (1);
    auto* b = engine.getPlugin (2);
    REQUIRE (a != nullptr && b != nullptr);

    TEST_INFO ("buses: " + a->getName() + " in " + juce::String (a->getMainInputChannels()) + " out "
               + juce::String (a->getMainOutputChannels()) + ", " + b->getName() + " in "
               + juce::String (b->getMainInputChannels()) + " out " + juce::String (b->getMainOutputChannels())
               + " sidechain " + juce::String (b->getSidechainChannels()));
    TEST_INFO ("latency: " + juce::String (a->getLatencySamples()) + " + " + juce::String (b->getLatencySamples())
               + " = " + juce::String (engine.getTotalLatency()) + " samples");

    CHECK_EQ (a->getMainOutputChannels(), 2);
    CHECK_EQ (b->getMainOutputChannels(), 2);
    CHECK (! a->isInstrument());
    CHECK (! b->isInstrument());
    CHECK_EQ (engine.getTotalLatency(), a->getLatencySamples() + b->getLatencySamples());
    CHECK_EQ (engine.getTotalLatency(), b->getInstance().getLatencySamples() + a->getInstance().getLatencySamples());

    auto input = makeNoise ((int) kRate, 77, 0.25f);
    const auto out = runEngine (engine, input, 512);

    CHECK (allFinite (out));
    CHECK_GT (rms (out, 0, 24000, 24000), 0.01);
    CHECK_GT (rms (out, 1, 24000, 24000), 0.01);
    CHECK (! a->hasCrashed());
    CHECK (! b->hasCrashed());

    // default settings are (near) neutral for both: the output follows the latency-aligned input
    const auto latency = engine.getTotalLatency();
    double err = 0.0, ref = 0.0;

    for (int n = 24000; n < 48000; ++n)
    {
        const auto d = out.getSample (0, n) - input.getSample (0, n - latency);
        err += d * d;
        ref += (double) input.getSample (0, n - latency) * input.getSample (0, n - latency);
    }

    TEST_INFO ("residual vs. delayed input: " + juce::String (juce::Decibels::gainToDecibels (std::sqrt (err / ref)), 1) + " dB");
    CHECK_SOFT (err < ref * 0.01, "default settings are expected to be close to neutral");

    // bypass + mix keep everything finite and the latency constant
    b->setBypassed (true);
    a->setMix (0.5f);
    const auto out2 = runEngine (engine, input, 333);
    CHECK (allFinite (out2));
    CHECK_EQ (engine.getTotalLatency(), latency);

    // state round trip through the wrapper
    const auto state = b->getStateBlob();
    CHECK_GT ((int) state.getSize(), 0);
    b->setStateBlob (state);
}

TEST_CASE ("integration/vst3/Pro-Q 4 parallel with kHs Gain and macro push")
{
    if (! juce::File (kGainPath).exists() || ! juce::File (kProQPath).exists())
        SKIP_TEST ("kHs Gain or FabFilter Pro-Q 4 is not installed");

    juce::String error;
    auto gain = loadVst3 (kGainPath, error);
    REQUIRE_MSG (gain != nullptr, error);
    auto proq = loadVst3 (kProQPath, error);
    REQUIRE_MSG (proq != nullptr, error);

    RackEngine engine;
    engine.setRouting (Routing::parallel);
    engine.addPlugin (1, std::make_unique<HostedPlugin> (std::move (gain)));
    engine.addPlugin (2, std::make_unique<HostedPlugin> (std::move (proq)));
    engine.prepare (kRate, 256, 2, 2);

    CHECK_EQ (engine.getTotalLatency(), juce::jmax (engine.getPlugin (1)->getLatencySamples(),
                                                    engine.getPlugin (2)->getLatencySamples()));

    auto owner = makeFake ({ .name = "Owner" });
    tr::engine::MacroBank bank (*owner);
    bank.setEngine (&engine);
    bank.pluginsChanged();

    auto& params = engine.getPlugin (1)->getInstance().getParameters();
    REQUIRE (params.size() > 0);
    REQUIRE (bank.map (0, 1, 0));
    TEST_INFO ("macro 1: " + bank.getParameter (0)->getName (100));

    const auto target = params[0]->getValue() > 0.5f ? 0.2f : 0.8f;
    bank.getParameter (0)->setValueNotifyingHost (target);
    bank.pushToHostedParameters();
    CHECK_NEAR (params[0]->getValue(), target, 0.02);

    auto input = makeNoise (24000, 5, 0.25f);
    auto sc = makeNoise (24000, 6, 0.25f);
    const auto out = runEngine (engine, input, 256, &sc);
    CHECK (allFinite (out));
    CHECK_GT (rms (out, 0, 12000, 12000), 0.001);

    bank.setEngine (nullptr);
}
