// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "RackSession.h"
#include "SessionLink.h"
#include "../cfg/KeyNames.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace tr
{

namespace
{
    // Format version of the saved TILERACK tree (the "version" attribute). Every build so far, 0.1.0 included, wrote 1.
    // When the format changes: bump it and convert older trees in Impl::migrateState, so old projects keep loading.
    constexpr int kStateVersion = 1;
    constexpr int kCrashPollMs = 250;
    constexpr int kForeignThreadStateTimeoutMs = 2000;
    constexpr juce::uint32 kSnapshotMinIntervalMs = 1000;       // fallback snapshot: at most one rebuild a second
    constexpr juce::uint32 kSnapshotPluginIntervalMs = 10000;   // ...and plugins are asked for their state this rarely
    constexpr int kMaxEditorWidth = 7680, kMaxEditorHeight = 4320;
    constexpr size_t kMaxClosedPlugins = 10;                    // what "reopenclosed" can bring back
    constexpr float kMaxNodePosition = 1.0e6f;                  // wiring editor units
    constexpr size_t kMaxReopened = 64;                         // renamed nodes other racks are told about
    constexpr int kMaxRackNameLength = 64;
    constexpr int kMaxLane = 9999;

    /** "ALT + SHIFT + T" for a bind (the same wording as the help overlay). */
    juce::String bindLabel (const cfg::Bind& bind)
    {
        const auto key = bind.keyCode >= 0x10000 || bind.keyName.isEmpty() || bind.keyName.startsWithIgnoreCase ("code:")
                           ? cfg::keyCodeToDisplayName (bind.keyCode)
                           : bind.keyName.toUpperCase();
        const auto mods = cfg::modifiersToDisplayString (bind.mods);
        return mods.isEmpty() ? key : mods + " + " + key;
    }

    /** "+1", "-3", "12" -> int (whole token must be an integer). */
    std::optional<int> parseInt (const juce::String& text)
    {
        auto t = text.trim();

        if (t.startsWithChar ('+'))
            t = t.substring (1);

        const auto digits = t.startsWithChar ('-') ? t.substring (1) : t;

        if (digits.isEmpty() || ! digits.containsOnly ("0123456789") || digits.length() > 9)
            return std::nullopt;

        return t.getIntValue();
    }

    /** "50", "-3.5", "+2", "50%", "-6dB" -> double. */
    std::optional<double> parseNumber (const juce::String& text, const juce::String& optionalSuffix = {})
    {
        auto t = text.trim();

        if (optionalSuffix.isNotEmpty() && t.endsWithIgnoreCase (optionalSuffix))
            t = t.dropLastCharacters (optionalSuffix.length()).trimEnd();

        if (t.startsWithChar ('+'))
            t = t.substring (1);

        const auto body = t.startsWithChar ('-') ? t.substring (1) : t;

        if (body.isEmpty() || ! body.containsOnly ("0123456789.") || ! body.containsAnyOf ("0123456789")
             || body.indexOfChar ('.') != body.lastIndexOfChar ('.'))
            return std::nullopt;

        return t.getDoubleValue();
    }

    /** "id:12" -> 12. */
    std::optional<wm::WindowId> parseIdToken (const juce::String& token)
    {
        const auto t = token.trim();

        if (! t.startsWithIgnoreCase ("id:"))
            return std::nullopt;

        const auto digits = t.substring (3).trim();

        if (digits.isEmpty() || ! digits.containsOnly ("0123456789") || digits.length() > 9)
            return std::nullopt;

        return (wm::WindowId) digits.getLargeIntValue();
    }

    /** Splits a trailing "id:N" token off the arguments. */
    struct TargetArgs
    {
        juce::String rest;
        std::optional<wm::WindowId> id;
    };

    TargetArgs splitTarget (const juce::String& args)
    {
        const auto trimmed = args.trim();
        const auto lastSpace = trimmed.lastIndexOfAnyOf (" \t");
        const auto lastToken = lastSpace >= 0 ? trimmed.substring (lastSpace + 1) : trimmed;

        if (auto id = parseIdToken (lastToken))
            return { lastSpace >= 0 ? trimmed.substring (0, lastSpace).trim() : juce::String(), id };

        return { trimmed, std::nullopt };
    }

    /** "3", "macro 3", "macro3", "M3" -> 0-based macro index (or nullopt). */
    std::optional<int> parseMacroIndex (const juce::String& text)
    {
        auto t = text.trim().toLowerCase();

        if (t.startsWith ("macro"))
            t = t.substring (5).trim();
        else if (t.startsWith ("m"))
            t = t.substring (1).trim();

        if (auto n = parseInt (t); n.has_value() && *n >= 1 && *n <= engine::MacroBank::numMacros)
            return *n - 1;

        return std::nullopt;
    }

    /** Drops text nodes that sit next to child elements. JUCE's single-line XML writer (used by copyXmlToBinary)
        dereferences a null newline string for an element that follows a text node, so mixed content from a foreign
        or damaged state must never reach getState. */
    void removeMixedText (juce::XmlElement& e)
    {
        bool hasElements = false;

        for (auto* child : e.getChildIterator())
            if (! child->isTextElement())
                hasElements = true;

        if (! hasElements)
            return;

        for (int i = e.getNumChildElements(); --i >= 0;)
        {
            auto* child = e.getChildElement (i);

            if (child->isTextElement())
                e.removeChildElement (child, true);
            else
                removeMixedText (*child);
        }
    }

    double finiteOr (double value, double fallback) noexcept
    {
        return std::isfinite (value) ? value : fallback;
    }

    /** Like StringArray::fromTokens, but quotes may stand anywhere around the breaks they protect, and are removed:
        @"Drum Bus"/id:3 and "@Drum Bus/id:3" are the same token. */
    juce::StringArray splitQuoted (const juce::String& text, const juce::String& breaks)
    {
        juce::StringArray tokens;
        juce::String token;
        bool quoted = false, any = false;

        for (auto p = text.getCharPointer(); ! p.isEmpty(); ++p)
        {
            if (*p == '"')
            {
                quoted = ! quoted;
                any = true;
            }
            else if (! quoted && breaks.containsChar (*p))
            {
                if (any)
                    tokens.add (token);

                token = {};
                any = false;
            }
            else
            {
                token += *p;
                any = true;
            }
        }

        if (any)
            tokens.add (token);

        return tokens;
    }

    /** Splits "dispatcher args", with an optional "dispatch " in front. */
    std::pair<juce::String, juce::String> splitLine (const juce::String& lineIn)
    {
        auto line = lineIn.trim();

        if (line.startsWithIgnoreCase ("dispatch "))
            line = line.substring (9).trim();

        const auto firstBreak = line.indexOfAnyOf (" \t,");
        auto dispatcher = firstBreak >= 0 ? line.substring (0, firstBreak) : line;
        auto args = firstBreak >= 0 ? line.substring (firstBreak + 1).trim() : juce::String();

        if (args.startsWithChar (','))
            args = args.substring (1).trim();

        return { dispatcher, args };
    }

    /** What one rack may do to another; empty = fine. */
    juce::String whyNotFromOtherRack (const juce::String& line)
    {
        static const juce::StringArray allowed { "wire", "unwire", "wiring", "routing", "bypass", "mix", "gain", "load",
                                                 "killactive", "closewindow", "reopenclosed", "rackname", "showplugin" };
        const auto [dispatcher, args] = splitLine (line);
        const auto d = dispatcher.toLowerCase();

        if (! allowed.contains (d))
            return "'" + dispatcher + "' can't be used on another rack";

        if ((d == "killactive" || d == "closewindow") && ! splitTarget (args).id.has_value())
            return d + ": which plugin of the other rack? (id:N)";

        return {};
    }

    juce::String describeForUser (const juce::PluginDescription& d)
    {
        if (d.manufacturerName.isNotEmpty() && ! d.name.startsWithIgnoreCase (d.manufacturerName))
            return d.manufacturerName + " " + d.name;

        return d.name;
    }
}

//==============================================================================
struct RackSession::Impl : private juce::Timer,
                          private juce::AsyncUpdater,
                          private SessionLink::Client
{
    Impl (RackSession& o, bool isInstrument, InstanceFactory* f)
        : owner (o), instrument (isInstrument), factory (f)
    {
        const auto& c = config->get();

        rackLink = std::make_unique<SessionLink> (engine, static_cast<SessionLink::Client&> (*this));
        engine.setRouting (engine::parseRouting (c.routing).value_or (engine::Routing::serial));
        applyConfig (c);

        wm.onChange = [this] { wmChanged(); };

        engine.onLatencyChanged = [this] (int samples)
        {
            if (owner.onLatencyChanged != nullptr)
                owner.onLatencyChanged (samples);

            chainChanged();
        };

        // The fallback snapshot exists from the start (an empty rack is a valid state too), and the first change is
        // picked up by the next timer tick.
        refreshSnapshot (true);
        lastSnapshotMs -= kSnapshotMinIntervalMs;
        lastPluginAskMs = lastSnapshotMs - kSnapshotPluginIntervalMs;

        startTimer (kCrashPollMs);
    }

    ~Impl() override
    {
        stopTimer();
        cancelPendingUpdate();
        *alive = false;
    }

    //== config =================================================================================================
    void applyConfig (const cfg::Config& c)
    {
        catalog->setExtraSearchPaths (c.scanPaths);
        catalog->setScanTimeoutSeconds (c.scanTimeoutSeconds);

        for (auto id : engine.getPluginIds())
            if (auto* p = engine.getPlugin (id))
                p->setCrashGuardEnabled (c.crashGuard);

        wm.setSettings (c.toWmSettings());
        rackLink->configure (c.linkEnabled, c.linkLatency);
    }

    void configReloaded (const cfg::Config& c)
    {
        beginBatch();
        applyConfig (c);
        endBatch();
        flush (false, false);

        callListeners ([] (Listener& l) { l.configChanged(); });

        const auto numErrors = (int) std::count_if (c.messages.begin(), c.messages.end(),
                                                    [] (const cfg::ConfigMessage& m) { return m.isError; });

        if (numErrors > 0)
            post (Notification::Kind::error, "Config: " + juce::String (numErrors) + (numErrors == 1 ? " error" : " errors"));
        else
            post (Notification::Kind::success, "Config reloaded");
    }

    //== listeners & change batching ============================================================================
    template <typename Fn>
    void callListeners (Fn&& fn)
    {
        const auto copy = listeners;

        for (auto* l : copy)
            if (listeners.contains (l))
                fn (*l);
    }

    void post (Notification::Kind kind, const juce::String& text, int durationMs = 4000)
    {
        // Whoever sent the command shows the error.
        if (kind == Notification::Kind::error && sender != nullptr)
        {
            if (sender->error.isEmpty())
                sender->error = text;

            return;
        }

        Notification n;
        n.kind = kind;
        n.text = text;
        n.durationMs = durationMs;
        postNotification (n);
    }

    void postNotification (const Notification& n)
    {
        if (! juce::MessageManager::existsAndIsCurrentThread())
        {
            auto flag = alive;
            juce::MessageManager::callAsync ([this, flag, n]
            {
                if (*flag)
                    postNotification (n);
            });
            return;
        }

        callListeners ([&n] (Listener& l) { l.notificationPosted (n); });
    }

    /** While a batch is open, WM / engine changes only mark what changed; flush() reports them once. */
    void beginBatch()   { ++batchDepth; }
    void endBatch()     { batchDepth = juce::jmax (0, batchDepth - 1); }

    void flush (bool forceLayout, bool forceChain)
    {
        if (batchDepth > 0)
            return;

        const auto layout = forceLayout || layoutDirty;
        layoutDirty = false;

        if (layout)
            syncEngineWorkspaces();

        const auto chain = forceChain || chainDirty;
        chainDirty = false;

        if (layout || chain)
        {
            snapshotDirty = true;
            rackLink->changed();
        }

        if (layout)
            callListeners ([] (Listener& l) { l.layoutChanged(); });

        if (chain)
            callListeners ([] (Listener& l) { l.chainChanged(); });
    }

    void wmChanged()
    {
        layoutDirty = true;
        flush (false, false);
    }

    void chainChanged()
    {
        chainDirty = true;
        flush (false, false);
    }

    /** Keeps the engine's workspace membership (Routing::workspaces) in sync with the window manager. */
    void syncEngineWorkspaces()
    {
        bool changed = false;
        std::map<wm::WindowId, int> now;

        for (auto id : wm.getWindowIds())
        {
            if (auto* w = wm.getWindow (id))
            {
                now[id] = w->workspace;
                const auto it = engineWorkspaces.find (id);

                if (it == engineWorkspaces.end() || it->second != w->workspace)
                {
                    engine.setPluginWorkspace (id, w->workspace);
                    changed = true;
                }
            }
        }

        engineWorkspaces = std::move (now);

        if (changed && engine.getRouting() == engine::Routing::workspaces)
            chainDirty = true;
    }

    //== plugins ================================================================================================
    std::unique_ptr<juce::AudioPluginInstance> createInstance (const juce::PluginDescription& desc, juce::String& error)
    {
        const auto rate = engine.isPrepared() ? engine.getSampleRate() : 48000.0;
        const auto block = engine.isPrepared() ? engine.getMaxBlockSize() : 512;

        if (factory != nullptr)
            return factory->create (desc, rate, block, error);

        return catalog->createInstance (desc, rate, block, error);
    }

    wm::WindowId focusedPlugin() const
    {
        const auto f = wm.getFocusedWindow();
        return engine.getPlugin (f) != nullptr ? f : wm::kNoWindow;
    }

    int defaultChainIndex() const
    {
        if (config->get().insertAfterFocused)
            if (const auto f = focusedPlugin(); f != wm::kNoWindow)
                return engine.getChainIndex (f) + 1;

        return -1;
    }

    //== wiring =================================================================================================
    /** The wiring without the wires of windows that don't exist (any more). */
    engine::Wiring withoutUnknownWindows (engine::Wiring wiring) const
    {
        const auto wires = wiring.getWires();

        for (auto& w : wires)
            for (auto node : { w.from, w.to })
                if (node.isPlugin() && ! hasWindow (node.id))
                    wiring.disconnectNode (node);

        return wiring;
    }

    void setCustomWiring (const engine::Wiring& wiring)
    {
        engine.setWiring (withoutUnknownWindows (wiring));
    }

    /** The ports to check a wire against that existed before: those of a plugin that was never prepared are only
        guessed (see RackEngine::setWiring), which must not cost a wire. */
    engine::NodeCaps lenientCaps (engine::NodeRef node) const
    {
        if (node.isPlugin())
            if (const auto* p = engine.getPlugin (node.id); p != nullptr && ! p->wasEverPrepared())
                return { true, true, true, true, true };

        return engine.getNodeCaps (node);
    }

    /** Makes this the custom wiring and plays it. */
    void playWiring (const engine::Wiring& wiring)
    {
        beginBatch();
        setCustomWiring (wiring);                       // first: wires that were heard before go on without a fade
        engine.setRouting (engine::Routing::wired);
        chainDirty = true;
        endBatch();
        flush (false, false);
        projectChanged();
    }

    bool editWiring (const std::function<bool (engine::Wiring&)>& fn)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (fn == nullptr)
            return false;

        syncEngineWorkspaces();

        const auto before = engine.getEffectiveWiring();
        auto wiring = before;

        if (! fn (wiring))
            return false;

        // Custom wires that can't be heard (yet) weren't in the copy: keep them, unless everything was removed.
        if (const auto& custom = engine.getCustomWiring();
            custom.has_value() && engine.getRouting() == engine::Routing::wired && ! wiring.isEmpty())
        {
            for (auto& w : custom->getWires())
                if (! before.contains (w))
                    wiring.connect (w, [this] (engine::NodeRef n) { return lenientCaps (n); });
        }

        if (closesLinkLoop (wiring))
        {
            fail (kLinkLoopText);
            return false;
        }

        playWiring (wiring);
        return true;
    }

    WiringSnapshot getWiringSnapshot() const
    {
        return { engine.getRouting(), engine.getCustomWiring() };
    }

    void restoreWiringSnapshot (const WiringSnapshot& snapshot)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        beginBatch();
        syncEngineWorkspaces();

        // The wiring is changed while it isn't heard, if possible.
        if (snapshot.routing != engine::Routing::wired)
            engine.setRouting (snapshot.routing);

        if (snapshot.custom.has_value())
            setCustomWiring (*snapshot.custom);

        engine.setRouting (snapshot.routing);

        if (! snapshot.custom.has_value())
            engine.clearCustomWiring();

        chainDirty = true;
        endBatch();
        flush (false, false);
        projectChanged();
    }

    void setNodePosition (engine::NodeRef node, std::optional<juce::Point<float>> position)
    {
        if (position.has_value() && position->isFinite())
            nodePositions[node] = { juce::jlimit (-kMaxNodePosition, kMaxNodePosition, position->x),
                                    juce::jlimit (-kMaxNodePosition, kMaxNodePosition, position->y) };
        else
            nodePositions.erase (node);

        nodesMoved();
    }

    void clearNodePositions()
    {
        nodePositions.clear();
        nodesMoved();
    }

    void nodesMoved()
    {
        snapshotDirty = true;
        rackLink->changed();
        projectChanged();
    }

    std::optional<juce::Point<float>> getNodePosition (engine::NodeRef node) const
    {
        const auto it = nodePositions.find (node);
        return it != nodePositions.end() ? std::optional (it->second) : std::nullopt;
    }

    /** What closing a plugin did to the custom wiring. */
    struct ClosedWires
    {
        std::vector<engine::Wire> wires;        // the plugin's own
        std::vector<engine::Wire> bridges;      // added to close the gap
    };

    /** Takes a plugin (or placeholder) that is about to close out of the custom wiring; nullopt if there is none. */
    std::optional<ClosedWires> unwireClosing (wm::WindowId id)
    {
        const auto& custom = engine.getCustomWiring();

        if (! custom.has_value())
            return std::nullopt;

        const auto node = engine::NodeRef::plugin (id);
        auto wiring = *custom;
        ClosedWires closed;

        for (auto& w : wiring.getWires())
            if (w.from == node || w.to == node)
                closed.wires.push_back (w);

        closed.bridges = wiring.removeNodeHealing (id);
        engine.setWiring (wiring);
        return closed;
    }

    /** Gives a reopened plugin its old wires back, as far as their other ends still exist, and removes the bridges
        that replaced them. False if none could be restored. */
    bool rewireReopened (wm::WindowId id, wm::WindowId oldId, const ClosedWires& closed)
    {
        const auto node = engine::NodeRef::plugin (id), oldNode = engine::NodeRef::plugin (oldId);
        auto wiring = *engine.getCustomWiring();

        for (auto w : closed.wires)
        {
            auto& own = w.from == oldNode ? w.from : w.to;
            const auto other = w.from == oldNode ? w.to : w.from;
            own = node;

            if (! other.isPlugin() || hasWindow (other.id))
                wiring.connect (w, [this] (engine::NodeRef n) { return lenientCaps (n); });
        }

        if (! wiring.contains (node))
            return false;

        for (auto& b : closed.bridges)
        {
            const auto typeIn = b.type == engine::WireType::midi ? engine::WireType::midi : engine::WireType::audio;

            if (wiring.contains ({ b.from, node, typeIn }) && wiring.contains ({ node, b.to, b.type }))
                wiring.disconnect (b);
        }

        engine.setWiring (wiring);
        return true;
    }

    /** Splices a new plugin into the custom wiring, after the plugin it follows in the chain. */
    void autoWire (wm::WindowId id)
    {
        const auto index = engine.getChainIndex (id);
        const auto after = index > 0 ? engine.getChainOrder()[(size_t) index - 1] : wm::kNoWindow;
        auto wiring = *engine.getCustomWiring();

        if (wiring.insertNode (id, after, [this] (engine::NodeRef n) { return engine.getNodeCaps (n); },
                               engine.hasHostSidechain()))
            engine.setWiring (wiring);
    }

    //== recently closed plugins ("reopenclosed") ===============================================================
    // Closing a plugin throws away everything the user tuned in it, and the DAW's undo doesn't cover the rack. So the
    // last few closed plugins are kept (this session only) with their state and place.
    struct ClosedPlugin
    {
        juce::PluginDescription description;
        juce::MemoryBlock state;
        bool bypassed = false;
        float mix = 1.0f, gainDb = 0.0f;
        int chainIndex = -1;
        wm::WorkspaceId workspace = 1;
        bool floating = false, pseudo = false;
        bool grouped = false;           // was a tab: may rejoin the focused group (closing a tab focuses its group)
        wm::Rect floatingBounds;
        wm::WindowId oldId = wm::kNoWindow;     // what 'wires' calls this plugin
        std::optional<ClosedWires> wires;       // if there was a custom wiring
        std::optional<juce::Point<float>> nodePosition;
    };

    /** Call before closeOne: heals the custom wiring and keeps what reopenclosed needs. Placeholders of missing plugins
        have nothing that could be reopened. */
    void rememberClosed (wm::WindowId id)
    {
        auto wires = unwireClosing (id);
        auto* p = engine.getPlugin (id);

        if (p == nullptr)
            return;

        ClosedPlugin closed;
        closed.description = p->getDescription();
        closed.bypassed = p->isBypassed();
        closed.mix = p->getMix();
        closed.gainDb = p->getGainDb();
        closed.chainIndex = engine.getChainIndex (id);
        closed.oldId = id;
        closed.wires = std::move (wires);
        closed.nodePosition = getNodePosition (engine::NodeRef::plugin (id));

        try
        {
            closed.state = p->getStateBlob();
        }
        catch (...)
        {
            closed.state.reset();
        }

        if (auto* w = wm.getWindow (id))
        {
            closed.workspace = w->workspace;
            closed.floating = w->floating;
            closed.pseudo = w->pseudo;
            closed.grouped = w->group != wm::kNoGroup;
            closed.floatingBounds = w->floatingBounds;
        }

        closedPlugins.push_back (std::move (closed));

        if (closedPlugins.size() > kMaxClosedPlugins)
            closedPlugins.erase (closedPlugins.begin());
    }

    /** " (ALT + SHIFT + T to reopen)", from the user's binds. */
    juce::String reopenHint() const
    {
        for (auto& bind : config->get().binds)
            if (bind.dispatcher == "reopenclosed" && bind.type != "bindm")
                return " (" + bindLabel (bind) + " to reopen)";

        return " (the reopenclosed dispatcher brings it back)";
    }

    juce::Result loadPlugin (const juce::PluginDescription& desc, const LoadOptions& options, wm::WindowId* newId,
                             const ClosedPlugin* reopened = nullptr)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (newId != nullptr)
            *newId = wm::kNoWindow;

        juce::String error;
        std::unique_ptr<juce::AudioPluginInstance> instance;

        try
        {
            instance = createInstance (desc, error);
        }
        catch (...)
        {
            instance.reset();
            error = "the plugin threw an exception while loading";
        }

        if (instance == nullptr)
        {
            const auto message = "Couldn't load " + (desc.name.isNotEmpty() ? desc.name : juce::String ("the plugin"))
                                   + (error.isNotEmpty() ? ": " + error : juce::String());
            post (Notification::Kind::error, message, 6000);
            return juce::Result::fail (message);
        }

        const auto chainIndex = options.chainIndex >= 0 ? options.chainIndex : defaultChainIndex();
        const auto& c = config->get();

        auto hosted = std::make_unique<engine::HostedPlugin> (std::move (instance));
        hosted->setCrashGuardEnabled (c.crashGuard);

        if (reopened != nullptr)
        {
            if (reopened->state.getSize() > 0)
            {
                try
                {
                    hosted->setStateBlob (reopened->state);
                }
                catch (...) {}
            }

            hosted->setBypassed (reopened->bypassed);
            hosted->setMix (reopened->mix);
            hosted->setGainDb (reopened->gainDb);
        }

        wm::WindowSpec spec;
        spec.title = desc.name.isNotEmpty() ? desc.name : hosted->getName();
        spec.klass = desc.manufacturerName;
        spec.preferredSize = options.preferredSize;
        spec.resizable = options.resizable;
        spec.workspace = options.workspace;
        spec.floating = options.floating;
        spec.focus = options.focus;
        spec.cursor = options.cursor;

        if ((! options.resizable && c.autoPseudo) || (reopened != nullptr && reopened->pseudo))
            spec.pseudo = true;

        // A reopened plugin that wasn't a tab comes back as its own tile, not as a tab of whatever group has the focus.
        if (reopened != nullptr && ! reopened->grouped)
            spec.autoGroup = false;

        beginBatch();

        // Wired mode without a custom wiring (after closeAllWindows) plays like serial: make that the user's wiring.
        if (engine.getRouting() == engine::Routing::wired && ! engine.getCustomWiring().has_value())
            engine.setWiring (engine.getEffectiveWiring());

        const auto id = wm.createWindow (spec);

        if (reopened != nullptr && reopened->floating && ! reopened->floatingBounds.isEmpty())
            wm.setFloatingBounds (id, reopened->floatingBounds);

        engine.addPlugin (id, std::move (hosted), chainIndex);

        // A custom wiring never misses a plugin, whatever the routing mode.
        bool unwired = false;

        if (engine.getCustomWiring().has_value())
        {
            const auto* old = reopened != nullptr && reopened->wires.has_value() ? &*reopened->wires : nullptr;

            // (a plugin that was closed without wires comes back like that)
            if (old == nullptr || (! old->wires.empty() && ! rewireReopened (id, reopened->oldId, *old)))
            {
                if (c.autoWire)
                    autoWire (id);
                else
                    unwired = engine.getRouting() == engine::Routing::wired;
            }
        }

        if (reopened != nullptr && reopened->nodePosition.has_value())
            setNodePosition (engine::NodeRef::plugin (id), reopened->nodePosition);

        if (auto* bank = macros.load())
            bank->pluginsChanged();

        endBatch();

        if (reopened == nullptr)
            catalog->noteRecentlyUsed (desc);

        if (newId != nullptr)
            *newId = id;

        callListeners ([id] (Listener& l) { l.windowAdded (id); });
        flush (true, true);

        post (Notification::Kind::success,
              (reopened != nullptr ? "Reopened " : "Loaded ") + spec.title
                + (unwired ? ", not wired yet (rack:auto_wire is off)" : ""),
              unwired ? 5000 : 2500);
        return juce::Result::ok();
    }

    bool hasWindow (wm::WindowId id) const
    {
        return wm.getWindow (id) != nullptr || engine.getPlugin (id) != nullptr || missing.count (id) > 0;
    }

    /** Removes one window without reporting layout/chain changes (the caller flushes). */
    void closeOne (wm::WindowId id)
    {
        callListeners ([id] (Listener& l) { l.windowAboutToClose (id); });

        auto plugin = engine.removePlugin (id);
        plugin.reset();
        missing.erase (id);

        if (auto* bank = macros.load())
        {
            bank->unmapWindow (id);
            bank->pluginsChanged();
        }

        wm.closeWindow (id);
        nodePositions.erase (engine::NodeRef::plugin (id));
        engineWorkspaces.erase (id);
        crashReported.erase (id);
    }

    void closeWindow (wm::WindowId id)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (id == wm::kNoWindow || ! hasWindow (id))
            return;

        const auto reopenable = engine.getPlugin (id) != nullptr;
        const auto title = getWindowTitle (id);

        beginBatch();
        rememberClosed (id);
        closeOne (id);
        endBatch();
        flush (true, true);

        if (reopenable)
            post (Notification::Kind::info, "Closed " + title + reopenHint(), 4000);
    }

    bool reopenClosed()
    {
        if (closedPlugins.empty())
        {
            if (sender != nullptr)
                return fail ("There is no closed plugin to reopen");

            post (Notification::Kind::info, "There is no closed plugin to reopen", 2500);
            return true;
        }

        const auto closed = std::move (closedPlugins.back());
        closedPlugins.pop_back();

        LoadOptions options;
        options.workspace = closed.workspace;
        options.floating = closed.floating;
        options.chainIndex = closed.chainIndex >= 0 ? juce::jmin (closed.chainIndex, (int) engine.getChainOrder().size()) : -1;

        wm::WindowId id = wm::kNoWindow;

        // A tiled window opens next to the focused one (the old split is gone); everything else comes back as it was.
        if (loadPlugin (closed.description, options, &id, &closed).wasOk())
        {
            // It has a new id: the wires that plugins closed before it had to it must follow.
            const auto rename = [from = engine::NodeRef::plugin (closed.oldId), to = engine::NodeRef::plugin (id)]
                                (std::vector<engine::Wire>& wires)
            {
                for (auto& w : wires)
                {
                    if (w.from == from)  w.from = to;
                    if (w.to == from)    w.to = to;
                }
            };

            for (auto& other : closedPlugins)
            {
                if (other.wires.has_value())
                {
                    rename (other.wires->wires);
                    rename (other.wires->bridges);
                }
            }

            // Wires in other racks follow by this list.
            const auto from = engine::NodeRef::plugin (closed.oldId), to = engine::NodeRef::plugin (id);

            for (auto& r : reopenedNodes)
                if (r.second == from)
                    r.second = to;

            reopenedNodes.emplace_back (from, to);

            if (reopenedNodes.size() > kMaxReopened)
                reopenedNodes.erase (reopenedNodes.begin());

            rackLink->changed();
            wm.focusWindow (id);   // also shows its workspace again if the user has moved on
        }

        return true;
    }

    std::vector<wm::WindowId> allWindowIds() const
    {
        std::set<wm::WindowId> ids;

        for (auto id : wm.getWindowIds())  ids.insert (id);
        for (auto id : engine.getPluginIds())  ids.insert (id);
        for (auto& [id, m] : missing)  ids.insert (id);

        return { ids.begin(), ids.end() };
    }

    void closeAllWindows()
    {
        JUCE_ASSERT_MESSAGE_THREAD

        const auto ids = allWindowIds();

        if (ids.empty() && ! engine.getCustomWiring().has_value())
            return;

        beginBatch();

        for (auto id : ids)
        {
            rememberClosed (id);
            closeOne (id);
        }

        engine.clearCustomWiring();
        endBatch();
        flush (true, true);
    }

    //== missing plugins ========================================================================================
    struct MissingPlugin
    {
        juce::PluginDescription description;
        std::unique_ptr<juce::XmlElement> saved;    // the original <PLUGIN> element, written back unchanged
        int chainIndex = 0;                         // position in the full chain (missing ones included)
    };

    /** Engine order with the missing plugins inserted at their remembered positions. */
    std::vector<wm::WindowId> fullChainOrder() const
    {
        auto order = engine.getChainOrder();

        std::vector<std::pair<int, wm::WindowId>> placeholders;

        for (auto& [id, m] : missing)
            placeholders.emplace_back (m.chainIndex, id);

        std::sort (placeholders.begin(), placeholders.end());

        for (auto& [index, id] : placeholders)
            order.insert (order.begin() + juce::jlimit (0, (int) order.size(), index), id);

        return order;
    }

    void rememberMissingPositions (const std::vector<wm::WindowId>& order)
    {
        for (int i = 0; i < (int) order.size(); ++i)
            if (auto it = missing.find (order[(size_t) i]); it != missing.end())
                it->second.chainIndex = i;
    }

    //== crash watch ============================================================================================
    void timerCallback() override
    {
        bool any = false;

        for (auto id : engine.getPluginIds())
        {
            if (auto* p = engine.getPlugin (id); p != nullptr && p->hasCrashed() && crashReported.insert (id).second)
            {
                post (Notification::Kind::error, getWindowTitle (id) + " crashed and was disabled", 8000);
                any = true;
            }
        }

        if (any)
        {
            chainChanged();
            wmChanged();   // border colour of crashed windows
        }

        // A plugin that doesn't lie on the way to the output may change its latency without anybody saying so here, but other
        // racks may listen to it.
        std::vector<int> latencies;

        for (auto id : engine.getPluginIds())
            latencies.push_back (engine.getPlugin (id)->getLatencySamples());

        if (std::exchange (lastPluginLatencies, latencies) != latencies)
            rackLink->changed();

        rackLink->checkWireStates();
        refreshSnapshot (false);
    }

    juce::String getWindowTitle (wm::WindowId id) const
    {
        if (auto* w = wm.getWindow (id); w != nullptr && w->title.isNotEmpty())
            return w->title;

        if (auto it = missing.find (id); it != missing.end())
            return it->second.description.name;

        if (auto* p = engine.getPlugin (id))
            return p->getName();

        return {};
    }

    //== state ==================================================================================================
    /** Where createStateXml takes the hosted plugins' states from. Only 'fresh' is a real save; the other two feed
        the fallback snapshot without calling into every plugin each time. */
    enum class PluginStates { fresh, cached, cachedUnlessChanged };

    std::unique_ptr<juce::XmlElement> createStateXml (PluginStates pluginStates = PluginStates::fresh) const
    {
        auto root = std::make_unique<juce::XmlElement> ("TILERACK");
        root->setAttribute ("version", kStateVersion);
        root->setAttribute ("variant", instrument ? "instrument" : "fx");
        root->setAttribute ("editorW", editorSize.x);
        root->setAttribute ("editorH", editorSize.y);
        root->setAttribute ("routing", engine::toString (engine.getRouting()));

        if (const auto id = rackLink->getId(); id != link::kNoInstance || ownName.isNotEmpty() || lane >= 0)
        {
            auto* e = root->createNewChildElement ("LINK");

            if (id != link::kNoInstance)
                e->setAttribute ("id", link::toString (id));

            if (ownName.isNotEmpty())
                e->setAttribute ("name", ownName);

            if (lane >= 0)
                e->setAttribute ("lane", lane);
        }

        if (auto wmXml = wm.toValueTree().createXml())
            root->addChildElement (wmXml.release());

        const auto order = fullChainOrder();
        juce::StringArray orderText;

        for (auto id : order)
            orderText.add (juce::String ((juce::int64) id));

        root->createNewChildElement ("CHAIN")->setAttribute ("order", orderText.joinIntoString (","));

        auto* plugins = root->createNewChildElement ("PLUGINS");

        for (auto id : order)
        {
            if (auto it = missing.find (id); it != missing.end())
            {
                auto copy = std::make_unique<juce::XmlElement> (*it->second.saved);
                copy->setAttribute ("window", juce::String ((juce::int64) id));
                plugins->addChildElement (copy.release());
                continue;
            }

            auto* p = engine.getPlugin (id);

            if (p == nullptr)
                continue;

            auto* e = plugins->createNewChildElement ("PLUGIN");
            e->setAttribute ("window", juce::String ((juce::int64) id));
            e->setAttribute ("bypass", p->isBypassed() ? 1 : 0);
            e->setAttribute ("mix", (double) p->getMix());
            e->setAttribute ("gain", (double) p->getGainDb());

            if (auto desc = p->getDescription().createXml())
                e->addChildElement (desc.release());

            juce::MemoryBlock blob;

            try
            {
                blob = pluginStates == PluginStates::fresh
                         ? p->getStateBlob()
                         : p->getStateBlobCached (pluginStates == PluginStates::cachedUnlessChanged);
            }
            catch (...)
            {
                blob.reset();
            }

            e->createNewChildElement ("STATE")->addTextElement (blob.toBase64Encoding());
        }

        if (const auto& wiring = engine.getCustomWiring())
            root->addChildElement (wiring->toXml().release());

        if (! nodePositions.empty())
        {
            auto* nodes = root->createNewChildElement ("WIRENODES");

            for (auto& [node, position] : nodePositions)
            {
                auto* e = nodes->createNewChildElement ("NODE");
                e->setAttribute ("ref", engine::toString (node));
                e->setAttribute ("x", (double) position.x);
                e->setAttribute ("y", (double) position.y);
            }
        }

        if (auto* bank = macros.load())
        {
            if (auto m = bank->toValueTree().createXml())
                root->addChildElement (m.release());
        }
        else if (savedMacros != nullptr)
        {
            root->addChildElement (new juce::XmlElement (*savedMacros));
        }

        return root;
    }

    void getState (juce::MemoryBlock& dest)
    {
        {
            const juce::ScopedLock sl (pendingLock);

            if (pendingState != nullptr)
            {
                dest = *pendingState;
                return;
            }
        }

        if (! juce::MessageManager::existsAndIsCurrentThread())
        {
            getStateFromOtherThread (dest);
            return;
        }

        juce::MemoryBlock fresh;

        if (auto xml = createStateXml())
            juce::AudioProcessor::copyXmlToBinary (*xml, fresh);

        storeSnapshot (fresh, true);
        dest = std::move (fresh);
    }

    //== fallback snapshot ======================================================================================
    // What getState hands out when a host asks on another thread while the message thread is blocked. It has to be
    // current at that moment, so it is kept up to date from the timer: rebuilt after every change of the rack, and
    // (rarely) with the fresh state of plugins that reported a change. It is never empty.
    void storeSnapshot (const juce::MemoryBlock& state, bool pluginsWereAsked)
    {
        {
            const juce::ScopedLock sl (pendingLock);
            lastBuiltState = state;
        }

        snapshotDirty = false;
        lastSnapshotMs = juce::Time::getMillisecondCounter();

        if (pluginsWereAsked)
            lastPluginAskMs = lastSnapshotMs;
    }

    /** force: rebuild now (from the plugins' cached states); otherwise only if something changed, rate-limited. */
    void refreshSnapshot (bool force)
    {
        const auto now = juce::Time::getMillisecondCounter();
        bool askPlugins = false;

        if (! force)
        {
            if (now - lastSnapshotMs < kSnapshotMinIntervalMs)
                return;

            // Asking a plugin for its state can be expensive, and some plugins report changes all the time (meters
            // exposed as parameters): do it rarely.
            if (now - lastPluginAskMs >= kSnapshotPluginIntervalMs)
                for (auto id : engine.getPluginIds())
                    if (auto* p = engine.getPlugin (id); p != nullptr && ! p->hasCrashed() && p->hasUnsavedStateChange())
                        askPlugins = true;

            if (! snapshotDirty && ! askPlugins)
                return;
        }

        juce::MemoryBlock state;

        if (auto xml = createStateXml (askPlugins ? PluginStates::cachedUnlessChanged : PluginStates::cached))
            juce::AudioProcessor::copyXmlToBinary (*xml, state);

        storeSnapshot (state, askPlugins);
    }

    /** Hosts may ask for the state on a non-message thread: build it on the message thread and wait (bounded, so a
        blocked message thread can't deadlock the host); on timeout return the snapshot (or the state a setState that
        started meanwhile is restoring). */
    void getStateFromOtherThread (juce::MemoryBlock& dest)
    {
        struct Request
        {
            juce::WaitableEvent done;
            juce::MemoryBlock data;
        };

        auto request = std::make_shared<Request>();
        auto flag = alive;

        const auto posted = juce::MessageManager::callAsync ([this, flag, request]
        {
            if (*flag)
                getState (request->data);

            request->done.signal();
        });

        if (posted && request->done.wait (kForeignThreadStateTimeoutMs))
        {
            dest = request->data;
            return;
        }

        const juce::ScopedLock sl (pendingLock);
        dest = pendingState != nullptr ? *pendingState : lastBuiltState;
    }

    void setState (const void* data, int size)
    {
        stateRestored = true;

        if (! juce::MessageManager::existsAndIsCurrentThread())
        {
            {
                const juce::ScopedLock sl (pendingLock);
                pendingState = std::make_unique<juce::MemoryBlock> (data, data != nullptr ? (size_t) juce::jmax (0, size) : 0);
                ++pendingGeneration;
            }

            triggerAsyncUpdate();
            return;
        }

        auto xml = parseState (data, size);
        std::uint64_t generation = 0;

        {
            // Until the rack is rebuilt, the incoming data IS the state: a host thread that asks for the state while
            // the plugins are still loading gets it (not a half-restored rack or the previous project's snapshot).
            // Unreadable data leaves the rack unchanged, so it is never handed out.
            const juce::ScopedLock sl (pendingLock);

            if (xml != nullptr)
                pendingState = std::make_unique<juce::MemoryBlock> (data, (size_t) size);
            else
                pendingState.reset();

            generation = ++pendingGeneration;
        }

        applyParsedState (std::move (xml), size);
        finishPending (generation);
    }

    void finishPending (std::uint64_t generation)
    {
        {
            const juce::ScopedLock sl (pendingLock);

            if (pendingGeneration == generation)
                pendingState.reset();
        }

        rackLink->update();     // the latency of wires from other racks is right from the start
    }

    void handleAsyncUpdate() override
    {
        juce::MemoryBlock copy;
        std::uint64_t generation = 0;

        {
            const juce::ScopedLock sl (pendingLock);

            if (pendingState == nullptr)
                return;

            copy = *pendingState;
            generation = pendingGeneration;
        }

        applyState (copy.getData(), (int) copy.getSize());
        finishPending (generation);
    }

    static std::unique_ptr<juce::XmlElement> parseState (const void* data, int size)
    {
        if (data == nullptr || size <= 0)
            return {};

        auto xml = juce::AudioProcessor::getXmlFromBinary (data, size);

        if (xml == nullptr)
        {
            // Best effort: plain XML text (e.g. a hand-edited preset).
            const auto text = juce::String::fromUTF8 (static_cast<const char*> (data), size).trimStart();

            if (text.startsWithChar ('<'))
                xml = juce::parseXML (text);
        }

        if (xml == nullptr || ! xml->hasTagName ("TILERACK"))
            return {};

        return xml;
    }

    void applyState (const void* data, int size)
    {
        applyParsedState (parseState (data, size), size);
    }

    /** The saved tree's format version; a tree without one is treated as version 1 (the first format). */
    static int getStateVersion (const juce::XmlElement& xml)
    {
        return juce::jmax (1, xml.getIntAttribute ("version", 1));
    }

    /** Converts a tree saved in an older format (fromVersion < kStateVersion) to the current one, in place.
        Version 1 is the current format: nothing to do yet. Future format changes add a step per version here. */
    static void migrateState (juce::XmlElement& xml, int fromVersion)
    {
        juce::ignoreUnused (xml, fromVersion);
    }

    void applyParsedState (std::unique_ptr<juce::XmlElement> xml, int size)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (xml == nullptr)
        {
            if (size > 0)
                post (Notification::Kind::error, "Couldn't read the saved TileRack state (the rack was left unchanged)", 8000);

            return;
        }

        stateRestored = true;

        const auto savedVersion = getStateVersion (*xml);

        if (savedVersion > kStateVersion)
            post (Notification::Kind::warning, "This project was saved by a newer TileRack (state format "
                                                   + juce::String (savedVersion) + "): restoring what this version knows",
                  8000);
        else
            migrateState (*xml, savedVersion);

        // Plugins may run a message loop while they load: until everything is there, no other rack gets to see or change it.
        const juce::ScopedValueSetter<bool> loading (restoring, true);
        const auto isFresh = ! hasIdentity && allWindowIds().empty();
        const auto* linkXml = xml->getChildByName ("LINK");
        hasIdentity = true;
        ownName = linkXml != nullptr ? cleanRackName (linkXml->getStringAttribute ("name")) : juce::String();
        lane = linkXml != nullptr ? juce::jlimit (-1, kMaxLane, linkXml->getIntAttribute ("lane", -1)) : -1;

        beginBatch();
        engine.clearCustomWiring();
        nodePositions.clear();
        reopenedNodes.clear();

        if (linkXml != nullptr)
            rackLink->adoptId (link::parseInstanceId (linkXml->getStringAttribute ("id")).value_or (link::kNoInstance), isFresh);

        // The restored windows bring their own ids: what the closed plugins were wired to is gone.
        for (auto& closed : closedPlugins)
        {
            closed.wires.reset();
            closed.nodePosition.reset();
        }

        for (auto id : allWindowIds())
            closeOne (id);

        // Window manager
        if (auto* wmXml = xml->getChildByName ("WM"))
            wm.fromValueTree (juce::ValueTree::fromXml (*wmXml));
        else
            wm.clear();

        // Saved chain order
        std::vector<wm::WindowId> savedOrder;

        if (auto* chain = xml->getChildByName ("CHAIN"))
        {
            juce::StringArray tokens;
            tokens.addTokens (chain->getStringAttribute ("order"), ", ", {});
            tokens.removeEmptyStrings();

            for (auto& t : tokens)
                if (auto n = parseInt (t); n.has_value() && *n > 0)
                    if (std::find (savedOrder.begin(), savedOrder.end(), (wm::WindowId) *n) == savedOrder.end())
                        savedOrder.push_back ((wm::WindowId) *n);
        }

        // Plugins
        const auto& c = config->get();
        juce::StringArray failedNames;
        std::set<wm::WindowId> restored;
        std::vector<wm::WindowId> loadOrder;

        if (auto* plugins = xml->getChildByName ("PLUGINS"))
        {
            for (auto* e : plugins->getChildWithTagNameIterator ("PLUGIN"))
            {
                const auto id = (wm::WindowId) juce::jlimit ((juce::int64) 0, (juce::int64) 0xffffffff,
                                                            e->getStringAttribute ("window").getLargeIntValue());

                if (id == wm::kNoWindow || wm.getWindow (id) == nullptr || restored.count (id) > 0)
                    continue;

                restored.insert (id);

                juce::PluginDescription desc;
                bool descOk = false;

                if (auto* d = e->getChildByName ("PLUGIN"))
                    descOk = desc.loadFromXml (*d);

                if (desc.name.isEmpty())
                    desc.name = getWindowTitle (id);

                juce::String error;
                std::unique_ptr<juce::AudioPluginInstance> instance;

                if (descOk)
                {
                    try
                    {
                        instance = createInstance (desc, error);
                    }
                    catch (...)
                    {
                        instance.reset();
                    }
                }

                if (instance == nullptr)
                {
                    MissingPlugin m;
                    m.description = desc;
                    m.saved = std::make_unique<juce::XmlElement> (*e);
                    removeMixedText (*m.saved);
                    missing[id] = std::move (m);
                    failedNames.add (desc.name.isNotEmpty() ? desc.name : "window " + juce::String ((juce::int64) id));
                    continue;
                }

                auto hosted = std::make_unique<engine::HostedPlugin> (std::move (instance));
                hosted->setCrashGuardEnabled (c.crashGuard);

                if (auto* stateEl = e->getChildByName ("STATE"))
                {
                    juce::MemoryBlock blob;

                    if (blob.fromBase64Encoding (stateEl->getAllSubText().trim()) && blob.getSize() > 0)
                    {
                        try
                        {
                            hosted->setStateBlob (blob);
                        }
                        catch (...) {}
                    }
                }

                hosted->setBypassed (e->getBoolAttribute ("bypass", false));
                hosted->setMix ((float) juce::jlimit (0.0, 1.0, finiteOr (e->getDoubleAttribute ("mix", 1.0), 1.0)));
                hosted->setGainDb ((float) juce::jlimit (-48.0, 24.0, finiteOr (e->getDoubleAttribute ("gain", 0.0), 0.0)));

                engine.addPlugin (id, std::move (hosted), -1);
                loadOrder.push_back (id);
            }
        }

        // Windows without a PLUGIN entry have nothing to show: close them.
        for (auto id : wm.getWindowIds())
            if (restored.count (id) == 0)
                wm.closeWindow (id);

        // Chain order: saved order first (unknown ids dropped), then anything the CHAIN list didn't mention.
        std::vector<wm::WindowId> fullOrder;

        for (auto id : savedOrder)
            if (restored.count (id) > 0)
                fullOrder.push_back (id);

        for (auto id : loadOrder)
            if (std::find (fullOrder.begin(), fullOrder.end(), id) == fullOrder.end())
                fullOrder.push_back (id);

        for (auto& [id, m] : missing)
            if (std::find (fullOrder.begin(), fullOrder.end(), id) == fullOrder.end())
                fullOrder.push_back (id);

        std::vector<wm::WindowId> liveOrder;

        for (auto id : fullOrder)
            if (engine.getPlugin (id) != nullptr)
                liveOrder.push_back (id);

        engine.setChainOrder (liveOrder);
        rememberMissingPositions (fullOrder);

        // Wiring (after the plugins, whose ports decide what is possible; missing ones keep their wires)
        if (auto* wiringXml = xml->getChildByName ("WIRING"))
            setCustomWiring (engine::Wiring::fromXml (*wiringXml));

        if (auto* nodes = xml->getChildByName ("WIRENODES"))
        {
            for (auto* e : nodes->getChildWithTagNameIterator ("NODE"))
            {
                const auto node = engine::parseNodeRef (e->getStringAttribute ("ref"));

                if (node.has_value() && e->hasAttribute ("x") && e->hasAttribute ("y")
                     && (! node->isPlugin() || hasWindow (node->id)))
                    setNodePosition (*node, juce::Point<float> ((float) e->getDoubleAttribute ("x"),
                                                                (float) e->getDoubleAttribute ("y")));
            }
        }

        if (auto r = engine::parseRouting (xml->getStringAttribute ("routing")))
        {
            // Without a saved wiring, wired starts from serial, not from the mode the previous rack happened to be in.
            if (*r == engine::Routing::wired && ! engine.getCustomWiring().has_value())
                engine.setRouting (engine::Routing::serial);

            engine.setRouting (*r);
        }

        setEditorSize ({ xml->getIntAttribute ("editorW", 0), xml->getIntAttribute ("editorH", 0) });

        // Macros
        const auto* macrosXml = xml->getChildByName ("MACROS");

        if (auto* bank = macros.load())
        {
            bank->fromValueTree (macrosXml != nullptr ? juce::ValueTree::fromXml (*macrosXml) : juce::ValueTree());
            bank->pluginsChanged();
            savedMacros.reset();
        }
        else
        {
            savedMacros = macrosXml != nullptr ? std::make_unique<juce::XmlElement> (*macrosXml) : nullptr;

            if (savedMacros != nullptr)
                removeMixedText (*savedMacros);
        }

        endBatch();

        for (auto id : wm.getWindowIds())
            callListeners ([id] (Listener& l) { l.windowAdded (id); });

        flush (true, true);
        refreshSnapshot (true);   // the old snapshot describes the previous rack

        if (! failedNames.isEmpty())
            post (Notification::Kind::error,
                  juce::String (failedNames.size()) + (failedNames.size() == 1 ? " plugin is" : " plugins are")
                    + " not installed: " + failedNames.joinIntoString (", ") + " (settings kept)", 10000);
    }

    //== dispatchers ============================================================================================
    bool fail (const juce::String& message)
    {
        post (Notification::Kind::error, message, 5000);
        return true;
    }

    /** Resolves the target window of a session dispatcher: explicit id:N, else the focused window. */
    std::optional<wm::WindowId> resolveTarget (const TargetArgs& t, const juce::String& dispatcher)
    {
        if (t.id.has_value())
        {
            if (! hasWindow (*t.id))
            {
                fail (dispatcher + ": there is no window id:" + juce::String ((juce::int64) *t.id));
                return std::nullopt;
            }

            return *t.id;
        }

        const auto f = wm.getFocusedWindow();

        if (f == wm::kNoWindow)
        {
            if (sender != nullptr)
                fail (dispatcher + ": no plugin is focused");

            return std::nullopt;
        }

        return f;
    }

    /** "in", "sc", "out", "id:N" or "focused", or "@RACK/NODE" with a node of another rack; reports what is wrong with it.
        A node of this rack always comes back without the rack. mayBeGone: a rack given by its id needn't exist. */
    std::optional<engine::NodeRef> resolveNode (const juce::String& text, const juce::String& dispatcher, bool mayBeGone)
    {
        if (text.startsWithChar ('@'))
        {
            const auto rackText = text.substring (1).upToLastOccurrenceOf ("/", false, false);
            const auto node = engine::parseNodeRef (text.fromLastOccurrenceOf ("/", false, false));

            if (! text.containsChar ('/') || rackText.isEmpty() || ! node.has_value() || node->isRemote())
            {
                fail (dispatcher + ": '" + text + "' is not a node of another rack (expected e.g. @Drums/id:2 or @Drums/out)");
                return std::nullopt;
            }

            const auto givenId = link::parseInstanceId (rackText);
            const auto rack = mayBeGone && givenId.has_value() && rackLink->resolve (*givenId) == link::kNoInstance
                                ? givenId : resolveRack (rackText, dispatcher);

            if (! rack.has_value())
                return std::nullopt;

            if (*rack != rackLink->getId())
                return engine::NodeRef::remote (*rack, *node);

            return resolveNode (engine::toString (*node), dispatcher, mayBeGone);
        }

        if (text.equalsIgnoreCase ("focused"))
        {
            if (const auto f = wm.getFocusedWindow(); f != wm::kNoWindow)
                return engine::NodeRef::plugin (f);

            fail (dispatcher + ": no plugin is focused");
            return std::nullopt;
        }

        const auto node = engine::parseNodeRef (text);

        if (! node.has_value())
            fail (dispatcher + ": '" + text + "' is not a node (in, sc, out, id:N or focused)");
        else if (node->isPlugin() && ! hasWindow (node->id))
            fail (dispatcher + ": there is no plugin " + engine::toString (*node));
        else
            return node;

        return std::nullopt;
    }

    /** wire FROM TO [type] / unwire FROM TO [type | all] */
    bool dispatchWire (const juce::String& d, const juce::String& args)
    {
        const auto adding = d == "wire";
        const auto tokens = splitQuoted (args, " \t,");

        if (tokens.size() < 2 || tokens.size() > 3)
            return fail (adding ? "wire: expected FROM TO [audio|sidechain|midi], e.g. \"wire in id:1\""
                                : "unwire: expected FROM TO [audio|sidechain|midi|all], e.g. \"unwire in id:1\"");

        const auto from = resolveNode (tokens[0], d, ! adding);

        if (! from.has_value())
            return true;

        const auto to = resolveNode (tokens[1], d, false);

        if (! to.has_value())
            return true;

        const auto type = engine::parseWireType (tokens[2]);
        const auto all = ! adding && (tokens.size() == 2 || tokens[2].equalsIgnoreCase ("all"));

        if (tokens.size() == 3 && ! type.has_value() && ! all)
            return fail (d + ": '" + tokens[2] + "' is not a wire type (audio, sidechain" + (adding ? " or midi)" : ", midi or all)"));

        // A wire belongs to the rack it ends in.
        if (to->isRemote())
        {
            const auto start = from->instance == to->instance ? from->withoutInstance()
                             : from->isRemote()               ? *from
                                                              : engine::NodeRef::remote (rackLink->getId(), *from);

            return forward (to->instance, d + " " + engine::toString (start) + " " + engine::toString (to->withoutInstance())
                                            + (tokens.size() == 3 ? " " + tokens[2] : juce::String()));
        }

        if (adding)
        {
            juce::String whyNot;
            const engine::Wire wire { *from, *to, type.value_or (engine::WireType::audio) };

            // What the engine can't know: the ports of the other racks and the loops through them.
            if (rackLink->isOn() && ! LinkGraph (rackLink->getRacks()).canConnect (rackLink->getId(), wire, whyNot))
                return fail ("wire: " + whyNot);

            if (! editWiring ([&] (engine::Wiring& w)
                              { return w.connect (wire, [this] (engine::NodeRef n) { return engine.getNodeCaps (n); }, &whyNot); }))
                return whyNot.isEmpty() ? true : fail ("wire: " + whyNot);      // (empty: reported already)

            return true;
        }

        const auto removed = editWiring ([&] (engine::Wiring& wiring)
        {
            bool any = false;

            for (auto t : { engine::WireType::audio, engine::WireType::sidechain, engine::WireType::midi })
                if (all || t == *type)
                    any = wiring.disconnect ({ *from, *to, t }) || any;

            return any;
        });

        if (! removed)
            return fail ("unwire: there is no " + (all ? juce::String() : juce::String (engine::toString (*type)) + " ")
                           + "wire from " + engine::toString (*from) + " to " + engine::toString (*to));

        return true;
    }

    /** wiring reset | clear | set WIRES | restore MODE [WIRES] | place NODE X Y [NODE X Y ...] | place NODE auto | arrange | lane N | lane auto */
    bool dispatchWiring (const juce::String& args)
    {
        const auto what = args.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
        const auto rest = args.fromFirstOccurrenceOf (" ", false, false).trim();

        if (rest.isEmpty() && what == "reset")
        {
            playWiring (engine.getImpliedWiring (engine::Routing::serial));
            return true;
        }

        if (rest.isEmpty() && what == "clear")
        {
            playWiring ({});
            return true;
        }

        if (rest.isEmpty() && what == "arrange")
        {
            clearNodePositions();
            reportLinkChange();
            return true;
        }

        if (what == "set")
        {
            juce::String error;
            const auto wiring = wiringFromText (rest, error);

            if (! wiring.has_value())
                return fail ("wiring set: " + error);

            if (closesLinkLoop (withoutUnknownWindows (*wiring)))
                return fail (juce::String ("wiring set: ") + kLinkLoopText);

            playWiring (*wiring);
            return true;
        }

        if (what == "restore")
        {
            WiringSnapshot snapshot;
            const auto routing = engine::parseRouting (rest.upToFirstOccurrenceOf (" ", false, false));
            const auto wires = rest.fromFirstOccurrenceOf (" ", false, false).trim();

            if (! routing.has_value())
                return fail ("wiring restore: expected a routing mode and the wires (got '" + rest + "')");

            snapshot.routing = *routing;

            if (wires.isNotEmpty())
            {
                juce::String error;
                snapshot.custom = wiringFromText (wires, error);

                if (! snapshot.custom.has_value())
                    return fail ("wiring restore: " + error);

                if (*routing == engine::Routing::wired && closesLinkLoop (withoutUnknownWindows (*snapshot.custom)))
                    return fail (juce::String ("wiring restore: ") + kLinkLoopText);
            }

            restoreWiringSnapshot (snapshot);
            return true;
        }

        if (what == "place")
        {
            const auto tokens = splitQuoted (rest, " \t,");
            const auto automatic = tokens.size() == 2 && tokens[1].equalsIgnoreCase ("auto");
            std::vector<std::pair<engine::NodeRef, std::optional<juce::Point<float>>>> places;

            // The wiring editor of another rack places all nodes with one command.
            for (int i = 0; i < juce::jmax (1, tokens.size()); i += 3)
            {
                const auto x = parseNumber (tokens[i + 1]), y = parseNumber (tokens[i + 2]);

                if (! automatic && (tokens.size() % 3 != 0 || ! x.has_value() || ! y.has_value()))
                    return fail ("wiring place: expected NODE X Y or NODE auto (got '" + rest + "')");

                const auto node = resolveNode (tokens[i], "wiring place", false);

                if (! node.has_value())
                    return true;

                if (node->isRemote())
                    return fail ("wiring place: " + tokens[i] + " is in another rack");

                places.emplace_back (*node, automatic ? std::nullopt : std::optional (juce::Point<float> ((float) *x, (float) *y)));
            }

            for (auto& [node, position] : places)
                setNodePosition (node, position);

            reportLinkChange();
            return true;
        }

        if (what == "lane")
        {
            const auto n = parseInt (rest);

            if (! rest.equalsIgnoreCase ("auto") && (! n.has_value() || *n < 0 || *n > kMaxLane))
                return fail ("wiring lane: expected a number from 0 or auto (got '" + rest + "')");

            lane = n.value_or (-1);
            rackEdited();
            return true;
        }

        return fail ("wiring: expected reset or clear, set WIRES, restore MODE [WIRES], place NODE X Y, arrange or lane N (got '"
                       + args + "'); \"exec wiring\" opens the editor");
    }

    //== other racks ============================================================================================
    static constexpr const char* kLinkLoopText = "That would create a feedback loop through another rack";

    using Reply = SessionLink::Reply;

    /** Set while a command runs whose sender wants to know how it went. */
    struct Command
    {
        bool isRemote = false;      // from another rack
        juce::String error;         // the first one
        Reply reply;                // taken by a command that another rack has to answer
        bool forwarded = false;
    };

    /** Runs the line here with its errors going to 'c'. */
    bool runCommand (Command& c, const juce::String& line)
    {
        const juce::ScopedValueSetter<Command*> current (sender, &c);
        return dispatchLine (line);
    }

    static juce::String notUnderstood (const juce::String& line)
    {
        return "'" + line.trim() + "' couldn't be run";
    }

    void dispatchTo (link::InstanceId to, const juce::String& line, const Reply& reply)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (to == link::kNoInstance || to == rackLink->getId())
        {
            if (reply == nullptr)
            {
                dispatchLine (line);
                return;
            }

            Command c;
            c.reply = reply;
            const auto handled = runCommand (c, line);

            if (! c.forwarded)
                reply (c.error.isNotEmpty() ? juce::Result::fail (c.error)
                                            : handled ? juce::Result::ok() : juce::Result::fail (notUnderstood (line)));

            return;
        }

        const auto finish = reply != nullptr ? reply : Reply ([this] (juce::Result r)
        {
            if (r.failed())
                fail (r.getErrorMessage());
        });

        if (const auto whyNot = whyNotFromOtherRack (line); whyNot.isNotEmpty())
            finish (juce::Result::fail (whyNot));
        else
            rackLink->send (to, line, finish);
    }

    /** Sends a command on; its answer goes to whoever sent the current one. */
    bool forward (link::InstanceId to, const juce::String& line)
    {
        if (sender == nullptr)
        {
            dispatchTo (to, line, {});
            return true;
        }

        if (sender->isRemote)
            return fail ("A command from another rack can't be sent on");

        sender->forwarded = true;
        dispatchTo (to, line, sender->reply);
        return true;
    }

    /** on @RACK DISPATCHER ARGS */
    bool dispatchOn (const juce::String& args)
    {
        bool quoted = false;
        int end = 0;

        while (end < args.length() && (quoted || ! juce::String (" \t,").containsChar (args[end])))
            if (args[end++] == '"')
                quoted = ! quoted;

        auto rack = args.substring (0, end).removeCharacters ("\"");
        const auto line = args.substring (end + 1).trim();

        if (rack.startsWithChar ('@'))
            rack = rack.substring (1);

        if (rack.isEmpty() || line.isEmpty())
            return fail ("on: expected a rack and a dispatcher, e.g. \"on @Drums bypass id:2\"");

        const auto to = resolveRack (rack, "on");

        if (! to.has_value())
            return true;

        if (const auto whyNot = whyNotFromOtherRack (line); whyNot.isNotEmpty())
            return fail ("on: " + whyNot);

        if (*to != rackLink->getId())
            return forward (*to, line);

        dispatchLine (line);
        return true;
    }

    /** A rack by its id or its name; reports what is wrong with it. */
    std::optional<link::InstanceId> resolveRack (const juce::String& text, const juce::String& dispatcher)
    {
        const auto wanted = text.trim();

        if (const auto id = link::parseInstanceId (wanted))
        {
            if (const auto rack = rackLink->resolve (*id); rack != link::kNoInstance)
                return rack;
        }
        else
        {
            std::vector<link::InstanceId> found;

            for (auto& r : rackLink->getRacks())
                if (r.name.equalsIgnoreCase (wanted))
                    found.push_back (r.id);

            if (found.size() == 1)
                return found.front();

            if (found.size() > 1)
            {
                fail (dispatcher + ": several racks are called '" + wanted + "' (rackname gives one another name)");
                return std::nullopt;
            }
        }

        fail (dispatcher + ": there is no rack '" + wanted + "' in the project"
                + (rackLink->isStarted() && ! rackLink->isOn() ? " (rack:link is off)" : ""));
        return std::nullopt;
    }

    /** Whether hearing this wiring closes a feedback loop through other racks (that isn't there already). */
    bool closesLinkLoop (const engine::Wiring& wiring) const
    {
        if (! rackLink->isOn() || ! rackLink->hasOthers())
            return false;

        auto racks = rackLink->getRacks();
        const auto before = LinkGraph (racks).findVictims();

        for (auto& r : racks)
            if (r.isSelf)
                r.wiring = wiring;

        const auto after = LinkGraph (racks).findVictims();
        return ! std::includes (before.begin(), before.end(), after.begin(), after.end());
    }

    static juce::String cleanRackName (const juce::String& name)
    {
        return name.replaceCharacters ("\"\t\r\n", "'   ").trim().substring (0, kMaxRackNameLength).trimEnd();
    }

    /** The name or the lane was changed. */
    void rackEdited()
    {
        snapshotDirty = true;
        rackLink->changed();
        projectChanged();
        reportLinkChange();
    }

    /** For what no other listener call tells: at once, the link does it with some delay (and only if it is started). */
    void reportLinkChange()
    {
        callListeners ([] (Listener& l) { l.linkChanged(); });
    }

    /** Tells the host, not in the middle of whatever is going on. */
    void projectChanged()
    {
        if (owner.onProjectChanged == nullptr || restoring || projectChangePosted)
            return;

        projectChangePosted = juce::MessageManager::callAsync ([this, flag = alive]
        {
            if (! *flag)
                return;

            projectChangePosted = false;

            if (owner.onProjectChanged != nullptr)
                owner.onProjectChanged();
        });
    }

    void setTrackProperties (const std::optional<juce::String>& name, std::optional<juce::Colour> colour)
    {
        if (! juce::MessageManager::existsAndIsCurrentThread())
        {
            juce::MessageManager::callAsync ([this, flag = alive, name, colour]
            {
                if (*flag)
                    setTrackProperties (name, colour);
            });
            return;
        }

        const auto newName = cleanRackName (name.value_or (juce::String()));
        const auto newColour = colour.value_or (juce::Colour()).withAlpha (colour.has_value() ? 1.0f : 0.0f);

        if (newName == trackName && newColour == trackColour)
            return;

        trackName = newName;
        trackColour = newColour;
        rackLink->changed();
        reportLinkChange();
    }

    //== SessionLink::Client ====================================================================================
    RackInfo describeRack() const override
    {
        RackInfo r;
        r.name = ownName.isNotEmpty() ? ownName : trackName;
        r.ownName = ownName.isNotEmpty();
        r.colour = trackColour;
        r.instrument = instrument;
        r.lane = lane;
        r.routing = engine.getRouting();
        r.wiring = engine.getEffectiveWiring();
        r.custom = engine.getCustomWiring();
        r.totalLatency = engine.getTotalLatency();
        r.renamed = reopenedNodes;

        if (engine.isPrepared())
        {
            r.sampleRate = engine.getSampleRate();
            r.maxBlockSize = engine.getMaxBlockSize();
        }

        const auto add = [&] (engine::NodeRef ref) -> RackNode&
        {
            RackNode n;
            n.ref = ref;
            n.caps = engine.getNodeCaps (ref);
            n.arrival = engine.getArrivalLatency (ref);
            n.outLatency = engine.getNodeLatency (ref);
            n.position = getNodePosition (ref);
            r.nodes.push_back (std::move (n));
            return r.nodes.back();
        };

        add (engine::NodeRef::in());

        if (! instrument)
            add (engine::NodeRef::sidechain());

        for (auto id : fullChainOrder())
        {
            auto& n = add (engine::NodeRef::plugin (id));
            n.name = getWindowTitle (id);

            if (const auto it = missing.find (id); it != missing.end())
            {
                n.missing = true;
                n.manufacturer = it->second.description.manufacturerName;
            }
            else if (const auto* p = engine.getPlugin (id))
            {
                n.manufacturer = p->getDescription().manufacturerName;
                n.bypassed = p->isBypassed();
                n.crashed = p->hasCrashed();
                n.latency = p->getLatencySamples();
            }
        }

        add (engine::NodeRef::out());
        return r;
    }

    bool isLoading() const override
    {
        const juce::ScopedLock sl (pendingLock);
        return restoring || pendingState != nullptr;
    }

    void renameRemoteNodes (const SessionLink::NodeMap& names) override
    {
        const auto rename = [&names] (engine::NodeRef& n)
        {
            if (const auto it = names.find (n); it != names.end())
                n = it->second;
        };

        beginBatch();

        if (const auto custom = engine.getCustomWiring(); custom.has_value())
        {
            engine::Wiring wiring;

            for (auto w : custom->getWires())
            {
                rename (w.from);
                wiring.connect (w, [] (engine::NodeRef) { return engine::NodeCaps { true, true, true, true, true }; });
            }

            engine.setWiring (wiring);
        }

        for (auto& closed : closedPlugins)
            if (closed.wires.has_value())
                for (auto* wires : { &closed.wires->wires, &closed.wires->bridges })
                    for (auto& w : *wires)
                        rename (w.from);

        chainDirty = true;
        endBatch();
        flush (false, false);
        projectChanged();
    }

    /** Behaves like the same line typed here, but for the errors, which go back. */
    juce::Result runRemoteCommand (link::InstanceId, const juce::String& line) override
    {
        if (isLoading())
            return juce::Result::fail ("The other rack is still loading");

        if (const auto whyNot = whyNotFromOtherRack (line); whyNot.isNotEmpty())
            return juce::Result::fail (whyNot);

        Command c;
        c.isRemote = true;
        const auto handled = runCommand (c, line);

        if (c.error.isNotEmpty() || ! handled)
            return juce::Result::fail (c.error.isNotEmpty() ? c.error : notUnderstood (line));

        projectChanged();
        rackLink->update();     // whoever gets the answer finds the result in the snapshot
        return juce::Result::ok();
    }

    void linkChanged() override     { reportLinkChange(); }

    void startRescan()
    {
        const auto& c = config->get();
        catalog->setExtraSearchPaths (c.scanPaths);
        catalog->setScanTimeoutSeconds (c.scanTimeoutSeconds);
        catalog->startScan (true);
        post (Notification::Kind::info, "Rescanning plugins...", 3000);
    }

    bool uiCommand (const juce::String& dispatcher, const juce::String& args)
    {
        bool handled = false;

        callListeners ([&] (Listener& l)
        {
            if (! handled)
                handled = l.uiCommand (dispatcher, args);
        });

        return handled;
    }

    bool dispatch (const juce::String& dispatcherIn, const juce::String& argsIn)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        const auto d = dispatcherIn.trim().toLowerCase();
        const auto args = argsIn.trim();

        if (d.isEmpty())
            return false;

        if (d == "killactive" || d == "closewindow")
        {
            const auto t = splitTarget (args);

            if (auto id = resolveTarget (t, d))
                closeWindow (*id);

            return true;
        }

        if (d == "reopenclosed")
            return reopenClosed();

        if (d == "load" || d == "loadfloat")
        {
            if (args.isEmpty())
                return fail (d + ": which plugin? (e.g. \"" + d + " Pro-Q 4\")");

            const auto desc = catalog->findPlugin (args);

            if (! desc.has_value())
                return fail ("No plugin matches '" + args + "'");

            LoadOptions options;

            if (d == "loadfloat")
                options.floating = true;

            loadPlugin (*desc, options, nullptr);
            return true;
        }

        if (d == "bypass")
        {
            const auto t = splitTarget (args);
            const auto mode = t.rest.toLowerCase();

            if (! t.id.has_value() && (mode == "all" || mode == "none"))
            {
                for (auto id : engine.getPluginIds())
                    if (auto* p = engine.getPlugin (id))
                        p->setBypassed (mode == "all");

                chainChanged();
                return true;
            }

            if (mode.isNotEmpty())
                return fail ("bypass: expected nothing, all, none or id:N (got '" + t.rest + "')");

            if (auto id = resolveTarget (t, d))
            {
                if (auto* p = engine.getPlugin (*id))
                {
                    p->setBypassed (! p->isBypassed());
                    chainChanged();
                }
            }

            return true;
        }

        if (d == "mix" || d == "gain")
        {
            const auto t = splitTarget (args);
            const auto value = d == "mix" ? parseNumber (t.rest, "%") : parseNumber (t.rest, "db");

            if (! value.has_value())
                return fail (d == "mix" ? "mix: expected a percentage 0..100 (got '" + t.rest + "')"
                                        : "gain: expected a value in dB (got '" + t.rest + "')");

            if (auto id = resolveTarget (t, d))
            {
                if (auto* p = engine.getPlugin (*id))
                {
                    if (d == "mix")
                        p->setMix ((float) juce::jlimit (0.0, 100.0, *value) / 100.0f);
                    else
                        p->setGainDb ((float) *value);

                    chainChanged();
                }
            }

            return true;
        }

        if (d == "routing")
        {
            const auto mode = args.toLowerCase();
            std::optional<engine::Routing> r;

            if (mode == "next" || mode == "prev")
            {
                constexpr int numModes = (int) engine::Routing::wired + 1;
                const auto current = (int) engine.getRouting();
                r = (engine::Routing) ((current + (mode == "next" ? 1 : numModes - 1)) % numModes);
            }
            else
            {
                r = engine::parseRouting (mode);
            }

            if (! r.has_value())
                return fail ("routing: expected serial, parallel, workspaces, wired, next or prev (got '" + args + "')");

            if (*r != engine.getRouting())
            {
                syncEngineWorkspaces();
                engine.setRouting (*r);
                chainChanged();
                projectChanged();
            }

            return true;
        }

        if (d == "wire" || d == "unwire")
            return dispatchWire (d, args);

        if (d == "wiring")
            return dispatchWiring (args);

        if (d == "on")
            return dispatchOn (args);

        if (d == "rackname")
        {
            ownName = cleanRackName (args.unquoted());
            rackEdited();
            return true;
        }

        if (d == "showplugin")
        {
            const auto id = parseIdToken (args.upToFirstOccurrenceOf (" ", false, false));

            if (! id.has_value())
                return fail ("showplugin: expected id:N (got '" + args + "')");

            if (! hasWindow (*id))
                return fail ("showplugin: there is no window id:" + juce::String ((juce::int64) *id));

            if (missing.count (*id) > 0)
                return fail (getWindowTitle (*id) + " is not installed");

            return uiCommand (d, args) || fail ("showplugin: " + getWindowTitle (*id) + " can't be shown at the moment");
        }

        if (d == "chainmove")
        {
            const auto t = splitTarget (args);
            const auto delta = parseInt (t.rest);

            if (! delta.has_value())
                return fail ("chainmove: expected +1, -1 or a number of positions (got '" + t.rest + "')");

            if (auto id = resolveTarget (t, d))
                if (engine.getPlugin (*id) != nullptr && engine.moveInChain (*id, *delta))
                    chainChanged();

            return true;
        }

        if (d == "chainorder")
        {
            juce::StringArray tokens;
            tokens.addTokens (args, ", ", {});
            tokens.removeEmptyStrings();

            std::vector<wm::WindowId> order;

            for (auto& token : tokens)
            {
                auto n = parseIdToken (token);

                if (! n.has_value())
                    if (auto i = parseInt (token); i.has_value() && *i > 0)
                        n = (wm::WindowId) *i;

                if (! n.has_value())
                    return fail ("chainorder: '" + token + "' is not a window id");

                order.push_back (*n);
            }

            std::vector<wm::WindowId> live;

            for (auto id : order)
                if (engine.getPlugin (id) != nullptr)
                    live.push_back (id);

            if (live != engine.getChainOrder())
                if (! engine.setChainOrder (live))
                    return fail ("chainorder: the list must contain every plugin exactly once");

            rememberMissingPositions (order);
            chainChanged();
            return true;
        }

        if (d == "chainfocus")
        {
            const auto delta = parseInt (args.isEmpty() ? juce::String ("+1") : args);

            if (! delta.has_value())
                return fail ("chainfocus: expected +1 or -1 (got '" + args + "')");

            const auto order = fullChainOrder();

            if (order.empty() || *delta == 0)
                return true;

            const auto n = (int) order.size();
            const auto it = std::find (order.begin(), order.end(), wm.getFocusedWindow());
            int index;

            if (it == order.end())
                index = *delta > 0 ? 0 : n - 1;
            else
                index = (((int) (it - order.begin()) + *delta) % n + n) % n;

            wm.focusWindow (order[(size_t) index]);
            return true;
        }

        if (d == "learn")
        {
            auto* bank = macros.load();

            if (bank == nullptr)
                return fail ("learn: macros are not available");

            const auto t = splitTarget (args);
            const auto mode = t.rest.toLowerCase();

            if (mode == "cancel" || mode == "stop")
            {
                bank->cancelLearn();
                learnAnnounced = false;
                post (Notification::Kind::info, "Macro learn cancelled", 2500);
                return true;
            }

            int macro = -1;

            if (mode.isNotEmpty())
            {
                const auto m = parseMacroIndex (mode);

                if (! m.has_value())
                    return fail ("learn: expected a macro number 1..64 or cancel (got '" + t.rest + "')");

                macro = *m;
            }

            bank->startLearn (macro);
            learnAnnounced = true;
            post (Notification::Kind::info,
                  "Learn: move a parameter on any plugin to map it to "
                    + (macro >= 0 ? "Macro " + juce::String (macro + 1) : juce::String ("the next free macro")),
                  8000);
            return true;
        }

        if (d == "unmap")
        {
            auto* bank = macros.load();

            if (bank == nullptr)
                return fail ("unmap: macros are not available");

            const auto m = parseMacroIndex (args);

            if (! m.has_value())
                return fail ("unmap: expected a macro number 1..64 (got '" + args + "')");

            bank->unmap (*m);
            return true;
        }

        if (d == "reload")
        {
            config->reload();
            return true;
        }

        if (d == "rescan")
        {
            startRescan();
            return true;
        }

        if (d == "notify")
        {
            post (Notification::Kind::info, args);
            return true;
        }

        if (d == "exec")
        {
            const auto command = args.upToFirstOccurrenceOf (" ", false, false).trim().toLowerCase();

            if (command == "scan" || command == "rescan")
            {
                startRescan();
                return true;
            }

            if (uiCommand ("exec", args))
                return true;

            fail ("exec: '" + args + "' is not a TileRack command (shell commands are not run)");
            return false;
        }

        // Window-manager dispatchers. A trailing id:N (from frame buttons / menus) focuses that window first;
        // focuswindow takes id:N as its own argument.
        auto wmArgs = args;

        if (d != "focuswindow")
        {
            const auto t = splitTarget (args);

            if (t.id.has_value() && wm.getWindow (*t.id) != nullptr)
            {
                if (isWmDispatcher (d))
                {
                    wm.focusWindow (*t.id);
                    wmArgs = t.rest;
                }
            }
        }

        const auto result = wm.dispatch (d, wmArgs);

        if (result.handled)
        {
            if (result.error.isNotEmpty())
                fail (result.error);

            return true;
        }

        if (uiCommand (d, args))
            return true;

        post (Notification::Kind::error, "Unknown dispatcher '" + d + "'", 5000);
        return false;
    }

    static bool isWmDispatcher (const juce::String& d)
    {
        static const juce::StringArray names { "movefocus", "movewindow", "swapwindow", "togglefloating", "setfloating",
                                               "settiled", "fullscreen", "pseudo", "togglesplit", "swapsplit",
                                               "resizeactive", "moveactive", "centerwindow", "movetoworkspace",
                                               "movetoworkspacesilent", "togglegroup", "changegroupactive",
                                               "moveintogroup", "moveoutofgroup", "bringactivetotop", "layoutmsg" };
        return names.contains (d);
    }

    bool dispatchLine (const juce::String& lineIn)
    {
        const auto [dispatcher, args] = splitLine (lineIn);
        return dispatch (dispatcher, args);
    }

    void runExecOnceIfNeeded()
    {
        if (execOnceDone)
            return;

        execOnceDone = true;

        if (stateRestored || wm.getNumWindows() > 0 || ! missing.empty())
            return;

        {
            const juce::ScopedLock sl (pendingLock);

            if (pendingState != nullptr)
                return;
        }

        // A copy: a line may reload the config ("exec-once = reload"), which replaces the list being iterated.
        const auto lines = config->get().execOnce;

        for (auto& line : lines)
            dispatchLine (line);
    }

    /** Sizes from a saved state are untrusted: a huge editor would allocate a huge wallpaper image. */
    void setEditorSize (wm::Point size)
    {
        const wm::Point clamped { juce::jlimit (0, kMaxEditorWidth, size.x), juce::jlimit (0, kMaxEditorHeight, size.y) };

        if (clamped.x != editorSize.x || clamped.y != editorSize.y)
        {
            editorSize = clamped;
            snapshotDirty = true;
        }
    }

    //== macros =================================================================================================
    void setMacroBank (engine::MacroBank* bank)
    {
        auto* old = macros.load();

        if (old == bank)
            return;

        if (old != nullptr)
        {
            old->onMappingChanged = std::move (previousMappingCallback);
            previousMappingCallback = nullptr;
            macros = nullptr;
            old->setEngine (nullptr);
        }

        if (bank == nullptr)
            return;

        bank->setEngine (&engine);
        previousMappingCallback = std::move (bank->onMappingChanged);
        bank->onMappingChanged = [this] (int macro) { mappingChanged (macro); };
        macros = bank;

        if (savedMacros != nullptr)
        {
            bank->fromValueTree (juce::ValueTree::fromXml (*savedMacros));
            savedMacros.reset();
        }

        bank->pluginsChanged();
    }

    void mappingChanged (int macro)
    {
        if (previousMappingCallback != nullptr)
            previousMappingCallback (macro);

        auto* bank = macros.load();

        if (bank != nullptr && learnAnnounced && ! bank->isLearning())
        {
            const auto m = bank->getMapping (macro);

            if (m.window != wm::kNoWindow)
            {
                learnAnnounced = false;
                post (Notification::Kind::success, "Macro " + juce::String (macro + 1) + " -> " + getWindowTitle (m.window)
                                                     + ": " + m.parameterName, 4000);
            }
        }

        chainChanged();
    }

    //== audio ==================================================================================================
    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                  juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept
    {
        captureTransport (playHead);

        if (auto* bank = macros.load())
            bank->pushToHostedParameters();

        engine.process (io, sidechain, midi, playHead, isNonRealtime);
    }

    void captureTransport (juce::AudioPlayHead* playHead) noexcept
    {
        if (playHead == nullptr)
        {
            transportValid = false;
            return;
        }

        const auto pos = playHead->getPosition();

        if (! pos.hasValue())
        {
            transportValid = false;
            return;
        }

        transportPlaying = pos->getIsPlaying();

        if (auto bpm = pos->getBpm())
            transportBpm = *bpm;

        if (auto ppq = pos->getPpqPosition())
            transportPpq = *ppq;

        if (auto sig = pos->getTimeSignature())
        {
            transportNum = sig->numerator;
            transportDen = sig->denominator;
        }

        transportValid = true;
    }

    TransportInfo getTransport() const noexcept
    {
        TransportInfo t;
        t.valid = transportValid.load();
        t.playing = transportPlaying.load();
        t.bpm = transportBpm.load();
        t.ppqPosition = transportPpq.load();
        t.timeSigNumerator = transportNum.load();
        t.timeSigDenominator = transportDen.load();
        return t;
    }

    //==========================================================================================================
    RackSession& owner;
    const bool instrument;
    InstanceFactory* const factory;

    juce::SharedResourcePointer<cfg::ConfigManager> config;
    juce::SharedResourcePointer<catalog::PluginCatalog> catalog;

    engine::RackEngine engine;
    wm::WindowManager wm;
    std::atomic<engine::MacroBank*> macros { nullptr };
    std::function<void (int)> previousMappingCallback;
    std::unique_ptr<juce::XmlElement> savedMacros;      // macros of a restored state while no bank is attached
    bool learnAnnounced = false;

    std::map<wm::WindowId, MissingPlugin> missing;
    std::vector<ClosedPlugin> closedPlugins;            // oldest first, at most kMaxClosedPlugins
    std::map<wm::WindowId, int> engineWorkspaces;
    std::map<engine::NodeRef, juce::Point<float>> nodePositions;    // of the wiring editor
    std::set<wm::WindowId> crashReported;

    // This rack among the others of the project (SessionLink)
    std::unique_ptr<SessionLink> rackLink;              // always there, until the session is destroyed
    juce::String ownName, trackName;                    // the user's (saved), the host's
    juce::Colour trackColour;                           // transparent = unknown
    int lane = -1;                                      // in the wiring editor, -1 = none
    std::vector<std::pair<engine::NodeRef, engine::NodeRef>> reopenedNodes;  // old and new node of reopened plugins
    bool hasIdentity = false;                           // a state was applied, so the id isn't up for grabs any more
    bool restoring = false;
    bool projectChangePosted = false;
    std::vector<int> lastPluginLatencies;               // as last seen by the timer
    Command* sender = nullptr;                          // of the command that is running, if it wants to know the outcome

    juce::Array<Listener*> listeners;
    int batchDepth = 0;
    bool layoutDirty = false, chainDirty = false;

    std::atomic<bool> stateRestored { false };
    bool execOnceDone = false;
    wm::Point editorSize;
    juce::NamedValueSet uiMemory;

    juce::CriticalSection pendingLock;
    std::unique_ptr<juce::MemoryBlock> pendingState;     // setState from another thread, not applied yet
    std::uint64_t pendingGeneration = 0;
    juce::MemoryBlock lastBuiltState;                    // the fallback snapshot (guarded by pendingLock)
    bool snapshotDirty = false;                          // message thread: the rack changed since the snapshot
    juce::uint32 lastSnapshotMs = 0, lastPluginAskMs = 0;

    std::atomic<bool> transportValid { false }, transportPlaying { false };
    std::atomic<double> transportBpm { 0.0 }, transportPpq { 0.0 };
    std::atomic<int> transportNum { 4 }, transportDen { 4 };

    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>> (true);
};

