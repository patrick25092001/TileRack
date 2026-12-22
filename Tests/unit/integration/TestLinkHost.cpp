// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "DawSimulation.h"

#include <algorithm>
#include <functional>

// Linked racks from end to end: the two finished VST3 bundles in one process, wired across the DLL boundary, with real
// plugins in them (docs/SPEC.md 5.5, 7.5). Skipped if the bundles aren't built next to this program.

using namespace tr;
using namespace tr::test;
using namespace tr::test::daw;

namespace
{
    constexpr InstanceId kDrums = 0xd100000000000001ull, kBass = 0xba00000000000002ull, kKeys = 0x4e00000000000003ull;

    juce::String at (InstanceId id, const juce::String& node)   { return "@" + link::toString (id) + "/" + node; }

    /** What stays in the way of a test if the previous one left something behind. */
    void checkNothingIsLeft()
    {
        CHECK_EQ (findKernelObjects (link::kernelName (link::getGroupKey()).fromFirstOccurrenceOf ("\\", false, false)).joinIntoString (", "),
                  juce::String());
        CHECK (! isModuleLoaded (Files::dllOf (Files::builtBundle ("TileRack", "TileRack"))));
        CHECK (! isModuleLoaded (Files::dllOf (Files::builtBundle ("TileRackInstrument", "TileRack Instrument"))));
    }

    /** The project of these tests, wires of every kind between the two DLLs:

            Drums (effect)       kHs Filter > kHs Gain
            Bass (effect)        Faturator > Probe, + the filter of Drums, + sidechain from the output of Drums
                                 + MIDI of the Drums track into the Probe
            Keys (instrument)    MIDI of its own track and of the Drums track > Probe > kHs Gain, + the output of Bass

        and two reference tracks that have the filter and the saturator without TileRack. */
    struct Song
    {
        explicit Song (double rate = 48000.0, int blockSize = 256) : host (rate, blockSize)
        {
            states[kDrums] = Daw::makeState (kDrums, false, { "kHs Filter", "kHs Gain" }, "in>id:1 id:1>id:2 id:2>out");
            states[kBass] = Daw::makeState (kBass, false, { "Faturator", "TileRack Test Probe" },
                                            "in>id:1 id:1>id:2 id:2>out " + at (kDrums, "id:1") + ">id:2 "
                                            + at (kDrums, "out") + ">id:2:sidechain " + at (kDrums, "in") + ">id:2:midi");
            states[kKeys] = Daw::makeState (kKeys, true, { "TileRack Test Probe", "kHs Gain" },
                                            "in>id:1:midi id:1>id:2 id:2>out " + at (kDrums, "in") + ">id:1:midi "
                                            + at (kBass, "out") + ">id:1");
        }

        Track& load (InstanceId id)
        {
            auto& t = id == kDrums ? host.addRack ("Drums", false, states[id], id, 0xffcc3322)
                    : id == kBass  ? host.addRack ("Bass", false, states[id], id, 0xff22cc33)
                                   : host.addRack ("Keys", true, states[id], id, 0xff3322cc);

            (id == kDrums ? drums : id == kBass ? bass : keys) = &t;
            return t;
        }

        void loadAll()
        {
            for (auto id : { kDrums, kBass, kKeys })
                load (id);

            addReferences();
        }

        void addReferences()
        {
            filter = &host.addPlugin ("kHs Filter", "Reference 1");
            saturator = &host.addPlugin ("Faturator", "Reference 2");
            filter->input.makeCopyOf (drums->input);
            saturator->input.makeCopyOf (bass->input);
            filter->prepare (host.rate, host.blockSize, host.offline);
            saturator->prepare (host.rate, host.blockSize, host.offline);

            addNotes (*drums, 60, 5300);
            addNotes (*keys, 67, 7700);
        }

        static void addNotes (Track& t, int number, int distance)
        {
            for (int i = distance; i + distance < Daw::kLength; i += distance)
            {
                t.notes.emplace (i, juce::MidiMessage::noteOn (1, number, 0.25f));
                t.notes.emplace (i + distance / 3, juce::MidiMessage::noteOff (1, number));
            }
        }

