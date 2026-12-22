// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Connects one RackSession to the other TileRack instances of the project (docs/SPEC.md 7.5):
// publishes the rack, reads the others, keeps the audio taps open that others listen to and the sources that the own wiring
// listens to, and keeps references to other racks valid. The part of the session that knows Source/link.
//
// Message thread, except prepare().

#include "LinkedRacks.h"
#include "../engine/RackEngine.h"
#include "../link/Hub.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>

namespace tr
{

class SessionLink final : private juce::Timer
{
public:
    using Reply = std::function<void (juce::Result)>;
    using NodeMap = std::map<engine::NodeRef, engine::NodeRef>;

    /** The session. */
    struct Client
    {
        virtual ~Client() = default;
        /** The rack as it is now. id, formerIds, number, isSelf and incoming are filled in by the link, and a name if it
            is empty. */
        virtual RackInfo describeRack() const = 0;
        /** The project is being restored: nothing is published, no command accepted. */
        virtual bool isLoading() const = 0;
        /** Nodes of other racks go by another name now: change them wherever they are stored. */
        virtual void renameRemoteNodes (const NodeMap&) = 0;
        virtual juce::Result runRemoteCommand (link::InstanceId from, const juce::String& line) = 0;
        /** Something about the racks (this one included) or the wires between them is different. */
        virtual void linkChanged() = 0;
    };

    SessionLink (engine::RackEngine&, Client&);
    /** Quiet: open commands are not answered any more. */
    ~SessionLink() override;

    //== on and off =============================================================================================
    void start (const juce::String& groupKeyForTests);
    void stop();
    /** rack:link and rack:link_latency. Switched off, the rack keeps its id and its wires, which are silent. */
    void configure (bool enabled, int minimumLatency);
    bool isStarted() const noexcept             { return started; }
    /** Among the others now. */
    bool isOn() const noexcept                  { return hub != nullptr; }

    //== identity ===============================================================================================
    /** kNoInstance if the link was never started and no project gave the rack one. */
    link::InstanceId getId() const noexcept     { return id; }

    /** A state with this id is being loaded. A fresh rack (nothing was loaded or done in it yet) becomes that one, if it
        isn't there already. Another one keeps its id, since others may refer to it, and also answers to the saved one. */
    void adoptId (link::InstanceId fromState, bool isFresh);

    /** The id that a reference to 'wanted' means now: itself if it is there, otherwise the only rack that used to have it.
        kNoInstance if there is none. */
    link::InstanceId resolve (link::InstanceId wanted) const;

    //== the racks ==============================================================================================
    /** Everyone who has published something, and this rack (always, up to date), by lane, then by when they came. */
    std::vector<RackInfo> getRacks() const;
    bool hasOthers() const noexcept;
    juce::String getOwnName() const;

    /** Something about this rack changed: publishes it soon. */
    void changed();
    /** Publishes and brings taps and sources up to date now. */
    void update();
    /** Looks at the state of the wires from other racks; call it now and then. */
    void checkWireStates();
    void setFastPolling (bool);

    /** Runs a dispatcher line in another rack. The reply always comes, unless this object is destroyed before. */
    void send (link::InstanceId to, const juce::String& line, Reply);

    //== audio ==================================================================================================
    /** Any thread, before the engine is prepared, never while it processes. */
    void prepare (double sampleRate, int maxBlockSize);

private:
    struct Source;
    struct Tap;

    struct Peer
    {
        link::InstanceId id = link::kNoInstance, origin = link::kNoInstance;
        bool isSelf = false;
        juce::String snapshot;
        std::shared_ptr<const RackInfo> info;       // null for this rack, and if there is no (readable) snapshot
    };

    void timerCallback() override;
    void join();
    void leave (bool answerOpenCommands);
    bool readPeers();
    const Peer* findPeer (link::InstanceId) const;
    bool hasFormerId (const Peer&, link::InstanceId) const;
    bool updateReferences();
    void updateSources (const RackInfo& own);
    void updateTaps (const RackInfo& own);
    void prepareStreams();
    CrossWireState stateOf (engine::NodeRef source) const;
    RackInfo makeOwnInfo() const;

    engine::RackEngine& engine;
    Client& client;

    bool started = false, enabled = true, fastPolling = false;
    int minimumLatency = 0;
    juce::String groupKey;                          // only in tests
    link::InstanceId id = link::kNoInstance;
    std::vector<link::InstanceId> formerIds;        // newest first; of this run, not saved

    std::unique_ptr<link::Hub> hub;
    std::vector<Peer> peers;                        // in the order they joined, this rack included
    std::map<engine::NodeRef, std::shared_ptr<Source>> sources;     // by remote node
    std::map<engine::NodeRef, std::shared_ptr<Tap>> taps;           // by own node
    std::set<LinkGraph::Victim> victims;
    std::map<engine::NodeRef, link::InstanceId> movedFrom;  // references that were changed because their rack was gone

    std::map<int, Reply> openCommands;
    int lastCommand = 0;

    juce::String published;                         // as last seen by linkChanged, too
    bool updating = false;

    // The host's, for streams that are made later.
    std::atomic<double> sampleRate { 0.0 };
    std::shared_ptr<std::atomic<int>> maxBlockSize = std::make_shared<std::atomic<int>> (0);
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SessionLink)
};

} // namespace tr
