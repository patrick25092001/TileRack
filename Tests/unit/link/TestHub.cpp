// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Registry, snapshots, mailbox and tap directory (Source/link/Hub.h).

#include "LinkTestUtils.h"
#include "link/Hub.h"

#include <juce_events/juce_events.h>

#include <atomic>
#include <thread>

using namespace tr::link;
using namespace tr::link::test;

namespace
{
    std::vector<InstanceId> idsOf (const Hub& hub)
    {
        std::vector<InstanceId> ids;

        for (auto& p : hub.getPeers())
            ids.push_back (p.id);

        return ids;
    }

    const PeerInfo* find (const std::vector<PeerInfo>& peers, InstanceId id)
    {
        for (auto& p : peers)
            if (p.id == id)
                return &p;

        return nullptr;
    }

    juce::String snapshotOf (const Hub& hub, InstanceId id)
    {
        const auto peers = hub.getPeers();
        const auto* p = find (peers, id);
        return p != nullptr ? p->snapshot : "<gone>";
    }

    /** Polls all hubs until the condition holds. */
    template <typename Condition>
    bool pollUntil (std::initializer_list<Hub*> hubs, int timeoutMs, Condition&& condition)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;

        while (! condition())
        {
            if (juce::Time::getMillisecondCounterHiRes() > end)
                return false;

            for (auto* hub : hubs)
                hub->poll();

            juce::Thread::sleep (2);
        }

        return true;
    }

    /** This test runner again, as another process with one instance (see --link-peer below). */
    struct OtherProcess
    {
        OtherProcess (const juce::String& group, InstanceId id)
        {
            process.start (juce::StringArray { juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName(),
                                               "--link-peer", group, toString (id) },
                           0);
        }

        ~OtherProcess()     { process.kill(); }

        juce::ChildProcess process;
    };
}

/** Joins, publishes, sends a sine on "id:1", answers commands: "echo X" fails with X, "quit" ends without cleaning up. */
TEST_COMMAND ("--link-peer", "<group> <id>  one instance of a link group (used by the link tests)")
{
    auto hub = args.size() == 2 ? Hub::join (*parseInstanceId (args[1]), args[0]) : nullptr;

    if (hub == nullptr)
        return 1;

    auto tap = hub->createTap ("id:1");
    tap->prepare (kSampleRate, 256);
    hub->publish ("from the other process");
    std::atomic<bool> quit { false };

    hub->onCommand = [&] (InstanceId, const juce::String& command)
    {
        quit = command == "quit";
        return command.startsWith ("echo ") ? juce::Result::fail (command.substring (5)) : juce::Result::ok();
    };

    SimSender sender;
    Transport transport;
    transport.change (0, 0, true);
    sender.transport = &transport;
    sender.writer = tap;
    const auto end = juce::Time::getMillisecondCounterHiRes() + 30000.0;

    while (! quit && juce::Time::getMillisecondCounterHiRes() < end)
    {
        sender.process (256);
        hub->poll();
        juce::Thread::sleep (1);
    }

    std::_Exit (0);
}

//==============================================================================
TEST_CASE ("link/hub/join, leave, numbers, order")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (0xaaaa, group);
    REQUIRE (a != nullptr);
    CHECK_EQ (a->getId(), (InstanceId) 0xaaaa);
    CHECK_EQ (a->getOrigin(), kNoInstance);
    CHECK_EQ (a->getNumber(), 1);
    CHECK_EQ ((int) a->getPeers().size(), 1);
    CHECK (a->getPeers()[0].isSelf);

    auto changes = 0;
    a->onPeersChanged = [&] { ++changes; };

    auto b = Hub::join (0xbbbb, group);
    auto c = Hub::join (0, group);
    REQUIRE (b != nullptr && c != nullptr);
    CHECK_NE (c->getId(), kNoInstance);
    CHECK_EQ (b->getNumber(), 2);
    CHECK_EQ (c->getNumber(), 3);

    a->poll();
    CHECK_EQ (changes, 1);                          // coalesced
    const std::vector<InstanceId> all { 0xaaaa, 0xbbbb, c->getId() };
    CHECK (idsOf (*a) == all);
    CHECK (idsOf (*c) == all);                      // knows the others at once
    CHECK (c->getPeers()[2].isSelf);
    a->poll();
    CHECK_EQ (changes, 1);

    b.reset();
    a->poll();
    CHECK_EQ (changes, 2);
    CHECK_EQ ((int) a->getPeers().size(), 2);

    // The number is free again, the order isn't changed by that.
    auto d = Hub::join (0xdddd, group);
    CHECK_EQ (d->getNumber(), 2);
    a->poll();
    CHECK (idsOf (*a) == (std::vector<InstanceId> { 0xaaaa, c->getId(), 0xdddd }));

    // Another group knows nothing of this.
    auto other = Hub::join (0xaaaa, uniqueGroup());
    CHECK_EQ (other->getId(), (InstanceId) 0xaaaa);
    CHECK_EQ ((int) other->getPeers().size(), 1);
}

