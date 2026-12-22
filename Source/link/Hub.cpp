// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Hub.h"

#include "Layout.h"
#include "ProcessGroup.h"
#include "SharedMemory.h"

#include <juce_events/juce_events.h>

#include <algorithm>
#include <cstring>
#include <set>

namespace tr::link
{

using namespace shm;

static_assert (Hub::kMaxSnapshotBytes == (int) shm::kMaxSnapshotBytes && Hub::kMaxCommandBytes == (int) shm::kMaxCommandBytes);

namespace
{
    constexpr int kIdleIntervalMs = 100;
    constexpr int kFastIntervalMs = 33;
    constexpr double kReplyTimeoutMs = 2000.0;
    constexpr double kBusyTimeoutMs = 60000.0;      // for a command that was accepted
    constexpr int kMinPollsBeforeTimeout = 4;       // our own message thread was blocked: that isn't the other's fault
    constexpr double kLifeCheckMs = 1000.0;
    constexpr int kJoinTimeoutMs = 2000;

    std::uint64_t newToken()
    {
        for (;;)
            if (const auto token = randomId() & ~(std::uint64_t) 3; token != 0)
                return token;
    }

    juce::String lifeName (const juce::String& group, std::uint64_t token)     { return kernelName (group, "a." + toString (token)); }
    juce::String blockName (const juce::String& group, std::uint64_t token)    { return kernelName (group, "i." + toString (token)); }

    /** An instance's block, its own or another one's. */
    struct Block
    {
        explicit Block (std::unique_ptr<SharedMemory> m)
            : memory (std::move (m)), data (static_cast<InstanceBlock*> (memory->data())) {}

        char* at (size_t offset) const noexcept     { return static_cast<char*> (memory->data()) + offset; }

        std::unique_ptr<SharedMemory> memory;
        InstanceBlock* data;
    };

    juce::String textFrom (const char* data, size_t numBytes)
    {
        return juce::String::fromUTF8 (data, (int) numBytes);
    }

    /** Text cut to a number of bytes without breaking a character. */
    size_t cutLength (const char* text, size_t limit)
    {
        auto n = std::strlen (text);

        if (n > limit)
            for (n = limit; n > 0 && ((unsigned char) text[n] & 0xc0) == 0x80;)
                --n;

        return n;
    }

    enum class Queue { commands, replies };

