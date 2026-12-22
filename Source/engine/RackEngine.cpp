// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "RackEngine.h"

#include <map>
#include <set>

namespace tr::engine
{

namespace
{
    constexpr int midiReserveBytes = 32768;
    constexpr double wireFadeSeconds = 0.010;
    constexpr int maxRemoteLatency = 1 << 20;       // sanity limit, about 20 s

    /** Fixed delay (2 channels) that aligns a shorter chain with the longest one. */
    struct CompensationDelay
    {
        void prepare (int samples)
        {
            delay = juce::jmax (0, samples);
            pos = 0;

            if (delay > 0)
            {
                data.setSize (2, delay);
                data.clear();
            }
        }

        void process (juce::AudioBuffer<float>& buffer, int numSamples) noexcept
        {
            if (delay == 0)
                return;

            auto p = pos;

            for (int ch = 0; ch < 2; ++ch)
            {
                auto* line = data.getWritePointer (ch);
                auto* x = buffer.getWritePointer (ch);
                p = pos;

                for (int i = 0; i < numSamples; ++i)
                {
                    const auto y = line[p];
                    line[p] = x[i];
                    x[i] = y;

                    if (++p == delay)
                        p = 0;
                }
            }

            pos = p;
        }

        juce::AudioBuffer<float> data;
        int delay = 0;
        int pos = 0;
    };

    /** Fixed delay for MIDI. Events never overtake each other, also when the delay changes: a note-off must not come
        before its note-on. */
    struct MidiDelay
    {
        void prepare (int samples)
        {
            delay = juce::jmax (0, samples);
            pending.ensureSize (midiReserveBytes);
            rest.ensureSize (midiReserveBytes);
        }

        /** Adds the events that are due to dest. */
        void process (const juce::MidiBuffer& source, int numSamples, juce::MidiBuffer& dest) noexcept
        {
            if (delay == 0 && pending.isEmpty())
            {
                dest.addEvents (source, 0, numSamples, 0);
                return;
            }

            constexpr int headerBytes = (int) (sizeof (juce::int32) + sizeof (juce::uint16));

            for (const auto meta : source)
                if (meta.samplePosition < numSamples
                    && pending.data.size() + meta.numBytes + headerBytes <= midiReserveBytes)    // never allocates
                    pending.addEvent (meta.data, meta.numBytes, juce::jmax (meta.samplePosition + delay, pending.getLastEventTime()));

            dest.addEvents (pending, 0, numSamples, 0);
            rest.clear();
            rest.addEvents (pending, numSamples, -1, -numSamples);
            pending.swapWith (rest);
        }

        int delay = 0;
        juce::MidiBuffer pending, rest;     // pending: positions relative to the next block
    };

    struct Chain
    {
        std::vector<HostedPlugin*> plugins;
        std::vector<int> taps;  // per plugin an index into Plan::taps or -1; empty = none in this chain
        int latency = 0;
        std::unique_ptr<CompensationDelay> compensation;
        int inheritFrom = -1;   // index of an identical chain in the previous plan whose delay state is carried over
    };

    /** What a wire of the graph remembers between blocks; carried over to the next plan while the wire stays. */
    struct WireState
    {
        std::unique_ptr<CompensationDelay> delay;       // audio and sidechain wires
        std::unique_ptr<MidiDelay> midiDelay;           // MIDI wires that have to be lined up with other racks
        float gain = 1.0f;      // < 1 while a new wire fades in (in front of the delay)
    };

    struct GraphWire
    {
        Wire wire;
        int from = -1;              // index into Graph::nodes
        WireState state;
        int inheritWire = -1;       // the same wire (and delay, unless MIDI) in the previous plan's graph ...
        int inheritChain = -1;      // ... or the chain of a classic plan whose output this wire carries on
    };

    struct GraphNode
    {
        NodeRef ref;
        HostedPlugin* plugin = nullptr;     // null: input, sidechain, output, a node of another rack, or a pass-through
        std::shared_ptr<RemoteSource> remote;   // nodes of other racks; null = silence
        int tap = -1;                       // index into Plan::taps
        std::vector<int> audioIn, sidechainIn, midiIn;   // indices into Graph::wires
        juce::AudioBuffer<float> audio, sidechain;       // the input, then (audio, midi) the plugin's output
        juce::MidiBuffer midi;
        bool releaseNotes = false;          // a MIDI wire into this node is gone: stop the notes it left sounding
        int inheritNode = -1;               // the node in the previous plan's graph
    };

    /** The wired routing mode. The nodes are in processing order, the output is the last one. */
    struct Graph
    {
        std::vector<GraphNode> nodes;
        std::vector<GraphWire> wires;
        juce::AudioBuffer<float> wireBuffer;
        float fadeStep = 1.0f;
    };

    /** Hands a node's output to another rack. */
    struct Tap
    {
        NodeRef ref;
        std::shared_ptr<TapSink> sink;
        MidiDelay midiDelay;                // MIDI lags less than the audio: lines it up
        juce::MidiBuffer midi;
        int inheritTap = -1;                // the same tap in the previous plan
    };

    /** Immutable structure (plus the audio thread's private scratch) published to the audio thread. */
    struct Plan
    {
        std::vector<Chain> chains;
        std::unique_ptr<Graph> graph;   // Routing::wired only (chains is empty then)
        Wiring wiring;                  // what this plan plays (message thread, to compare the next plan with)
        std::vector<std::pair<wm::WindowId, HostedPlugin*>> live;
        std::vector<HostedPlugin*> releaseNotes;    // chains only: have to let go of notes the wired mode played
        std::vector<Tap> taps;
        int inputTap = -1, sidechainTap = -1, outputTap = -1;   // indices into taps (the plugins' are in chains / graph)
        juce::AudioBuffer<float> silence;                       // what the sidechain tap gets without a host sidechain
        bool needsTime = false;         // there are taps or remote sources
        int totalLatency = 0;
        juce::AudioBuffer<float> chainBuffer, sumBuffer;
        juce::MidiBuffer chainMidi;
    };

    struct Entry
    {
        wm::WindowId id = wm::kNoWindow;
        std::unique_ptr<HostedPlugin> plugin;
    };
}

//==============================================================================
struct RackEngine::Impl : private juce::AsyncUpdater
{
    explicit Impl (RackEngine& o) : owner (o)
    {
        plan = buildPlan();
    }

