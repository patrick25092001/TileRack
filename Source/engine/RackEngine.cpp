// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "RackEngine.h"

#include <map>

namespace tr::engine
{

namespace
{
    constexpr int midiReserveBytes = 32768;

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

    struct Chain
    {
        std::vector<HostedPlugin*> plugins;
        int latency = 0;
        std::unique_ptr<CompensationDelay> compensation;
        int inheritFrom = -1;   // index of an identical chain in the previous plan whose delay state is carried over
    };

    /** Immutable structure (plus the audio thread's private scratch) published to the audio thread. */
    struct Plan
    {
        std::vector<Chain> chains;
        std::vector<std::pair<wm::WindowId, HostedPlugin*>> live;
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
            next->live.emplace_back (e.id, e.plugin.get());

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

        return next;
    }

    /** Swaps the plan under the lock (nothing else happens while it is held) and destroys the old one outside. */
    void publish (std::unique_ptr<Plan> next, bool commitLatencies)
    {
        {
            const juce::SpinLock::ScopedLockType sl (planLock);

            if (plan != nullptr)
                for (auto& chain : next->chains)
                    if (chain.inheritFrom >= 0 && chain.inheritFrom < (int) plan->chains.size())
                        std::swap (chain.compensation, plan->chains[(size_t) chain.inheritFrom].compensation);

            std::swap (plan, next);

            if (commitLatencies)
                for (auto& e : entries)
                    e.plugin->commitStagedLatency();
        }

        next.reset();

        if (commitLatencies)
            for (auto& e : entries)
                e.plugin->freeRetiredBuffers();

        totalLatency = plan->totalLatency;
        reportLatency();
    }

    void rebuild()
    {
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

    void renderChunk (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                      bool isNonRealtime) noexcept
    {
        auto& p = *plan;

        if (p.chains.empty())
            return;

        if (p.chains.size() == 1)
        {
            for (auto* plugin : p.chains.front().plugins)
                plugin->process (io, sidechain, midi, isNonRealtime);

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

            for (auto* plugin : chain.plugins)
                plugin->process (chainIo, sidechain, p.chainMidi, isNonRealtime);

            if (chain.compensation != nullptr)
                chain.compensation->process (chainIo, n);
            sum.addFrom (0, 0, chainIo, 0, 0, n);
            sum.addFrom (1, 0, chainIo, 1, 0, n);
        }

        io.copyFrom (0, 0, sum, 0, 0, n);
        io.copyFrom (1, 0, sum, 1, 0, n);
    }

    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                  juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept
    {
        const auto numSamples = io.getNumSamples();

        if (io.getNumChannels() < 2 || numSamples <= 0)
            return;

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

        if (numSamples <= maxBlockSize)
        {
            if (io.getNumChannels() == 2)
            {
                renderChunk (io, sidechain, midi, isNonRealtime);
            }
            else
            {
                juce::AudioBuffer<float> stereo (io.getArrayOfWritePointers(), 2, 0, numSamples);
                renderChunk (stereo, sidechain, midi, isNonRealtime);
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
                renderChunk (ioView, &scView, chunkMidi, isNonRealtime);
            }
            else
            {
                renderChunk (ioView, nullptr, chunkMidi, isNonRealtime);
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
        e.plugin->prepare (impl->sampleRate, impl->maxBlockSize, impl->sidechainChannels, nonRealtime);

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
        plugin->prepare (impl->sampleRate, impl->maxBlockSize, impl->sidechainChannels, impl->nonRealtime);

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