    size_t dataOffset (Queue queue, int index) noexcept
    {
        return queue == Queue::commands ? kCommandsOffset + (size_t) index * kMaxCommandBytes
                                        : kRepliesOffset + (size_t) index * kMaxReplyBytes;
    }
}

//==============================================================================
struct Hub::Impl : private juce::Timer,
                   public std::enable_shared_from_this<Hub::Impl>
{
    struct Peer
    {
        std::uint64_t token = 0, order = 0;
        std::shared_ptr<Block> block;
        PeerInfo info;
    };

    struct Posted
    {
        int index = -1;
        std::uint64_t state = 0;
    };

    struct Pending
    {
        std::uint64_t request = 0, token = 0;
        std::shared_ptr<Block> block;
        Posted posted;
        double sentAt = 0.0;
        int polls = 0;
        std::function<void (juce::Result)> reply;
    };

    struct Reply
    {
        std::uint64_t token = 0, request = 0;
        bool ok = false;
        juce::String text;
        double since = 0.0;
    };

    struct OpenReader
    {
        std::weak_ptr<TapReader> reader;
        InstanceId id = kNoInstance;
        juce::String node;
    };

    ~Impl() override        { leave(); }

    //== joining and leaving ====================================================================================
    bool join (InstanceId wanted)
    {
        registryMemory = SharedMemory::create (kernelName (group), sizeof (Registry));

        if (registryMemory == nullptr)
            return false;

        registry = static_cast<Registry*> (registryMemory->data());
        token = newToken();
        life = LifeToken::create (lifeName (group, token));

        auto memory = SharedMemory::create (blockName (group, token), kInstanceBytes, SharedMemory::Commit::onDemand);

        if (life == nullptr || memory == nullptr || ! memory->commit (0, kBlockBytes))
            return false;

        own = std::make_shared<Block> (std::move (memory));

        {
            const ScopedNamedLock lock (kernelName (group, "lock"), kJoinTimeoutMs);

            if (! lock.isLocked())
                return false;

            removeDeadInstances();

            std::set<InstanceId> ids;
            std::set<int> numbers;
            Slot* freeSlot = nullptr;

            for (auto& s : registry->slots)
            {
                if (s.token.load (std::memory_order_acquire) == 0)
                {
                    freeSlot = freeSlot != nullptr ? freeSlot : &s;
                    continue;
                }

                ids.insert (s.id.load (std::memory_order_relaxed));
                numbers.insert ((int) s.number.load (std::memory_order_relaxed));
            }

            if (freeSlot == nullptr)
                return false;

            id = wanted;

            if (id == kNoInstance || ids.count (id) > 0)
            {
                origin = wanted;

                do
                    id = randomId();
                while (ids.count (id) > 0);
            }

            for (number = 1; numbers.count (number) > 0;)
                ++number;

            slot = freeSlot;
            slot->id.store (id, std::memory_order_relaxed);
            slot->origin.store (origin, std::memory_order_relaxed);
            slot->order.store (registry->nextOrder.fetch_add (1) + 1, std::memory_order_relaxed);
            slot->number.store ((std::uint32_t) number, std::memory_order_relaxed);
            slot->snapshotRevision.store (0, std::memory_order_relaxed);
            slot->tapsRevision.store (0, std::memory_order_relaxed);
            slot->token.store (token, std::memory_order_release);
        }

        announce();
        refreshPeers();
        startTimer (kIdleIntervalMs);
        return true;
    }

    void leave()
    {
        stopTimer();
        closed = true;

        if (slot != nullptr)
        {
            auto expected = token;

            if (slot->token.compare_exchange_strong (expected, 0))
                announce();

            slot = nullptr;
        }

        life.reset();
    }

    void announce() noexcept        { registry->changes.fetch_add (1, std::memory_order_release); }

    /** Frees the slots of processes that ended without cleaning up. Tokens are never used twice, so no lock is needed. */
    void removeDeadInstances()
    {
        for (auto& s : registry->slots)
            if (auto t = s.token.load (std::memory_order_acquire); t != 0 && t != token && ! LifeToken::isAlive (lifeName (group, t)))
                if (s.token.compare_exchange_strong (t, 0))
                    announce();

        // Messages that a sender was just writing when it died.
        if (own != nullptr)
            for (auto* queue : { own->data->commands, own->data->replies })
                for (int i = 0; i < kQueueLength; ++i)
                    if (auto state = queue[i].state.load (std::memory_order_acquire); (state & Message::mask) == Message::writing)
                        if (! LifeToken::isAlive (lifeName (group, state & ~Message::mask)))
                            queue[i].state.compare_exchange_strong (state, 0);
    }

    //== peers and snapshots ====================================================================================
    bool publish (const juce::String& text)
    {
        const auto* bytes = text.toRawUTF8();
        const auto numBytes = std::strlen (bytes);

        if (numBytes > shm::kMaxSnapshotBytes)
            return false;

        if (revision > 0 && text == ownSnapshot)
            return true;

        const auto next = revision + 1;
        const auto index = next & 1;
        const auto offset = kBlockBytes + index * shm::kMaxSnapshotBytes;
        auto& buffer = own->data->snapshots[index];

        if (! own->memory->commit (offset, numBytes))
            return false;

        buffer.sequence.store ((std::uint64_t) next * 2 - 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        std::memcpy (own->at (offset), bytes, numBytes);
        buffer.numBytes.store ((std::uint32_t) numBytes, std::memory_order_relaxed);
        buffer.sequence.store ((std::uint64_t) next * 2, std::memory_order_release);
        own->data->snapshotRevision.store (next, std::memory_order_release);

        revision = next;
        ownSnapshot = text;
        slot->snapshotRevision.store (next, std::memory_order_release);
        announce();
        return true;
    }

    static bool readSnapshot (const Block& block, PeerInfo& info)
    {
        for (int attempt = 0; attempt < 5; ++attempt)
        {
            const auto r = block.data->snapshotRevision.load (std::memory_order_acquire);

            if (r == info.revision)
                return true;

            const auto index = r & 1;
            const auto& buffer = block.data->snapshots[index];

            if (buffer.sequence.load (std::memory_order_acquire) != (std::uint64_t) r * 2)
                continue;

            const auto numBytes = juce::jmin ((size_t) buffer.numBytes.load (std::memory_order_relaxed), shm::kMaxSnapshotBytes);
            juce::HeapBlock<char> copy (numBytes + 1);
            std::memcpy (copy, block.at (kBlockBytes + index * shm::kMaxSnapshotBytes), numBytes);
            std::atomic_thread_fence (std::memory_order_acquire);

            if (buffer.sequence.load (std::memory_order_relaxed) != (std::uint64_t) r * 2)
                continue;       // the writer has come round

            info.snapshot = textFrom (copy, numBytes);
            info.revision = r;
            return true;
        }

        return false;
    }

    /** True if something about the others is different. */
    bool refreshPeers()
    {
        seenChanges = registry->changes.load (std::memory_order_acquire);
        incomplete = false;
        auto changed = false;
        std::vector<Peer> next;

        for (auto& s : registry->slots)
        {
            const auto t = s.token.load (std::memory_order_acquire);

            if (t == 0 || t == token)
                continue;

            const auto known = std::find_if (peers.begin(), peers.end(), [t] (const Peer& p) { return p.token == t; });
            Peer peer;

            if (known != peers.end())
            {
                peer = *known;
            }
            else
            {
                peer.token = t;
                peer.order = s.order.load (std::memory_order_relaxed);
                peer.info.id = s.id.load (std::memory_order_relaxed);
                peer.info.origin = s.origin.load (std::memory_order_relaxed);
                peer.info.number = (int) s.number.load (std::memory_order_relaxed);
                std::atomic_thread_fence (std::memory_order_acquire);

                auto memory = SharedMemory::open (blockName (group, t), kInstanceBytes);

                // It left while we were looking.
                if (memory == nullptr || s.token.load (std::memory_order_relaxed) != t)
                {
                    incomplete = true;
                    continue;
                }

                peer.block = std::make_shared<Block> (std::move (memory));
                changed = true;
            }

            const auto before = peer.info.revision;
            incomplete = ! readSnapshot (*peer.block, peer.info) || incomplete;
            changed = changed || peer.info.revision != before;
            next.push_back (std::move (peer));
        }

        std::sort (next.begin(), next.end(), [] (const Peer& a, const Peer& b) { return a.order < b.order; });
        changed = changed || next.size() != peers.size();
        peers = std::move (next);
        return changed;
    }

    const Peer* findPeer (InstanceId wanted) const
    {
        const auto it = std::find_if (peers.begin(), peers.end(), [wanted] (const Peer& p) { return p.info.id == wanted; });
        return it != peers.end() ? &*it : nullptr;
    }

    std::vector<PeerInfo> getPeers() const
    {
        std::vector<PeerInfo> result;
        PeerInfo self { id, origin, number, true, revision, ownSnapshot };
        const auto ownOrder = slot->order.load (std::memory_order_relaxed);
        auto added = false;

        for (auto& p : peers)
        {
            if (! added && p.order > ownOrder)
            {
                result.push_back (self);
                added = true;
            }

            result.push_back (p.info);
        }

        if (! added)
            result.push_back (self);

        return result;
    }

    //== messages ===============================================================================================
    /** Puts a message into another instance's queue; index -1 if that is full. */
    Posted post (const Block& block, Queue queue, std::uint64_t request, bool ok, const char* text, size_t numBytes) const
    {
        auto* messages = queue == Queue::commands ? block.data->commands : block.data->replies;

        for (int i = 0; i < kQueueLength; ++i)
        {
            auto& m = messages[i];
            std::uint64_t expected = 0;

            if (m.state.load (std::memory_order_relaxed) != 0
                || ! m.state.compare_exchange_strong (expected, token | Message::writing))
                continue;

            if (! block.memory->commit (dataOffset (queue, i), numBytes))
            {
                m.state.store (0);
                return {};
            }

            m.fromId = id;
            m.fromToken = token;
            m.request = request;
            m.ok = ok ? 1u : 0u;
            m.numBytes = (std::uint32_t) numBytes;
            std::memcpy (block.at (dataOffset (queue, i)), text, numBytes);

            const auto ticket = block.data->nextTicket.fetch_add (1) + 1;
            const Posted posted { i, (ticket << 2) | Message::ready };
            m.state.store (posted.state, std::memory_order_release);
            return posted;
        }

        return {};
    }

    struct Received
    {
        std::uint64_t ticket = 0, fromToken = 0, request = 0;
        InstanceId from = kNoInstance;
        bool ok = false;
        juce::String text;
    };

    /** Takes the oldest message out of an own queue. */
    std::optional<Received> takeNext (Queue queue)
    {
        auto* messages = queue == Queue::commands ? own->data->commands : own->data->replies;

        for (;;)
        {
            auto best = -1;
            auto bestState = ~(std::uint64_t) 0;

            for (int i = 0; i < kQueueLength; ++i)
            {
                const auto state = messages[i].state.load (std::memory_order_acquire);

                if ((state & Message::mask) == Message::ready && state < bestState)
                {
                    best = i;
                    bestState = state;
                }
            }

            if (best < 0)
                return std::nullopt;

            auto& m = messages[best];

            if (! m.state.compare_exchange_strong (bestState, bestState + (Message::taken - Message::ready)))
                continue;       // withdrawn at the last moment

            Received r;
            r.ticket = bestState >> 2;
            r.fromToken = m.fromToken;
            r.from = m.fromId;
            r.request = m.request;
            r.ok = m.ok != 0;
            r.text = textFrom (own->at (dataOffset (queue, best)),
                               juce::jmin ((size_t) m.numBytes, queue == Queue::commands ? shm::kMaxCommandBytes : kMaxReplyBytes));
            m.state.store (0, std::memory_order_release);
            return r;
        }
    }

    void send (InstanceId to, const juce::String& command, std::function<void (juce::Result)> reply)
    {
        const auto fail = [&reply] (const juce::String& why)
        {
            if (reply != nullptr)
                reply (juce::Result::fail (why));
        };

        const auto* bytes = command.toRawUTF8();
        const auto numBytes = std::strlen (bytes);

        if (numBytes > shm::kMaxCommandBytes)
            return fail ("The command is too long for another rack");

        if (to == id)
        {
            const auto result = runCommand (id, command);

            if (reply != nullptr)
                reply (result);

            return;
        }

        const auto* peer = findPeer (to);

        if (peer == nullptr)
        {
            refreshPeersLater();
            peer = findPeer (to);
        }

        if (peer == nullptr)
            return fail ("That rack is not in the project any more");

        Pending p;
        p.request = ++lastRequest;
        p.token = peer->token;
        p.block = peer->block;
        p.posted = post (*peer->block, Queue::commands, p.request, true, bytes, numBytes);
        p.sentAt = juce::Time::getMillisecondCounterHiRes();
        p.reply = std::move (reply);

        if (p.posted.index < 0)
        {
            if (p.reply != nullptr)
                p.reply (juce::Result::fail ("The other rack is busy, try again"));

            return;
        }

        pending.push_back (std::move (p));
    }

    /** Somebody new may have joined since the last poll; the callback for it still comes with the next one. */
    void refreshPeersLater()
    {
        peersDirty = refreshPeers() || peersDirty;
    }

    juce::Result runCommand (InstanceId from, const juce::String& command)
    {
        const auto handler = hub != nullptr ? hub->onCommand : nullptr;     // a copy: the handler may destroy the hub
        return handler != nullptr ? handler (from, command) : juce::Result::fail ("The other rack takes no commands");
    }

    void runCommands()
    {
        if (runningCommand)         // a command opened a modal loop: one after the other
            return;

        // Not more than were there at first, so nobody can keep us busy for ever.
        for (int i = 0; i < kQueueLength && ! closed; ++i)
        {
            const auto message = takeNext (Queue::commands);

            if (! message.has_value())
                return;

            runningCommand = true;
            const auto result = runCommand (message->from, message->text);
            runningCommand = false;

            if (closed)
                return;

            replies.push_back ({ message->fromToken, message->request, result.wasOk(), result.getErrorMessage(),
                                 juce::Time::getMillisecondCounterHiRes() });
            sendReplies();
        }
    }

    void sendReplies()
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();

        replies.erase (std::remove_if (replies.begin(), replies.end(), [&] (const Reply& r)
        {
            auto peer = std::find_if (peers.begin(), peers.end(), [&] (const Peer& p) { return p.token == r.token; });

            if (peer == peers.end())
            {
                refreshPeersLater();
                peer = std::find_if (peers.begin(), peers.end(), [&] (const Peer& p) { return p.token == r.token; });
            }

            if (peer == peers.end())
                return true;

            const auto* bytes = r.text.toRawUTF8();
            return post (*peer->block, Queue::replies, r.request, r.ok, bytes, cutLength (bytes, kMaxReplyBytes)).index >= 0
                || now - r.since > kReplyTimeoutMs;
        }), replies.end());
    }

    void finish (std::uint64_t request, const juce::Result& result)
    {
        const auto it = std::find_if (pending.begin(), pending.end(), [request] (const Pending& p) { return p.request == request; });

        if (it == pending.end())
            return;

        const auto reply = std::move (it->reply);
        pending.erase (it);

        if (reply != nullptr)
            reply (result);
    }

    void takeReplies()
    {
        while (! closed)
        {
            const auto message = takeNext (Queue::replies);

            if (! message.has_value())
                return;

            finish (message->request, message->ok ? juce::Result::ok()
                                                  : juce::Result::fail (message->text.isNotEmpty() ? message->text : "Failed"));
        }
    }

    void checkPending()
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        std::vector<std::pair<std::uint64_t, juce::String>> failed;

        for (auto& p : pending)
        {
            ++p.polls;

            if (std::none_of (peers.begin(), peers.end(), [&] (const Peer& peer) { return peer.token == p.token; }))
            {
                failed.emplace_back (p.request, "That rack is not in the project any more");
                continue;
            }

            if (now - p.sentAt < kReplyTimeoutMs || p.polls < kMinPollsBeforeTimeout)
                continue;

            // Withdraw it. If that fails it was accepted, and the answer is still to come.
            auto expected = p.posted.state;

            if (p.block->data->commands[p.posted.index].state.compare_exchange_strong (expected, 0))
                failed.emplace_back (p.request, "The other rack doesn't answer");
            else if (now - p.sentAt > kBusyTimeoutMs)
                failed.emplace_back (p.request, "The other rack doesn't answer");
        }

        for (auto& [request, why] : failed)
        {
            if (closed)
                return;

            finish (request, juce::Result::fail (why));
        }
    }