    ~Impl() override
    {
        cancelPendingUpdate();
    }

    //== message thread ========================================================
    int indexOf (wm::WindowId id) const
    {
        for (size_t i = 0; i < entries.size(); ++i)
            if (entries[i].id == id)
                return (int) i;

        return -1;
    }

    int workspaceOf (wm::WindowId id) const
    {
        const auto it = workspaces.find (id);
        return it != workspaces.end() ? it->second : 1;
    }

    std::unique_ptr<Plan> buildPlan() const
    {
        auto next = std::make_unique<Plan>();

        for (auto& e : entries)
            if (suspended.count (e.id) == 0)
                next->live.emplace_back (e.id, e.plugin.get());

        next->wiring = effectiveWiring();

        if (routing == Routing::wired)
        {
            buildGraph (*next);
            connectTaps (*next);
            return next;
        }

        if (! entries.empty())
        {
            switch (routing)
            {
                case Routing::serial:
                {
                    auto& chain = next->chains.emplace_back();

                    for (auto& e : entries)
                        chain.plugins.push_back (e.plugin.get());

                    break;
                }

                case Routing::parallel:
                {
                    for (auto& e : entries)
                        next->chains.emplace_back().plugins.push_back (e.plugin.get());

                    break;
                }

                case Routing::workspaces:
                {
                    std::map<int, std::vector<HostedPlugin*>> groups;

                    for (auto& e : entries)
                        groups[workspaceOf (e.id)].push_back (e.plugin.get());

                    for (auto& [ws, plugins] : groups)
                        next->chains.emplace_back().plugins = std::move (plugins);

                    break;
                }

                case Routing::wired:
                    break;
            }
        }

        for (auto& chain : next->chains)
        {
            chain.latency = 0;

            for (auto* p : chain.plugins)
                chain.latency += p->getLatencySamples();

            next->totalLatency = juce::jmax (next->totalLatency, chain.latency);
        }

        if (next->chains.size() > 1)
        {
            for (auto& chain : next->chains)
            {
                chain.compensation = std::make_unique<CompensationDelay>();
                chain.compensation->prepare (next->totalLatency - chain.latency);

                // Keep the running delay of a branch that didn't change, so restructuring other branches doesn't
                // glitch it. The old plan's structure is only read here (the audio thread only touches contents).
                if (plan != nullptr && chain.compensation->delay > 0)
                {
                    for (size_t i = 0; i < plan->chains.size(); ++i)
                    {
                        const auto& old = plan->chains[i];

                        if (old.compensation != nullptr && old.compensation->delay == chain.compensation->delay
                            && old.plugins == chain.plugins)
                        {
                            chain.inheritFrom = (int) i;
                            break;
                        }
                    }
                }
            }

            next->chainBuffer.setSize (2, maxBlockSize);
            next->chainBuffer.clear();
            next->sumBuffer.setSize (2, maxBlockSize);
            next->sumBuffer.clear();
            next->chainMidi.ensureSize (midiReserveBytes);
        }

        releaseWiredNotes (*next);
        connectTaps (*next);
        return next;
    }

    /** From wired to a classic mode: a plugin that loses a MIDI wire, or events still on their way through one, would
        never get the note-offs of what it is playing. */
    void releaseWiredNotes (Plan& next) const
    {
        if (! prepared.load() || plan == nullptr || plan->graph == nullptr)
            return;

        for (auto& w : plan->graph->wires)
            if (w.wire.type == WireType::midi && (w.state.midiDelay != nullptr || ! next.wiring.contains (w.wire)))
                if (const auto index = indexOf (w.wire.to.id); index >= 0)
                    next.releaseNotes.push_back (entries[(size_t) index].plugin.get());
    }

    /** Where the plan notes the tap of a node; null if the plan doesn't render the node. */
    int* tapSlot (Plan& next, NodeRef ref) const
    {
        switch (ref.kind)
        {
            case NodeKind::input:     return &next.inputTap;
            case NodeKind::sidechain: return &next.sidechainTap;
            case NodeKind::output:    return &next.outputTap;
            case NodeKind::plugin:    break;
        }

        if (next.graph != nullptr)
        {
            for (auto& node : next.graph->nodes)
                if (node.ref == ref)
                    return &node.tap;

            return nullptr;
        }

        const auto* plugin = pluginFor (ref);

        for (auto& chain : next.chains)
        {
            for (size_t i = 0; i < chain.plugins.size(); ++i)
            {
                if (chain.plugins[i] == plugin)
                {
                    chain.taps.resize (chain.plugins.size(), -1);
                    return &chain.taps[i];
                }
            }
        }

        return nullptr;
    }

    void connectTaps (Plan& next) const
    {
        if (taps.empty())
            return;

        const auto running = prepared.load() && plan != nullptr;
        const auto lags = latencies (next.wiring);

        for (auto& [ref, sink] : taps)
        {
            auto* slot = tapSlot (next, ref);

            if (slot == nullptr)
                continue;

            *slot = (int) next.taps.size();
            auto& tap = next.taps.emplace_back();
            tap.ref = ref;
            tap.sink = sink;
            tap.midi.ensureSize (midiReserveBytes);
            tap.midiDelay.prepare (ref.isPlugin() ? valueAt (lags.arrival, ref) + nodeLatency (ref) - valueAt (lags.midi, ref) : 0);

            if (running)
                for (size_t i = 0; i < plan->taps.size(); ++i)
                    if (plan->taps[i].ref == ref && plan->taps[i].sink == sink)
                        tap.inheritTap = (int) i;
        }

        if (next.sidechainTap >= 0)
        {
            next.silence.setSize (2, maxBlockSize);
            next.silence.clear();
        }

        next.needsTime = true;
    }

    static int valueAt (const std::map<NodeRef, int>& values, NodeRef ref)
    {
        const auto it = values.find (ref);
        return it != values.end() ? it->second : 0;
    }

    /** The plugin whose audio leaves a classic chain; null if there are only MIDI tools in it (the input does). */
    static const HostedPlugin* audioTail (const Chain& chain)
    {
        for (auto i = chain.plugins.size(); i-- > 0;)
            if (chain.plugins[i]->hasMainInput() || chain.plugins[i]->hasMainOutput())
                return chain.plugins[i];

        return nullptr;
    }

