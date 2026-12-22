// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionLink.h"
#include "../link/SharedMemory.h"

#include <algorithm>
#include <limits>

namespace tr
{

using engine::NodeRef;
using link::InstanceId;
using link::kNoInstance;

namespace
{
    constexpr int kPublishDelayMs = 25;             // changes are collected this long
    constexpr size_t kMaxFormerIds = 4;

    std::vector<NodeRef> remoteSourcesOf (const engine::Wiring& wiring)
    {
        std::vector<NodeRef> result;

        for (auto& w : wiring.getWires())
            if (w.from.isRemote() && std::find (result.begin(), result.end(), w.from) == result.end())
                result.push_back (w.from);

        return result;
    }
}

//==============================================================================
/** What the engine plays for a node of another rack. The audio thread only ever tries the lock, which the message thread
    holds while it prepares the reader; the engine may be processing by then. */
struct SessionLink::Source final : engine::RemoteSource
{
    int getLatency() const noexcept override
    {
        // The host's block size counts at once, even if the reader can't be prepared for it yet.
        return nodeLatency.load() + juce::jmax (reader->getLatency(), hostBlockSize->load());
    }

    void read (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, int numSamples, const engine::BlockTime& time) noexcept override
    {
        const juce::SpinLock::ScopedTryLockType sl (lock);

        if (sl.isLocked() && numSamples <= preparedBlockSize)
            reader->read (audio, midi, numSamples, time);
        else
            audio.clear();
    }

    void prepare (double rate, int blockSize)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        reader->prepare (rate, blockSize);
        preparedBlockSize = blockSize;
    }

    std::shared_ptr<link::TapReader> reader;
    std::shared_ptr<const std::atomic<int>> hostBlockSize;
    std::atomic<int> nodeLatency { 0 };             // of the node in its own rack; the last known if that is gone
    link::TapState shownState = link::TapState::waiting;    // message thread: as last published

private:
    juce::SpinLock lock;
    int preparedBlockSize = 0;
};

/** What the engine writes one of this rack's nodes to. */
struct SessionLink::Tap final : engine::TapSink
{
    void write (const juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi, int numSamples,
                const engine::BlockTime& time) noexcept override
    {
        const juce::SpinLock::ScopedTryLockType sl (lock);

        if (sl.isLocked() && prepared)
            writer->write (audio, midi, numSamples, time);
    }

    void prepare (double rate, int blockSize)
    {
        const juce::SpinLock::ScopedLockType sl (lock);
        writer->prepare (rate, blockSize);
        prepared = true;
    }

    std::shared_ptr<link::TapWriter> writer;

private:
    juce::SpinLock lock;
    bool prepared = false;
};

//==============================================================================
SessionLink::SessionLink (engine::RackEngine& e, Client& c) : engine (e), client (c) {}

SessionLink::~SessionLink()
{
    *alive = false;
    leave (false);
    stopTimer();
}

void SessionLink::start (const juce::String& groupKeyForTests)
{
    if (started)
        return;

    started = true;
    groupKey = groupKeyForTests;

    if (id == kNoInstance)
        id = link::randomId();

    join();
}

void SessionLink::stop()
{
    leave (true);
    started = false;
    stopTimer();
}

void SessionLink::configure (bool shouldBeEnabled, int samples)
{
    enabled = shouldBeEnabled;
    minimumLatency = samples;

    if (! started)
        return;

    if (enabled && hub == nullptr)
        join();
    else if (! enabled && hub != nullptr)
        leave (true);

    changed();
}

void SessionLink::join()
{
    if (! enabled || hub != nullptr)
        return;

    hub = link::Hub::join (id, groupKey);

    if (hub != nullptr)
    {
        if (const auto origin = hub->getOrigin(); origin != kNoInstance)
            formerIds.insert (formerIds.begin(), origin);

        id = hub->getId();
        std::erase (formerIds, id);

        if (formerIds.size() > kMaxFormerIds)
            formerIds.resize (kMaxFormerIds);

        hub->setFastPolling (fastPolling);
        hub->onPeersChanged = [this] { update(); };
        hub->onCommand = [this] (InstanceId from, const juce::String& line) { return client.runRemoteCommand (from, line); };
        published = {};     // so that the next update reports the others
        readPeers();
    }

    changed();
}

