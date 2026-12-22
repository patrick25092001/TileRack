// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "PluginEditor.h"
#include "ui/Animator.h"
#if TILERACK_DEV_TOOLS
 #include "ui/DemoScript.h"
#endif
#include "ui/EmbeddedSurface.h"
#include "ui/NativeWindowing.h"
#include "ui/PopoutWindows.h"

namespace
{
    constexpr int kDefaultWidth = 1600;
    constexpr int kDefaultHeight = 900;
    constexpr int kMinWidth = 720, kMinHeight = 420;
    constexpr int kMaxWidth = 7680, kMaxHeight = 4320;
    constexpr int kEscapeKey = 0x1B;   // VK_ESCAPE

    /** Raises every native surface below 'root' (overlays/toasts must stay above the plugin frames). */
    void raiseSurfacesIn (juce::Component& root)
    {
        if (auto* surface = dynamic_cast<tr::ui::EmbeddedSurface*> (&root))
            surface->raiseToTop();

        for (auto* child : root.getChildren())
            raiseSurfacesIn (*child);
    }

    std::vector<tr::cfg::ConfigMessage> errorsOf (const tr::cfg::Config& config)
    {
        std::vector<tr::cfg::ConfigMessage> errors;

        for (const auto& m : config.messages)
            if (m.isError)
                errors.push_back (m);

        return errors;
    }
}