TEST_CASE ("link/hub/id conflict and origin, reload overlap")
{
    const auto group = uniqueGroup();
    auto original = Hub::join (0x1234, group);
    auto duplicate = Hub::join (0x1234, group);
    REQUIRE (original != nullptr && duplicate != nullptr);
    CHECK_NE (duplicate->getId(), (InstanceId) 0x1234);
    CHECK_EQ (duplicate->getOrigin(), (InstanceId) 0x1234);

    original->poll();
    const auto peers = original->getPeers();
    const auto* seen = find (peers, duplicate->getId());
    REQUIRE (seen != nullptr);
    CHECK_EQ (seen->origin, (InstanceId) 0x1234);

    // The project is loaded again while the old one is still closing: the new instances point to the old ids by origin,
    // and once everything old is gone the id can be had again.
    original.reset();
    auto again = Hub::join (0x1234, group);
    CHECK_EQ (again->getId(), (InstanceId) 0x1234);
    CHECK_EQ (again->getOrigin(), kNoInstance);
}

TEST_CASE ("link/hub/128 instances")
{
    const auto group = uniqueGroup();
    std::vector<std::unique_ptr<Hub>> hubs;

    for (int i = 0; i < 128; ++i)
    {
        hubs.push_back (Hub::join ((InstanceId) (1000 + i), group));
        REQUIRE (hubs.back() != nullptr);
        hubs.back()->publish ("rack " + juce::String (i));
    }

    CHECK (Hub::join (0, group) == nullptr);        // full
    hubs[0]->poll();
    const auto peers = hubs[0]->getPeers();
    REQUIRE (peers.size() == 128);
    auto wrong = 0;

    for (int i = 0; i < 128; ++i)
        wrong += peers[(size_t) i].snapshot != "rack " + juce::String (i) || peers[(size_t) i].number != i + 1 ? 1 : 0;

    CHECK_EQ (wrong, 0);
    hubs[64].reset();
    CHECK (Hub::join (0, group) != nullptr);
}

TEST_CASE ("link/hub/snapshots")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    auto changes = 0;
    b->onPeersChanged = [&] { ++changes; };

    CHECK (a->publish (juce::CharPointer_UTF8 ("Dr\xc3\xbcms \xe2\x80\x94 <xml/>")));
    b->poll();
    CHECK_EQ (snapshotOf (*b, 1), juce::String (juce::CharPointer_UTF8 ("Dr\xc3\xbcms \xe2\x80\x94 <xml/>")));
    CHECK_EQ (changes, 1);

    const auto revision = b->getPeers()[0].revision;
    a->publish (a->getPeers()[0].snapshot);         // nothing new
    b->poll();
    CHECK_EQ (changes, 1);
    CHECK_EQ (b->getPeers()[0].revision, revision);

    const auto largest = juce::String::repeatedString ("x", Hub::kMaxSnapshotBytes);
    CHECK (a->publish (largest));
    CHECK (! a->publish (largest + "x"));
    b->poll();
    CHECK (snapshotOf (*b, 1) == largest);
    CHECK (a->publish ({}));
    b->poll();
    CHECK (snapshotOf (*b, 1).isEmpty());
    CHECK_EQ (changes, 3);
    CHECK_EQ (snapshotOf (*a, 1), juce::String());
}