        /** What the DAW has to compensate if everything is right. */
        int bassLatency() const     { return host.blockSize; }      // more than the saturator's
        int keysLatency() const     { return 2 * host.blockSize; }

        void checkLatencies()
        {
            CHECK_EQ (drums->latency(), 0);
            CHECK_EQ (bass->latency(), bassLatency());
            CHECK_EQ (keys->latency(), keysLatency());
        }

        /** The largest deviations of the three racks from the references, each delayed by exactly the latency that the rack
            reports to the DAW. */
        void checkOutputs (int from, int to, const juce::String& what)
        {
            const auto drumNotes = drums->noteLevels(), keyNotes = keys->noteLevels();
            const auto lb = bass->latency(), lk = keys->latency(), ls = saturator->latency();

            const auto drumsAt = [&] (int ch, int i) { return filter->output.getSample (ch, i); };
            const auto bassAt = [&] (int ch, int i)
            {
                return saturator->output.getSample (ch, i + ls) + 1.5f * drumsAt (ch, i) + drumNotes[(size_t) i];
            };
            const auto keysAt = [&] (int ch, int i) { return bassAt (ch, i) + drumNotes[(size_t) i] + keyNotes[(size_t) i]; };

            const auto deviation = [&] (const Track& t, int latency, const std::function<float (int, int)>& expected)
            {
                double worst = 0.0;

                for (int ch = 0; ch < 2; ++ch)
                    for (int i = from; i < to; ++i)
                        worst = juce::jmax (worst, (double) std::abs (t.output.getSample (ch, i) - expected (ch, i - latency)));

                return worst;
            };

            CHECK_MSG (from >= 2 * host.blockSize && to > from && to <= Daw::kLength, "bad range");
            CHECK_MSG (deviation (*drums, 0, drumsAt) < kTolerance, what + ": Drums " + juce::String (deviation (*drums, 0, drumsAt)));
            CHECK_MSG (deviation (*bass, lb, bassAt) < kTolerance, what + ": Bass " + juce::String (deviation (*bass, lb, bassAt)));
            CHECK_MSG (deviation (*keys, lk, keysAt) < kTolerance, what + ": Keys " + juce::String (deviation (*keys, lk, keysAt)));
            CHECK_GT (filter->output.getRMSLevel (0, from, to - from), 0.01f);      // (it isn't silence that is compared)
        }

        /** Aligned and faded in after this many samples. */
        int settling() const        { return host.blockSize * 24 + 4096; }

        static constexpr double kTolerance = 2.0e-5;

        std::map<InstanceId, juce::MemoryBlock> states;
        Daw host;
        Track *drums = nullptr, *bass = nullptr, *keys = nullptr, *filter = nullptr, *saturator = nullptr;
    };
}

#define SKIP_WITHOUT_BUNDLES \
    if (const auto missing = Files::whatIsMissing(); missing.isNotEmpty()) \
        SKIP_TEST (missing)