//==============================================================================
RackSession::RackSession (bool isInstrumentVariant, InstanceFactory* factoryForTests)
    : impl (std::make_unique<Impl> (*this, isInstrumentVariant, factoryForTests))
{
    impl->config->addListener (this);
}

RackSession::~RackSession()
{
    impl->config->removeListener (this);
    impl->listeners.clear();

    impl->setMacroBank (nullptr);

    // Destroy the plugins while the engine and the window manager still exist (no listeners are left to notify).
    impl->wm.onChange = nullptr;
    impl->engine.onLatencyChanged = nullptr;
    onLatencyChanged = nullptr;
    onProjectChanged = nullptr;
    impl->rackLink.reset();

    for (auto id : impl->engine.getPluginIds())
        impl->engine.removePlugin (id).reset();
}

wm::WindowManager& RackSession::getWindowManager() noexcept        { return impl->wm; }
engine::RackEngine& RackSession::getEngine() noexcept              { return impl->engine; }
catalog::PluginCatalog& RackSession::getCatalog() noexcept         { return *impl->catalog; }
const cfg::Config& RackSession::getConfig() const noexcept         { return impl->config->get(); }
cfg::ConfigManager& RackSession::getConfigManager() noexcept       { return *impl->config; }
bool RackSession::isInstrumentVariant() const noexcept             { return impl->instrument; }