TEST_CASE ("link/hub/no torn snapshots under stress")
{
    // The writer never pauses; whatever a reader gets must be one complete snapshot, and never an older one.
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    std::atomic<bool> stop { false };

    std::thread writer ([&]
    {
        for (int i = 1; ! stop; ++i)
            a->publish (juce::String::repeatedString (juce::String (i % 10), 20000 + (i * 7919) % 200000) + ":" + juce::String (i));
    });

    auto torn = 0, read = 0, last = 0;
    const auto end = juce::Time::getMillisecondCounterHiRes() + 1500.0;

    while (juce::Time::getMillisecondCounterHiRes() < end)
    {
        b->poll();
        const auto text = snapshotOf (*b, 1);

        if (text.isEmpty())
            continue;

        const auto n = text.fromFirstOccurrenceOf (":", false, false).getIntValue();
        const auto body = text.upToFirstOccurrenceOf (":", false, false);
        const auto digit = juce::String (n % 10);

        if (n < last || body.length() != 20000 + (n * 7919) % 200000 || ! body.containsOnly (digit))
            ++torn;

        read += n != last ? 1 : 0;
        last = n;
    }

    stop = true;
    writer.join();
    CHECK_EQ (torn, 0);
    CHECK_GT (read, 10);
    TEST_INFO ("snapshots read: " + juce::String (read) + " of " + juce::String (last));
}

TEST_CASE ("link/hub/commands and replies")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    juce::StringArray received;

    b->onCommand = [&] (InstanceId from, const juce::String& command)
    {
        received.add (juce::String ((juce::int64) from) + ":" + command);
        return command == "bad" ? juce::Result::fail ("not like that") : juce::Result::ok();
    };

    juce::StringArray replies;
    const auto note = [&] (juce::Result r) { replies.add (r.wasOk() ? "ok" : r.getErrorMessage()); };

    a->send (2, "wire in id:3", note);
    a->send (2, "bad", note);
    a->send (2, "no reply wanted");
    CHECK (replies.isEmpty());
    b->poll();
    CHECK_EQ (received.joinIntoString ("|"), juce::String ("1:wire in id:3|1:bad|1:no reply wanted"));
    a->poll();
    CHECK_EQ (replies.joinIntoString ("|"), juce::String ("ok|not like that"));

    // Large ones, non-ASCII.
    replies.clear();
    received.clear();
    const auto large = juce::String::repeatedString (juce::CharPointer_UTF8 ("\xc3\xa4"), Hub::kMaxCommandBytes / 2);
    a->send (2, large, note);
    a->send (2, large + "x", note);
    CHECK_EQ (replies.size(), 1);                   // too long, known at once
    b->poll();
    CHECK (received.size() == 1 && received[0] == "1:" + large);

    // Nobody there; oneself; no handler.
    replies.clear();
    a->send (99, "x", note);
    CHECK_EQ (replies.size(), 1);
    CHECK (replies[0].isNotEmpty() && replies[0] != "ok");
    a->send (1, "x", note);
    CHECK_EQ (replies.size(), 2);
    b->send (2, "myself", note);
    CHECK_EQ (replies[2], juce::String ("ok"));
}

TEST_CASE ("link/hub/full queue")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    auto received = 0, ok = 0, failed = 0;
    auto inOrder = true;
    b->onCommand = [&] (InstanceId, const juce::String& c) { inOrder = inOrder && c.getIntValue() == received; ++received; return juce::Result::ok(); };

    for (int i = 0; i < 100; ++i)
        a->send (2, juce::String (i), [&] (juce::Result r) { ++(r.wasOk() ? ok : failed); });

    CHECK_EQ (failed, 100 - 64);                    // at once
    CHECK (pollUntil ({ a.get(), b.get() }, 3000, [&] { return ok == 64; }));
    CHECK_EQ (received, 64);
    CHECK (inOrder);

    // Everything is free again, many times over.
    for (int i = 0; i < 1000; ++i)
    {
        received = i;
        a->send (2, juce::String (i), [&] (juce::Result r) { ++(r.wasOk() ? ok : failed); });
        b->poll();
        a->poll();
    }

    CHECK_EQ (ok, 1064);
    CHECK (inOrder);
}

