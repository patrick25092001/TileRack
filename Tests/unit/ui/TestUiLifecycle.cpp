// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Review fixes in the UI (pre-release code review): teardown order of overlays and native surfaces, binds deferred
// out of the input hook, overlay close requests, editor size clamp, DPI propagation into embedded windows, mouse
// binds over plugin editors. These tests create hidden native windows only (nothing is shown on screen).

#include "unit/session/SessionTestUtils.h"
#include "PluginEditor.h"
#include "ui/Animator.h"
#include "ui/EmbeddedSurface.h"
#include "ui/FrameContent.h"
#include "ui/NativeWindowing.h"
#include "ui/Overlays.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

using namespace tr::test;

namespace
{
    using sessiontest::pumpMessages;

    /** Records how it was destroyed: still on the desktop means its EmbeddedSurface outlived it. */
    struct ProbePanel : public tr::ui::OverlayPanel
    {
        struct Record
        {
            bool destroyed = false;
            bool wasOnDesktopWhenDestroyed = false;
        };

        explicit ProbePanel (Record& r) : record (r) {}

        ~ProbePanel() override
        {
            record.destroyed = true;
            record.wasOnDesktopWhenDestroyed = isOnDesktop();
        }

        juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> area) const override   { return area; }

        Record& record;
    };

    /** A processor + editor on a temp data directory with the default config (the user's files stay untouched). */
    struct EditorRig
    {
        EditorRig()
        {
            sessiontest::writeCatalogCache (dir.dir.getChildFile ("plugins.xml"), {});
            config->setTextForTesting (tr::cfg::Config::defaultConfigText());
            processor = std::make_unique<TileRackProcessor>();
        }

        ~EditorRig()
        {
            editor.reset();
            processor.reset();
        }

        /** In a hidden window of its own (like a host's, minus showing it): toasts and overlays need a peer. */
        TileRackEditor& open()
        {
            editor = std::make_unique<TileRackEditor> (*processor);
            editor->addToDesktop (0);
            return *editor;
        }

        tr::RackSession& session()      { return processor->getSession(); }

        sessiontest::TempDataDir dir;
        juce::SharedResourcePointer<tr::cfg::ConfigManager> config;
        std::unique_ptr<TileRackProcessor> processor;
        std::unique_ptr<TileRackEditor> editor;
    };

    constexpr int kVk2 = 0x32, kVkR = 0x52;
}

//==============================================================================
TEST_CASE ("ui/overlays/destroying the host with a closed panel destroys the surface before the panel")
{
    // lifecycle-1: the editor closes the open overlay right before its OverlayHost dies; the buried panel must not be
    // freed while its EmbeddedSurface still references it.
    ProbePanel::Record first, second;

    {
        auto host = std::make_unique<tr::ui::OverlayHost>();
        host->setBounds (0, 0, 300, 200);

        host->show (std::make_unique<ProbePanel> (first), "first");
        host->show (std::make_unique<ProbePanel> (second), "second");   // buries 'first'
        CHECK (host->isOpen());
        host->close();                                                   // buries 'second'
        CHECK (! host->isOpen());
        CHECK (! first.destroyed);
        CHECK (! second.destroyed);

        host.reset();   // no message loop in between: both are still in the graveyard
    }

    CHECK (first.destroyed);
    CHECK (second.destroyed);
    CHECK_MSG (! first.wasOnDesktopWhenDestroyed, "panel destroyed before its surface");
    CHECK_MSG (! second.wasOnDesktopWhenDestroyed, "panel destroyed before its surface");
}

TEST_CASE ("ui/overlays/destroying the host with an open panel")
{
    ProbePanel::Record record;

    {
        tr::ui::OverlayHost host;
        host.setBounds (0, 0, 300, 200);
        host.show (std::make_unique<ProbePanel> (record), "open");
    }

    CHECK (record.destroyed);
    CHECK (! record.wasOnDesktopWhenDestroyed);
}

//==============================================================================
TEST_CASE ("ui/editor/key binds dispatch after the input hook returned")
{
    // native-1 / lifecycle-2: the hook only decides; the dispatcher runs from the message loop (a plugin's hook may be
    // on the stack below ours, and 'reload' replaces the bind list being matched).
    EditorRig rig;
    auto& editor = rig.open();
    auto& handler = editor.getInputHandler();
    auto& wm = rig.session().getWindowManager();

    const auto before = wm.getActiveWorkspace();
    CHECK (handler.hookKeyDown (kVk2, tr::cfg::modAlt, false));            // ALT+2 = workspace 2
    CHECK_EQ (wm.getActiveWorkspace(), before);                            // not inside the hook
    pumpMessages (50);
    CHECK_EQ (wm.getActiveWorkspace(), 2);

    // An unbound combo is not swallowed and dispatches nothing.
    CHECK (! handler.hookKeyDown (kVk2, tr::cfg::modCtrl | tr::cfg::modShift | tr::cfg::modSuper, false));

    // A plain repeat of a 'bind' is swallowed but doesn't dispatch again.
    CHECK (handler.hookKeyDown (0x31, tr::cfg::modAlt, false));            // ALT+1
    CHECK (handler.hookKeyDown (kVk2, tr::cfg::modAlt, true));             // held ALT+2: ignored
    pumpMessages (50);
    CHECK_EQ (wm.getActiveWorkspace(), 1);

    // ALT+SHIFT+R = reload, with a workspace switch queued behind it. The reload replaces the config while the queue
    // runs; the queue holds copies, so the second dispatcher still runs.
    CHECK (handler.hookKeyDown (kVkR, tr::cfg::modAlt | tr::cfg::modShift, false));
    CHECK (handler.hookKeyDown (0x33, tr::cfg::modAlt, false));            // ALT+3
    pumpMessages (50);
    CHECK_EQ (wm.getActiveWorkspace(), 3);
    CHECK (! rig.session().getConfig().binds.empty());
}