//==============================================================================
TEST_CASE ("integration/link/racks of both DLLs see each other, and their wires are exact in every order")
{
    SKIP_WITHOUT_BUNDLES;
    checkNothingIsLeft();

    {
        Settings settings;
        Song song;
        song.loadAll();
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        CHECK (isModuleLoaded (Files::dllOf (Files::builtBundle ("TileRack", "TileRack"))));
        CHECK (isModuleLoaded (Files::dllOf (Files::builtBundle ("TileRackInstrument", "TileRack Instrument"))));
        CHECK (settings.temp.dir.getChildFile ("tilerack.conf").existsAsFile());       // they do use it

        // Who is there, by name and colour of the tracks.
        CHECK_EQ (song.host.numRacksSeen(), 3);
        CHECK_EQ (song.host.info (*song.drums).name, juce::String ("Drums"));
        CHECK_EQ (song.host.info (*song.bass).name, juce::String ("Bass"));
        CHECK_EQ (song.host.info (*song.keys).name, juce::String ("Keys"));
        CHECK_EQ (song.host.info (*song.drums).colour.toString(), juce::String ("ffcc3322"));
        CHECK (! song.host.info (*song.bass).instrument);
        CHECK (song.host.info (*song.keys).instrument);
        CHECK_EQ (song.host.info (*song.bass).getNumPlugins(), 2);
        CHECK_EQ ((int) song.host.info (*song.bass).incoming.size(), 3);
        CHECK_EQ ((int) song.host.info (*song.keys).incoming.size(), 2);
        CHECK_EQ (song.host.wireStates (*song.keys), juce::String ("waiting waiting"));     // nothing is processed yet
        song.checkLatencies();
        CHECK (std::isinf (song.bass->plugin->getTailLengthSeconds()) || song.bass->plugin->getTailLengthSeconds() > 3600.0);

        // Every order of the three, then a new order in every cycle, then blocks of any size.
        std::vector<Track*> order { song.drums, song.bass, song.keys };
        std::sort (order.begin(), order.end());

        do
        {
            auto all = order;
            all.push_back (song.filter);
            all.push_back (song.saturator);
            const auto from = song.host.now + song.settling();
            song.host.play (song.host.plan (24000), all);
            song.checkOutputs (from, song.host.now, "order");
        }
        while (std::next_permutation (order.begin(), order.end()));

        auto from = song.host.now;      // no settling: nothing may happen when only the order changes
        song.host.play (song.host.plan (48000), {}, true);
        song.checkOutputs (from, song.host.now, "shuffled");

        from = song.host.now;
        song.host.play (song.host.plan (48000, Daw::Blocks::varying), {}, true);
        song.checkOutputs (from, song.host.now, "varying blocks");

        CHECK (Daw::waitUntil ([&] { return song.host.wireStates (*song.bass) == "active active active"; }));
        CHECK (Daw::waitUntil ([&] { return song.host.wireStates (*song.keys) == "active active"; }));
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/every track on its own thread, while the wiring is edited from another rack")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        Song song;
        song.loadAll();
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());

        auto from = song.host.now + song.settling();
        song.host.playParallel (song.host.plan (144000));
        song.checkOutputs (from, song.host.now, "parallel");

        // Real time, edits meanwhile: no wire is allowed to do more than fade, and the project gets modified.
        const auto modified = song.bass->modifications.load();
        const auto start = song.host.now;
        song.host.playParallel (song.host.plan (96000), [&]
        {
            CHECK_EQ (song.host.ask (*song.bass, "unwire " + at (kDrums, "out") + " id:2 sidechain"), juce::String());
            sessiontest::pumpMessages (200);
            CHECK_EQ ((int) song.host.info (*song.bass).incoming.size(), 2);
            CHECK_EQ (song.host.ask (*song.bass, "wire " + at (kDrums, "out") + " id:2 sidechain"), juce::String());
            CHECK_EQ (song.host.ask (*song.keys, "wire " + at (kDrums, "id:2") + " id:2"), juce::String());
            sessiontest::pumpMessages (200);
            CHECK_EQ (song.host.ask (*song.keys, "unwire " + at (kDrums, "id:2") + " id:2"), juce::String());

            // Drums -> Bass -> Keys exists: this would be a loop through two DLLs.
            CHECK (song.host.ask (*song.drums, "wire " + at (kKeys, "out") + " id:1").containsIgnoreCase ("loop"));
        }, true);

        CHECK_GT (song.bass->modifications.load(), modified);

        for (auto* t : { song.drums, song.bass, song.keys })
        {
            CHECK (allFinite (t->output));
            CHECK_LT (t->output.getMagnitude (start, song.host.now - start), 4.0f);
        }

        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        song.checkLatencies();
        from = song.host.now + song.settling();
        song.host.playParallel (song.host.plan (48000));
        song.checkOutputs (from, song.host.now, "after the edits");
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/loops, jumps, stops and tracks that are rendered ahead")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        Song song;
        song.loadAll();
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());

        auto from = song.host.now + song.settling();
        song.host.play (song.host.planLoop (96000, 1000, 1000 + 9001), {}, true);       // cuts blocks into pieces
        song.checkOutputs (from, song.host.now, "loop");

        from = song.host.now;
        song.host.song = 4000000;
        song.host.play (song.host.plan (24000));
        song.host.song = 123;
        song.host.play (song.host.plan (24000));
        song.checkOutputs (from, song.host.now, "jumps");

        from = song.host.now;
        song.host.play (song.host.plan (24000, Daw::Blocks::full, false));              // stopped, but still processed
        song.host.play (song.host.plan (24000));
        song.checkOutputs (from, song.host.now, "stop and start");

        // REAPER and Cubase do this with tracks that nobody listens to live. The receivers have what they need already.
        from = song.host.now + song.settling();
        song.host.playAhead (song.host.plan (96000), { { song.drums, 12 }, { song.bass, 5 } });
        song.checkOutputs (from, song.host.now, "ahead");
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/the host changes the sample rate and the block size")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        Song song;
        song.loadAll();
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        song.host.play (song.host.plan (24000));

        for (const auto [rate, blockSize] : { std::pair (48000.0, 1024), std::pair (96000.0, 512), std::pair (44100.0, 64), std::pair (48000.0, 256) })
        {
            song.host.prepare (rate, blockSize);
            REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
            CHECK_EQ (song.host.info (*song.keys).maxBlockSize, blockSize);
            CHECK_NEAR (song.host.info (*song.keys).sampleRate, rate, 0.1);
            song.checkLatencies();

            const auto from = song.host.now + song.settling();
            song.host.play (song.host.plan (96000), {}, true);
            song.checkOutputs (from, song.host.now, juce::String (rate) + " Hz, " + juce::String (blockSize));
        }
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/a track is deleted and comes back, and is duplicated")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        Song song;
        song.loadAll();
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        song.host.play (song.host.plan (24000));

        const auto saved = Daw::save (*song.drums);
        const auto input = song.drums->input;
        song.host.remove (*song.drums);
        song.drums = nullptr;
        CHECK (Daw::waitUntil ([&] { return song.host.wireStates (*song.bass) == "missing missing missing"; }));
        CHECK_EQ (song.host.numRacksSeen(), 2);
        CHECK_EQ (song.bass->latency(), song.bassLatency());      // the host isn't bothered twice

        // Without the drums: the saturator alone.
        auto from = song.host.now + song.settling();
        song.host.play (song.host.plan (24000));
        double worst = 0.0;

        for (int i = from; i < song.host.now; ++i)
            worst = juce::jmax (worst, (double) std::abs (song.bass->output.getSample (0, i)
                                                           - song.saturator->output.getSample (0, i - song.bassLatency() + song.saturator->latency())));

        CHECK_LT (worst, Song::kTolerance);

        // Undo of the deletion.
        song.states[kDrums] = saved;
        song.load (kDrums).input = input;
        Song::addNotes (*song.drums, 60, 5300);
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        song.checkLatencies();
        from = song.host.now + song.settling();
        song.host.play (song.host.plan (48000), {}, true);
        song.checkOutputs (from, song.host.now, "back again");

        // A duplicate has the same state. It becomes a rack of its own, and the wires stay with the original.
        auto& copy = song.host.addRack ("Drums 2", false, saved, link::kNoInstance);
        CHECK (Daw::waitUntil ([&] { return song.host.numRacksSeen() == 4; }));
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        from = song.host.now + song.settling();
        song.host.play (song.host.plan (48000), {}, true);
        song.checkOutputs (from, song.host.now, "with a duplicate");
        song.host.remove (copy);
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        CHECK_EQ (song.host.numRacksSeen(), 3);
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/a saved project comes back, whatever the host loads first")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        std::map<InstanceId, juce::MemoryBlock> saved;

        {
            Song song;
            song.loadAll();
            REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
            song.host.play (song.host.plan (24000));
            CHECK_EQ (song.host.ask (*song.keys, "rackname Pads"), juce::String());

            for (auto* t : { song.drums, song.bass, song.keys })
                saved[t->id] = Daw::save (*t);
        }

        checkNothingIsLeft();

        for (const auto& order : { std::vector<InstanceId> { kKeys, kBass, kDrums }, std::vector<InstanceId> { kBass, kDrums, kKeys } })
        {
            Song song;
            song.states = saved;

            for (auto id : order)
                song.load (id);

            song.addReferences();
            REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
            CHECK_EQ (song.host.info (*song.keys).name, juce::String ("Pads"));
            song.checkLatencies();

            const auto from = song.host.now + song.settling();
            song.host.play (song.host.plan (48000), {}, true);
            song.checkOutputs (from, song.host.now, "reloaded");

            for (auto* t : { song.drums, song.bass, song.keys })
                saved[t->id] = Daw::save (*t);
        }
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/offline rendering is complete from the first sample on")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        Song song;
        song.loadAll();
        song.host.prepare (48000.0, 512, true);
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        song.checkLatencies();

        const auto from = song.host.now + song.settling();
        const auto start = juce::Time::getMillisecondCounterHiRes();
        song.host.play (song.host.plan (144000), {}, true);
        song.checkOutputs (from, song.host.now, "one thread");
        TEST_INFO ("offline, 5 plugins, 3 s of audio on one thread: " + juce::String (juce::Time::getMillisecondCounterHiRes() - start, 0) + " ms");

        song.host.playParallel (song.host.plan (144000));
        song.checkOutputs (from, song.host.now, "several threads");

        // The usual bounce starts at the beginning, with everything reset.
        song.host.song = 0;
        song.host.prepare (48000.0, 512, true);
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        const auto bounce = song.host.now;
        song.host.play (song.host.plan (96000), { song.keys, song.bass, song.drums, song.filter, song.saturator });
        song.checkOutputs (bounce + song.keysLatency(), song.host.now, "bounce");
    }

    checkNothingIsLeft();
}