void SessionLink::leave (bool answerOpenCommands)
{
    if (hub == nullptr)
        return;

    // First the audio thread lets go of the streams, then they are released.
    engine.setRemoteSources ({});
    engine.setTaps ({});
    sources.clear();
    taps.clear();
    peers.clear();
    victims.clear();
    hub.reset();

    const auto open = std::exchange (openCommands, {});

    if (answerOpenCommands)
        for (auto& [key, reply] : open)
            if (reply != nullptr)
                reply (juce::Result::fail ("This rack has left the link"));
}

//==============================================================================
void SessionLink::adoptId (InstanceId fromState, bool isFresh)
{
    if (fromState == kNoInstance || fromState == id
        || std::find (formerIds.begin(), formerIds.end(), fromState) != formerIds.end())
        return;

    if (hub == nullptr)
    {
        id = fromState;
        return;
    }

    if (! isFresh)
    {
        formerIds.insert (formerIds.begin(), fromState);
        formerIds.resize (juce::jmin (formerIds.size(), kMaxFormerIds));
        changed();
        return;
    }

    // Somebody may have wired something to the fresh rack already (its output, say).
    if (published.isNotEmpty())
        formerIds.insert (formerIds.begin(), id);

    leave (true);
    id = fromState;
    join();
}

bool SessionLink::hasFormerId (const Peer& p, InstanceId wanted) const
{
    const auto& former = p.isSelf ? formerIds : p.info != nullptr ? p.info->formerIds : std::vector<InstanceId>();
    return (! p.isSelf && p.origin == wanted) || std::find (former.begin(), former.end(), wanted) != former.end();
}

const SessionLink::Peer* SessionLink::findPeer (InstanceId wanted) const
{
    const auto it = std::find_if (peers.begin(), peers.end(), [wanted] (const Peer& p) { return p.id == wanted; });
    return it != peers.end() ? &*it : nullptr;
}

InstanceId SessionLink::resolve (InstanceId wanted) const
{
    if (wanted == kNoInstance || wanted == id || findPeer (wanted) != nullptr)
        return wanted;

    auto found = kNoInstance;

    for (auto& p : peers)
    {
        if (! hasFormerId (p, wanted))
            continue;

        if (found != kNoInstance)
            return kNoInstance;     // which one?

        found = p.id;
    }

    return found;
}

//==============================================================================
/** Takes over what the hub knows; true if something is different. */
bool SessionLink::readPeers()
{
    std::vector<Peer> next;
    auto different = false;

    for (auto& p : hub->getPeers())
    {
        Peer peer { p.id, p.origin, p.isSelf, p.isSelf ? juce::String() : p.snapshot, nullptr };

        if (! p.isSelf)
        {
            if (const auto* known = findPeer (p.id); known != nullptr && known->snapshot == peer.snapshot && known->origin == peer.origin)
            {
                peer.info = known->info;
            }
            else
            {
                different = true;

                if (auto info = RackInfo::fromXml (p.snapshot))
                {
                    info->id = p.id;
                    info->number = p.number;

                    if (p.origin != kNoInstance && std::find (info->formerIds.begin(), info->formerIds.end(), p.origin) == info->formerIds.end())
                        info->formerIds.push_back (p.origin);

                    peer.info = std::make_shared<const RackInfo> (std::move (*info));
                }
            }
        }

        next.push_back (std::move (peer));
    }

    different = different || next.size() != peers.size();
    peers = std::move (next);
    return different;
}

RackInfo SessionLink::makeOwnInfo() const
{
    auto info = client.describeRack();
    info.id = id;
    info.formerIds = formerIds;
    info.number = hub != nullptr ? hub->getNumber() : 1;
    info.isSelf = true;

    if (info.name.isEmpty())
        info.name = "Rack " + juce::String (info.number);

    for (auto& w : info.wiring.getWires())
        if (w.from.isRemote())
            info.incoming.push_back ({ w, stateOf (w.from), engine.getNodeLatency (w.from) });

    return info;
}

std::vector<RackInfo> SessionLink::getRacks() const
{
    std::vector<RackInfo> racks;

    for (auto& p : peers)
    {
        if (p.isSelf)
            racks.push_back (makeOwnInfo());
        else if (p.info != nullptr)
            racks.push_back (*p.info);
    }

    if (std::none_of (racks.begin(), racks.end(), [] (const RackInfo& r) { return r.isSelf; }))
        racks.push_back (makeOwnInfo());

    // Racks without a lane of their own come last, so a new one doesn't push in.
    std::stable_sort (racks.begin(), racks.end(), [] (const RackInfo& a, const RackInfo& b)
    {
        const auto lane = [] (const RackInfo& r) { return r.lane >= 0 ? r.lane : std::numeric_limits<int>::max(); };
        return lane (a) < lane (b);
    });

    return racks;
}