    void buildGraph (Plan& next) const
    {
        next.graph = std::make_unique<Graph>();
        auto& graph = *next.graph;
        graph.fadeStep = (float) (1.0 / juce::jmax (1.0, wireFadeSeconds * sampleRate));
        graph.wireBuffer.setSize (2, maxBlockSize);
        graph.wireBuffer.clear();

        // While the plan is live, wires that were heard before go on and new ones fade in. Otherwise (first plan, or
        // a prepare) everything starts afresh.
        const auto running = prepared.load() && plan != nullptr;
        const auto* old = running ? plan->graph.get() : nullptr;

        auto order = next.wiring.topologicalOrder();
        std::erase (order, NodeRef::out());

        for (auto& e : entries)   // plugins without wires run too (on silence)
            if (const auto ref = NodeRef::plugin (e.id); ! next.wiring.contains (ref))
                order.push_back (ref);

        order.push_back (NodeRef::out());

        std::map<NodeRef, int> indices;

        for (auto ref : order)
        {
            indices[ref] = (int) graph.nodes.size();
            auto& node = graph.nodes.emplace_back();
            node.ref = ref;

            if (ref.isPlugin() && suspended.count (ref.id) == 0)
                if (const auto index = indexOf (ref.id); index >= 0)
                    node.plugin = entries[(size_t) index].plugin.get();

            if (ref.isRemote())
            {
                node.remote = remoteSourceFor (ref);
                next.needsTime = true;
            }

            if (ref.isPlugin() || ref.isRemote() || ref.kind == NodeKind::output)
            {
                node.audio.setSize (2, maxBlockSize);
                node.audio.clear();
            }

            if (ref.isPlugin() || ref.isRemote())
                node.midi.ensureSize (midiReserveBytes);

            if (old != nullptr)
                for (size_t i = 0; i < old->nodes.size(); ++i)
                    if (old->nodes[i].ref == ref)
                        node.inheritNode = (int) i;
        }

        const auto lags = latencies (next.wiring);
        const auto arrivalAt = [&lags] (NodeRef ref) { return valueAt (lags.arrival, ref); };

        // Another object (or none) behind a remote node is another signal: its wires start afresh.
        const auto sameSource = [&graph, old] (const GraphWire& w)
        {
            const auto& from = graph.nodes[(size_t) w.from];
            return from.inheritNode < 0 || old->nodes[(size_t) from.inheritNode].remote == from.remote;
        };

        for (auto& w : next.wiring.getWires())
        {
            const auto index = (int) graph.wires.size();
            auto& wire = graph.wires.emplace_back();
            wire.wire = w;
            wire.from = indices[w.from];
            auto& to = graph.nodes[(size_t) indices[w.to]];

            if (w.type == WireType::midi)
            {
                to.midiIn.push_back (index);

                if (old != nullptr && ! sameSource (wire))     // nothing sends the note-offs of its notes any more
                    to.releaseNotes = to.releaseNotes || old->nodes[(size_t) graph.nodes[(size_t) wire.from].inheritNode].remote != nullptr;
                else if (old != nullptr)
                    for (size_t i = 0; i < old->wires.size(); ++i)
                        if (old->wires[i].wire == w && old->wires[i].state.midiDelay != nullptr)
                            wire.inheritWire = (int) i;

                // A wire that isn't lined up any more keeps the object for the events still in it.
                if (const auto linedUp = lags.midi.count (w.to) > 0; linedUp || wire.inheritWire >= 0)
                {
                    wire.state.midiDelay = std::make_unique<MidiDelay>();
                    wire.state.midiDelay->prepare (linedUp ? arrivalAt (w.to) - valueAt (lags.midi, w.from) : 0);
                }

                continue;
            }

            if (w.type == WireType::audio)
            {
                to.audioIn.push_back (index);
            }
            else
            {
                to.sidechainIn.push_back (index);
                to.sidechain.setSize (2, maxBlockSize);
                to.sidechain.clear();
            }

            wire.state.delay = std::make_unique<CompensationDelay>();
            wire.state.delay->prepare (arrivalAt (w.to) - arrivalAt (w.from) - nodeLatency (w.from));

            if (! running)
                continue;

            const auto delay = wire.state.delay->delay;

            // The old plan's structure is only read here (the audio thread only touches contents).
            if (old != nullptr)
            {
                for (size_t i = 0; i < old->wires.size(); ++i)
                    if (old->wires[i].wire == w && old->wires[i].state.delay->delay == delay && sameSource (wire))
                        wire.inheritWire = (int) i;
            }
            else if (w.type == WireType::audio && w.to == NodeRef::out() && delay > 0)
            {
                const auto* source = graph.nodes[(size_t) wire.from].plugin;    // null: the input

                for (size_t i = 0; i < plan->chains.size(); ++i)
                    if (auto& c = plan->chains[i]; c.compensation != nullptr && c.compensation->delay == delay
                                                   && audioTail (c) == source
                                                   && (source != nullptr || w.from == NodeRef::in()))
                        wire.inheritChain = (int) i;
            }

            // Converted from a classic mode, a wire goes on at full level. Everything else starts with a fade (also a
            // wire whose delay changed: its line starts empty); an inherited state replaces this.
            const auto goesOn = old == nullptr && plan->wiring.contains (w) && (delay == 0 || wire.inheritChain >= 0);
            wire.state.gain = goesOn ? 1.0f : 0.0f;
        }

        if (running)
            for (auto& w : plan->wiring.getWires())
                if (w.type == WireType::midi && ! next.wiring.contains (w))
                    if (const auto it = indices.find (w.to); it != indices.end())
                        graph.nodes[(size_t) it->second].releaseNotes = true;

        next.totalLatency = arrivalAt (NodeRef::out());
    }

    //== wiring (message thread) ===============================================
    const HostedPlugin* pluginFor (NodeRef ref) const
    {
        const auto index = ref.isPlugin() ? indexOf (ref.id) : -1;
        return index >= 0 ? entries[(size_t) index].plugin.get() : nullptr;
    }