TEST_CASE ("ui/editor/a panel's close request only closes that panel")
{
    // lifecycle-4: runAndClose closes its panel first and then dispatches, which may open another overlay.
    EditorRig rig;
    auto& editor = rig.open();
    auto& overlay = editor.getOverlayHost();

    editor.openOverlay ("rack");
    REQUIRE (overlay.getOpenName() == "rack");
    auto* rack = overlay.getPanel();
    REQUIRE (rack != nullptr);
    const auto closeRack = rack->requestClose;
    REQUIRE (closeRack != nullptr);

    closeRack();                                            // what runAndClose ("exec", "launcher") does first ...
    CHECK (! overlay.isOpen());
    editor.runDispatcher ("exec", "launcher");              // ... then the dispatch opens the launcher
    CHECK_EQ (overlay.getOpenName(), juce::String ("launcher"));

    pumpMessages (50);
    CHECK_EQ (overlay.getOpenName(), juce::String ("launcher"));

    // A late close request of the old panel leaves the new one alone.
    closeRack();
    pumpMessages (30);
    CHECK_EQ (overlay.getOpenName(), juce::String ("launcher"));

    // The launcher's own request closes it.
    overlay.getPanel()->requestClose();
    CHECK (! overlay.isOpen());
}

TEST_CASE ("ui/editor/an absurd saved editor size opens clamped")
{
    // state-5 (editor half): setSize bypasses the resize limits.
    EditorRig rig;
    rig.session().setEditorSize ({ 200000, 200000 });
    auto& editor = rig.open();
    CHECK_LE (editor.getWidth(), 7680);
    CHECK_LE (editor.getHeight(), 4320);
    CHECK_GE (editor.getWidth(), 720);
    CHECK_GE (editor.getHeight(), 420);
}

//==============================================================================
TEST_CASE ("ui/frame/mouse binds can tell the plugin's UI from the frame decorations")
{
    // hyprland-2: with input:mouse_binds_over_plugins = false, ALT + click / drag / wheel on the plugin's own UI goes
    // to the plugin; the title bar and the holder background around a small editor stay TileRack's.
    sessiontest::RigOptions options;
    options.specs = { { .name = "Knobs", .hasEditor = true, .editorWidth = 400, .editorHeight = 300 } };
    sessiontest::Rig rig (options);

    const auto id = rig.load ("Knobs");
    REQUIRE (id != tr::wm::kNoWindow);

    tr::ui::FrameContent frame (*rig.session, id);
    frame.setBounds (0, 0, 800, 600);
    frame.fitEditor();

    REQUIRE (frame.getHostedEditor() != nullptr);

    // The frame has no parent, so its screen space is its own: a fixed 400 x 300 editor centred below the
    // decorations of an 800 x 600 frame.
    const auto deco = frame.getDecorationHeight();
    const juce::Point<int> centre (400, deco + (600 - deco) / 2);

    CHECK (frame.isOverHostedEditor (centre));
    CHECK (frame.isOverHostedEditor (centre + juce::Point<int> (190, 140)));
    CHECK (! frame.isOverHostedEditor ({ 400, juce::jmax (1, deco / 2) }));     // title bar
    CHECK (! frame.isOverHostedEditor (centre + juce::Point<int> (215, 0)));    // holder background beside it
    CHECK (! frame.isOverHostedEditor ({ 4, 596 }));
    CHECK (! frame.isOverHostedEditor ({ 2000, 2000 }));

    frame.deleteHostedEditor();
    CHECK (! frame.isOverHostedEditor (centre));
}

//==============================================================================
#if JUCE_WINDOWS