juce::String SessionLink::getOwnName() const        { return makeOwnInfo().name; }

bool SessionLink::hasOthers() const noexcept
{
    return std::any_of (peers.begin(), peers.end(), [] (const Peer& p) { return p.info != nullptr; });
}

CrossWireState SessionLink::stateOf (NodeRef source) const
{
    if (hub == nullptr)
        return CrossWireState::off;

    if (source.instance == id || victims.count ({ id, source }) > 0)
        return CrossWireState::loop;

    const auto* peer = findPeer (source.instance);

    if (peer == nullptr)
        return CrossWireState::missing;

    if (peer->info == nullptr)
        return CrossWireState::waiting;     // still loading

    if (! peer->info->hasNode (source.withoutInstance()))
        return CrossWireState::missing;

    if (const auto it = sources.find (source); it != sources.end())
    {
        switch (it->second->reader->getState())
        {
            case link::TapState::active:   return CrossWireState::active;
            case link::TapState::late:     return CrossWireState::late;
            case link::TapState::waiting:  break;
        }
    }

    return CrossWireState::waiting;
}

//==============================================================================
void SessionLink::changed()
{
    if (started && ! isTimerRunning())
        startTimer (kPublishDelayMs);
}

void SessionLink::timerCallback()
{
    update();
}

void SessionLink::update()
{
    if (! started || updating)
        return;

    if (client.isLoading())
    {
        startTimer (kPublishDelayMs);
        return;
    }

    // From here on a change (also one made by a listener of what follows) asks for the next update.
    stopTimer();
    updating = true;
    auto different = false;

    if (hub != nullptr)
    {
        different = readPeers();
        different = updateReferences() || different;

        // Loops first: the latencies of a rack that waits for itself would grow without end.
        victims = hasOthers() || ! sources.empty() ? LinkGraph (getRacks()).findVictims() : std::set<LinkGraph::Victim>();

        const auto own = makeOwnInfo();
        updateSources (own);

        if (hub != nullptr)     // (the host may have done anything in the latency callback)
            updateTaps (own);
    }

    for (auto& [ref, source] : sources)
        source->shownState = source->reader->getState();

    const auto snapshot = makeOwnInfo().toXml();
    different = different || snapshot != published;
    published = snapshot;

    if (hub != nullptr)
        hub->publish (snapshot);

    updating = false;

    if (different)
        client.linkChanged();
}

void SessionLink::checkWireStates()
{
    if (std::any_of (sources.begin(), sources.end(), [] (const auto& s) { return s.second->shownState != s.second->reader->getState(); }))
        update();
}

void SessionLink::setFastPolling (bool fast)
{
    fastPolling = fast;

    if (hub != nullptr)
        hub->setFastPolling (fast);
}

/** Follows racks that have another id now (they were duplicated, or reloaded while the old one still existed), and plugins
    that were closed and reopened. True if the wiring was changed. */
bool SessionLink::updateReferences()
{
    const auto& custom = engine.getCustomWiring();

    if (! custom.has_value())
        return false;

    NodeMap renamed;

    for (auto ref : remoteSourcesOf (*custom))
    {
        auto now = ref;
        auto original = kNoInstance;

        if (const auto it = movedFrom.find (ref); it != movedFrom.end())
            original = it->second;

        if (original != kNoInstance && findPeer (original) != nullptr)
        {
            now.instance = std::exchange (original, kNoInstance);   // it is back (the DAW undid deleting its track)
        }
        else if (findPeer (ref.instance) == nullptr)
        {
            if (const auto other = resolve (ref.instance); other != kNoInstance && other != id)
            {
                now.instance = other;
                original = original != kNoInstance ? original : ref.instance;
            }
        }

        if (const auto* peer = findPeer (now.instance); peer != nullptr && peer->info != nullptr && ! peer->info->hasNode (now.withoutInstance()))
            for (auto& [from, to] : peer->info->renamed)
                if (from == now.withoutInstance() && peer->info->hasNode (to))
                {
                    now = NodeRef::remote (now.instance, to);
                    break;
                }

        if (now == ref)
            continue;

        renamed[ref] = now;
        movedFrom.erase (ref);

        if (original != kNoInstance)
            movedFrom[now] = original;
    }

    if (renamed.empty())
        return false;

    client.renameRemoteNodes (renamed);
    return true;
}

