// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// A small DAW for the tests of the finished plugins: loads the built VST3 bundles (TileRack and TileRack Instrument, two
// DLLs) into this process, gives them track names, project states, a transport and audio, and moves around in the song
// like DAWs do. The tests look at the racks from outside only: at what the host sees, and at what they publish.

#include "KernelObjects.h"
#include "framework/TestFramework.h"
#include "unit/session/SessionTestUtils.h"
#include "link/Hub.h"
#include "link/ProcessGroup.h"
#include "link/SharedMemory.h"

#include <barrier>
#include <list>
#include <map>
#include <thread>

namespace tr::test::daw
{

using link::InstanceId;

//==============================================================================
/** Where the plugins are. */
struct Files
{
    static juce::File builtBundle (const juce::String& target, const juce::String& name)
    {
        // <build>/TileRackTests_artefacts/<config>/TileRackTests.exe
        const auto config = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory();
        return config.getParentDirectory().getParentDirectory().getChildFile (target + "_artefacts")
                     .getChildFile (config.getFileName()).getChildFile ("VST3").getChildFile (name + ".vst3");
    }

    static juce::File dllOf (const juce::File& bundle)
    {
        return bundle.isDirectory() ? bundle.getChildFile ("Contents/x86_64-win").getChildFile (bundle.getFileName()) : bundle;
    }

    static juce::File installed (const juce::String& name)
    {
        return juce::File ("C:\\Program Files\\Common Files\\VST3\\kiloHearts").getChildFile (name + ".vst3");
    }

    /** Empty, or why the tests can't run. */
    static juce::String whatIsMissing()
    {
        for (auto& bundle : { builtBundle ("TileRack", "TileRack"), builtBundle ("TileRackInstrument", "TileRack Instrument") })
        {
            juce::MemoryBlock content;

            if (! dllOf (bundle).loadFileAsData (content))
                return bundle.getFileName() + " isn't built in this build directory";

            // Older ones would use the user's own settings.
            const std::string_view text (static_cast<const char*> (content.getData()), content.getSize());

            if (text.find ("TILERACK_DATA_DIR") == std::string_view::npos)
                return bundle.getFileName() + " has no TILERACK_DATA_DIR (an old or a release build)";
        }

        if (! dllOf (builtBundle ("TileRackTestProbe", "TileRack Test Probe")).existsAsFile())
            return "TileRack Test Probe.vst3 isn't built";

        for (auto* name : { "kHs Gain", "kHs Filter", "Faturator" })
            if (! installed (name).exists())
                return juce::String (name) + " is not installed";

        return {};
    }
};

//==============================================================================
/** The plugins and this program use a temporary folder instead of %APPDATA%\TileRack, whose content must stay as it is. */
struct Settings
{
    Settings() : before (describeUserFolder())
    {
        setProcessEnvironment ("TILERACK_DATA_DIR", temp.dir.getFullPathName());
        sessiontest::writeCatalogCache (temp.dir.getChildFile ("plugins.xml"), {});      // or the first editor would scan
    }

    ~Settings()
    {
        setProcessEnvironment ("TILERACK_DATA_DIR", {});
        CHECK_EQ (describeUserFolder(), before);
    }

    static juce::String describeUserFolder()
    {
        juce::StringArray lines;

        for (auto& f : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("TileRack")
                           .findChildFiles (juce::File::findFilesAndDirectories, true))
            lines.add (f.getFileName() + " " + juce::String (f.getSize()) + " " + juce::String (f.getLastModificationTime().toMilliseconds()));

        lines.sort (false);
        return lines.joinIntoString ("\n");
    }

    sessiontest::TempDataDir temp;
    juce::String before;
};

//==============================================================================
/** One call of every plugin's process function. */
struct Cycle
{
    int start = 0;                      // in the inputs and outputs of the tracks: simply goes on
    juce::int64 song = 0;               // the host's position, which may jump
    int length = 0;
    bool playing = true;
};

struct Track final : private juce::AudioProcessorListener
{
    explicit Track (std::unique_ptr<juce::AudioPluginInstance> p) : plugin (std::move (p))
    {
        plugin->addListener (this);
        plugin->setPlayHead (&head);
    }

    ~Track() override
    {
        plugin->setPlayHead (nullptr);
        plugin->removeListener (this);
    }

    int latency() const         { return plugin->getLatencySamples(); }     // what the DAW compensates

    void prepare (double rate, int blockSize, bool offline)
    {
        plugin->releaseResources();
        plugin->setNonRealtime (offline);
        plugin->setRateAndBufferSizeDetails (rate, blockSize);
        plugin->prepareToPlay (rate, blockSize);
        head.rate = rate;
        buffer.setSize (juce::jmax (2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), blockSize);
    }

