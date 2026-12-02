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
        most recent one back (state, bypass/mix/gain, chain position, workspace, floating bounds). */
    void closeWindow (wm::WindowId);
    void closeAllWindows();

    engine::HostedPlugin* getPlugin (wm::WindowId) const;
    /** A window whose plugin could not be restored from the project (state kept so saving doesn't lose it). */
    bool isMissing (wm::WindowId) const;
    juce::String getMissingDescription (wm::WindowId) const;   // "FabFilter Pro-Q 4 (not installed)"
    juce::String getWindowTitle (wm::WindowId) const;

    //== dispatchers ============================================================================================
    /** Runs one Hyprland-style dispatcher (docs/SPEC.md 7.2). Order: session dispatchers (killactive, closewindow,
        reopenclosed, load, loadfloat, bypass, routing, chainmove, mix, gain, learn, reload, rescan) -> WindowManager::dispatch ->
        listeners' uiCommand (exec launcher/help/rack/config ...). Returns false if nobody handled it. Errors become
        notifications. */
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