TEST_CASE ("link/hub/timeout")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    auto executed = 0;
    b->onCommand = [&] (InstanceId, const juce::String&) { ++executed; return juce::Result::ok(); };
    juce::StringArray replies;
    const auto start = juce::Time::getMillisecondCounterHiRes();
    a->send (2, "x", [&] (juce::Result r) { replies.add (r.wasOk() ? "ok" : r.getErrorMessage()); });

    // The other message thread is frozen: it stays in the list, and the command fails after about two seconds.
    CHECK (pollUntil ({ a.get() }, 5000, [&] { return ! replies.isEmpty(); }));
    const auto waited = juce::Time::getMillisecondCounterHiRes() - start;
    CHECK_GE (waited, 1900.0);
    CHECK_LE (waited, 2700.0);
    CHECK_NE (replies[0], juce::String ("ok"));
    CHECK_EQ ((int) a->getPeers().size(), 2);

    b->poll();
    CHECK_EQ (executed, 0);                         // withdrawn: what was reported as failed doesn't happen later
    a->poll();
    CHECK_EQ (replies.size(), 1);

    // Gone while the command waits: reported at the next poll.
    a->send (2, "y", [&] (juce::Result r) { replies.add (r.wasOk() ? "ok" : r.getErrorMessage()); });
    b.reset();
    a->poll();
    CHECK_EQ (replies.size(), 2);
}

TEST_CASE ("link/hub/callbacks may destroy, send and nest")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    auto inside = false, nested = false;
    auto count = 0;

    b->onCommand = [&] (InstanceId, const juce::String&)
    {
        nested = nested || inside;
        inside = true;
        ++count;
        b->poll();                                  // a modal loop
        inside = false;
        return juce::Result::ok();
    };

    auto ok = 0;

    for (int i = 0; i < 3; ++i)
        a->send (2, "x", [&] (juce::Result r) { ok += r.wasOk() ? 1 : 0; if (ok == 1) a->send (2, "from a reply"); });

    CHECK (pollUntil ({ b.get(), a.get() }, 2000, [&] { return ok == 3 && count == 4; }));
    CHECK (! nested);

    b->onCommand = [&] (InstanceId, const juce::String&) { b.reset(); return juce::Result::ok(); };
    a->send (2, "die");
    auto* raw = b.get();
    raw->poll();
    CHECK (b == nullptr);
    a->onPeersChanged = [&] { a.reset(); };
    raw = a.get();
    raw->poll();
    CHECK (a == nullptr);
}

TEST_CASE ("link/hub/polls by itself")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);
    auto done = false;
    b->onCommand = [] (InstanceId, const juce::String&) { return juce::Result::ok(); };
    a->setFastPolling (true);
    a->setFastPolling (false);
    b->setFastPolling (true);
    a->send (2, "x", [&] (juce::Result) { done = true; });

    for (int i = 0; i < 100 && ! done; ++i)
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);

    CHECK (done);
}

