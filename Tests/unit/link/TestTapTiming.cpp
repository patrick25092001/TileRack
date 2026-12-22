// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// The delay of a tap is exactly its latency, whatever the host does (Source/link/Taps.h, Alignment.h).

#include "LinkTestUtils.h"

#include <atomic>
#include <random>
#include <thread>

using namespace tr::link;
using namespace tr::link::test;

namespace
{
    constexpr int N = 512;

    /** Silence until the song starts, then sound at once (a cosine: the hardest attack). */
    Signal startingAt (std::int64_t start)
    {
        return [start] (std::int64_t t, int ch)
        {
            return t < start ? 0.0f : 0.5f * (float) std::cos ((double) (t - start) * 0.0131 + ch * 0.1);
        };
    }
}

TEST_CASE ("link/timing/steady playback, sender first")
{
    Studio s;
    s.transport.change (0, 1000, true);
    s.run (100 * N, N, true);
    CHECK_EQ (s.latency(), N);
    CHECK_ALIGNED (s, 4 * N, 100 * N);
    CHECK_NO_CLICKS (s);
    CHECK (s.receiver.states.back() == TapState::active);
}

TEST_CASE ("link/timing/steady playback, receiver first")
{
    Studio s;
    s.transport.change (0, 1000, true);
    s.run (100 * N, N, false);
    CHECK_ALIGNED (s, 5 * N, 100 * N);
    CHECK_NO_CLICKS (s);
    CHECK (s.receiver.states.back() == TapState::active);
}

TEST_CASE ("link/timing/order changes every block")
{
    Studio s;
    s.transport.change (0, 0, true);

    for (int i = 0; i < 200; ++i)
        s.run ((i + 1) * N, N, i % 2 == 0);

    CHECK_ALIGNED (s, 5 * N, 200 * N);
    CHECK_NO_CLICKS (s);

    Studio r;
    r.transport.change (0, 0, true);
    std::mt19937 random (7);

    for (int i = 0; i < 400; ++i)
        r.run ((i + 1) * N, N, random() % 3 == 0);

    CHECK_ALIGNED (r, 5 * N, 400 * N);
    CHECK_NO_CLICKS (r);
}

TEST_CASE ("link/timing/the first beat after pressing play is untouched")
{
    for (const auto senderFirst : { true, false })
        for (const auto first : { true, false })
        {
            Studio s;
            constexpr auto start = 40 * N;
            s.transport.change (start, 96000, true);
            s.sender.signal = startingAt (start);
            s.run (20 * N, N, senderFirst);             // stopped; the order may differ from the one during playback
            s.run (100 * N, N, first);
            CHECK_ALIGNED (s, 5 * N, 100 * N);
        }
}

TEST_CASE ("link/timing/unequal and varying block sizes")
{
    struct Sizes { int sender, receiver; };

    for (const auto sizes : { Sizes { 1024, 128 }, Sizes { 64, 2048 }, Sizes { 480, 512 }, Sizes { 333, 1000 } })
    {
        Studio s (sizes.sender, sizes.receiver);
        s.transport.change (0, 0, true);
        CHECK_EQ (s.latency(), juce::jmax (sizes.sender, sizes.receiver));

        // Each side runs whenever the other one has caught up, as in cycles of different length.
        while (s.receiver.time < 200000)
        {
            if (s.sender.time <= s.receiver.time)
                s.sender.process (sizes.sender);
            else
                s.receiver.process (sizes.receiver);
        }

        CHECK_ALIGNED (s, 5 * 2048, 200000);
        CHECK_NO_CLICKS (s);
    }

    // Any size up to the maximum, differently split on both sides, in any order.
    Studio s;
    s.transport.change (0, 777, true);
    std::mt19937 random (3);

    for (std::int64_t cycleEnd = N; cycleEnd < 600 * N; cycleEnd += N)
    {
        const auto fill = [&] (auto& instance)
        {
            while (instance.time < cycleEnd)
                instance.process ((int) std::min<std::int64_t> (cycleEnd - instance.time, 1 + (int) (random() % N)));
        };

        if (random() % 2 == 0)  { fill (s.sender); fill (s.receiver); }
        else                    { fill (s.receiver); fill (s.sender); }
    }

    CHECK_ALIGNED (s, 6 * N, 599 * N);
    CHECK_NO_CLICKS (s);
}