void RackSession::setMacroBank (engine::MacroBank* bank)           { impl->setMacroBank (bank); }
engine::MacroBank* RackSession::getMacroBank() const noexcept      { return impl->macros.load(); }

juce::Result RackSession::loadPlugin (const juce::PluginDescription& desc, const LoadOptions& options, wm::WindowId* newId)
{
    return impl->loadPlugin (desc, options, newId);
}

void RackSession::closeWindow (wm::WindowId id)                    { impl->closeWindow (id); }
void RackSession::closeAllWindows()                                { impl->closeAllWindows(); }

engine::HostedPlugin* RackSession::getPlugin (wm::WindowId id) const
{
    return impl->engine.getPlugin (id);
}

bool RackSession::isMissing (wm::WindowId id) const
{
    return impl->missing.count (id) > 0;
}

juce::String RackSession::getMissingDescription (wm::WindowId id) const
{
    const auto it = impl->missing.find (id);

    if (it == impl->missing.end())
        return {};

    return describeForUser (it->second.description) + " (not installed)";
}

juce::String RackSession::getWindowTitle (wm::WindowId id) const   { return impl->getWindowTitle (id); }

engine::Wiring RackSession::getWiring() const                      { return impl->engine.getEffectiveWiring(); }

bool RackSession::editWiring (const std::function<bool (engine::Wiring&)>& fn)
{
    return impl->editWiring (fn);
}