    NodeCaps capsOf (NodeRef ref) const
    {
        NodeCaps caps;

        if (ref.isRemote())     // only the other rack knows better, and it may not be there yet
        {
            caps.audioOut = true;
            caps.midiOut = ref.kind == NodeKind::input || ref.kind == NodeKind::plugin;
            return caps;
        }

        switch (ref.kind)
        {
            case NodeKind::input:
                caps.audioOut = mainInputChannels.load() > 0;
                caps.midiOut = true;
                break;

            case NodeKind::sidechain:
                caps.audioOut = mainInputChannels.load() > 0;   // the variant with a main input is the one with the bus
                break;

            case NodeKind::output:
                caps.audioIn = true;
                break;

            case NodeKind::plugin:
                if (const auto* p = pluginFor (ref))
                {
                    caps.audioIn = p->hasMainInput();
                    caps.audioOut = p->hasMainOutput() || caps.audioIn;
                    caps.sidechainIn = p->supportsSidechain();
                    caps.midiIn = p->acceptsMidi();
                    caps.midiOut = p->producesMidi();
                }
                else
                {
                    caps = { true, true, true, true, true };    // a missing plugin keeps its wires
                }

                break;
        }

        return caps;
    }

    /** For a wiring that is being stored: until its first prepare, a plugin's ports are only a guess, which must not
        cost the user a wire (impossible ones are left out of the effective wiring anyway). */
    NodeCaps capsForStoring (NodeRef ref) const
    {
        const auto* p = pluginFor (ref);
        return p != nullptr && ! p->wasEverPrepared() ? NodeCaps { true, true, true, true, true } : capsOf (ref);
    }

    Wiring impliedWiring (Routing r) const
    {
        std::vector<Wiring::ChainItem> chain;

        for (auto& e : entries)
            chain.push_back ({ e.id, workspaceOf (e.id) });

        return Wiring::implied (r, chain, [this] (NodeRef ref) { return capsOf (ref); }, sidechainChannels > 0);
    }

    Wiring effectiveWiring() const
    {
        if (routing != Routing::wired || ! customWiring.has_value())
            return impliedWiring (routing);

        auto wiring = *customWiring;
        wiring.sanitise ([this] (NodeRef ref) { return capsOf (ref); });
        return wiring;
    }

    std::shared_ptr<RemoteSource> remoteSourceFor (NodeRef ref) const
    {
        const auto it = remoteSources.find (ref);
        return it != remoteSources.end() ? it->second : nullptr;
    }

    /** Returns true if one changed. */
    bool readRemoteLatencies()
    {
        std::map<NodeRef, int> now;

        for (auto& [ref, source] : remoteSources)
            now[ref] = juce::jlimit (0, maxRemoteLatency, source->getLatency());

        return std::exchange (remoteLatencies, now) != now;
    }

    int nodeLatency (NodeRef ref) const
    {
        if (ref.isRemote())
            return valueAt (remoteLatencies, ref);

        const auto* p = pluginFor (ref);
        return p != nullptr ? p->getLatencySamples() : 0;
    }

    Wiring::Latencies latencies (const Wiring& wiring) const
    {
        return wiring.latencies ([this] (NodeRef ref) { return nodeLatency (ref); });
    }

    /** Another plugin (of any rack) is wired to this one's sidechain input, so it needs the bus even if the host has no
        sidechain. */
    bool needsOwnSidechain (wm::WindowId id) const
    {
        if (routing != Routing::wired || ! customWiring.has_value())
            return false;

        for (auto& w : customWiring->getWires())
            if (w.type == WireType::sidechain && w.to == NodeRef::plugin (id)
                && (w.from.isPlugin() || w.from.isRemote()))
                return true;

        return false;
    }

    int sidechainChannelsFor (wm::WindowId id) const
    {
        return sidechainChannels > 0 ? sidechainChannels : (needsOwnSidechain (id) ? 2 : 0);
    }

    /** Prepares the plugins again that need their sidechain bus now. Their slots pass the signal through meanwhile. */
    void enableWiredSidechains()
    {
        if (! prepared.load())
            return;     // prepare will do it

        for (auto& e : entries)
            if (needsOwnSidechain (e.id) && ! e.plugin->hasSidechainInput() && e.plugin->supportsSidechain()
                && ! e.plugin->hasCrashed())
                suspended.insert (e.id);

        if (suspended.empty())
            return;

        // Same latencies as before, so nothing else in the rack notices. After this the audio thread can't reach them.
        publish (buildPlan(), false, false);

        for (auto& e : entries)
            if (suspended.count (e.id) > 0)
                e.plugin->prepare (sampleRate, maxBlockSize, 2, nonRealtime);

        suspended.clear();
    }

    /** Swaps the plan under the lock (nothing else happens while it is held) and destroys the old one outside. */
    void publish (std::unique_ptr<Plan> next, bool commitLatencies, bool report = true)
    {
        {
            const juce::SpinLock::ScopedLockType sl (planLock);

            if (plan != nullptr)
                for (auto& chain : next->chains)
                    if (chain.inheritFrom >= 0 && chain.inheritFrom < (int) plan->chains.size())
                        std::swap (chain.compensation, plan->chains[(size_t) chain.inheritFrom].compensation);

            if (next->graph != nullptr)
                inheritGraphState (*next->graph, *plan);

            for (auto* plugin : next->releaseNotes)
                plugin->releaseNotes();

            if (next->graph == nullptr && plan != nullptr && plan->graph != nullptr)
                for (auto& n : plan->graph->nodes)
                    if (n.releaseNotes && n.plugin != nullptr)      // no block has run since
                        n.plugin->releaseNotes();

            for (auto& tap : next->taps)
                if (tap.inheritTap >= 0)
                    tap.midiDelay.pending.swapWith (plan->taps[(size_t) tap.inheritTap].midiDelay.pending);

            std::swap (plan, next);

            if (commitLatencies)
                for (auto& e : entries)
                    e.plugin->commitStagedLatency();
        }

        next.reset();

        if (commitLatencies)
            for (auto& e : entries)
                e.plugin->freeRetiredBuffers();

        if (report)
        {
            totalLatency = plan->totalLatency;
            reportLatency();
        }
    }