TEST_CASE ("link/timing/transport stops and starts again")
{
    for (const auto senderFirst : { true, false })
    {
        Studio s;
        s.transport.change (0, 0, true);
        s.transport.change (50 * N, 50 * N, false);
        s.transport.change (90 * N, 10 * N, true);           // from an earlier place
        s.transport.change (130 * N, 48000, false);
        s.transport.change (131 * N, 48000, true);           // one block only
        s.run (200 * N, N, senderFirst);
        CHECK_ALIGNED (s, 5 * N, 200 * N);                   // also while it stands still
        CHECK_NO_CLICKS (s);
    }
}

TEST_CASE ("link/timing/loops and locates")
{
    for (const auto senderFirst : { true, false })
    {
        Studio s;
        s.transport.change (0, 0, true);
        s.transport.loop (50 * N, 90 * N, 4 * N, 4 * N);                    // whole blocks
        s.transport.loop (90 * N, 90 * N + 40 * 1111, 5000, 1111);          // wraps within blocks
        const auto after = 90 * N + 40 * 1111;
        s.transport.change (after, 5000000, true);                          // far ahead
        s.transport.change (after + 20 * N, 5000000 + 21 * N, true);        // one block ahead
        s.transport.change (after + 40 * N, 100, true);                     // back
        s.run (after + 80 * N, N, senderFirst);
        CHECK_ALIGNED (s, 5 * N, after + 80 * N);
        CHECK_NO_CLICKS (s);
    }
}

TEST_CASE ("link/timing/a jump reaches the two one block apart")
{
    // One side already gets the new position for the block that the other one still renders at the old one.
    for (const auto early : { true, false })
        for (const auto senderFirst : { true, false })
        {
            Studio s;
            s.transport.change (0, 0, true);
            s.transport.change (60 * N, 960000, true);
            s.transport.change (100 * N, 100, true);
            s.transport.change (140 * N, 100 + 41 * N, true);
            s.transport.change (180 * N, 0, false);
            s.transport.change (220 * N, 7000, true);

            auto& other = early ? static_cast<Instance&> (s.sender) : s.receiver;
            other.transportOverride = [&s] (std::int64_t t)
            {
                // At a change: what comes one block later, as if it were now (positions go on normally afterwards).
                const auto now = s.transport.at (t), next = s.transport.at (t + N);
                const auto jumps = next.playing != now.playing || next.hostPosition != now.hostPosition + (now.playing ? N : 0);

                if (! jumps)
                    return now;

                auto result = next;
                result.hostPosition -= next.playing ? N : 0;
                return result;
            };

            s.run (300 * N, N, senderFirst);
            CHECK_ALIGNED (s, 5 * N, 300 * N);
            CHECK_NO_CLICKS (s);
        }
}

TEST_CASE ("link/timing/sender rendered several blocks ahead")
{
    for (const auto ahead : { 3, 12, 40 })
    {
        Studio s;
        s.transport.change (0, 0, true);
        s.transport.loop (200 * N, 300 * N, 0, 50 * N);
        s.transport.change (300 * N, 999999, true);

        while (s.receiver.time < 400 * N)
        {
            // Bursts, like REAPER's anticipative processing: refill when half used.
            if (s.sender.time - s.receiver.time < ahead * N / 2)
                while (s.sender.time < s.receiver.time + ahead * N)
                    s.sender.process (N);

            s.receiver.process (N);
        }

        CHECK_ALIGNED (s, 6 * N, 400 * N);
        CHECK_NO_CLICKS (s);
        CHECK (s.receiver.states.back() == TapState::active);
    }
}