TEST_CASE ("link/hub/taps connect and reconnect by themselves")
{
    const auto group = uniqueGroup();
    auto a = Hub::join (1, group), b = Hub::join (2, group);

    Studio s;                                       // uses the hub's taps instead of its own
    s.sender.writer.reset();
    s.transport.change (0, 0, true);
    auto shared = b->openTap (1, "id:7");           // nobody offers it yet
    shared->prepare (kSampleRate, 512);
    s.receiver.reader.reset();
    juce::AudioBuffer<float> audio (2, 512);
    juce::MidiBuffer midi;

    const auto run = [&] (int blocks)
    {
        auto wrong = 0;

        for (int i = 0; i < blocks; ++i)
        {
            s.sender.process (512);
            const auto time = s.receiver.time;
            shared->read (audio, midi, 512, s.receiver.blockTime());
            s.receiver.advance (512);

            for (int k = 0; k < 512; ++k)
                wrong += audio.getSample (0, k) != smoothSignal (time + k - shared->getLatency(), 0) ? 1 : 0;
        }

        return wrong;
    };

    run (3);
    CHECK (shared->getState() == TapState::waiting);

    s.sender.writer = a->createTap ("id:7");
    REQUIRE (s.sender.writer != nullptr);
    auto other = a->createTap ("in");
    s.sender.writer->prepare (kSampleRate, 512);
    b->poll();
    run (6);
    CHECK_EQ (run (20), 0);
    CHECK (shared->getState() == TapState::active);

    // The whole sending instance is reloaded with the same id.
    s.sender.writer.reset();
    a.reset();
    b->poll();
    run (10);
    CHECK (shared->getState() == TapState::waiting);
    a = Hub::join (1, group);
    s.sender.writer = a->createTap ("id:7");
    s.sender.writer->prepare (kSampleRate, 512);
    s.sender.counter = 0;
    b->poll();
    run (6);
    CHECK_EQ (run (20), 0);

    // Writers and readers may outlive their hubs; names must fit.
    CHECK (a->createTap ({}) == nullptr);
    CHECK (a->createTap (juce::String::repeatedString ("x", 56)) == nullptr);
    a.reset();
    b.reset();
    CHECK_EQ (run (5), 0);
    other.reset();
    s.sender.writer.reset();
}

TEST_CASE ("link/hub/another process, killed without cleaning up")
{
    const auto group = uniqueGroup();
    auto hub = Hub::join (1, group);
    auto reader = hub->openTap (0x77, "id:1");
    reader->prepare (kSampleRate, 256);

    OtherProcess other (group, 0x77);
    REQUIRE (pollUntil ({ hub.get() }, 15000, [&] { return snapshotOf (*hub, 0x77) == "from the other process"; }));

    juce::String reply;
    hub->send (0x77, juce::CharPointer_UTF8 ("echo gr\xc3\xbc\xc3\x9f""e"), [&] (juce::Result r) { reply = r.getErrorMessage(); });
    CHECK (pollUntil ({ hub.get() }, 5000, [&] { return reply.isNotEmpty(); }));
    CHECK_EQ (reply, juce::String (juce::CharPointer_UTF8 ("gr\xc3\xbc\xc3\x9f""e")));

    // Its audio arrives here: follow it for a while.
    juce::AudioBuffer<float> audio (2, 256);
    juce::MidiBuffer midi;
    BlockTime time;
    auto blocksWithSound = 0;
    const auto listen = [&]
    {
        reader->read (audio, midi, 256, time);
        time = time.advancedBy (256);
        blocksWithSound += audio.getMagnitude (0, 256) > 0.0f ? 1 : 0;
        return blocksWithSound > 20;
    };

    CHECK (pollUntil ({ hub.get() }, 10000, listen));

    // Killed: the slot is free within about a second, the reader goes quiet, commands fail.
    REQUIRE (other.process.kill());
    CHECK (pollUntil ({ hub.get() }, 5000, [&] { listen(); return hub->getPeers().size() == 1; }));

    for (int i = 0; i < 100; ++i)
        listen();

    CHECK_EQ (audio.getMagnitude (0, 256), 0.0f);
    CHECK (reader->getState() == TapState::waiting);

    auto failed = false;
    hub->send (0x77, "x", [&] (juce::Result r) { failed = r.failed(); });
    CHECK (failed);

    // A new process gets the id back even if nobody has cleaned up yet, and one that quits itself is noticed as well.
    OtherProcess again (group, 0x77);
    REQUIRE (pollUntil ({ hub.get() }, 15000, [&] { return snapshotOf (*hub, 0x77) == "from the other process"; }));
    blocksWithSound = 0;
    CHECK (pollUntil ({ hub.get() }, 10000, listen));
    hub->send (0x77, "quit");
    CHECK (pollUntil ({ hub.get() }, 5000, [&] { return hub->getPeers().size() == 1; }));
}