    /** Under the plan lock: only swaps. The indices refer to 'old' because only this thread replaces the plan. */
    static void inheritGraphState (Graph& graph, Plan& old) noexcept
    {
        for (auto& w : graph.wires)
        {
            if (w.inheritWire >= 0 && w.state.midiDelay != nullptr)     // the events go on, the delay may have changed
                w.state.midiDelay->pending.swapWith (old.graph->wires[(size_t) w.inheritWire].state.midiDelay->pending);
            else if (w.inheritWire >= 0)
                std::swap (w.state, old.graph->wires[(size_t) w.inheritWire].state);
            else if (w.inheritChain >= 0)
                std::swap (w.state.delay, old.chains[(size_t) w.inheritChain].compensation);
        }

        for (auto& n : graph.nodes)
            if (n.inheritNode >= 0 && old.graph->nodes[(size_t) n.inheritNode].releaseNotes)
                n.releaseNotes = true;      // no block has run since
    }

    void rebuild()
    {
        readRemoteLatencies();
        enableWiredSidechains();
        publish (buildPlan(), false);
    }

    void refreshLatencies()
    {
        bool changed = false;

        for (auto& e : entries)
            changed = e.plugin->stageLatency() || changed;

        if (changed)
            publish (buildPlan(), true);
        else
            for (auto& e : entries)
                e.plugin->freeRetiredBuffers();
    }

    void reportLatency()
    {
        if (! juce::MessageManager::existsAndIsCurrentThread())
        {
            triggerAsyncUpdate();
            return;
        }

        const auto total = totalLatency.load();

        if (total != lastReportedLatency)
        {
            lastReportedLatency = total;

            if (owner.onLatencyChanged != nullptr)
                owner.onLatencyChanged (total);
        }
    }

    void handleAsyncUpdate() override
    {
        reportLatency();
    }

    //== audio thread ==========================================================
    static void prepareInput (juce::AudioBuffer<float>& io, int mainIns) noexcept
    {
        const auto n = io.getNumSamples();

        if (mainIns <= 0)
        {
            io.clear (0, 0, n);
            io.clear (1, 0, n);
        }
        else if (mainIns == 1)
        {
            io.copyFrom (1, 0, io, 0, 0, n);
        }
    }

    /** Runs one wire: source (null = silence) -> fade -> delay -> dest (replaced by the first wire, then added to). */
    static void runWire (GraphWire& wire, const float* const* source, juce::AudioBuffer<float>& dest, bool first,
                         juce::AudioBuffer<float>& wireBuffer, float fadeStep, int n) noexcept
    {
        juce::AudioBuffer<float> work (wireBuffer.getArrayOfWritePointers(), 2, 0, n);

        for (int ch = 0; ch < 2; ++ch)
        {
            if (source != nullptr)
                work.copyFrom (ch, 0, source[ch], n);
            else
                work.clear (ch, 0, n);
        }

        if (auto& gain = wire.state.gain; gain < 1.0f)
        {
            auto* L = work.getWritePointer (0);
            auto* R = work.getWritePointer (1);

            for (int i = 0; i < n; ++i)
            {
                gain = juce::jmin (1.0f, gain + fadeStep);
                L[i] *= gain;
                R[i] *= gain;
            }
        }

        wire.state.delay->process (work, n);

        for (int ch = 0; ch < 2; ++ch)
        {
            if (first)
                dest.copyFrom (ch, 0, work, ch, 0, n);
            else
                dest.addFrom (ch, 0, work, ch, 0, n);
        }
    }

    /** midi null: the node has no MIDI output. */
    static void writeTap (Tap& tap, const juce::AudioBuffer<float>& audio, const juce::MidiBuffer* midi,
                          const BlockTime& time) noexcept
    {
        const auto n = audio.getNumSamples();
        tap.midi.clear();

        if (midi != nullptr)
            tap.midiDelay.process (*midi, n, tap.midi);

        tap.sink->write (audio, tap.midi, n, time);
    }

    static void renderGraph (Plan& p, juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain,
                             juce::MidiBuffer& midi, bool isNonRealtime, const BlockTime& time) noexcept
    {
        auto& graph = *p.graph;
        const auto n = io.getNumSamples();

        const auto sumWires = [&] (const std::vector<int>& wires, juce::AudioBuffer<float>& dest)
        {
            if (wires.empty())
                dest.clear (0, n);

            for (size_t i = 0; i < wires.size(); ++i)
            {
                auto& wire = graph.wires[(size_t) wires[i]];
                auto& from = graph.nodes[(size_t) wire.from];
                const float* channels[2] = {};

                if (from.ref == NodeRef::in())
                {
                    channels[0] = io.getReadPointer (0);
                    channels[1] = io.getReadPointer (1);
                }
                else if (from.ref == NodeRef::sidechain())
                {
                    if (sidechain != nullptr)
                    {
                        channels[0] = sidechain->getReadPointer (0);
                        channels[1] = sidechain->getReadPointer (sidechain->getNumChannels() > 1 ? 1 : 0);
                    }
                }
                else
                {
                    channels[0] = from.audio.getReadPointer (0);
                    channels[1] = from.audio.getReadPointer (1);
                }

                runWire (wire, channels[0] != nullptr ? channels : nullptr, dest, i == 0, graph.wireBuffer, graph.fadeStep, n);
            }
        };

        for (auto& node : graph.nodes)
        {
            if (node.ref.isRemote())
            {
                juce::AudioBuffer<float> audio (node.audio.getArrayOfWritePointers(), 2, 0, n);
                node.midi.clear();

                if (node.remote != nullptr)
                    node.remote->read (audio, node.midi, n, time);
                else
                    audio.clear();
            }
            else if (node.ref.isPlugin())
            {
                sumWires (node.audioIn, node.audio);

                if (! node.sidechainIn.empty())
                    sumWires (node.sidechainIn, node.sidechain);

                node.midi.clear();

                if (node.releaseNotes)
                {
                    node.releaseNotes = false;

                    for (int channel = 1; channel <= 16; ++channel)
                        node.midi.addEvent (juce::MidiMessage::allNotesOff (channel), 0);
                }

                for (auto index : node.midiIn)
                {
                    auto& wire = graph.wires[(size_t) index];
                    auto& from = graph.nodes[(size_t) wire.from];
                    const auto& source = from.ref == NodeRef::in() ? midi : from.midi;

                    if (wire.state.midiDelay != nullptr)
                        wire.state.midiDelay->process (source, n, node.midi);
                    else
                        node.midi.addEvents (source, 0, n, 0);
                }

                juce::AudioBuffer<float> audio (node.audio.getArrayOfWritePointers(), 2, 0, n);

                if (node.plugin != nullptr)
                {
                    if (node.sidechainIn.empty())
                    {
                        node.plugin->process (audio, nullptr, node.midi, isNonRealtime);
                    }
                    else
                    {
                        const juce::AudioBuffer<float> sc (node.sidechain.getArrayOfWritePointers(), 2, 0, n);
                        node.plugin->process (audio, &sc, node.midi, isNonRealtime);
                    }
                }

                if (node.tap >= 0)
                    writeTap (p.taps[(size_t) node.tap], audio, &node.midi, time);
            }
            else if (node.ref.kind == NodeKind::output)
            {
                sumWires (node.audioIn, node.audio);    // the last node: nobody reads io after this
                io.copyFrom (0, 0, node.audio, 0, 0, n);
                io.copyFrom (1, 0, node.audio, 1, 0, n);
            }
        }
    }