TEST_CASE ("integration/link/instances and DLLs go in any order")
{
    SKIP_WITHOUT_BUNDLES;

    {
        Settings settings;
        Song song;
        const auto effectDll = Files::dllOf (Files::builtBundle ("TileRack", "TileRack"));
        const auto instrumentDll = Files::dllOf (Files::builtBundle ("TileRackInstrument", "TileRack Instrument"));
        std::vector<InstanceId> order { kDrums, kBass, kKeys };
        std::sort (order.begin(), order.end());

        do
        {
            song.loadAll();
            REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
            song.host.play (song.host.plan (4096));

            for (auto id : order)
            {
                // While the others go on processing on their threads.
                std::atomic<bool> stop { false };
                std::vector<std::thread> threads;

                for (auto& t : song.host.tracks)
                    if (t.id != id)
                        threads.emplace_back ([&, track = &t, c = Cycle { song.host.now, song.host.song, 256, true }]
                        {
                            while (! stop)
                                track->process (c);
                        });

                song.host.remove (*(id == kDrums ? song.drums : id == kBass ? song.bass : song.keys));
                sessiontest::pumpMessages (30);
                stop = true;

                for (auto& t : threads)
                    t.join();

                const auto isLeft = [&] (InstanceId other)
                {
                    return std::find (std::find (order.begin(), order.end(), id) + 1, order.end(), other) != order.end();
                };

                // The last instance takes its DLL with it, the other one stays.
                CHECK_EQ (isModuleLoaded (effectDll), isLeft (kDrums) || isLeft (kBass));
                CHECK_EQ (isModuleLoaded (instrumentDll), isLeft (kKeys));
            }

            song.host.tracks.clear();
            CHECK (Daw::waitUntil ([&] { return song.host.numRacksSeen() == 0; }));
        }
        while (std::next_permutation (order.begin(), order.end()));

        // A DLL that comes back finds the other one's racks again.
        song.loadAll();
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        song.states[kKeys] = Daw::save (*song.keys);
        song.host.remove (*song.keys);
        CHECK (! isModuleLoaded (instrumentDll));
        song.host.play (song.host.plan (4096), { song.drums, song.bass, song.filter, song.saturator });
        song.load (kKeys);
        Song::addNotes (*song.keys, 67, 7700);
        REQUIRE_MSG (song.host.settle(), song.host.describeRacks());
        const auto from = song.host.now + song.settling();
        song.host.play (song.host.plan (48000), {}, true);
        song.checkOutputs (from, song.host.now, "after the DLL was unloaded");
    }

    checkNothingIsLeft();
}