    //== taps ===================================================================================================
    static std::uint64_t findTap (const Block& block, const juce::String& node)
    {
        const auto* key = node.toRawUTF8();

        for (auto& tap : block.data->taps)
        {
            const auto t = tap.token.load (std::memory_order_acquire);

            if (t == 0)
                continue;

            char name[kMaxTapKeyBytes];
            std::memcpy (name, tap.key, sizeof (name));
            name[kMaxTapKeyBytes - 1] = 0;
            std::atomic_thread_fence (std::memory_order_acquire);

            if (std::strcmp (name, key) == 0 && tap.token.load (std::memory_order_relaxed) == t)
                return t;
        }

        return 0;
    }

    std::shared_ptr<TapWriter> createTap (const juce::String& node)
    {
        const auto* key = node.toRawUTF8();
        const auto length = std::strlen (key);

        if (length == 0 || length >= (size_t) kMaxTapKeyBytes)
            return nullptr;

        shm::Tap* entry = nullptr;

        for (auto& tap : own->data->taps)
        {
            const auto t = tap.token.load (std::memory_order_relaxed);

            if (t != 0 && std::strcmp (tap.key, key) == 0)
            {
                entry = &tap;
                break;
            }

            if (t == 0 && entry == nullptr)
                entry = &tap;
        }

        auto writer = entry != nullptr ? TapWriter::create (group) : nullptr;

        if (writer == nullptr)
            return nullptr;

        const auto t = writer->getToken();
        entry->token.store (0, std::memory_order_release);
        std::atomic_thread_fence (std::memory_order_release);
        std::memcpy (entry->key, key, length + 1);
        entry->token.store (t, std::memory_order_release);
        slot->tapsRevision.fetch_add (1);
        announce();

        // The writer may outlive the hub: it holds on to the block, and tells the others only while we are here.
        writer->onDestroyed = [block = own, entry, t, weak = weak_from_this()]
        {
            auto expected = t;
            const auto removed = entry->token.compare_exchange_strong (expected, 0);

            if (const auto self = weak.lock(); removed && self != nullptr && ! self->closed)
            {
                self->slot->tapsRevision.fetch_add (1);
                self->announce();
            }
        };

        return writer;
    }