    void renderChunk (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                      bool isNonRealtime, const BlockTime& time) noexcept
    {
        auto& p = *plan;

        if (p.inputTap >= 0)
            writeTap (p.taps[(size_t) p.inputTap], io, &midi, time);

        if (p.sidechainTap >= 0)
        {
            const auto* channels = p.silence.getArrayOfReadPointers();
            const float* stereo[2] = { channels[0], channels[1] };

            if (sidechain != nullptr)
            {
                stereo[0] = sidechain->getReadPointer (0);
                stereo[1] = sidechain->getReadPointer (sidechain->getNumChannels() > 1 ? 1 : 0);
            }

            const juce::AudioBuffer<float> audio (const_cast<float* const*> (stereo), 2, io.getNumSamples());
            writeTap (p.taps[(size_t) p.sidechainTap], audio, nullptr, time);
        }

        render (p, io, sidechain, midi, isNonRealtime, time);

        if (p.outputTap >= 0)
            writeTap (p.taps[(size_t) p.outputTap], io, nullptr, time);
    }

    static void runChain (Plan& p, Chain& chain, juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain,
                          juce::MidiBuffer& midi, bool isNonRealtime, const BlockTime& time) noexcept
    {
        if (chain.taps.empty())
        {
            for (auto* plugin : chain.plugins)
                plugin->process (io, sidechain, midi, isNonRealtime);

            return;
        }

        for (size_t i = 0; i < chain.plugins.size(); ++i)
        {
            chain.plugins[i]->process (io, sidechain, midi, isNonRealtime);

            if (chain.taps[i] >= 0)
                writeTap (p.taps[(size_t) chain.taps[i]], io, &midi, time);
        }
    }

    static void render (Plan& p, juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain,
                        juce::MidiBuffer& midi, bool isNonRealtime, const BlockTime& time) noexcept
    {
        if (p.graph != nullptr)
        {
            renderGraph (p, io, sidechain, midi, isNonRealtime, time);
            return;
        }

        if (p.chains.empty())
            return;

        if (p.chains.size() == 1)
        {
            runChain (p, p.chains.front(), io, sidechain, midi, isNonRealtime, time);
            return;
        }

        const auto n = io.getNumSamples();
        juce::AudioBuffer<float> sum (p.sumBuffer.getArrayOfWritePointers(), 2, 0, n);
        juce::AudioBuffer<float> chainIo (p.chainBuffer.getArrayOfWritePointers(), 2, 0, n);
        sum.clear();

        for (auto& chain : p.chains)
        {
            chainIo.copyFrom (0, 0, io, 0, 0, n);
            chainIo.copyFrom (1, 0, io, 1, 0, n);
            p.chainMidi.clear();
            p.chainMidi.addEvents (midi, 0, n, 0);

            runChain (p, chain, chainIo, sidechain, p.chainMidi, isNonRealtime, time);

            if (chain.compensation != nullptr)
                chain.compensation->process (chainIo, n);
            sum.addFrom (0, 0, chainIo, 0, 0, n);
            sum.addFrom (1, 0, chainIo, 1, 0, n);
        }

        io.copyFrom (0, 0, sum, 0, 0, n);
        io.copyFrom (1, 0, sum, 1, 0, n);
    }