TEST_CASE ("link/timing/receiver rendered several blocks ahead")
{
    // With enough latency it works ...
    Studio s (N, N, 10 * N);
    CHECK_EQ (s.latency(), 10 * N);
    s.transport.change (0, 0, true);
    s.transport.loop (200 * N, 300 * N, 0, 50 * N);
    s.transport.change (300 * N, 999999, true);
    s.transport.change (340 * N, 999999 + 43 * N, true);

    const auto runAhead = [] (Studio& studio, std::int64_t end, int ahead)
    {
        while (studio.receiver.time < end)
        {
            if (studio.receiver.time - studio.sender.time < ahead * N / 2)
                while (studio.receiver.time < studio.sender.time + ahead * N)
                    studio.receiver.process (N);

            studio.sender.process (N);
        }
    };

    runAhead (s, 400 * N, 9);
    CHECK_ALIGNED (s, 20 * N, 400 * N);
    CHECK_NO_CLICKS (s);
    CHECK (s.receiver.states.back() == TapState::active);

    // ... without it the user is told, and hears silence instead of scraps.
    Studio late;
    late.transport.change (0, 0, true);
    runAhead (late, 200 * N, 9);
    CHECK (late.receiver.states.back() == TapState::late);
    CHECK_NO_CLICKS (late);

    // Raising it helps at once.
    late.receiver.reader->setMinimumLatency (10 * N);
    const auto raised = late.receiver.time;
    runAhead (late, raised + 250 * N, 9);
    CHECK_ALIGNED (late, raised + 20 * N, raised + 250 * N);
    CHECK (late.receiver.states.back() == TapState::active);
    CHECK_NO_CLICKS (late);
}

TEST_CASE ("link/timing/sender or receiver paused and resumed")
{
    for (const auto pauseSender : { true, false })
        for (const auto senderFirst : { true, false })
        {
            Studio s;
            s.transport.change (0, 0, true);
            s.run (60 * N, N, senderFirst);

            // One of them isn't processed for a while (its counter stands still, the song goes on).
            for (int i = 0; i < 37; ++i)
            {
                if (pauseSender)    { s.sender.skip (N); s.receiver.process (N); }
                else                { s.receiver.skip (N); s.sender.process (N); }
            }

            if (pauseSender)
            {
                CHECK (s.isSilent (63 * N, 97 * N));         // never stale audio
                CHECK (s.receiver.states.back() == TapState::waiting);
            }

            s.run (200 * N, N, senderFirst);
            CHECK_ALIGNED (s, 5 * N, 60 * N);
            CHECK_ALIGNED (s, 101 * N, 200 * N);
            CHECK_NO_CLICKS (s);
            CHECK (s.receiver.states.back() == TapState::active);
        }
}

TEST_CASE ("link/timing/pausing while the transport stands still heals too")
{
    for (const auto pauseSender : { true, false })
    {
        Studio s;
        s.run (60 * N, N, true);

        for (int i = 0; i < 100; ++i)
        {
            if (pauseSender)    { s.sender.skip (N); s.receiver.process (N); }
            else                { s.receiver.skip (N); s.sender.process (N); }
        }

        s.run (300 * N, N, true);
        CHECK_ALIGNED (s, 220 * N, 300 * N);
        CHECK_NO_CLICKS (s);
        CHECK (s.receiver.states.back() == TapState::active);
    }
}

TEST_CASE ("link/timing/sender destroyed and created again")
{
    Studio s;
    s.transport.change (0, 0, true);
    s.run (60 * N, N, true);

    s.sender.writer.reset();
    s.run (90 * N, N, true);
    CHECK (s.isSilent (63 * N, 90 * N));
    CHECK (s.receiver.states.back() == TapState::waiting);

    s.sender.counter = 0;
    s.connect();
    s.run (150 * N, N, false);
    CHECK_ALIGNED (s, 5 * N, 60 * N);
    CHECK_ALIGNED (s, 95 * N, 150 * N);

    // Replaced on the fly.
    s.connect();
    s.run (200 * N, N, true);
    CHECK_ALIGNED (s, 155 * N, 200 * N);
    CHECK_NO_CLICKS (s);
}