    std::shared_ptr<TapReader> openTap (InstanceId from, const juce::String& node)
    {
        auto reader = std::make_shared<TapReader> (group);
        readers.push_back ({ reader, from, node });
        pollReader (*reader, from, node);
        return reader;
    }

    void pollReader (TapReader& reader, InstanceId from, const juce::String& node)
    {
        const auto* peer = findPeer (from);
        reader.poll (peer != nullptr ? findTap (*peer->block, node) : from == id ? findTap (*own, node) : 0);
    }

    void pollReaders()
    {
        // By index, and strong references first: a callback may open or drop readers.
        for (size_t i = 0; i < readers.size() && ! closed; ++i)
        {
            const auto entry = readers[i];

            if (const auto reader = entry.reader.lock())
                pollReader (*reader, entry.id, entry.node);
        }

        readers.erase (std::remove_if (readers.begin(), readers.end(), [] (const OpenReader& r) { return r.reader.expired(); }),
                       readers.end());
    }

    //== polling ================================================================================================
    void timerCallback() override       { poll(); }

    void poll()
    {
        const auto self = shared_from_this();       // any callback may destroy the hub
        const auto now = juce::Time::getMillisecondCounterHiRes();

        if (now - lastLifeCheck > kLifeCheckMs)
        {
            lastLifeCheck = now;
            removeDeadInstances();
        }

        if (incomplete || registry->changes.load (std::memory_order_acquire) != seenChanges)
            refreshPeersLater();

        pollReaders();

        if (! closed && own->data->nextTicket.load (std::memory_order_acquire) != seenTickets)
        {
            // Commands left over by the limit or a modal loop keep the counter "new".
            const auto tickets = own->data->nextTicket.load (std::memory_order_acquire);
            takeReplies();
            runCommands();

            if (! runningCommand && ! hasWaitingMessages())
                seenTickets = tickets;
        }

        if (! closed && ! replies.empty())
            sendReplies();

        if (! closed && ! pending.empty())
            checkPending();

        if (! closed && std::exchange (peersDirty, false))
            if (const auto callback = hub->onPeersChanged)
                callback();
    }

