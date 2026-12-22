// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// MIDI through a tap: at the exact sample, and nothing hangs when the stream breaks.

#include "LinkTestUtils.h"

#include <random>
#include <set>

using namespace tr::link;
using namespace tr::link::test;

namespace
{
    constexpr int N = 512;

    /** Notes still on after all events. */
    std::set<std::pair<int, int>> hangingNotes (const std::vector<SimReceiver::Event>& events)
    {
        std::set<std::pair<int, int>> on;

        for (auto& e : events)
        {
            if (e.message.isNoteOn())           on.insert ({ e.message.getChannel(), e.message.getNoteNumber() });
            else if (e.message.isNoteOff())     on.erase ({ e.message.getChannel(), e.message.getNoteNumber() });
        }

        return on;
    }
}

TEST_CASE ("link/midi/arrives at the exact sample")
{
    std::mt19937 random (5);

    for (const auto senderFirst : { true, false })
    {
        Studio s;
        s.transport.change (0, 0, true);
        std::int64_t at = 10 * N;

        while (at < 380 * N)
        {
            const auto note = (int) (random() % 128);
            s.sender.midi.emplace (at, juce::MidiMessage::noteOn (1 + (int) (random() % 16), note, (juce::uint8) 100));
            s.sender.midi.emplace (at, juce::MidiMessage::controllerEvent (1, 7, note));           // same sample, in order
            at += 1 + (std::int64_t) (random() % 300);
        }

        s.run (400 * N, N, senderFirst);
        REQUIRE (s.receiver.events.size() == s.sender.midi.size());
        auto wrong = 0;
        auto sent = s.sender.midi.begin();

        for (auto& e : s.receiver.events)
        {
            wrong += e.time != sent->first + s.latency() || e.message.getDescription() != sent->second.getDescription() ? 1 : 0;
            ++sent;
        }

        CHECK_EQ (wrong, 0);
    }
}

TEST_CASE ("link/midi/sysex")
{
    Studio s;
    s.transport.change (0, 0, true);
    std::vector<juce::uint8> data (3000, 0x11);

    for (const auto size : { 1, 500, 1022, 1023, 3000 })            // plus F0 and F7: up to 1024 pass
        s.sender.midi.emplace (10 * N + size, juce::MidiMessage::createSysExMessage (data.data(), size));

    // More than the ring holds; it goes round several times.
    for (int i = 0; i < 3000; ++i)
        s.sender.midi.emplace (30 * N + i * 100, juce::MidiMessage::createSysExMessage (data.data(), 700));

    s.run (700 * N, N, false);
    REQUIRE (s.receiver.events.size() == 3 + 3000);
    CHECK_EQ (s.receiver.events[2].message.getSysExDataSize(), 1022);
    CHECK_EQ (s.receiver.events[2].time, (std::int64_t) 10 * N + 1022 + s.latency());
    CHECK_EQ (s.receiver.events.back().time, (std::int64_t) 30 * N + 299900 + s.latency());
}

TEST_CASE ("link/midi/notes end when the data goes missing")
{
    for (const auto how : { 0, 1, 2, 3 })
    {
        Studio s;
        s.transport.change (0, 0, true);

        for (int note = 40; note < 60; ++note)
            s.sender.midi.emplace (20 * N + note, juce::MidiMessage::noteOn (1 + note % 16, note, (juce::uint8) 90));

        s.sender.midi.emplace (21 * N, juce::MidiMessage::controllerEvent (3, 64, 127));
        s.sender.midi.emplace (50 * N, juce::MidiMessage::allNotesOff (1));     // inside the pause: never sent
        s.run (40 * N, N, true);
        CHECK_EQ ((int) hangingNotes (s.receiver.events).size(), 20);

        switch (how)
        {
            case 0:                                             // the sender isn't processed for a while
                s.sender.skip (30 * N);
                break;
            case 1:                                             // it is destroyed
                s.sender.writer.reset();
                break;
            case 2:                                             // it is replaced
                s.connect();
                break;
            default:                                            // the receiver isn't processed: it hears a jump
                for (int i = 0; i < 30; ++i)
                    s.sender.process (N);

                s.receiver.skip (30 * N);
                break;
        }

        for (int i = 0; i < 30; ++i)
        {
            s.receiver.process (N);

            if (how != 0)
                s.sender.process (N);
        }

        CHECK_EQ ((int) hangingNotes (s.receiver.events).size(), 0);
        auto pedalDown = false;

        for (auto& e : s.receiver.events)
            if (e.message.isController() && e.message.getControllerNumber() == 64 && e.message.getChannel() == 3)
                pedalDown = e.message.getControllerValue() >= 64;

        CHECK (! pedalDown);
    }
}

TEST_CASE ("link/midi/a flood never allocates and never loses note-offs")
{
    Studio s;
    s.transport.change (0, 0, true);

    for (int i = 0; i < 128; ++i)
        s.sender.midi.emplace (20 * N + i, juce::MidiMessage::noteOn (1, i, (juce::uint8) 90));

    for (int i = 0; i < 4000; ++i)
        s.sender.midi.emplace (30 * N, juce::MidiMessage::controllerEvent (2, 1, i % 128));

    for (int i = 0; i < 128; ++i)
        s.sender.midi.emplace (30 * N + 1, juce::MidiMessage::noteOff (1, i));

    s.run (60 * N, N, true);
    CHECK_EQ ((int) hangingNotes (s.receiver.events).size(), 0);
    CHECK_LE (s.receiver.largestMidi, TapReader::kMidiReserveBytes);
    CHECK_GT (s.receiver.largestMidi, 8192);
}

TEST_CASE ("link/midi/transport loop keeps held notes")
{
    Studio s;
    s.transport.change (0, 0, true);
    s.transport.loop (30 * N, 60 * N, 0, 5 * N);
    s.sender.midi.emplace (20 * N, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 90));
    s.sender.midi.emplace (70 * N, juce::MidiMessage::noteOff (1, 60));
    s.run (100 * N, N, false);
    REQUIRE (s.receiver.events.size() == 2);
    CHECK_EQ (s.receiver.events[1].time, (std::int64_t) 71 * N);
}
