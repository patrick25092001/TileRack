// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The hub of one TileRack instance (docs/SPEC.md section 7). Owned by the processor, so it outlives editors: the
// window manager model, the audio engine, the shared config and plugin catalog, plugin loading/closing, dispatchers,
// project state and notifications. Message thread unless stated otherwise.

#include "../wm/WindowManager.h"
#include "../engine/RackEngine.h"
#include "../engine/MacroBank.h"
#include "../cfg/ConfigManager.h"
#include "../catalog/PluginCatalog.h"
#include "LinkedRacks.h"

namespace tr
{

struct Notification
{
    enum class Kind { info, success, warning, error };
    Kind kind = Kind::info;
    juce::String text;
    int durationMs = 4000;              // <= 0: stays until dismissed
};

/** Last known transport state (written on the audio thread, read by the bar). */
struct TransportInfo
{
    bool valid = false;
    bool playing = false;
    double bpm = 0.0;
    double ppqPosition = 0.0;
    int timeSigNumerator = 4, timeSigDenominator = 4;
};

class RackSession : private cfg::ConfigManager::Listener
{
public:
    /** Creates plugin instances (tests inject fakes; the default uses the PluginCatalog). */
    struct InstanceFactory
    {
        virtual ~InstanceFactory() = default;
        virtual std::unique_ptr<juce::AudioPluginInstance> create (const juce::PluginDescription&, double sampleRate,
                                                                   int blockSize, juce::String& error) = 0;
    };

    explicit RackSession (bool isInstrumentVariant, InstanceFactory* factoryForTests = nullptr);
    ~RackSession() override;

    wm::WindowManager& getWindowManager() noexcept;
    engine::RackEngine& getEngine() noexcept;
    catalog::PluginCatalog& getCatalog() noexcept;
    const cfg::Config& getConfig() const noexcept;
    cfg::ConfigManager& getConfigManager() noexcept;
    bool isInstrumentVariant() const noexcept;

    /** The processor's macro bank (parameters must live in the processor). May be null in tests. */
    void setMacroBank (engine::MacroBank*);
    engine::MacroBank* getMacroBank() const noexcept;

    //== plugins / windows ======================================================================================
    struct LoadOptions
    {
        std::optional<wm::WorkspaceId> workspace;   // default: active (special if visible)
        std::optional<bool> floating;
        int chainIndex = -1;                        // -1 = after the focused plugin (rack:insert_after_focused) or end
        std::optional<wm::Point> cursor;            // desktop coords, for dwindle's split side
        bool focus = true;
        wm::Point preferredSize;                    // natural frame size if the UI already knows it
        bool resizable = true;
    };

    /** Instantiates the plugin, adds it to the engine and opens a window for it (listeners: windowAdded). Posts a
        notification on failure. Returns the error (Result::ok on success). */
    juce::Result loadPlugin (const juce::PluginDescription&, const LoadOptions& = {}, wm::WindowId* newId = nullptr);

    /** Closes a window: listeners get windowAboutToClose (delete the hosted editor!), then the plugin leaves the
        engine and is destroyed, macros mapped to it are unmapped, the window leaves the window manager. The last 10
        closed plugins are remembered with their state (this session only): the "reopenclosed" dispatcher brings the
        most recent one back (state, bypass/mix/gain, chain position, workspace, floating bounds, wires). If there is
        a custom wiring, what fed the plugin is connected to what it fed. */
    void closeWindow (wm::WindowId);
    /** Also forgets the custom wiring. */
    void closeAllWindows();

    engine::HostedPlugin* getPlugin (wm::WindowId) const;
    /** A window whose plugin could not be restored from the project (state kept so saving doesn't lose it). */
    bool isMissing (wm::WindowId) const;
    juce::String getMissingDescription (wm::WindowId) const;   // "FabFilter Pro-Q 4 (not installed)"
    juce::String getWindowTitle (wm::WindowId) const;

    //== wiring (docs/SPEC.md 5.2, engine/Wiring.h) ==============================================================
    // The custom wiring belongs to the engine (Routing::wired plays it), the session keeps it complete: with a custom
    // wiring, in whatever routing mode, loaded plugins are spliced in (rack:auto_wire) and closed ones healed over.

    /** What is heard now: the custom wiring in wired mode, else what the routing mode amounts to. */
    engine::Wiring getWiring() const;

    /** Calls fn with a copy of getWiring(); what fn makes of it becomes the custom wiring and the routing switches to
        wired (listeners: one chainChanged). If fn returns false nothing changes. Returns what fn returned, or false (with
        an error notification) if the result would close a feedback loop through other racks. */
    bool editWiring (const std::function<bool (engine::Wiring&)>& fn);

    /** For undo in the wiring editor. Wires of plugins that were closed since are left out when restoring. */
    struct WiringSnapshot
    {
        engine::Routing routing = engine::Routing::serial;
        std::optional<engine::Wiring> custom;
    };

    WiringSnapshot getWiringSnapshot() const;
    void restoreWiringSnapshot (const WiringSnapshot&);

    /** Where the wiring editor shows a node, in its canvas units; saved with the project, no chainChanged for it.
        nullopt = the editor finds a place. */
    std::optional<juce::Point<float>> getNodePosition (engine::NodeRef) const;
    void setNodePosition (engine::NodeRef, std::optional<juce::Point<float>>);
    void clearNodePositions();