    void process (const Cycle& c)
    {
        const auto channels = buffer.getNumChannels();
        juce::AudioBuffer<float> io (buffer.getArrayOfWritePointers(), channels, c.length);
        io.clear();

        if (plugin->getTotalNumInputChannels() >= 2)
            for (int ch = 0; ch < 2; ++ch)
                io.copyFrom (ch, 0, input, ch, c.start, c.length);

        midi.clear();

        for (auto it = notes.lower_bound (c.start); it != notes.end() && it->first < c.start + c.length; ++it)
            midi.addEvent (it->second, it->first - c.start);

        head.cycle = c;
        plugin->processBlock (io, midi);

        for (int ch = 0; ch < 2; ++ch)
            output.copyFrom (ch, c.start, io, ch, 0, c.length);
    }

    /** The velocities of the notes that are held at every sample. */
    std::vector<float> noteLevels() const
    {
        std::vector<float> levels ((size_t) output.getNumSamples(), 0.0f);
        std::map<int, float> held;
        float level = 0.0f;
        size_t position = 0;

        for (auto& [at, m] : notes)
        {
            std::fill (levels.begin() + (std::ptrdiff_t) position, levels.begin() + at, level);
            position = (size_t) at;
            level += m.isNoteOn() ? m.getFloatVelocity() : -held[m.getNoteNumber()];
            held[m.getNoteNumber()] = m.isNoteOn() ? m.getFloatVelocity() : 0.0f;
        }

        std::fill (levels.begin() + (std::ptrdiff_t) position, levels.end(), level);
        return levels;
    }

    struct Head final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (cycle.playing);
            info.setTimeInSamples (cycle.song);
            info.setTimeInSeconds ((double) cycle.song / rate);
            info.setBpm (120.0);
            info.setPpqPosition ((double) cycle.song / rate * 2.0);
            return info;
        }

        Cycle cycle;
        double rate = 48000.0;
    };

    juce::String name;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    juce::AudioBuffer<float> input, output;
    std::multimap<int, juce::MidiMessage> notes;
    InstanceId id = link::kNoInstance;          // racks only
    std::atomic<int> modifications { 0 };       // "the project has unsaved changes"

private:
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}

    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& details) override
    {
        if (details.nonParameterStateChanged)
            ++modifications;
    }

    Head head;
    juce::AudioBuffer<float> buffer;
    juce::MidiBuffer midi;
};

//==============================================================================
class Daw
{
public:
    static constexpr int kLength = 48000 * 12;      // of the inputs and outputs
    static constexpr int kMostAhead = 64;           // cycles

    Daw (double sampleRate = 48000.0, int maxBlockSize = 256) : rate (sampleRate), blockSize (maxBlockSize)
    {
        observer = link::Hub::join (link::kNoInstance);     // like one more DLL
        CHECK (observer != nullptr);
    }

    //== the project ============================================================================================
    /** What the host has saved for a rack with plugins (windows 1, 2, ...) and wires, made by the same code as in the plugins. */
    static juce::MemoryBlock makeState (InstanceId id, bool instrument, const juce::StringArray& plugins, const juce::String& wires)
    {
        RackSession session (instrument);

        for (auto& p : plugins)
            CHECK (session.loadPlugin (describe (p)).wasOk());

        CHECK (session.dispatchLine ("wiring set " + wires));

        juce::MemoryBlock inner;
        session.getState (inner);
        auto rack = juce::AudioProcessor::getXmlFromBinary (inner.getData(), (int) inner.getSize());
        rack->deleteAllChildElementsWithTagName ("LINK");
        rack->createNewChildElement ("LINK")->setAttribute ("id", link::toString (id));
        juce::AudioProcessor::copyXmlToBinary (*rack, inner);

        juce::XmlElement outer ("TILERACKPLUGIN");
        outer.setAttribute ("version", 1);
        outer.createNewChildElement ("SESSION")->addTextElement (inner.toBase64Encoding());
        juce::MemoryBlock component, state;
        juce::AudioProcessor::copyXmlToBinary (outer, component);

        // JUCE as a host puts a wrapper of its own around it.
        juce::XmlElement wrapper ("VST3PluginState");
        wrapper.createNewChildElement ("IComponent")->addTextElement (component.toBase64Encoding());
        juce::AudioProcessor::copyXmlToBinary (wrapper, state);
        return state;
    }

    static juce::MemoryBlock save (Track& t)
    {
        juce::MemoryBlock state;
        t.plugin->getStateInformation (state);
        return state;
    }

