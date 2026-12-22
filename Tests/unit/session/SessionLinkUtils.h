// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// A project with several linked racks in one group of its own, and a simulated host that processes them block by block.

#include "SessionTestUtils.h"
#include "link/SharedMemory.h"

#include <functional>
#include <list>

namespace tr::test::sessiontest
{

using link::InstanceId;
using engine::NodeRef;

/** Runs the message loop until the condition holds. */
template <typename Condition>
bool waitUntil (Condition&& condition, int timeoutMs = 5000)
{
    const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;

    while (! condition())
    {
        if (juce::Time::getMillisecondCounterHiRes() > end)
            return false;

        pumpMessages (5);
    }

    return true;
}

struct LinkRecorder : Recorder
{
    void linkChanged() override     { ++linkChanges; }

    bool uiCommand (const juce::String& dispatcher, const juce::String& args) override
    {
        return Recorder::uiCommand (dispatcher, args);
    }

    int linkChanges = 0;
};

/** One TileRack instance. */
struct Rack
{
    WindowId load (const juce::PluginDescription& d)
    {
        WindowId w = tr::wm::kNoWindow;
        session->loadPlugin (d, {}, &w);
        return w;
    }

    FakePlugin* fake (WindowId w) const
    {
        auto* p = session->getPlugin (w);
        return p != nullptr ? dynamic_cast<FakePlugin*> (&p->getInstance()) : nullptr;
    }

    InstanceId id() const                       { return session->getLinkId(); }
    juce::String ref (const juce::String& node) const   { return "@" + link::toString (id()) + "/" + node; }

    RackInfo self() const
    {
        for (auto& r : session->getLinkedRacks())
            if (r.isSelf)
                return r;

        return {};
    }

    /** What this rack knows about another one. */
    std::optional<RackInfo> sees (InstanceId other) const
    {
        for (auto& r : session->getLinkedRacks())
            if (r.id == other && ! r.isSelf)
                return r;

        return std::nullopt;
    }

    /** "in>id:1:audio ...", as stored. */
    juce::String custom() const
    {
        const auto& w = session->getEngine().getCustomWiring();
        return w.has_value() ? wiringToText (*w) : juce::String ("(none)");
    }

    /** The state of the only wire from another rack; nullopt if there isn't exactly one. */
    std::optional<CrossWireState> wireState() const
    {
        const auto info = self();
        return info.incoming.size() == 1 ? std::optional (info.incoming.front().state) : std::nullopt;
    }

    int latency() const                         { return session->getLatencySamples(); }

    /** Runs the line like the wiring editor does and waits for the answer: "" = ok. */
    juce::String ask (InstanceId to, const juce::String& line, int timeoutMs = 5000)
    {
        auto answer = std::make_shared<juce::String> ("no answer");
        auto done = std::make_shared<bool> (false);

        session->dispatchTo (to, line, [answer, done] (juce::Result r)
        {
            CHECK_MSG (! *done, "answered twice");
            *answer = r.getErrorMessage();
            *done = true;
        });

        waitUntil ([done] { return *done; }, timeoutMs);
        return *answer;
    }

    juce::MemoryBlock state()
    {
        juce::MemoryBlock mb;
        session->getState (mb);
        return mb;
    }

    // audio
    juce::AudioBuffer<float> input, output;     // by host position
    std::multimap<int, juce::MidiMessage> notes;
    bool processed = true;                      // false: the host has frozen the track

    LinkRecorder rec;
    int projectChanges = 0;
    std::unique_ptr<RackSession> session;
};

struct Project
{
    explicit Project (std::vector<Spec> specs = defaultSpecs(), const juce::String& configText = {})
    {
        juce::Array<juce::PluginDescription> descs;

        for (auto& s : specs)
            descs.add (factory.add (s));

        writeCatalogCache (dir.dir.getChildFile ("plugins.xml"), descs);
        config->setTextForTesting (configText);
    }