//==============================================================================
namespace
{
    struct Cost
    {
        double blockMicroseconds = 0.0;     // one cycle of all racks, the median
        double idlePercent = 0.0;           // of one core, message loop and timers, no audio
        double megabytes = 0.0;             // of this process, with all racks
    };

    constexpr int kRacks = 40, kCostBlock = 512;

    Cost measure (bool linked, int numCrossWires)
    {
        Settings settings;
        settings.temp.dir.getChildFile ("tilerack.conf").replaceWithText (linked ? "rack:link = true\n" : "rack:link = false\n");
        const auto memoryBefore = getPrivateBytes();
        Daw host (48000.0, kCostBlock);
        std::vector<Track*> racks;

        for (int i = 0; i < kRacks; ++i)
        {
            const auto id = 0xc057000000000001ull + (InstanceId) i;
            const auto wires = i < numCrossWires ? "in>out " + at (id + (InstanceId) kRacks / 2, "out") + ">out" : juce::String ("in>out");
            racks.push_back (&host.addRack ("Track " + juce::String (i + 1), false, Daw::makeState (id, false, {}, wires), id));
        }

        if (linked)
            CHECK_MSG (host.settle(), host.describeRacks());

        CHECK_EQ (host.numRacksSeen(), linked ? kRacks : 0);
        sessiontest::pumpMessages (1000);

        Cost cost;
        cost.megabytes = (double) (getPrivateBytes() - memoryBefore) / 1048576.0;

        const auto before = CpuClock::now();
        sessiontest::pumpMessages (6000);
        const auto after = CpuClock::now();
        cost.idlePercent = 100.0 * (double) (after.used - before.used) / (double) juce::jmax<std::uint64_t> (1, after.passed - before.passed);

        std::vector<double> times;

        for (auto& c : host.plan (48000 * 8))
        {
            const auto start = juce::Time::getHighResolutionTicks();
            host.play ({ c });
            times.push_back (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - start) * 1.0e6);
        }

