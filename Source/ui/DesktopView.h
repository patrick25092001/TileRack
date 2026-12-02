// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The "monitor" (docs/SPEC.md 8.2): covers the whole editor. Paints the wallpaper, shadows and the Hyprland-style
// gradient borders around frames, owns one EmbeddedSurface + FrameContent per window, applies the window manager's
// placements with bezier animations, and handles mouse interaction on the desktop (dragging gaps to resize splits,
// title-bar drags to move/swap/float, mod+drag binds, focus follows mouse, splash on an empty workspace).

#include "EmbeddedSurface.h"
#include "FrameContent.h"

#include <map>

namespace tr::ui
{

class DesktopView : public juce::Component,
                    private juce::Timer
{
public:
    explicit DesktopView (RackSession&);
    ~DesktopView() override;

    void setTheme (const Theme&, const cfg::Config&);
    /** Edges covered by the bar (Hyprland exclusive zone); updates the window manager's monitor/desktop area. */
    void setReservedArea (juce::BorderSize<int>);

    //== session events (forwarded by the editor) ================================================================
    void syncAllWindows();                    // create/destroy frames to match the session's windows
    void windowAdded (wm::WindowId);
    void windowAboutToClose (wm::WindowId);   // destroys the frame (and hosted editor) synchronously
    void layoutChanged();                     // animate towards the window manager's new placements
    void chainChanged();                      // refresh title bars (bypass, latency)

    //== input (screen coordinates, from the InputHook via the editor) ==========================================
    /** Starts a mod+drag bind on the window under screenPos: "movewindow" (floating: move; tiled: drag & drop
        swap/insert) or "resizewindow" (floating: resize from the nearest corner; tiled: drag the nearest splits).
        Tracks the mouse by polling until the button is released. Returns false if there is no window there. */
    bool beginMouseBind (const juce::String& bindDispatcher, int button, juce::Point<int> screenPos);
    wm::WindowId windowAtScreenPos (juce::Point<int> screenPos) const;
    /** True if mouse binds (mod + drag / mod + wheel) must leave screenPos to the plugin: it is on a hosted editor's
        own UI and input:mouse_binds_over_plugins is off. beginMouseBind checks this itself. */
    bool isMouseBindBlockedAt (juce::Point<int> screenPos) const;
    /** Click-to-focus on a plugin's native area. */
    void focusWindowAtScreenPos (juce::Point<int> screenPos);

    /** While an overlay has the keyboard, focus-follows-mouse pauses. */
    void setOverlayActive (bool);

    FrameContent* getFrame (wm::WindowId) const;
    /** True while an animation runs (demo harness waits for settle). */
    bool isAnimating() const;

    /** Dispatchers triggered by the desktop (title bar buttons, drags, scroll) - the editor routes them. */
    std::function<void (const juce::String& dispatcher, const juce::String& args)> onDispatch;

    /** Called after frame surfaces were re-stacked (the editor re-raises overlays and notifications above them). */
    std::function<void()> onRestacked;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    /** The frame surfaces are re-parented into the editor's peer when it changes: restack them afterwards. */
    void parentHierarchyChanged() override;
    void visibilityChanged() override;

private:
    void timerCallback() override;

    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DesktopView)
};

} // namespace tr::ui