//==============================================================================
struct TileRackEditor::Impl : private tr::RackSession::Listener,
                              public tr::ui::InputHook::Handler,
                              private juce::Timer,
                              private juce::AsyncUpdater
{
    Impl (TileRackEditor& e, TileRackProcessor& p)
        : editor (e), processor (p), session (p.getSession()), desktop (session), bar (session), peerGuard (e)
    {
        theme = tr::ui::Theme::fromConfig (session.getConfig());

        editor.addAndMakeVisible (desktop);
        editor.addAndMakeVisible (bar);
        editor.addAndMakeVisible (notifications);
        editor.addChildComponent (overlay);

        desktop.onDispatch = [this] (const juce::String& d, const juce::String& a) { runDispatcher (d, a); };
        bar.onDispatch     = [this] (const juce::String& d, const juce::String& a) { runDispatcher (d, a); };
        desktop.onRestacked = [this] { raiseLayers(); };
        overlay.onClosed = [this] { overlayClosed(); };

        applyTheme();
        processor.getPopouts().setEditorOpen (true);    // a plugin has one editor only: the frames get them now
        session.addListener (this);
        desktop.syncAllWindows();

        hook = std::make_unique<tr::ui::InputHook> (editor, *this);
        hook->bringToFront();       // the restored plugins' views attach (and install their hooks) once shown
       #if TILERACK_DEV_TOOLS
        demo = tr::ui::DemoScript::createFromEnvironment (editor, session);   // dev builds only (TILERACK_DEMO)
       #endif

        startTimer (250);
    }

    ~Impl() override
    {
        stopTimer();
        cancelPendingUpdate();
        hook.reset();
       #if TILERACK_DEV_TOOLS
        demo.reset();
       #endif
        session.removeListener (this);
        overlay.close();
    }

    //==========================================================================================================
    void applyTheme()
    {
        const auto& config = session.getConfig();
        theme = tr::ui::Theme::fromConfig (config);
        desktop.setTheme (theme, config);
        bar.setTheme (theme, config);
        notifications.setTheme (theme);
        notifications.setConfigErrors (errorsOf (config));
    }

    void layout()
    {
        const auto bounds = editor.getLocalBounds();
        desktop.setBounds (bounds);
        notifications.setBounds (bounds);

        const int barHeight = (theme.barEnabled && ! barHidden) ? theme.barHeight : 0;
        auto rest = bounds;

        if (barHeight > 0)
        {
            bar.setVisible (true);
            bar.setBounds (theme.barAtTop ? rest.removeFromTop (barHeight) : rest.removeFromBottom (barHeight));
        }
        else
        {
            bar.setVisible (false);
        }

        desktop.setReservedArea (juce::BorderSize<int> (theme.barAtTop ? barHeight : 0, 0,
                                                        theme.barAtTop ? 0 : barHeight, 0));
        desktopArea = rest;
        notifications.setDesktopArea (desktopArea);
        positionOverlay();

        session.setEditorSize ({ editor.getWidth(), editor.getHeight() });
    }

    void positionOverlay()
    {
        if (auto* panel = overlay.getPanel())
            overlay.setBounds (panel->getPreferredBounds (desktopArea));
    }

    void raiseLayers()
    {
        raiseSurfacesIn (overlay);
        raiseSurfacesIn (notifications);
    }

    //== dispatching ============================================================================================
    bool runDispatcher (const juce::String& dispatcher, const juce::String& args)
    {
        if (handleUiCommand (dispatcher, args))
            return true;

        return session.dispatch (dispatcher, args);
    }

    bool handleUiCommand (const juce::String& dispatcher, const juce::String& args)
    {
        const auto name = dispatcher.trim().toLowerCase();
        const auto arg = args.trim();

        if (name == "exec")
        {
            const auto command = arg.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
            const auto rest = arg.fromFirstOccurrenceOf (" ", false, false).trim();

            if (command == "launcher" || command == "help" || command == "rack" || command == "wiring"
                 || command == "config")
            {
                const auto isOpen = overlay.isOpen() && overlay.getOpenName() == command;

                if (isOpen && command == "wiring" && rest.isNotEmpty() && overlay.getPanel() != nullptr)
                {
                    // This rack <-> all tracks; the view that is open already closes, like every other overlay.
                    if (! tr::ui::showWiringView (*overlay.getPanel(), rest))
                        closeOverlay();
                }
                else if (isOpen && rest.isEmpty())
                    closeOverlay();
                else
                    openOverlay (command, rest);

                return true;
            }

            if (command == "scan" || command == "rescan")
                return session.dispatch ("rescan", {});

            return false;
        }

        if (name == "togglebar")
        {
            barHidden = ! barHidden;
            layout();
            return true;
        }

        if (name == "closeoverlay")
        {
            closeOverlay();
            return true;
        }

        return false;
    }

    //== overlays ===============================================================================================
    void openOverlay (const juce::String& name, const juce::String& argument)
    {
        std::unique_ptr<tr::ui::OverlayPanel> panel;

        if (name == "launcher")     panel = tr::ui::createLauncherPanel (session, theme, argument);
        else if (name == "help")    panel = tr::ui::createHelpPanel (session, theme, argument);
        else if (name == "rack")    panel = tr::ui::createRackPanel (session, theme);
        else if (name == "wiring")  panel = tr::ui::createWiringPanel (session, theme, argument);
        else if (name == "config")  panel = tr::ui::createConfigPanel (session, theme);

        if (panel == nullptr)
            return;

        panel->dispatch = [this] (const juce::String& d, const juce::String& a) { runDispatcher (d, a); };

        // Closes this panel only, and right away: PanelBase::runAndClose closes first and then dispatches, which may
        // open another overlay; a deferred unconditional close would close that one instead. Closing synchronously
        // is safe from inside the panel's own handlers (OverlayHost destroys the panel asynchronously).
        panel->requestClose = [this, p = panel.get()]
        {
            if (overlay.getPanel() == p)
                closeOverlay();
        };

        overlay.show (std::move (panel), name);
        overlay.setVisible (true);
        positionOverlay();
        desktop.setOverlayActive (true);
        raiseLayers();
    }

    void closeOverlay()
    {
        if (overlay.isOpen())
            overlay.close();

        overlayClosed();
    }

    void overlayClosed()
    {
        overlay.setVisible (false);
        desktop.setOverlayActive (false);
    }

    //== session listener =======================================================================================
    void windowAdded (tr::wm::WindowId id) override
    {
        desktop.windowAdded (id);
        bar.refresh();

        // A JUCE-based plugin installs its own message hook when its view attaches; ours must stay in front of it.
        if (hook != nullptr)
            hook->bringToFront();
    }

    void windowAboutToClose (tr::wm::WindowId id) override { desktop.windowAboutToClose (id); }
    void layoutChanged() override                          { desktop.layoutChanged(); bar.refresh(); }
    void chainChanged() override                           { desktop.chainChanged(); bar.refresh(); }
    void notificationPosted (const tr::Notification& n) override
    {
        // The "Learn: move a parameter ..." instruction stays for 8 s; once learn has ended (mapped or cancelled -
        // both post their own toast) it is stale and would sit above whatever the user opens next.
        const auto* bank = session.getMacroBank();
        const auto learning = bank != nullptr && bank->isLearning();

        if (learning && ! wasLearning)
        {
            learnToastText = n.text;
        }
        else if (! learning && learnToastText.isNotEmpty())
        {
            notifications.dismiss (learnToastText);
            learnToastText.clear();
        }

        wasLearning = learning;
        notifications.post (n);
    }

    void linkChanged() override                            { bar.racksChanged(); }

    void configChanged() override
    {
        applyTheme();
        layout();
    }

    /** showplugin, mostly from another rack's wiring editor: the plugin gets the focus here, and this window comes to
        the front. */
    bool showPlugin (const juce::String& args)
    {
        const auto request = tr::ui::PopoutWindows::parseRequest (args);

        if (! request.has_value() || ! tr::ui::native::isWindowVisible (editor))
            return false;

        closeOverlay();
        session.dispatch ("focuswindow", "id:" + juce::String ((juce::int64) request->id));
        processor.getPopouts().bringToFront (editor);
        return true;
    }

    bool uiCommand (const juce::String& dispatcher, const juce::String& args) override
    {
        if (dispatcher == "showplugin")
            return showPlugin (args);

        return handleUiCommand (dispatcher, args);
    }

    //== input hook =============================================================================================
    // The hook handlers only decide whether to swallow. Dispatchers run after the hook returned (handleAsyncUpdate):
    // a hosted plugin's own message hook may be on the stack below ours, and killactive can unload that plugin's DLL;
    // and 'reload' replaces the config whose bind list is being matched here.

    /** Dispatchers of the binds matching (type filter, key, mods), copied out of the config. */
    using Dispatch = std::pair<juce::String, juce::String>;

    template <typename Predicate>
    std::vector<Dispatch> matchingBinds (Predicate&& matches) const
    {
        std::vector<Dispatch> result;

        for (const auto& bind : session.getConfig().binds)
            if (matches (bind))
                result.push_back ({ bind.dispatcher, bind.args });

        return result;
    }

    void postDispatches (std::vector<Dispatch> dispatches)
    {
        if (dispatches.empty())
            return;

        for (auto& d : dispatches)
            pendingDispatches.push_back (std::move (d));

        triggerAsyncUpdate();
    }

    void handleAsyncUpdate() override
    {
        auto closes = std::move (pendingCloses);
        pendingCloses.clear();

        for (auto* panel : closes)
            if (panel != nullptr && overlay.getPanel() == panel)
                closeOverlay();

        // FIFO across hook calls (binde repeats stay in order). A dispatcher may post more: they run on the next round.
        auto queue = std::move (pendingDispatches);
        pendingDispatches.clear();

        for (const auto& [dispatcher, args] : queue)
            runDispatcher (dispatcher, args);
    }

    bool hookKeyDown (int vk, int mods, bool isRepeat) override
    {
        const bool overlayOpen = overlay.isOpen();

        // Hiding the overlay is safe here (OverlayHost destroys the panel asynchronously).
        if (overlayOpen && vk == kEscapeKey && mods == 0)
        {
            if (overlay.getPanel()->wantsEscapeKey())
                return false;

            closeOverlay();
            return true;
        }

        // While a panel has a text field, plain keys belong to it.
        if (overlayOpen && mods == 0)
            return false;

        bool matched = false;

        auto dispatches = matchingBinds ([&] (const tr::cfg::Bind& bind)
        {
            if (bind.type == "bindm" || bind.keyCode != vk || bind.mods != mods)
                return false;

            matched = true;

            // Held keys repeat only binde binds; other repeats are swallowed so they don't leak into the plugin.
            return ! isRepeat || bind.type == "binde";
        });

        postDispatches (std::move (dispatches));
        return matched;
    }

    bool hookMouseDown (int button, int mods, juce::Point<int> screenPos) override
    {
        if (mods != 0)
        {
            // Copied: beginMouseBind changes focus, which reaches the session's listeners.
            const auto binds = matchingBinds ([&] (const tr::cfg::Bind& bind)
            {
                return bind.type == "bindm" && bind.keyCode == button && bind.mods == mods;
            });

            for (const auto& [dispatcher, args] : binds)
                if (desktop.beginMouseBind (dispatcher, button, screenPos))
                    return true;
        }

        if (overlay.isOpen() && ! overlay.getScreenBounds().contains (screenPos))
        {
            // Closing destroys a native window: never do that inside the hook callback. Only the panel that is open
            // now: if something else replaced it meanwhile, that one stays.
            pendingCloses.push_back (overlay.getPanel());
            triggerAsyncUpdate();
        }

        desktop.focusWindowAtScreenPos (screenPos);
        return false;
    }

    bool hookMouseWheel (int wheelCode, int mods, juce::Point<int> screenPos, int wheelDelta) override
    {
        auto dispatches = matchingBinds ([&] (const tr::cfg::Bind& bind)
        {
            return bind.type != "bindm" && bind.keyCode == wheelCode && bind.mods == mods;
        });

        // No bind, or over a plugin's own UI (it gets its ALT + wheel unless input:mouse_binds_over_plugins is set).
        if (dispatches.empty() || desktop.isMouseBindBlockedAt (screenPos))
            return false;

        // Swallowed either way, so the steps between two accepted ones don't leak into the plugin.
        if (wheelGate.feed (wheelDelta, juce::Time::getMillisecondCounterHiRes(),
                            (double) session.getConfig().scrollEventDelayMs))
            postDispatches (std::move (dispatches));

        return true;
    }

    //== first show =============================================================================================
    void timerCallback() override
    {
        if (! editor.isShowing())
            return;

        auto& catalog = session.getCatalog();

        if (! scanChecked)
        {
            scanChecked = true;

            if (! catalog.hasEverScanned() && ! catalog.getScanStatus().scanning)
            {
                catalog.startScan (false);
                session.postNotification ({ tr::Notification::Kind::info,
                                            "Scanning your plugins (first run) - the launcher fills up as it goes", 6000 });
            }
        }

        // exec-once needs the plugin list: wait for a first-run scan to finish.
        if (catalog.getScanStatus().scanning && ! catalog.hasEverScanned())
            return;

        session.runExecOnceIfNeeded();
        stopTimer();
    }

    //==========================================================================================================
    TileRackEditor& editor;
    TileRackProcessor& processor;
    tr::RackSession& session;
    tr::ui::Theme theme;

    tr::ui::DesktopView desktop;
    tr::ui::Bar bar;
    tr::ui::NotificationLayer notifications;
    tr::ui::OverlayHost overlay;
    tr::ui::native::PeerDestroyGuard peerGuard;     // the host may destroy our window before deleting the editor

    std::unique_ptr<tr::ui::InputHook> hook;
   #if TILERACK_DEV_TOOLS
    std::unique_ptr<tr::ui::DemoScript> demo;
   #endif

    std::vector<Dispatch> pendingDispatches;                // from the input hook, run by handleAsyncUpdate
    std::vector<tr::ui::OverlayPanel*> pendingCloses;       // click outside: close this panel if it is still open
    tr::ui::anim::WheelGate wheelGate;                      // binds:scroll_event_delay

    juce::Rectangle<int> desktopArea;
    bool barHidden = false;
    bool scanChecked = false;
    bool wasLearning = false;
    juce::String learnToastText;        // the learn instruction toast while learn is armed
};

