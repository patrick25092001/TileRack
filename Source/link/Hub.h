// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// One instance's view of all TileRack instances of the same DAW (docs/SPEC.md 5.5): who is
// there, what they publish, commands to them, and taps on their audio. Everything goes through named shared memory, so it
// works the same inside one DLL, between the two plugin variants and between processes.
//
// Message thread only. A timer polls; an idle tick only compares counters.

#include "LinkTypes.h"
#include "Taps.h"

#include <functional>
#include <memory>
#include <vector>

namespace tr::link
{

struct PeerInfo
{
    InstanceId id = kNoInstance, origin = kNoInstance;      // origin: the id it was saved with, if that was taken
    int number = 0;                                         // 1, 2, ...: the lowest free one when it joined, stays
    bool isSelf = false;
    std::uint32_t revision = 0;                             // of the snapshot; 0 = nothing published yet
    juce::String snapshot;
};

class Hub
{
public:
    static constexpr int kMaxSnapshotBytes = 512 * 1024;    // UTF-8
    static constexpr int kMaxCommandBytes = 64 * 1024;

    /** wanted: the id from the project state, kNoInstance = a new one. If it is live in the group already, this instance
        gets a new id and remembers the wanted one as its origin. nullptr if shared memory isn't available or the group is
        full. */
    static std::unique_ptr<Hub> join (InstanceId wanted, const juce::String& groupKeyForTests = {});
    ~Hub();

    InstanceId getId() const;
    InstanceId getOrigin() const;
    int getNumber() const;

    /** Replaces this instance's snapshot. The same text again does nothing; false (and the old one stays) if it is too
        long. */
    bool publish (const juce::String& snapshot);

    /** All instances including this one, in the order they joined. As of the last poll. */
    std::vector<PeerInfo> getPeers() const;

    /** Another instance came, went or published something new. At most once per poll. */
    std::function<void()> onPeersChanged;

    /** Runs a command from another instance. */
    std::function<juce::Result (InstanceId from, const juce::String& command)> onCommand;

    /** Sends a command. The reply comes once: from the other side, or as an error if it is gone, its queue is full or it
        doesn't answer within about two seconds; in the last case the command is withdrawn, so it won't run later. A
        command that was accepted in time may take longer. Errors that are known at once are reported before send
        returns. Nothing is reported after the hub is destroyed. */
    void send (InstanceId to, const juce::String& command, std::function<void (juce::Result)> reply = {});

    /** About 30 instead of 10 polls per second. */
    void setFastPolling (bool);

    /** What the timer does; callbacks happen in here. */
    void poll();

    //== taps ===================================================================================================
    /** Offers the output of a node ("in", "id:3", ...; up to 55 bytes) to the others; it is on offer as long as the
        writer lives. nullptr if there is no memory. A second one for the same node replaces the first. */
    std::shared_ptr<TapWriter> createTap (const juce::String& node);

    /** Listens to a node of an instance, whether or not it exists already. As long as the hub lives it connects and
        reconnects the reader when the sender (with that id) comes, goes and comes back. */
    std::shared_ptr<TapReader> openTap (InstanceId, const juce::String& node);

private:
    struct Impl;
    explicit Hub (std::shared_ptr<Impl>);
    std::shared_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Hub)
};

} // namespace tr::link
