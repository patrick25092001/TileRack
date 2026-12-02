// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Shared helpers for the engine / macros / integration tests in this folder.

#include "framework/TestFramework.h"
#include "framework/FakePlugins.h"
#include "engine/RackEngine.h"
#include "engine/MacroBank.h"

#include <cmath>

namespace tr::test::enginetest
{

using tr::engine::HostedPlugin;
using tr::engine::RackEngine;
using tr::engine::Routing;
using Spec = FakePlugin::Spec;

constexpr double kRate = 48000.0;

/** A HostedPlugin around a new fake; 'raw' receives the fake (owned by the HostedPlugin). */
inline std::unique_ptr<HostedPlugin> hostFake (const Spec& spec, FakePlugin** raw = nullptr)
{
    auto fake = makeFake (spec);

    if (raw != nullptr)
        *raw = fake.get();

    return std::make_unique<HostedPlugin> (std::move (fake));
}

inline juce::AudioBuffer<float> makeImpulse (int numSamples, int position, float amplitude = 1.0f, int channels = 2)
{
    juce::AudioBuffer<float> b (channels, numSamples);
    b.clear();

    for (int ch = 0; ch < channels; ++ch)
        b.setSample (ch, position, amplitude);

    return b;
}

inline juce::AudioBuffer<float> makeNoise (int numSamples, int seed = 1, float amplitude = 0.5f, int channels = 2)
{
    juce::AudioBuffer<float> b (channels, numSamples);
    juce::Random random (seed);
    fillNoise (b, random, amplitude);
    return b;
}

/** Runs 'input' through the engine in blocks of blockSize (MIDI events given with absolute positions are delivered
    in the block that contains them; output MIDI is collected with absolute positions). */
inline juce::AudioBuffer<float> runEngine (RackEngine& engine, const juce::AudioBuffer<float>& input, int blockSize,
                                           const juce::AudioBuffer<float>* sidechain = nullptr,
                                           const juce::MidiBuffer* midiIn = nullptr, juce::MidiBuffer* midiOut = nullptr,
                                           juce::AudioPlayHead* playHead = nullptr, bool nonRealtime = false)
{
    juce::AudioBuffer<float> out (2, input.getNumSamples());
    juce::AudioBuffer<float> block (2, blockSize);
    juce::AudioBuffer<float> scBlock (2, blockSize);
    juce::MidiBuffer midi;

    for (int start = 0; start < input.getNumSamples(); start += blockSize)
    {
        const auto len = juce::jmin (blockSize, input.getNumSamples() - start);
        block.setSize (2, len, false, false, true);

        for (int ch = 0; ch < 2; ++ch)
            block.copyFrom (ch, 0, input, juce::jmin (ch, input.getNumChannels() - 1), start, len);

        if (sidechain != nullptr)
        {
            scBlock.setSize (2, len, false, false, true);

            for (int ch = 0; ch < 2; ++ch)
                scBlock.copyFrom (ch, 0, *sidechain, juce::jmin (ch, sidechain->getNumChannels() - 1), start, len);
        }

        midi.clear();

        if (midiIn != nullptr)
            midi.addEvents (*midiIn, start, len, -start);

        engine.process (block, sidechain != nullptr ? &scBlock : nullptr, midi, playHead, nonRealtime);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, start, block, ch, 0, len);

        if (midiOut != nullptr)
            midiOut->addEvents (midi, 0, len, start);
    }

    return out;
}

/** Same for a single HostedPlugin. */
inline juce::AudioBuffer<float> runHosted (HostedPlugin& plugin, const juce::AudioBuffer<float>& input, int blockSize,
                                           const juce::AudioBuffer<float>* sidechain = nullptr,
                                           const juce::MidiBuffer* midiIn = nullptr, juce::MidiBuffer* midiOut = nullptr,
                                           bool nonRealtime = false)
{
    juce::AudioBuffer<float> out (2, input.getNumSamples());
    juce::AudioBuffer<float> block (2, blockSize);
    juce::AudioBuffer<float> scBlock (2, blockSize);
    juce::MidiBuffer midi;

    for (int start = 0; start < input.getNumSamples(); start += blockSize)
    {
        const auto len = juce::jmin (blockSize, input.getNumSamples() - start);
        block.setSize (2, len, false, false, true);

        for (int ch = 0; ch < 2; ++ch)
            block.copyFrom (ch, 0, input, juce::jmin (ch, input.getNumChannels() - 1), start, len);

        if (sidechain != nullptr)
        {
            scBlock.setSize (2, len, false, false, true);

            for (int ch = 0; ch < 2; ++ch)
                scBlock.copyFrom (ch, 0, *sidechain, juce::jmin (ch, sidechain->getNumChannels() - 1), start, len);
        }

        midi.clear();

        if (midiIn != nullptr)
            midi.addEvents (*midiIn, start, len, -start);

        plugin.process (block, sidechain != nullptr ? &scBlock : nullptr, midi, nonRealtime);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom (ch, start, block, ch, 0, len);

        if (midiOut != nullptr)
            midiOut->addEvents (midi, 0, len, start);
    }

    return out;
}

/** max |a[n] - gain * b[n - delay]| over all channels (b treated as 0 before its start). */
inline double maxDeviationFromDelayed (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int delay,
                                       float gain = 1.0f, int fromSample = 0)
{
    double worst = 0.0;

    for (int ch = 0; ch < a.getNumChannels(); ++ch)
    {
        const auto bch = juce::jmin (ch, b.getNumChannels() - 1);

        for (int n = fromSample; n < a.getNumSamples(); ++n)
        {
            const auto ref = (n - delay >= 0 && n - delay < b.getNumSamples()) ? gain * b.getSample (bch, n - delay) : 0.0f;
            worst = juce::jmax (worst, (double) std::abs (a.getSample (ch, n) - ref));
        }
    }

    return worst;
}

inline int peakIndex (const juce::AudioBuffer<float>& b, int channel = 0)
{
    int best = 0;

    for (int n = 1; n < b.getNumSamples(); ++n)
        if (std::abs (b.getSample (channel, n)) > std::abs (b.getSample (channel, best)))
            best = n;

    return best;
}

inline double rms (const juce::AudioBuffer<float>& b, int channel, int start, int num)
{
    double sum = 0.0;

    for (int n = start; n < start + num; ++n)
        sum += (double) b.getSample (channel, n) * b.getSample (channel, n);

    return std::sqrt (sum / juce::jmax (1, num));
}

/** Sum of |x| outside [index - 0, index] i.e. everything except one sample. */
inline double energyExcept (const juce::AudioBuffer<float>& b, int channel, int index)
{
    double sum = 0.0;

    for (int n = 0; n < b.getNumSamples(); ++n)
        if (n != index)
            sum += std::abs (b.getSample (channel, n));

    return sum;
}

inline void pumpMessages (int milliseconds = 30)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds);
}

} // namespace tr::test::enginetest