//==============================================================================
TileRackEditor::TileRackEditor (TileRackProcessor& p)
    : AudioProcessorEditor (p)
{
    impl = std::make_unique<Impl> (*this, p);

    setWantsKeyboardFocus (true);

    // setSize bypasses the resize limits, and a damaged project may carry any size (a 200000 px desktop would make
    // the wallpaper allocate a full-size image): clamp here too, not only in the session.
    const auto saved = p.getSession().getEditorSize();
    const int w = saved.x >= kMinWidth ? juce::jmin (saved.x, kMaxWidth) : kDefaultWidth;
    const int h = saved.y >= kMinHeight ? juce::jmin (saved.y, kMaxHeight) : kDefaultHeight;

    // After the children so the resize corner sits above the desktop.
    setResizable (true, true);
    setResizeLimits (kMinWidth, kMinHeight, kMaxWidth, kMaxHeight);
    setSize (w, h);
}

TileRackEditor::~TileRackEditor()
{
    auto& popouts = impl->processor.getPopouts();
    impl.reset();
    popouts.setEditorOpen (false);      // the frames are gone
}

void TileRackEditor::paint (juce::Graphics& g)
{
    g.fillAll (impl->theme.background);
}

void TileRackEditor::resized()
{
    if (impl != nullptr)
        impl->layout();
}