    bool hasWaitingMessages() const noexcept
    {
        for (const auto* queue : { own->data->commands, own->data->replies })
            for (int i = 0; i < kQueueLength; ++i)
                if (queue[i].state.load (std::memory_order_acquire) != 0)
                    return true;

        return false;
    }

    void setFastPolling (bool fast)
    {
        if (const auto interval = fast ? kFastIntervalMs : kIdleIntervalMs; interval != getTimerInterval())
            startTimer (interval);
    }

    //==========================================================================================================
    Hub* hub = nullptr;
    juce::String group;
    bool closed = false;

    std::unique_ptr<SharedMemory> registryMemory;
    Registry* registry = nullptr;
    std::unique_ptr<LifeToken> life;
    std::shared_ptr<Block> own;
    Slot* slot = nullptr;

    std::uint64_t token = 0;
    InstanceId id = kNoInstance, origin = kNoInstance;
    int number = 0;

    std::uint32_t revision = 0;
    juce::String ownSnapshot;

    std::vector<Peer> peers;                    // the others, in the order they joined
    std::uint32_t seenChanges = 0;
    bool incomplete = false, peersDirty = false;
    double lastLifeCheck = 0.0;

    std::uint64_t seenTickets = 0, lastRequest = 0;
    bool runningCommand = false;
    std::vector<Pending> pending;
    std::vector<Reply> replies;
    std::vector<OpenReader> readers;
};