RackSession::WiringSnapshot RackSession::getWiringSnapshot() const { return impl->getWiringSnapshot(); }
void RackSession::restoreWiringSnapshot (const WiringSnapshot& s)  { impl->restoreWiringSnapshot (s); }

std::optional<juce::Point<float>> RackSession::getNodePosition (engine::NodeRef node) const
{
    return impl->getNodePosition (node);
}

void RackSession::setNodePosition (engine::NodeRef node, std::optional<juce::Point<float>> position)
{
    impl->setNodePosition (node, position);
}

void RackSession::clearNodePositions()
{
    impl->clearNodePositions();
}

void RackSession::startLink (const juce::String& groupKeyForTests) { impl->rackLink->start (groupKeyForTests); }
void RackSession::stopLink()                                       { impl->rackLink->stop(); }
bool RackSession::isLinkOn() const noexcept                        { return impl->rackLink->isOn(); }
bool RackSession::isLinked() const noexcept                        { return impl->rackLink->hasOthers(); }
link::InstanceId RackSession::getLinkId() const noexcept           { return impl->rackLink->getId(); }
std::vector<RackInfo> RackSession::getLinkedRacks() const          { return impl->rackLink->getRacks(); }
void RackSession::setLinkFastPolling (bool fast)                   { impl->rackLink->setFastPolling (fast); }

