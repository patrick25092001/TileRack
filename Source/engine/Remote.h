// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// How the engine exchanges audio and MIDI with other racks without knowing anything about the link between them: the
// session implements these two interfaces with shared-memory taps (Source/link), the tests with buffers.

#include "../link/LinkTypes.h"

#include <juce_audio_basics/juce_audio_basics.h>

namespace tr::engine
{

using link::BlockTime;

/** Delivers what a node of another rack puts out. */
struct RemoteSource
{
    virtual ~RemoteSource() = default;

    /** Samples by which the delivered audio and MIDI lag: the sender's node latency + the link latency. Not called on
        the audio thread. After a change, call RackEngine::remoteLatencyChanged. */
    virtual int getLatency() const noexcept = 0;

    /** Audio thread, once per block (numSamples <= max block size). Fills both channels of audio, which is exactly
        numSamples long, and adds the events of the block to midi, which is empty. */
    virtual void read (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, int numSamples, const BlockTime&) noexcept = 0;
};

/** Takes what a node of this rack puts out. */
struct TapSink
{
    virtual ~TapSink() = default;

    /** Audio thread, once per block (numSamples <= max block size), stereo. Audio and MIDI lag the rack's input alike,
        by RackEngine::getNodeLatency. The block time is that of the rack's input. Blocks may be missing (the counter in
        the block time shows the gap). */
    virtual void write (const juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi, int numSamples, const BlockTime&) noexcept = 0;
};

} // namespace tr::engine