    static juce::PluginDescription describe (const juce::String& plugin)
    {
        // Known after the first time: looking into a file loads and unloads its DLL.
        static std::map<juce::String, juce::PluginDescription> known;

        if (const auto it = known.find (plugin); it != known.end())
            return it->second;

        const auto file = plugin == "TileRack"            ? Files::builtBundle ("TileRack", plugin)
                        : plugin == "TileRack Instrument" ? Files::builtBundle ("TileRackInstrument", plugin)
                        : plugin == "TileRack Test Probe" ? Files::builtBundle ("TileRackTestProbe", plugin)
                                                          : Files::installed (plugin);
        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> types;
        format.findAllTypesForFile (types, file.getFullPathName());

        if (! CHECK_MSG (types.size() > 0, file.getFullPathName()))
            return {};

        return known[plugin] = *types[0];
    }

    /** Loads a plugin into a track of its own. */
    Track& addPlugin (const juce::String& plugin, const juce::String& trackName)
    {
        juce::VST3PluginFormat format;
        juce::String error;
        auto instance = format.createInstanceFromDescription (describe (plugin), rate, blockSize, error);

        if (instance == nullptr)
            throw std::runtime_error ((plugin + ": " + error).toStdString());

        auto& t = tracks.emplace_back (std::move (instance));
        t.name = trackName;
        t.input.setSize (2, kLength);
        t.output.setSize (2, kLength);
        t.output.clear();
        juce::Random random (trackName.hashCode64());
        fillNoise (t.input, random, 0.2f);
        return t;
    }

    /** A track with a rack, as when a project is loaded: created, named, restored, prepared. */
    Track& addRack (const juce::String& trackName, bool instrument, const juce::MemoryBlock& state, InstanceId expectedId,
                    juce::uint32 colour = 0xff336699)
    {
        auto& t = addPlugin (instrument ? "TileRack Instrument" : "TileRack", trackName);
        setTrackProperties (t, trackName, colour);

        if (! state.isEmpty())
            t.plugin->setStateInformation (state.getData(), (int) state.getSize());

        t.id = expectedId;
        t.prepare (rate, blockSize, offline);
        return t;
    }

    static void setTrackProperties (Track& t, const juce::String& name, juce::uint32 colour)
    {
        juce::AudioProcessor::TrackProperties properties;
        properties.name = name;
        properties.colourARGB = colour;
        t.plugin->updateTrackProperties (properties);
    }

    void remove (Track& track)
    {
        tracks.remove_if ([&track] (const Track& t) { return &t == &track; });
    }

    void prepare (double newRate, int newBlockSize, bool isOffline = false)
    {
        rate = newRate;
        blockSize = newBlockSize;
        offline = isOffline;

        for (auto& t : tracks)
            t.prepare (rate, blockSize, offline);
    }

    //== the racks, as one of them sees the others ==============================================================
    std::optional<RackInfo> info (InstanceId id) const
    {
        for (auto& p : observer->getPeers())
            if (p.id == id && p.snapshot.isNotEmpty())
            {
                auto rack = RackInfo::fromXml (p.snapshot);

                if (rack.has_value())
                    rack->id = id;

                return rack;
            }

        return std::nullopt;
    }

    RackInfo info (const Track& t) const                { return info (t.id).value_or (RackInfo()); }

    int numRacksSeen() const
    {
        int n = 0;

        for (auto& p : observer->getPeers())
            n += p.isSelf ? 0 : 1;

        return n;
    }

    /** "active", "waiting" ... of every wire from another rack. */
    juce::String wireStates (const Track& t) const
    {
        juce::StringArray states;

        for (auto& w : info (t).incoming)
            states.add (toString (w.state));

        return states.joinIntoString (" ");
    }

    /** Sends a command like the wiring editor of another rack does; "" = ok. */
    juce::String ask (const Track& t, const juce::String& line)
    {
        auto answer = std::make_shared<std::optional<juce::String>>();
        observer->send (t.id, line, [answer] (juce::Result r) { *answer = r.getErrorMessage(); });
        waitUntil ([&] { return answer->has_value(); });
        return answer->value_or ("no answer");
    }

    template <typename Condition>
    static bool waitUntil (Condition&& condition, int timeoutMs = 5000)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;

        while (! condition())
        {
            if (juce::Time::getMillisecondCounterHiRes() > end)
                return false;

            sessiontest::pumpMessages (5);
        }