void RackSession::dispatchTo (link::InstanceId to, const juce::String& line, std::function<void (juce::Result)> reply)
{
    impl->dispatchTo (to, line, reply);
}

juce::String RackSession::getRackName() const                      { return impl->rackLink->getOwnName(); }

void RackSession::setTrackProperties (const std::optional<juce::String>& name, std::optional<juce::Colour> colour)
{
    impl->setTrackProperties (name, colour);
}

bool RackSession::hasIncomingCrossWires() const
{
    const auto wiring = impl->engine.getEffectiveWiring();
    return std::any_of (wiring.getWires().begin(), wiring.getWires().end(), [] (const engine::Wire& w) { return w.from.isRemote(); });
}

bool RackSession::dispatch (const juce::String& dispatcher, const juce::String& args)
{
    return impl->dispatch (dispatcher, args);
}

bool RackSession::dispatchLine (const juce::String& line)          { return impl->dispatchLine (line); }
void RackSession::runExecOnceIfNeeded()                            { impl->runExecOnceIfNeeded(); }

void RackSession::getState (juce::MemoryBlock& dest)               { impl->getState (dest); }
void RackSession::setState (const void* data, int sizeInBytes)     { impl->setState (data, sizeInBytes); }
bool RackSession::wasStateRestored() const noexcept                { return impl->stateRestored.load(); }