        std::nth_element (times.begin(), times.begin() + (std::ptrdiff_t) times.size() / 2, times.end());
        cost.blockMicroseconds = times[times.size() / 2];

        if (numCrossWires > 0)
            CHECK (Daw::waitUntil ([&] { return host.wireStates (*racks[0]) == "active"; }));

        return cost;
    }
}

TEST_CASE ("integration/link/what 40 linked racks and 8 cross wires cost")
{
    SKIP_WITHOUT_BUNDLES;

    const auto alone = measure (false, 0);
    const auto linked = measure (true, 0);
    const auto wired = measure (true, 8);
    const auto blockLength = kCostBlock / 48000.0 * 1.0e6;

    const auto describe = [&] (const juce::String& what, const Cost& c)
    {
        TEST_INFO (what + ": idle " + juce::String (c.idlePercent, 2) + " % of a core, audio " + juce::String (c.blockMicroseconds, 1)
                     + " us per block of " + juce::String (blockLength, 0) + " us (" + juce::String (100.0 * c.blockMicroseconds / blockLength, 2)
                     + " %), memory " + juce::String (c.megabytes, 1) + " MB");
    };

    describe ("40 racks, link off    ", alone);
    describe ("40 racks, linked      ", linked);
    describe ("40 racks, 8 cross wires", wired);
    TEST_INFO ("one cross wire: " + juce::String ((wired.blockMicroseconds - linked.blockMicroseconds) / 8.0, 2) + " us per block");

    // Far above what it takes, so that a busy computer doesn't matter; a mistake like re-reading everything would show.
    CHECK_LT (linked.idlePercent - alone.idlePercent, 10.0);
    CHECK_LT (wired.blockMicroseconds - linked.blockMicroseconds, blockLength * 0.05);
    checkNothingIsLeft();
}
