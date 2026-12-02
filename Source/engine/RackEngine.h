// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The rack's audio graph (docs/SPEC.md section 5): hosted plugins keyed by WindowId, run serially, in parallel, or as
// one serial chain per workspace summed together. Latency is compensated and reported. The structure is edited on
// the message thread and published to the audio thread as an immutable render plan (lock-free read, see SPEC 5.2).

#include "HostedPlugin.h"
#include "../wm/WmTypes.h"

#include <vector>

namespace tr::engine
{

enum class Routing { serial, parallel, workspaces };

inline const char* toString (Routing r)
{
    switch (r)
    {
        case Routing::serial:     return "serial";
        case Routing::parallel:   return "parallel";
        case Routing::workspaces: return "workspaces";
    }
    return "serial";
}

inline std::optional<Routing> parseRouting (const juce::String& s)
{
    const auto t = s.trim().toLowerCase();
    if (t == "serial")     return Routing::serial;
    if (t == "parallel")   return Routing::parallel;
    if (t == "workspaces") return Routing::workspaces;
    return std::nullopt;
}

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

    void setRouting (Routing);
    Routing getRouting() const noexcept;

    /** Workspace membership for Routing::workspaces (each workspace = serial chain, workspaces summed). */
    void setPluginWorkspace (wm::WindowId id, int workspace);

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