//==============================================================================
std::unique_ptr<Hub> Hub::join (InstanceId wanted, const juce::String& groupKeyForTests)
{
    JUCE_ASSERT_MESSAGE_THREAD

    auto impl = std::make_shared<Impl>();
    impl->group = groupKeyForTests.isNotEmpty() ? groupKeyForTests : getGroupKey();

    if (impl->group.isEmpty() || ! impl->join (wanted))
        return nullptr;

    return std::unique_ptr<Hub> (new Hub (std::move (impl)));
}

Hub::Hub (std::shared_ptr<Impl> i) : impl (std::move (i))
{
    impl->hub = this;
}

Hub::~Hub()
{
    JUCE_ASSERT_MESSAGE_THREAD
    impl->leave();
    impl->hub = nullptr;
}

InstanceId Hub::getId() const                           { return impl->id; }
InstanceId Hub::getOrigin() const                       { return impl->origin; }
int Hub::getNumber() const                              { return impl->number; }
bool Hub::publish (const juce::String& snapshot)        { return impl->publish (snapshot); }
std::vector<PeerInfo> Hub::getPeers() const             { return impl->getPeers(); }
void Hub::setFastPolling (bool fast)                    { impl->setFastPolling (fast); }
void Hub::poll()                                        { impl->poll(); }

void Hub::send (InstanceId to, const juce::String& command, std::function<void (juce::Result)> reply)
{
    impl->send (to, command, std::move (reply));
}

std::shared_ptr<TapWriter> Hub::createTap (const juce::String& node)                    { return impl->createTap (node); }
std::shared_ptr<TapReader> Hub::openTap (InstanceId from, const juce::String& node)     { return impl->openTap (from, node); }

} // namespace tr::link
