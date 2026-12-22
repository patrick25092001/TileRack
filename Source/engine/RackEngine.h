// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The rack's audio graph (docs/SPEC.md section 5): hosted plugins keyed by WindowId, run serially, in parallel, as
// one serial chain per workspace summed together, or along the user's own wires (Wiring.h), which may also come from other
// racks (Remote.h). Latency is compensated and reported. The structure is edited on the message thread and published to the audio thread as an immutable render
// plan (lock-free read, see SPEC 5.2).

#include "HostedPlugin.h"
#include "Remote.h"
#include "Wiring.h"
#include "../wm/WmTypes.h"

#include <map>
#include <vector>

namespace tr::engine
{

class RackEngine
{
public:
    RackEngine();
    ~RackEngine();

    //== host calls (never concurrently with process) ===========================================================
    /** mainInputChannels: 0 (instrument variant), 1 or 2. sidechainChannels: 0..2. Prepares every plugin (and the
        ones added later) in the host's processing mode: nonRealtime = offline render. */
    void prepare (double sampleRate, int maxBlockSize, int mainInputChannels, int sidechainChannels,
                  bool nonRealtime = false);
    void release();
    bool isPrepared() const noexcept;
    double getSampleRate() const noexcept;
    int getMaxBlockSize() const noexcept;

    //== audio thread ===========================================================================================
    /** io has >= 2 channels (stereo out; channels beyond the main input count are silent on entry). Any block size
        (split internally to maxBlockSize). The play head is forwarded to every plugin. Never blocks or allocates. */
    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                  juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept;

    //== message thread: structure ==============================================================================
    /** Takes ownership; prepares the plugin if the engine is prepared; inserts at chainIndex (-1 = end). */
    void addPlugin (wm::WindowId id, std::unique_ptr<HostedPlugin> plugin, int chainIndex = -1);

    /** Removes from the plan; once this returns the audio thread can no longer touch it. nullptr if unknown. */
    std::unique_ptr<HostedPlugin> removePlugin (wm::WindowId id);

    HostedPlugin* getPlugin (wm::WindowId id) const;
    std::vector<wm::WindowId> getPluginIds() const;           // chain order

    std::vector<wm::WindowId> getChainOrder() const;
    /** Must contain exactly the current ids (else ignored, returns false). */
    bool setChainOrder (const std::vector<wm::WindowId>& order);
    /** Moves one plugin by delta positions (clamped). Returns true if the order changed. */
    bool moveInChain (wm::WindowId id, int delta);
    int getChainIndex (wm::WindowId id) const;                // -1 if unknown

    /** Routing::wired without a custom wiring creates it from the mode being left, so the sound stays the same. */
    void setRouting (Routing);
    Routing getRouting() const noexcept;

    /** Workspace membership for Routing::workspaces (each workspace = serial chain, workspaces summed). */
    void setPluginWorkspace (wm::WindowId id, int workspace);

    //== message thread: wiring (Routing::wired) ================================================================
    /** Stores the custom wiring without the wires that aren't possible (missing port, loop); it is heard if the
        routing is wired. Wires may name ids without a plugin: those pass audio and MIDI through. Ports of plugins that
        were never prepared aren't known yet, their wires are kept. False if something was dropped.
        addPlugin / removePlugin never change the custom wiring. */
    bool setWiring (const Wiring&);
    const std::optional<Wiring>& getCustomWiring() const;
    /** In wired mode without a custom wiring the plugins run like in serial mode. */
    void clearCustomWiring();
    /** What is heard now: the custom wiring in wired mode, else getImpliedWiring (getRouting()). */
    Wiring getEffectiveWiring() const;
    Wiring getImpliedWiring (Routing) const;
    NodeCaps getNodeCaps (NodeRef) const;
    /** The host feeds the rack's sidechain bus now (getNodeCaps (sidechain) only says that the rack has the bus). */
    bool hasHostSidechain() const noexcept;
    /** Samples by which the node's input lags the rack's input in the effective wiring, 0 if unknown. */
    int getArrivalLatency (NodeRef) const;
    /** Samples by which the node's output lags the rack's input (what a tap on it carries), 0 if unknown. out(): the
        total latency. A node of another rack: the latency of its remote source. */
    int getNodeLatency (NodeRef) const;

    //== message thread: other racks ============================================================================
    // The objects are used by the audio thread while they are set. Once a call that takes them away returns, it can't
    // reach them any more; the engine lets go of them on the message thread only.
    /** Where the nodes of other racks that the wiring names get their signal from. One without an object is silent and
        has no latency. An object that stays keeps playing without a gap. */
    void setRemoteSources (std::map<NodeRef, std::shared_ptr<RemoteSource>>);
    /** Hands the output of nodes of this rack (in, sc, id:N, out) to other racks, in every routing mode. A plugin's is
        taken behind its bypass, mix and trim. Ids that aren't rendered at the moment send nothing. */
    void setTaps (std::map<NodeRef, std::shared_ptr<TapSink>>);
    /** Reads the latencies of the remote sources again, see refreshLatencies. */
    void remoteLatencyChanged();

    /** Re-reads every plugin's latency, rebuilds the plan, updates getTotalLatency and calls onLatencyChanged if the
        total changed. Called automatically when a hosted plugin reports a change. */
    void refreshLatencies();

    //== info ===================================================================================================
    int getTotalLatency() const noexcept;                     // samples, what the host must compensate
    std::function<void (int newLatencySamples)> onLatencyChanged;   // message thread
    /** Smoothed fraction of the real-time budget used by process() (0..1, can exceed 1). */
    float getLoad() const noexcept;

    //== audio thread: access to the published plan (used by MacroBank) ==========================================
    /** Runs fn (context, *this) while the published plan is locked (the same try-lock as process), so plugins returned
        by findLivePlugin inside it stay alive. Never blocks: returns false without calling fn if the lock is busy. */
    using PlanCallback = void (*) (void* context, RackEngine&);
    bool callWithPlanLocked (PlanCallback fn, void* context) noexcept;

    /** Only valid inside callWithPlanLocked (or on the message thread): the plugin in the published plan, or null. */
    HostedPlugin* findLivePlugin (wm::WindowId) const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackEngine)
};

} // namespace tr::engine