TEST_CASE ("link/timing/a tap that is opened in the middle of the song")
{
    for (const auto senderFirst : { true, false })
    {
        Studio s;
        s.transport.change (0, 0, true);

        for (int i = 0; i < 1000; ++i)
            s.sender.process (N);

        s.receiver.skip (s.sender.time);
        const auto start = s.receiver.time;
        s.run (start + 50 * N, N, senderFirst);
        CHECK_ALIGNED (s, start + 5 * N, start + 50 * N);
        CHECK_NO_CLICKS (s);
    }

    // The sender stopped long ago: its last sounds must not come up, whether or not the transport runs.
    for (const auto playing : { true, false })
    {
        Studio s;
        s.transport.change (0, 0, playing);

        for (int i = 0; i < 1000; ++i)
            s.sender.process (N);

        s.receiver.reader = std::make_unique<TapReader> (s.group);
        s.receiver.reader->prepare (kSampleRate, N);
        s.receiver.reader->poll (s.sender.writer->getToken());
        s.receiver.skip (s.sender.time);

        for (int i = 0; i < 50; ++i)
            s.receiver.process (N);

        CHECK (s.isSilent (1000 * N, 1050 * N));
    }
}

TEST_CASE ("link/timing/reader slower than the ring")
{
    Studio s;
    s.transport.change (0, 0, true);
    s.run (50 * N, N, true);

    // The sender goes round several times while the receiver sleeps, then again and again a bit too fast.
    for (int i = 0; i < 1000; ++i)
        s.sender.process (N);

    s.receiver.skip (1000 * N);
    s.run (1150 * N, N, true);
    CHECK_ALIGNED (s, 1055 * N, 1150 * N);

    for (int i = 0; i < 300; ++i)
    {
        s.sender.process (N);
        s.sender.process (N);
        s.sender.process (N);
        s.receiver.process (N);         // falls behind until everything it wants is overwritten
    }

    // What it did get was right.
    for (std::int64_t t = 1160 * N; t < 1250 * N; ++t)
        if (s.receiver.output.at (t)[0] != smoothSignal (t - N, 0))
        {
            CHECK_EQ (t, (std::int64_t) -1);
            break;
        }

    CHECK_NO_CLICKS (s);
    CHECK (s.receiver.states.back() != TapState::active);

    // The receiver catches up.
    s.receiver.skip (s.sender.time - s.receiver.time);
    const auto now = s.receiver.time;
    s.run (now + 60 * N, N, true);
    CHECK_ALIGNED (s, now + 6 * N, now + 60 * N);
    CHECK_NO_CLICKS (s);
}

TEST_CASE ("link/timing/hosts without a position")
{
    // Same cycle assumed: right if the sender goes first, one block more if the receiver does, no dropouts if it varies.
    for (const auto order : { 0, 1, 2 })
    {
        Studio s;
        s.transport.hasPosition = false;
        s.transport.change (0, 0, true);

        for (int i = 0; i < 200; ++i)
            s.run ((i + 1) * N, N, order == 0 || (order == 2 && i % 2 == 0));

        auto shift = 0;
        const auto value = s.receiver.output.at (100 * N)[0];

        for (const auto candidate : { 0, N })
            if (value == smoothSignal (100 * N - N - candidate, 0))
                shift = candidate;

        if (order == 0)
            CHECK_EQ (shift, 0);

        auto wrong = 0;

        for (std::int64_t t = 10 * N; t < 200 * N; ++t)
            wrong += s.receiver.output.at (t)[1] != smoothSignal (t - N - shift, 1) ? 1 : 0;

        CHECK_EQ (wrong, 0);
        CHECK_NO_CLICKS (s);
        CHECK (s.receiver.states.back() == TapState::active);
    }
}