    //== linked racks (docs/SPEC.md 7.5) ========================================================================
    // All TileRack instances of the project know each other. Wires from another rack's nodes (NodeRef::remote) are part
    // of the wiring of the rack they end in; everything else about another rack is changed with dispatchTo.

    /** Called by the processor only; without it the session is on its own. groupKeyForTests: tests find each other by it
        instead of by the host process. Whether there is a link now also depends on rack:link. */
    void startLink (const juce::String& groupKeyForTests = {});
    void stopLink();
    /** Part of the project's group now (false: not started, rack:link = false or no shared memory). */
    bool isLinkOn() const noexcept;
    /** At least one other rack is there. */
    bool isLinked() const noexcept;
    /** kNoInstance if the link was never started and no project gave the rack an id. */
    link::InstanceId getLinkId() const noexcept;

    /** All racks including this one (which is always there, and always up to date), in the order the wiring editor shows
        them: by lane, then by when they joined. */
    std::vector<RackInfo> getLinkedRacks() const;

    /** Runs a dispatcher line in a rack; kNoInstance or the own id: here, like dispatchLine. Other racks only take wire,
        unwire, wiring, routing, bypass, mix, gain, load, killactive / closewindow id:N, reopenclosed, rackname and
        showplugin. The reply comes once: at once for this rack and for errors that are known at once, otherwise when the
        other rack has answered (its snapshot is published by then) or after about two seconds without an answer. With a
        reply errors aren't posted as notifications. */
    void dispatchTo (link::InstanceId, const juce::String& line, std::function<void (juce::Result)> reply = {});

    /** While somebody is watching the other racks. */
    void setLinkFastPolling (bool);

    /** The user's name for the rack (dispatcher rackname), else the track's, else "Rack N". */
    juce::String getRackName() const;
    /** From the host; without a value: unknown. Any thread. */
    void setTrackProperties (const std::optional<juce::String>& name, std::optional<juce::Colour>);
    /** The wiring that is heard has wires from other racks. */
    bool hasIncomingCrossWires() const;

    /** Message thread, collected: the wiring, the rack's name or place was edited, or another rack changed something here.
        The processor tells the host that the project was modified. Not called while a state is restored. */
    std::function<void()> onProjectChanged;

    //== dispatchers ============================================================================================
    /** Runs one Hyprland-style dispatcher (docs/SPEC.md 7.2). Order: session dispatchers (killactive, closewindow,
        reopenclosed, load, loadfloat, bypass, routing, wire, unwire, wiring, on, rackname, showplugin, chainmove, mix,
        gain, learn, reload, rescan) -> WindowManager::dispatch -> listeners' uiCommand (exec launcher/help/rack/config
        ..., showplugin). Returns false if nobody handled it. Errors become notifications. */
    bool dispatch (const juce::String& dispatcher, const juce::String& args);
    /** "dispatcher args" in one string (exec-once lines, launcher commands). */
    bool dispatchLine (const juce::String& line);

    /** First editor open of a fresh (never restored, empty) session: runs the config's exec-once lines. */
    void runExecOnceIfNeeded();

    //== state ==================================================================================================
    void getState (juce::MemoryBlock& dest);
    /** Message thread: synchronous. Other threads: copied and applied asynchronously on the message thread
        (getState returns the pending copy until then, so nothing is lost). */
    void setState (const void* data, int sizeInBytes);
    bool wasStateRestored() const noexcept;

    wm::Point getEditorSize() const noexcept;     // {0,0} = default
    void setEditorSize (wm::Point);
    /** What the UI wants to remember for as long as the instance lives (editors come and go); not saved. */
    juce::NamedValueSet& getUiMemory() noexcept;

    //== audio (host threads) ===================================================================================
    /** nonRealtime: the host renders offline (hosted plugins are set up in that mode). */
    void prepare (double sampleRate, int maxBlockSize, int mainInputChannels, int sidechainChannels,
                  bool nonRealtime = false);
    void release();
    /** Audio thread: macros -> engine -> (master mix/gain are applied by the processor). Records transport info. */
    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                  juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept;
    TransportInfo getTransport() const noexcept;
    int getLatencySamples() const noexcept;
    std::function<void (int)> onLatencyChanged;   // message thread; the processor calls setLatencySamples

    //== listeners (UI) =========================================================================================
    struct Listener
    {
        virtual ~Listener() = default;
        virtual void windowAdded (wm::WindowId) {}
        virtual void windowAboutToClose (wm::WindowId) {}   // delete the hosted editor NOW (before the instance dies)
        virtual void layoutChanged() {}                     // any window-manager change
        virtual void chainChanged() {}                      // order / routing / bypass / mix / gain / latency
        virtual void configChanged() {}
        /** Something about the racks of the project (this one included, a moment after the change) or the state of the
            wires between them is different: getLinkedRacks. */
        virtual void linkChanged() {}
        virtual void notificationPosted (const Notification&) {}
        /** Dispatchers nobody else handles (exec launcher|help|rack|config|scan, togglebar ...). Return true if
            handled. */
        virtual bool uiCommand (const juce::String& dispatcher, const juce::String& args) { (void) dispatcher; (void) args; return false; }
    };

    void addListener (Listener*);
    void removeListener (Listener*);
    void postNotification (Notification);

private:
    void configReloaded (const cfg::Config&) override;

    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackSession)
};

} // namespace tr
