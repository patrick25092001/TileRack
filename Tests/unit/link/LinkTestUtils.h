// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// A simulated DAW for the link tests: one global song of audio time, processed block by block by a sender and a receiver
// in whatever order and size the test wants. No clocks: the same run every time.

#include "framework/TestFramework.h"
#include "link/SharedMemory.h"
#include "link/Taps.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace tr::link::test
{

constexpr double kSampleRate = 48000.0;

inline juce::String uniqueGroup()
{
    return "test." + toString (randomId());
}

/** The transport over audio time: a list of changes, straight lines between them. */
struct Transport
{
    struct Change { std::int64_t at, position; bool playing; };
    std::vector<Change> changes { { 0, 0, false } };
    bool hasPosition = true;

    void change (std::int64_t at, std::int64_t position, bool playing)     { changes.push_back ({ at, position, playing }); }

    /** From 'at' to 'end': plays the loop [start, start + length) over and over. */
    void loop (std::int64_t at, std::int64_t end, std::int64_t start, std::int64_t length)
    {
        for (auto t = at; t < end; t += length)
            change (t, start, true);
    }

    BlockTime at (std::int64_t time) const
    {
        const auto* current = &changes.front();

        for (auto& c : changes)
            if (c.at <= time)
                current = &c;

        BlockTime t;
        t.playing = current->playing;
        t.hasPosition = hasPosition;
        t.hostPosition = hasPosition ? current->position + (current->playing ? time - current->at : 0) : 0;
        return t;
    }
};

/** Smooth, never repeating, different on both channels: any wrong shift shows at once. */
inline float smoothSignal (std::int64_t time, int channel)
{
    const auto t = (double) time / kSampleRate * juce::MathConstants<double>::twoPi;
    return (float) (0.30 * std::sin (t * 97.31) + 0.15 * std::sin (t * 211.77 + 1.0 + channel) + 0.05 * std::sin (t * 1.713));
}

constexpr float kSignalPeak = 0.5f;

/** What no smooth signal, faded in and out over 5 ms, ever exceeds from one sample to the next. */
inline float maxStep()
{
    const auto w = juce::MathConstants<double>::twoPi / kSampleRate;
    const auto slope = 0.30 * 97.31 * w + 0.15 * 211.77 * w + 0.05 * 1.713 * w;
    const auto fade = kSignalPeak * juce::MathConstants<double>::pi / (2.0 * 240.0);
    return (float) (2.0 * (slope + fade));       // the old signal and the new one at the same time
}

using Signal = std::function<float (std::int64_t time, int channel)>;

/** One rack: processes audio time from 'time' on. counter runs only while it is processed. */
struct Instance
{
    std::int64_t time = 0, counter = 0;
    const Transport* transport = nullptr;
    std::function<BlockTime (std::int64_t)> transportOverride;
    bool offline = false;

    BlockTime blockTime() const
    {
        auto t = transportOverride != nullptr ? transportOverride (time) : transport->at (time);
        t.counter = counter;
        t.offline = offline;
        return t;
    }

    void advance (int n)      { time += n; counter += n; }
    void skip (std::int64_t n)  { time += n; }          // the host didn't process it
};

struct SimSender : Instance
{
    std::shared_ptr<TapWriter> writer;
    Signal signal = smoothSignal;
    std::multimap<std::int64_t, juce::MidiMessage> midi;
    juce::AudioBuffer<float> buffer { 2, 16384 };

    void process (int n)
    {
        juce::MidiBuffer events;

        for (int i = 0; i < n; ++i)
            for (int ch = 0; ch < 2; ++ch)
                buffer.setSample (ch, i, signal (time + i, ch));

        for (auto it = midi.lower_bound (time); it != midi.end() && it->first < time + n; ++it)
            events.addEvent (it->second, (int) (it->first - time));

        if (writer != nullptr)
            writer->write (buffer, events, n, blockTime());

        advance (n);
    }
};

struct SimReceiver : Instance
{
    struct Event { std::int64_t time; juce::MidiMessage message; };

    std::unique_ptr<TapReader> reader;
    std::map<std::int64_t, std::array<float, 2>> output;        // by audio time
    std::vector<std::array<float, 2>> heard;                    // in the order it was played
    std::vector<Event> events;
    std::vector<TapState> states;
    int largestMidi = 0;                                        // bytes
    juce::AudioBuffer<float> buffer { 2, 16384 };

    void process (int n)
    {
        juce::MidiBuffer midi;
        midi.ensureSize (TapReader::kMidiReserveBytes);

        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill (buffer.getWritePointer (ch), 99.0f, buffer.getNumSamples());

        reader->read (buffer, midi, n, blockTime());

        for (int i = 0; i < n; ++i)
        {
            const std::array<float, 2> v { buffer.getSample (0, i), buffer.getSample (1, i) };
            output[time + i] = v;
            heard.push_back (v);
        }

        largestMidi = std::max (largestMidi, midi.data.size());

        for (const auto e : midi)
            events.push_back ({ time + e.samplePosition, e.getMessage() });

        states.push_back (reader->getState());
        advance (n);
    }
};

/** Sender and receiver with one tap between them. */
struct Studio
{
    explicit Studio (int senderBlock = 512, int receiverBlock = 512, int minimumLatency = 0)
        : maxSenderBlock (senderBlock)
    {
        sender.counter = 480000;            // the rack has been there for a while
        sender.transport = receiver.transport = &transport;
        receiver.reader = std::make_unique<TapReader> (group);
        receiver.reader->prepare (kSampleRate, receiverBlock);
        receiver.reader->setMinimumLatency (minimumLatency);
        connect();
    }

    void connect()
    {
        sender.writer = TapWriter::create (group);

        if (sender.writer != nullptr)
        {
            sender.writer->prepare (kSampleRate, maxSenderBlock);
            receiver.reader->poll (sender.writer->getToken());
        }
    }

    int latency() const         { return receiver.reader->getLatency(); }

    /** Whole cycles until audio time 'end'. */
    void run (std::int64_t end, int n, bool senderFirst)
    {
        while (receiver.time < end)
        {
            if (senderFirst)
                sender.process (n);

            receiver.process (n);

            if (! senderFirst)
                sender.process (n);
        }
    }

    /** First sample in [from, to) that isn't exactly the sent one, latency() samples late; -1 = all are. */
    std::int64_t firstWrong (std::int64_t from, std::int64_t to) const
    {
        for (auto t = from; t < to; ++t)
        {
            const auto it = receiver.output.find (t);

            if (it == receiver.output.end())
                return t;

            for (int ch = 0; ch < 2; ++ch)
                if (it->second[(size_t) ch] != sender.signal (t - latency(), ch))
                    return t;
        }

        return -1;
    }

    /** The largest sample-to-sample step in everything that was played. */
    float largestStep() const
    {
        std::array<float, 2> last { 0.0f, 0.0f };
        auto largest = 0.0f;

        for (auto& v : receiver.heard)
        {
            for (size_t ch = 0; ch < 2; ++ch)
                largest = std::max (largest, std::abs (v[ch] - last[ch]));

            last = v;
        }

        return largest;
    }

    bool isSilent (std::int64_t from, std::int64_t to) const
    {
        for (auto t = from; t < to; ++t)
            for (auto v : receiver.output.at (t))
                if (v != 0.0f)
                    return false;

        return true;
    }

    juce::String group = uniqueGroup();
    Transport transport;
    SimSender sender;
    SimReceiver receiver;
    int maxSenderBlock;
};

#define CHECK_ALIGNED(studio, from, to)    CHECK_EQ ((studio).firstWrong (from, to), (std::int64_t) -1)
#define CHECK_NO_CLICKS(studio)            CHECK_LE ((studio).largestStep(), maxStep())

} // namespace tr::link::test