TEST_CASE ("ui/surfaces/an embedded window follows its parent's DPI scale")
{
    // native-2 / native-3: a content peer is created as a parentless popup (its scale listeners get that popup's
    // DPI), and nothing tells child windows about later scale changes of the editor's window.
    struct Probe : public juce::Component
    {
        Probe() : notifier (this, [this] (float s) { scales.push_back (s); }) {}
        std::vector<float> scales;
        juce::NativeScaleFactorNotifier notifier;
    };

    juce::Component top;
    top.setBounds (100, 100, 400, 300);
    top.addToDesktop (0);           // hidden
    auto* topPeer = top.getPeer();
    REQUIRE (topPeer != nullptr);

    Probe probe;

    {
        tr::ui::EmbeddedSurface surface (probe);
        top.addAndMakeVisible (surface);
        surface.setBounds (10, 10, 100, 80);
        REQUIRE (! probe.scales.empty());

        const auto base = (float) topPeer->getPlatformScaleFactor();
        const auto target = juce::approximatelyEqual (base, 2.0f) ? 1.25f : 2.0f;

        topPeer->setCustomPlatformScaleFactor ((double) target);
        surface.refreshScale();

        CHECK_NEAR (probe.scales.back(), target, 0.001);

        RECT r {};
        GetWindowRect (static_cast<HWND> (surface.getNativeHandle()), &r);
        CHECK_NEAR ((double) (r.right - r.left), 100.0 * target, 1.5);

        // And back.
        topPeer->setCustomPlatformScaleFactor (std::nullopt);
        surface.refreshScale();
        CHECK_NEAR (probe.scales.back(), base, 0.001);

        GetWindowRect (static_cast<HWND> (surface.getNativeHandle()), &r);
        CHECK_NEAR ((double) (r.right - r.left), 100.0 * base, 1.5);

        // Unchanged: nothing is re-sent.
        const auto count = probe.scales.size();
        surface.refreshScale();
        CHECK_EQ (probe.scales.size(), count);
    }

    top.removeFromDesktop();
}

TEST_CASE ("ui/surfaces/embedded windows survive the destruction of the editor's window")
{
    // lifecycle-3: a VST3 host destroys the wrapper window (and with it every child window) before deleting the
    // editor; the hosted plugin views inside our surfaces must still have their parent windows when they are removed.
    juce::Component top;
    top.setBounds (100, 100, 400, 300);
    top.addToDesktop (0);
    REQUIRE (top.getPeer() != nullptr);
    const auto topHwnd = static_cast<HWND> (top.getPeer()->getNativeHandle());

    juce::Component content;
    {
        tr::ui::EmbeddedSurface surface (content);
        top.addAndMakeVisible (surface);
        surface.setBounds (10, 10, 100, 80);

        const auto h = static_cast<HWND> (surface.getNativeHandle());
        REQUIRE (h != nullptr);
        CHECK (GetParent (h) == topHwnd);

        // A "plugin view" inside the surface.
        const auto pluginView = CreateWindowExW (0, L"STATIC", L"", WS_CHILD, 0, 0, 50, 50, h, nullptr, nullptr, nullptr);
        REQUIRE (pluginView != nullptr);

        {
            tr::ui::native::PeerDestroyGuard guard (top);
            top.removeFromDesktop();            // DestroyWindow on the editor's window
        }

        CHECK (IsWindow (h) != FALSE);
        CHECK (IsWindow (pluginView) != FALSE);
        CHECK (GetParent (pluginView) == h);

        DestroyWindow (pluginView);             // its owner tears it down first, while the parent still exists
    }

    CHECK (! content.isOnDesktop());
}

#endif

//==============================================================================
TEST_CASE ("ui/desktop/wheel binds: notches add up and at most one fires per delay")
{
    // hyprland-5
    using tr::ui::anim::WheelGate;

    {
        // A normal wheel: one notch fires at once, a fast spin only every 300 ms.
        WheelGate gate;
        CHECK (gate.feed (120, 0.0, 300.0));
        CHECK (! gate.feed (120, 40.0, 300.0));
        CHECK (! gate.feed (120, 80.0, 300.0));
        CHECK (gate.feed (120, 320.0, 300.0));
    }

    {
        // A touchpad swipe: many small steps make one notch.
        WheelGate gate;
        int fired = 0;

        for (int i = 0; i < 12; ++i)
            fired += gate.feed (-15, i * 8.0, 300.0) ? 1 : 0;     // 180 in total within 100 ms

        CHECK_EQ (fired, 1);
    }

    {
        // Changing direction starts over, a pause drops a partial notch.
        WheelGate gate;
        CHECK (! gate.feed (90, 0.0, 0.0));
        CHECK (! gate.feed (-90, 10.0, 0.0));
        CHECK (gate.feed (-30, 20.0, 0.0));
        CHECK (! gate.feed (100, 30.0, 0.0));
        CHECK (! gate.feed (100, 30.0 + WheelGate::kGestureGapMs + 1.0, 0.0));
        CHECK (gate.feed (20, 40.0 + WheelGate::kGestureGapMs, 0.0));
    }

    {
        // Delay 0: every full notch fires.
        WheelGate gate;
        CHECK (gate.feed (120, 0.0, 0.0));
        CHECK (gate.feed (120, 1.0, 0.0));
        CHECK (! gate.feed (0, 2.0, 0.0));
    }
}