    static BlockTime blockTime (std::int64_t counter, juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept
    {
        BlockTime time;
        time.counter = counter;
        time.offline = isNonRealtime;

        if (playHead != nullptr)
        {
            if (const auto position = playHead->getPosition(); position.hasValue())
            {
                time.playing = position->getIsPlaying();

                if (const auto samples = position->getTimeInSamples(); samples.hasValue())
                {
                    time.hostPosition = *samples;
                    time.hasPosition = true;
                }
            }
        }

        return time;
    }

    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                  juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept
    {
        const auto numSamples = io.getNumSamples();

        if (io.getNumChannels() < 2 || numSamples <= 0)
            return;

        const auto counter = samplesProcessed;      // also counts the blocks that aren't rendered
        samplesProcessed += numSamples;

        prepareInput (io, mainInputChannels.load (std::memory_order_relaxed));

        const juce::SpinLock::ScopedTryLockType sl (planLock);

        if (! sl.isLocked())
        {
            // The message thread is swapping the plan right now (a few instructions): the input passes unchanged
            // (silence for the instrument variant), but the block's MIDI must not be lost - a dropped note-off is a
            // hanging note. It is delivered at the start of the next block that runs.
            for (const auto meta : midi)
                carryMidi.addEvent (meta.data, meta.numBytes, 0);

            return;
        }

        if (! prepared.load (std::memory_order_relaxed) || plan == nullptr)
            return;   // the input passes unchanged

        if (! carryMidi.isEmpty())
        {
            carryMidi.addEvents (midi, 0, -1, 0);   // the carried events (all at sample 0) stay in front
            midi.clear();
            midi.addEvents (carryMidi, 0, -1, 0);
            carryMidi.clear();
        }

        const juce::AudioProcessLoadMeasurer::ScopedTimer timer (loadMeasurer, numSamples);

        for (auto& [id, plugin] : plan->live)
            plugin->getInstance().setPlayHead (playHead);

        if (sidechain != nullptr && (sidechain->getNumSamples() < numSamples || sidechain->getNumChannels() == 0))
            sidechain = nullptr;

        const auto time = plan->needsTime ? blockTime (counter, playHead, isNonRealtime) : BlockTime {};

        if (numSamples <= maxBlockSize)
        {
            if (io.getNumChannels() == 2)
            {
                renderChunk (io, sidechain, midi, isNonRealtime, time);
            }
            else
            {
                juce::AudioBuffer<float> stereo (io.getArrayOfWritePointers(), 2, 0, numSamples);
                renderChunk (stereo, sidechain, midi, isNonRealtime, time);
            }

            return;
        }

        // Larger than prepared: split into maxBlockSize chunks, MIDI split by sample position.
        outMidi.clear();

        for (int start = 0; start < numSamples; start += maxBlockSize)
        {
            const auto len = juce::jmin (maxBlockSize, numSamples - start);
            juce::AudioBuffer<float> ioView (io.getArrayOfWritePointers(), 2, start, len);

            chunkMidi.clear();
            chunkMidi.addEvents (midi, start, len, -start);

            if (sidechain != nullptr)
            {
                const juce::AudioBuffer<float> scView (const_cast<float* const*> (sidechain->getArrayOfReadPointers()),
                                                       juce::jmin (2, sidechain->getNumChannels()), start, len);
                renderChunk (ioView, &scView, chunkMidi, isNonRealtime, time.advancedBy (start));
            }
            else
            {
                renderChunk (ioView, nullptr, chunkMidi, isNonRealtime, time.advancedBy (start));
            }

            outMidi.addEvents (chunkMidi, 0, len, start);
        }

        midi.clear();
        midi.addEvents (outMidi, 0, -1, 0);
    }

    //==========================================================================
    RackEngine& owner;
    std::vector<Entry> entries;                    // chain order (message thread)
    std::map<wm::WindowId, int> workspaces;        // message thread
    Routing routing = Routing::serial;
    std::optional<Wiring> customWiring;
    std::map<NodeRef, std::shared_ptr<RemoteSource>> remoteSources;     // no null pointers; the plans hold copies, so
    std::map<NodeRef, std::shared_ptr<TapSink>> taps;                   // the last reference always goes with these
    std::map<NodeRef, int> remoteLatencies;        // of remoteSources, as last read
    std::set<wm::WindowId> suspended;              // left out of the plan being built (enableWiredSidechains)

    double sampleRate = 44100.0;
    int maxBlockSize = 512;
    std::atomic<int> mainInputChannels { 2 };
    int sidechainChannels = 0;
    bool nonRealtime = false;                      // the mode of the last prepare (message thread)
    std::atomic<bool> prepared { false };

    juce::SpinLock planLock;
    std::unique_ptr<Plan> plan;                    // read by the audio thread only while holding planLock

    std::atomic<int> totalLatency { 0 };
    int lastReportedLatency = 0;

    juce::AudioProcessLoadMeasurer loadMeasurer;
    std::int64_t samplesProcessed = 0;             // audio thread
    juce::MidiBuffer chunkMidi, outMidi;           // audio thread
    juce::MidiBuffer carryMidi;                    // audio thread: MIDI of blocks skipped because the plan lock was busy
};

//==============================================================================
RackEngine::RackEngine() : impl (std::make_unique<Impl> (*this)) {}

RackEngine::~RackEngine()
{
    for (auto& e : impl->entries)
        e.plugin->onLatencyMaybeChanged = nullptr;
}

void RackEngine::prepare (double sampleRate, int maxBlockSize, int mainInputChannels, int sidechainChannels,
                          bool nonRealtime)
{
    impl->prepared = false;
    impl->sampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    impl->maxBlockSize = juce::jmax (1, maxBlockSize);
    impl->mainInputChannels = juce::jlimit (0, 2, mainInputChannels);
    impl->sidechainChannels = juce::jlimit (0, 2, sidechainChannels);
    impl->nonRealtime = nonRealtime;

    for (auto& e : impl->entries)
        e.plugin->prepare (impl->sampleRate, impl->maxBlockSize, impl->sidechainChannelsFor (e.id), nonRealtime);

    impl->chunkMidi.ensureSize (midiReserveBytes);
    impl->outMidi.ensureSize (midiReserveBytes);
    impl->carryMidi.clear();
    impl->carryMidi.ensureSize (midiReserveBytes);
    impl->loadMeasurer.reset (impl->sampleRate, impl->maxBlockSize);

    impl->rebuild();
    impl->prepared = true;
}

void RackEngine::release()
{
    impl->prepared = false;

    for (auto& e : impl->entries)
        e.plugin->release();
}

bool RackEngine::isPrepared() const noexcept      { return impl->prepared.load(); }
double RackEngine::getSampleRate() const noexcept { return impl->sampleRate; }
int RackEngine::getMaxBlockSize() const noexcept  { return impl->maxBlockSize; }

void RackEngine::process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                          juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept
{
    impl->process (io, sidechain, midi, playHead, isNonRealtime);
}

void RackEngine::addPlugin (wm::WindowId id, std::unique_ptr<HostedPlugin> plugin, int chainIndex)
{
    if (plugin == nullptr)
        return;

    if (impl->indexOf (id) >= 0)
    {
        jassertfalse;   // ids are unique; replace the old plugin
        removePlugin (id);
    }

    if (impl->prepared.load())
        plugin->prepare (impl->sampleRate, impl->maxBlockSize, impl->sidechainChannelsFor (id), impl->nonRealtime);

    plugin->onLatencyMaybeChanged = [this] { refreshLatencies(); };

    const auto size = (int) impl->entries.size();
    const auto index = (chainIndex < 0 || chainIndex > size) ? size : chainIndex;
    impl->entries.insert (impl->entries.begin() + index, Entry { id, std::move (plugin) });
    impl->rebuild();
}

std::unique_ptr<HostedPlugin> RackEngine::removePlugin (wm::WindowId id)
{
    const auto index = impl->indexOf (id);

    if (index < 0)
        return {};

    auto plugin = std::move (impl->entries[(size_t) index].plugin);
    impl->entries.erase (impl->entries.begin() + index);
    impl->workspaces.erase (id);
    impl->rebuild();   // after this the audio thread can't reach the plugin any more

    plugin->onLatencyMaybeChanged = nullptr;
    return plugin;
}

HostedPlugin* RackEngine::getPlugin (wm::WindowId id) const
{
    const auto index = impl->indexOf (id);
    return index >= 0 ? impl->entries[(size_t) index].plugin.get() : nullptr;
}

std::vector<wm::WindowId> RackEngine::getPluginIds() const
{
    return getChainOrder();
}

std::vector<wm::WindowId> RackEngine::getChainOrder() const
{
    std::vector<wm::WindowId> ids;
    ids.reserve (impl->entries.size());

    for (auto& e : impl->entries)
        ids.push_back (e.id);

    return ids;
}

bool RackEngine::setChainOrder (const std::vector<wm::WindowId>& order)
{
    if (order.size() != impl->entries.size())
        return false;

    std::vector<Entry> reordered;
    reordered.reserve (order.size());
    std::vector<bool> used (impl->entries.size(), false);

    for (auto id : order)
    {
        const auto index = impl->indexOf (id);

        if (index < 0 || used[(size_t) index])
            return false;

        used[(size_t) index] = true;
    }

    if (order == getChainOrder())
        return true;

    for (auto id : order)
        reordered.push_back (std::move (impl->entries[(size_t) impl->indexOf (id)]));

    // The old plan still points at the same HostedPlugin objects (only the unique_ptrs moved), so swapping the
    // vector before publishing the new plan is safe.
    impl->entries = std::move (reordered);
    impl->rebuild();
    return true;
}

bool RackEngine::moveInChain (wm::WindowId id, int delta)
{
    const auto index = impl->indexOf (id);

    if (index < 0)
        return false;

    const auto target = juce::jlimit (0, (int) impl->entries.size() - 1, index + delta);

    if (target == index)
        return false;

    auto order = getChainOrder();
    const auto moved = order[(size_t) index];
    order.erase (order.begin() + index);
    order.insert (order.begin() + target, moved);
    return setChainOrder (order);
}

int RackEngine::getChainIndex (wm::WindowId id) const
{
    return impl->indexOf (id);
}

void RackEngine::setRouting (Routing r)
{
    if (r == impl->routing)
        return;

    if (r == Routing::wired && ! impl->customWiring.has_value())
        impl->customWiring = impl->impliedWiring (impl->routing);

    impl->routing = r;
    impl->rebuild();
}

Routing RackEngine::getRouting() const noexcept
{
    return impl->routing;
}

void RackEngine::setPluginWorkspace (wm::WindowId id, int workspace)
{
    if (impl->workspaceOf (id) == workspace && impl->workspaces.count (id) > 0)
        return;

    impl->workspaces[id] = workspace;

    if (impl->routing == Routing::workspaces && impl->indexOf (id) >= 0)
        impl->rebuild();
}

bool RackEngine::setWiring (const Wiring& wiring)
{
    auto next = wiring;
    const auto complete = next.sanitise ([this] (NodeRef ref) { return impl->capsForStoring (ref); });

    if (! impl->customWiring.has_value() || ! (*impl->customWiring == next))
    {
        impl->customWiring = std::move (next);

        if (impl->routing == Routing::wired)
            impl->rebuild();
    }

    return complete;
}

const std::optional<Wiring>& RackEngine::getCustomWiring() const
{
    return impl->customWiring;
}

void RackEngine::clearCustomWiring()
{
    if (! impl->customWiring.has_value())
        return;

    impl->customWiring.reset();

    if (impl->routing == Routing::wired)
        impl->rebuild();
}

Wiring RackEngine::getEffectiveWiring() const              { return impl->effectiveWiring(); }
Wiring RackEngine::getImpliedWiring (Routing r) const      { return impl->impliedWiring (r); }
NodeCaps RackEngine::getNodeCaps (NodeRef ref) const       { return impl->capsOf (ref); }
bool RackEngine::hasHostSidechain() const noexcept         { return impl->sidechainChannels > 0; }

int RackEngine::getArrivalLatency (NodeRef ref) const
{
    return impl->valueAt (impl->latencies (impl->effectiveWiring()).arrival, ref);
}

int RackEngine::getNodeLatency (NodeRef ref) const
{
    if (ref == NodeRef::out())
        return getTotalLatency();

    if (ref.isRemote())
        return impl->nodeLatency (ref);

    return ref.isPlugin() ? getArrivalLatency (ref) + impl->nodeLatency (ref) : 0;
}

void RackEngine::setRemoteSources (std::map<NodeRef, std::shared_ptr<RemoteSource>> sources)
{
    std::erase_if (sources, [] (const auto& s) { return s.second == nullptr || ! s.first.isRemote(); });

    if (sources == impl->remoteSources)
    {
        remoteLatencyChanged();
        return;
    }

    const auto previous = std::exchange (impl->remoteSources, std::move (sources));     // released after the rebuild

    if (impl->routing == Routing::wired)
        impl->rebuild();
    else
        impl->readRemoteLatencies();
}

void RackEngine::setTaps (std::map<NodeRef, std::shared_ptr<TapSink>> taps)
{
    std::erase_if (taps, [] (const auto& t) { return t.second == nullptr || t.first.isRemote(); });

    if (taps == impl->taps)
        return;

    const auto previous = std::exchange (impl->taps, std::move (taps));     // released after the rebuild
    impl->rebuild();
}

void RackEngine::remoteLatencyChanged()
{
    if (impl->readRemoteLatencies() && impl->routing == Routing::wired)
        impl->rebuild();
}

void RackEngine::refreshLatencies()
{
    impl->refreshLatencies();
}

int RackEngine::getTotalLatency() const noexcept
{
    return impl->totalLatency.load();
}

float RackEngine::getLoad() const noexcept
{
    return (float) impl->loadMeasurer.getLoadAsProportion();
}

bool RackEngine::callWithPlanLocked (PlanCallback fn, void* context) noexcept
{
    const juce::SpinLock::ScopedTryLockType sl (impl->planLock);

    if (! sl.isLocked())
        return false;

    fn (context, *this);
    return true;
}

HostedPlugin* RackEngine::findLivePlugin (wm::WindowId id) const noexcept
{
    if (impl->plan == nullptr)
        return nullptr;

    for (auto& [liveId, plugin] : impl->plan->live)
        if (liveId == id)
            return plugin;

    return nullptr;
}

} // namespace tr::engine