        return true;
    }

    /** For the messages of failed checks. */
    juce::String describeRacks() const
    {
        juce::StringArray lines;

        for (auto& t : tracks)
            if (t.id != link::kNoInstance)
                lines.add (t.name + ": the host knows " + juce::String (t.latency()) + ", " + info (t).toXml());

        return juce::String (numRacksSeen()) + " racks\n" + lines.joinIntoString ("\n");
    }

    /** Waits until all racks are there, nothing changes any more, and the host knows every latency. */
    bool settle()
    {
        const auto look = [this]
        {
            juce::StringArray seen;

            for (auto& t : tracks)
                if (t.id != link::kNoInstance)
                {
                    const auto rack = info (t.id);

                    if (! rack.has_value() || rack->totalLatency != t.latency())
                        return juce::String();

                    seen.add (rack->toXml());
                }

            return seen.joinIntoString ("\n") + " ";
        };

        juce::String last;
        auto quietSince = juce::Time::getMillisecondCounterHiRes();

        return waitUntil ([&]
        {
            const auto now = look();

            if (now.isEmpty() || now != last)
            {
                last = now;
                quietSince = juce::Time::getMillisecondCounterHiRes();
            }

            return juce::Time::getMillisecondCounterHiRes() - quietSince > 350.0;
        }, 10000);
    }

    //== the transport ==========================================================================================
    enum class Blocks { full, varying };

    /** The next cycles of the song. */
    std::vector<Cycle> plan (int numSamples, Blocks blocks = Blocks::full, bool playing = true)
    {
        std::vector<Cycle> cycles;

        for (const auto end = now + numSamples; now < end;)
        {
            const auto n = juce::jmin (end - now, blocks == Blocks::full ? blockSize : 1 + dice.nextInt (blockSize));
            cycles.push_back ({ now, song, n, playing });
            now += n;

            if (playing)
                song += n;
        }

        return cycles;
    }

    /** Like plan, but goes round between two song positions. */
    std::vector<Cycle> planLoop (int numSamples, juce::int64 loopStart, juce::int64 loopEnd)
    {
        std::vector<Cycle> cycles;

        for (const auto end = now + numSamples; now < end;)
        {
            const auto n = (int) juce::jmin ((juce::int64) (end - now), (juce::int64) blockSize, loopEnd - song);
            cycles.push_back ({ now, song, n, true });
            now += n;
            song += n;

            if (song >= loopEnd)
                song = loopStart;
        }

        return cycles;
    }

    std::vector<Track*> allTracks()
    {
        std::vector<Track*> result;

        for (auto& t : tracks)
            result.push_back (&t);

        return result;
    }

    /** One after the other, in the given order; shuffled: another one in every cycle. */
    void play (const std::vector<Cycle>& cycles, std::vector<Track*> order = {}, bool shuffled = false)
    {
        if (order.empty())
            order = allTracks();

        for (auto& c : cycles)
        {
            if (shuffled)
                for (int i = (int) order.size(); --i > 0;)
                    std::swap (order[(size_t) i], order[(size_t) dice.nextInt (i + 1)]);

            for (auto* t : order)
                t->process (c);
        }
    }

    /** Some tracks are rendered a number of cycles before the others (anticipative processing). */
    void playAhead (const std::vector<Cycle>& cycles, const std::map<Track*, int>& ahead)
    {
        for (int i = -kMostAhead; i < (int) cycles.size(); ++i)
            for (auto* t : allTracks())
            {
                const auto it = ahead.find (t);
                const auto extra = it != ahead.end() ? it->second : 0;
                const auto index = i + extra;

                if (index >= 0 && index < (int) cycles.size())
                    t->process (cycles[(size_t) index]);
            }
    }

    /** Every track on a thread of its own, all of them finish a cycle before the next one starts. Meanwhile this thread
        runs the message loop, and whatever else the test wants to do. */
    void playParallel (const std::vector<Cycle>& cycles, const std::function<void()>& meanwhile = {}, bool realTime = false)
    {
        auto all = allTracks();
        std::barrier start ((std::ptrdiff_t) all.size());
        std::atomic<int> running { (int) all.size() };
        std::vector<std::thread> threads;
        const auto began = std::chrono::steady_clock::now();

        for (auto* t : all)
            threads.emplace_back ([&, t, seed = dice.nextInt()]
            {
                juce::Random jitter (seed);

                for (auto& c : cycles)
                {
                    start.arrive_and_wait();

                    if (realTime)
                        std::this_thread::sleep_until (began + std::chrono::microseconds ((juce::int64) (1.0e6 * (c.start - cycles.front().start) / rate)));

                    for (volatile int spin = jitter.nextInt (20000); spin > 0; spin = spin - 1) {}

                    t->process (c);
                }

                --running;
            });

        if (meanwhile != nullptr)
            meanwhile();

        while (running > 0)
            sessiontest::pumpMessages (5);

        for (auto& t : threads)
            t.join();
    }

    double rate;
    int blockSize;
    bool offline = false;
    int now = 0;
    juce::int64 song = 0;
    juce::Random dice { 4711 };
    std::unique_ptr<link::Hub> observer;
    std::list<Track> tracks;
};

} // namespace tr::test::daw