juce::NamedValueSet& RackSession::getUiMemory() noexcept          { return impl->uiMemory; }
wm::Point RackSession::getEditorSize() const noexcept              { return impl->editorSize; }
void RackSession::setEditorSize (wm::Point size)                   { impl->setEditorSize (size); }

void RackSession::prepare (double sampleRate, int maxBlockSize, int mainInputChannels, int sidechainChannels,
                           bool nonRealtime)
{
    impl->rackLink->prepare (sampleRate, maxBlockSize);     // first: the engine asks for the latencies
    impl->engine.prepare (sampleRate, maxBlockSize, mainInputChannels, sidechainChannels, nonRealtime);
}

void RackSession::release()                                        { impl->engine.release(); }

void RackSession::process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain,
                           juce::MidiBuffer& midi, juce::AudioPlayHead* playHead, bool isNonRealtime) noexcept
{
    impl->process (io, sidechain, midi, playHead, isNonRealtime);
}

TransportInfo RackSession::getTransport() const noexcept           { return impl->getTransport(); }
int RackSession::getLatencySamples() const noexcept                { return impl->engine.getTotalLatency(); }

void RackSession::addListener (Listener* l)                        { impl->listeners.addIfNotAlreadyThere (l); }
void RackSession::removeListener (Listener* l)                     { impl->listeners.removeAllInstancesOf (l); }
void RackSession::postNotification (Notification n)                { impl->postNotification (n); }

void RackSession::configReloaded (const cfg::Config& c)            { impl->configReloaded (c); }

} // namespace tr
