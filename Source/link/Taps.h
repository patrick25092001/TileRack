// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Audio and MIDI from one TileRack instance to others: the sender's TapWriter fills a ring in shared memory, any number
// of TapReaders deliver it delayed by a fixed number of samples, whatever the order in which the host runs the two
// (docs/SPEC.md 5.5). Made by Hub::createTap / Hub::openTap.
//
// Threads: write() and read() run on the audio thread (no locks, no allocation; only an offline render may wait for
// data). Everything else, including creation and destruction, belongs to the message thread; prepare() additionally
// must not overlap with write() / read() of the same object. The other side may vanish at any time.

#include "LinkTypes.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <functional>
#include <memory>

namespace tr::link
{

enum class TapState
{
    waiting,        // no data: the sender is gone, stopped or frozen, or the two aren't aligned yet
    active,
    late            // data comes, but too late again and again: a higher minimum latency helps
};

//==============================================================================
class TapWriter
{
public:
    /** group: the hub's group key. nullptr if there is no memory for it. */
    static std::shared_ptr<TapWriter> create (const juce::String& group);
    ~TapWriter();

    void prepare (double sampleRate, int maxBlockSize);

    /** Audio thread. Uses the first two channels (one: on both sides, none: silence) and the events within the block.
        Sysex above 1 KB is dropped. */
    void write (const juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi, int numSamples,
                const BlockTime&) noexcept;

    /** Names the ring; new for every TapWriter. */
    std::uint64_t getToken() const noexcept;

    /** Called when the writer is destroyed (used by the hub to take it out of the directory). */
    std::function<void()> onDestroyed;

private:
    struct Impl;
    explicit TapWriter (std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TapWriter)
};

//==============================================================================
class TapReader
{
public:
    /** read() adds at most about this many bytes to the MidiBuffer; reserve them with MidiBuffer::ensureSize. */
    static constexpr int kMidiReserveBytes = 32768;

    explicit TapReader (const juce::String& group);
    ~TapReader();

    //== message thread =========================================================================================
    void prepare (double sampleRate, int maxBlockSize);

    /** The user's own link latency; may be changed while the audio runs. */
    void setMinimumLatency (int samples);

    /** By how many samples the delivered signal lags: the largest of both sides' maximum block sizes and the minimum
        latency. */
    int getLatency() const noexcept;
    /** The latency changed because the sender's block size did (or the sender was found). */
    std::function<void()> onLatencyChanged;

    /** Connects to a ring (0: keeps the one it has) and frees what the audio thread has let go. The hub calls this. */
    void poll (std::uint64_t token);

    //== audio thread ===========================================================================================
    /** Overwrites the first two channels of audio (further ones: silence) and adds the MIDI events. numSamples: not
        more than prepared. */
    void read (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, int numSamples, const BlockTime&) noexcept;

    //== any thread =============================================================================================
    TapState getState() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TapReader)
};

} // namespace tr::link