bool TileRackEditor::keyPressed (const juce::KeyPress& key)
{
    // On Windows the input hook sees keys first; this only runs for keys nobody bound.
    if (key == juce::KeyPress::escapeKey && impl->overlay.isOpen())
    {
        auto* panel = impl->overlay.getPanel();

        if (panel->wantsEscapeKey())
            return panel->keyPressed (key);

        closeOverlay();
        return true;
    }

    return false;
}

bool TileRackEditor::runDispatcher (const juce::String& dispatcher, const juce::String& args)
{
    return impl->runDispatcher (dispatcher, args);
}

void TileRackEditor::openOverlay (const juce::String& name, const juce::String& argument)
{
    impl->openOverlay (name, argument);
}

void TileRackEditor::closeOverlay()
{
    impl->closeOverlay();
}

bool TileRackEditor::isOverlayOpen() const
{
    return impl->overlay.isOpen();
}

tr::ui::DesktopView& TileRackEditor::getDesktop() noexcept  { return impl->desktop; }
tr::ui::Bar& TileRackEditor::getBar() noexcept              { return impl->bar; }
tr::ui::OverlayHost& TileRackEditor::getOverlayHost() noexcept  { return impl->overlay; }
tr::ui::InputHook::Handler& TileRackEditor::getInputHandler() noexcept  { return *impl; }