    ~Project()
    {
        for (auto& r : racks)
            r.session->removeListener (&r.rec);
    }

    Rack& add (bool linked = true, bool instrument = false)
    {
        auto& r = racks.emplace_back();
        r.session = std::make_unique<RackSession> (instrument, &factory);
        r.session->getWindowManager().setMonitor ({ 0, 0, 1600, 900 }, juce::BorderSize<int> (32, 0, 0, 0));
        r.rec.session = r.session.get();
        r.session->addListener (&r.rec);
        r.session->onProjectChanged = [&r] { ++r.projectChanges; };

        if (linked)
            r.session->startLink (group);

        return r;
    }

    /** A rack as the host makes it from a saved project. */
    Rack& add (const juce::MemoryBlock& state, bool instrument = false)
    {
        auto& r = add (true, instrument);
        r.session->setState (state.getData(), (int) state.getSize());
        return r;
    }

    void remove (Rack& rack)
    {
        rack.session->removeListener (&rack.rec);
        racks.remove_if ([&rack] (const Rack& r) { return &r == &rack; });
    }

    WindowId load (Rack& rack, const juce::String& name)    { return rack.load (factory.describe (name)); }

    /** Every rack knows all others in their current state, and nothing is on its way any more. */
    bool settle()
    {
        const auto settled = [this]
        {
            for (auto& r : racks)
                for (auto& other : racks)
                    if (&r != &other)
                    {
                        const auto seen = r.sees (other.id());

                        if (! seen.has_value() || seen->toXml() != other.self().toXml())
                            return false;
                    }

            return true;
        };

        for (int quiet = 0; quiet < 3;)
        {
            if (! waitUntil (settled))
                return false;

            pumpMessages (120);     // a poll of every hub, and what follows from it
            quiet = settled() ? quiet + 1 : 0;
        }

        return true;
    }

    //== the host ===============================================================================================
    struct PlayHead final : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setTimeInSamples (position);
            info.setBpm (120.0);
            info.setPpqPosition ((double) position / kRate * 2.0);
            return info;
        }

        juce::int64 position = 0;
    };

    void prepare (int blockSize = kBlock)
    {
        for (auto& r : racks)
            r.session->prepare (kRate, blockSize, r.session->isInstrumentVariant() ? 0 : 2, 0);
    }

    /** Different noise for every rack from position 0 on. */
    void makeInputs (int numSamples)
    {
        int seed = 1;

        for (auto& r : racks)
        {
            juce::Random random (seed++);
            r.input.setSize (2, numSamples);
            fillNoise (r.input, random, 0.25f);
            r.output.setSize (2, numSamples);
            r.output.clear();
        }
    }

    /** Plays the inputs in one go, or on from where it was; order: which rack comes first in a cycle. */
    void play (int untilSample, const std::vector<Rack*>& order, int blockSize = kBlock)
    {
        while (head.position + blockSize <= untilSample)
        {
            for (auto* r : order)
            {
                if (! r->processed)
                    continue;

                const auto start = (int) head.position;
                juce::AudioBuffer<float> io (2, blockSize);
                juce::MidiBuffer midi;

                for (int ch = 0; ch < 2; ++ch)
                    io.copyFrom (ch, 0, r->input, ch, start, blockSize);

                for (auto it = r->notes.lower_bound (start); it != r->notes.end() && it->first < start + blockSize; ++it)
                    midi.addEvent (it->second, it->first - start);

                r->session->process (io, nullptr, midi, &head, false);

                for (int ch = 0; ch < 2; ++ch)
                    r->output.copyFrom (ch, start, io, ch, 0, blockSize);
            }

            head.position += blockSize;
        }
    }

    juce::String group = "test." + link::toString (link::randomId());
    TempDataDir dir;
    juce::SharedResourcePointer<tr::cfg::ConfigManager> config;
    FakeInstanceFactory factory;
    PlayHead head;
    std::list<Rack> racks;
};

} // namespace tr::test::sessiontest