TEST_CASE ("link/timing/random host, everything at once")
{
    // Loops, locates, stops, pauses, changing order, sizes and lead. After every quiet stretch it is exact again.
    for (const auto seed : { 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u })
    {
        std::mt19937 random (seed);
        Studio s (N, N, 3 * N);
        s.transport.change (0, 0, true);
        auto settledFrom = 10 * (std::int64_t) N;

        for (int round = 0; round < 60; ++round)
        {
            const auto start = std::max (s.sender.time, s.receiver.time);

            switch (random() % 5)
            {
                case 0: s.transport.change (start + random() % 5000, (std::int64_t) (random() % 1000000), true); break;
                case 1: s.transport.loop (start, start + 20 * N, 1000, 700 + (int) (random() % 5000)); break;
                case 2: s.transport.change (start, 5, false); s.transport.change (start + 9 * N, 5, true); break;
                case 3: s.sender.skip (N * (int) (random() % 30)); settledFrom = 0; break;
                default: s.receiver.skip (N * (int) (random() % 30)); settledFrom = 0; break;
            }

            const auto end = start + 100 * N;

            while (std::min (s.sender.time, s.receiver.time) < end)
            {
                auto senderNext = s.sender.time <= s.receiver.time - 2 * N
                                    || (s.sender.time <= s.receiver.time + 2 * N && random() % 2 == 0);

                if (senderNext)     s.sender.process (1 + (int) (random() % N));
                else                s.receiver.process (1 + (int) (random() % N));
            }

            CHECK_ALIGNED (s, settledFrom > 0 ? settledFrom : start + 60 * N, end);
            settledFrom = end;
        }

        CHECK_NO_CLICKS (s);
    }
}

TEST_CASE ("link/timing/real threads")
{
    // Both sides run freely on their own threads, held together only loosely.
    Studio s (N, N, 4 * N);
    s.transport.change (0, 0, true);
    s.transport.loop (500 * N, 900 * N, 0, 37 * N);
    constexpr auto end = 3000 * (std::int64_t) N;
    std::atomic<std::int64_t> sent { 0 }, received { 0 };

    std::thread senderThread ([&]
    {
        while (s.sender.time < end)
        {
            while (s.sender.time > received.load() + 6 * N)
                std::this_thread::yield();

            s.sender.process (N);
            sent = s.sender.time;
        }
    });

    while (s.receiver.time < end)
    {
        while (s.receiver.time > sent.load() + 2 * N)
            std::this_thread::yield();

        s.receiver.process (N);
        received = s.receiver.time;
    }

    senderThread.join();
    CHECK_ALIGNED (s, 20 * N, end);
    CHECK_NO_CLICKS (s);
}

TEST_CASE ("link/timing/offline render waits for the sender")
{
    // The receiver's thread is faster; without waiting it would only get silence.
    Studio s;
    s.sender.offline = s.receiver.offline = true;
    s.sender.counter = 0;                    // the project was only just loaded
    s.transport.change (0, 0, true);
    s.sender.signal = startingAt (0);
    constexpr auto end = 400 * (std::int64_t) N;

    std::thread senderThread ([&]
    {
        while (s.sender.time < end)
        {
            if (s.sender.time % (8 * N) == 0)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            s.sender.process (N);
        }
    });

    while (s.receiver.time < end)
        s.receiver.process (N);

    senderThread.join();
    CHECK_ALIGNED (s, 0, end);               // from the very first sample

    // The sender is gone: gives up after a few blocks.
    const auto before = juce::Time::getMillisecondCounterHiRes();

    for (int i = 0; i < 1000; ++i)
        s.receiver.process (N);

    CHECK_LT (juce::Time::getMillisecondCounterHiRes() - before, 1000.0);
}