void SessionLink::updateSources (const RackInfo& own)
{
    std::map<NodeRef, std::shared_ptr<Source>> next;
    std::map<NodeRef, std::shared_ptr<engine::RemoteSource>> forEngine;

    for (auto ref : remoteSourcesOf (own.wiring))
    {
        if (ref.instance == id || victims.count ({ id, ref }) > 0)
            continue;       // silent, without latency

        std::shared_ptr<Source> source;

        if (const auto it = sources.find (ref); it != sources.end())
        {
            source = it->second;
        }
        else
        {
            source = std::make_shared<Source>();
            source->hostBlockSize = maxBlockSize;
            source->reader = hub->openTap (ref.instance, engine::toString (ref.withoutInstance()));
            source->reader->onLatencyChanged = [this]
            {
                engine.remoteLatencyChanged();
                changed();
            };

            if (const auto rate = sampleRate.load(); rate > 0.0)
                source->prepare (rate, maxBlockSize->load());
        }

        auto latency = minimumLatency;

        if (const auto* peer = findPeer (ref.instance); peer != nullptr && peer->info != nullptr)
        {
            if (const auto* node = peer->info->findNode (ref.withoutInstance()))
                source->nodeLatency = node->outLatency;

            // The reader learns it from the stream too, but only once that exists: this way the latency is right at once.
            latency = juce::jmax (latency, peer->info->maxBlockSize);
        }

        source->reader->setMinimumLatency (latency);
        next[ref] = source;
        forEngine[ref] = source;
    }

    const auto old = std::exchange (sources, std::move (next));     // released when the engine has let go
    engine.setRemoteSources (std::move (forEngine));
}

void SessionLink::updateTaps (const RackInfo& own)
{
    std::map<NodeRef, std::shared_ptr<Tap>> next;
    std::map<NodeRef, std::shared_ptr<engine::TapSink>> forEngine;

    for (auto& peer : peers)
    {
        if (peer.info == nullptr)
            continue;

        for (auto ref : remoteSourcesOf (peer.info->wiring))
        {
            const auto node = ref.withoutInstance();

            if (ref.instance != id || next.count (node) > 0 || ! own.hasNode (node))
                continue;

            std::shared_ptr<Tap> tap;

            if (const auto it = taps.find (node); it != taps.end())
            {
                tap = it->second;
            }
            else
            {
                tap = std::make_shared<Tap>();
                tap->writer = hub->createTap (engine::toString (node));

                if (tap->writer == nullptr)
                    continue;       // no memory: the other side keeps waiting

                if (const auto rate = sampleRate.load(); rate > 0.0)
                    tap->prepare (rate, maxBlockSize->load());
            }

            next[node] = tap;
            forEngine[node] = tap;
        }
    }

    const auto old = std::exchange (taps, std::move (next));
    engine.setTaps (std::move (forEngine));
}

//==============================================================================
void SessionLink::send (InstanceId to, const juce::String& line, Reply reply)
{
    if (hub == nullptr)
    {
        if (reply != nullptr)
            reply (juce::Result::fail ("This rack is not linked to others (rack:link)"));

        return;
    }

    const auto key = ++lastCommand;
    openCommands[key] = std::move (reply);

    hub->send (to, line, [this, key] (juce::Result result)
    {
        if (auto command = openCommands.extract (key); ! command.empty() && command.mapped() != nullptr)
            command.mapped() (result);
    });
}

//==============================================================================
void SessionLink::prepare (double rate, int blockSize)
{
    sampleRate = rate > 0.0 ? rate : 44100.0;
    *maxBlockSize = juce::jmax (1, blockSize);

    if (juce::MessageManager::existsAndIsCurrentThread())
    {
        prepareStreams();
        changed();
        return;
    }

    // Until then the streams are silent if the blocks got larger.
    juce::MessageManager::callAsync ([this, flag = alive]
    {
        if (*flag)
        {
            prepareStreams();
            engine.remoteLatencyChanged();
            changed();
        }
    });
}

void SessionLink::prepareStreams()
{
    const auto rate = sampleRate.load();
    const auto blockSize = maxBlockSize->load();

    for (auto& [ref, source] : sources)
        source->prepare (rate, blockSize);

    for (auto& [ref, tap] : taps)
        tap->prepare (rate, blockSize);
}

} // namespace tr