TEST_CASE ("link/timing/latency follows the sender's block size")
{
    Studio s (256, 128);
    CHECK_EQ (s.latency(), 256);
    auto changes = 0;
    s.receiver.reader->onLatencyChanged = [&] { ++changes; };

    s.sender.writer->prepare (kSampleRate, 1024);
    s.receiver.reader->poll (s.sender.writer->getToken());
    CHECK_EQ (s.latency(), 1024);
    CHECK_EQ (changes, 1);
    s.receiver.reader->poll (s.sender.writer->getToken());
    CHECK_EQ (changes, 1);
    s.receiver.reader->setMinimumLatency (5000);
    CHECK_EQ (s.latency(), 5000);

    // Another sample rate can't be used.
    s.transport.change (0, 0, true);
    s.sender.writer->prepare (96000.0, 128);
    s.run (100 * 128, 128, true);
    CHECK (s.isSilent (0, 100 * 128));
    CHECK (s.receiver.states.back() == TapState::waiting);
}

TEST_CASE ("link/timing/short dropouts, lone late blocks and mono")
{
    // The sender's engine skips single blocks (its counter goes on): a fade around the hole, no new alignment.
    Studio s;
    s.transport.change (0, 0, true);

    for (int i = 0; i < 300; ++i)
    {
        if (i % 50 == 40)
            s.sender.advance (N);
        else
            s.sender.process (N);

        s.receiver.process (N);
    }

    for (int i = 0; i < 6; ++i)
        CHECK_ALIGNED (s, (i * 50 + 5) * N, (i * 50 + 41) * N);

    CHECK_ALIGNED (s, 293 * N, 300 * N);
    CHECK_NO_CLICKS (s);

    // One channel goes to both sides, none is silence, a reader may want one, two or more channels.
    const auto group = uniqueGroup();
    auto writer = TapWriter::create (group);
    writer->prepare (kSampleRate, 64);
    TapReader reader (group);
    reader.prepare (kSampleRate, 64);
    reader.poll (writer->getToken());
    juce::AudioBuffer<float> mono (1, 64), none (0, 64), one (1, 64), four (4, 64);
    juce::FloatVectorOperations::fill (mono.getWritePointer (0), 0.25f, 64);
    juce::MidiBuffer midi;
    BlockTime time;
    time.hasPosition = time.playing = true;

    for (int i = 0; i < 40; ++i)
    {
        writer->write (i < 30 ? mono : none, midi, 64, time);
        juce::FloatVectorOperations::fill (four.getWritePointer (3), 1.0f, 64);

        if (i < 20)     reader.read (one, midi, 64, time);
        else            reader.read (four, midi, 64, time);

        if (i == 19)
            CHECK_EQ (one.getSample (0, 63), 0.25f);

        if (i == 29)
        {
            CHECK_EQ (four.getSample (0, 63), 0.25f);
            CHECK_EQ (four.getSample (1, 63), 0.25f);
            CHECK_EQ (four.getMagnitude (3, 0, 64), 0.0f);
        }

        time = time.advancedBy (64);
    }

    CHECK_EQ (four.getMagnitude (0, 64), 0.0f);
}

TEST_CASE ("link/timing/start after a stop while rendered ahead")
{
    // Anticipative rendering ends with the transport and starts again with it: the counters of the two differ by another
    // amount every time, and the first beat must still be right.
    Studio s;
    s.transport.change (0, 0, false);
    std::int64_t start = 40 * N;

    for (int round = 0; round < 8; ++round)
    {
        s.transport.change (start, 0, true);
        s.transport.change (start + 100 * N, 0, false);
        s.sender.signal = [start] (std::int64_t t, int ch)
        {
            return t < start || t >= start + 100 * N ? 0.0f : 0.5f * (float) std::cos ((double) (t - start) * 0.0131 + ch * 0.1);
        };

        s.run (start, N, round % 2 == 0);

        while (s.receiver.time < start + 100 * N)
        {
            while (s.sender.time < std::min (start + 100 * N, s.receiver.time + (3 + round) * N))
                s.sender.process (N);

            s.receiver.process (N);
        }

        // What was rendered ahead is thrown away: more was counted than was heard.
        for (int i = 0; i < 5; ++i)
            s.sender.process (N);

        s.sender.time -= 5 * N;
        CHECK_ALIGNED (s, start + 6 * N, start + 100 * N);
        CHECK_ALIGNED (s, start + N, start + 2 * N);
        start += 140 * N;
    }
}
