// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Small Win32 helpers shared by the UI (no-ops / fallbacks elsewhere).

#include <juce_gui_basics/juce_gui_basics.h>

namespace tr::ui::native
{

/** Rounded window region (physical px computed from the window's own size); radius <= 0 removes the region. */
void setRoundedRegion (void* hwnd, float logicalRadius, float scaleFactor);

/** Rounded window region for the rounded rect 'rect' (logical px, relative to the window; it may extend beyond the
    window when the window shows only part of it), so clipped windows keep the corners of the full shape. */
void setRoundedRegionAt (void* hwnd, juce::Rectangle<int> rect, float logicalRadius, float scaleFactor);

/** Z-order helpers for sibling child windows. */
void raiseToTop (void* hwnd);
void lowerToBottom (void* hwnd);
void placeAbove (void* hwnd, void* other);

/** A JUCE component added to the desktop and then embedded with an HWNDComponent (our EmbeddedSurface, JUCE's own
    VST3 / VST plugin view) starts as a top-level popup. When the HWNDComponent first gets a peer it un-parents the
    window (SetParent (nullptr)), which ACTIVATES a top-level popup: the new window takes the activation and keyboard
    focus from whatever the user was typing into, and the host's window loses its active state. Giving such a
    not-yet-embedded window the child style first avoids that (child windows are never activated).
    makeChildStyle: one window (only while it has no parent).
    For a hosted plugin's editor, whose view window JUCE creates in the editor's constructor but only adds to the
    editor once it is showing: take unembeddedPeerWindows() before creating the editor and pass it to
    makeNewPeerWindowsChildStyle() right after; every hidden, parentless peer window created meanwhile is fixed. */
void makeChildStyle (void* hwnd);
std::vector<void*> unembeddedPeerWindows();
void makeNewPeerWindowsChildStyle (const std::vector<void*>& before);

/** The window that has the keyboard focus on this thread (nullptr if none). */
void* getFocusWindow();

/** True if the component is on the desktop and its peer's native window still exists (a host may have destroyed
    it behind JUCE's back). */
bool hasLiveWindow (juce::Component&);

/** Gives the keyboard focus to 'hwnd' if it still exists, is visible and lies inside the window of 'root's peer.
    True if it has the focus afterwards. */
bool focusWindowIfInside (void* hwnd, juce::Component& root);

/** True if 'hwnd' is 'root' or one of its descendants. */
bool isSameOrDescendant (void* root, void* hwnd);

/** Captures what is on screen inside the top-level window that contains 'component' (native children included) by
    copying from the screen. Used by the demo/screenshot harness. Returns an invalid image on failure. */
juce::Image captureWindowOnScreen (juce::Component& component);

/** Brings the top-level window containing 'component' to the foreground (demo harness). */
void bringToForeground (juce::Component& component);

/** The top-level window that contains 'hwnd' (possibly of another process), nullptr if there is no such window. */
void* topLevelWindowOf (void* hwnd);

/** Where that window is on the screen, in logical coordinates. Empty if it is gone. */
juce::Rectangle<int> getWindowBounds (void* hwnd);

/** Makes a top-level window owned by another one (possibly of another process): it stays above it, is minimised with
    it, and Windows destroys it together with its owner (see PeerDestroyGuard). Doesn't activate anything. */
void setOwnerWindow (juce::Component& window, void* owner);
void* getOwnerWindow (juce::Component& window);

/** The user can see the window the component is in (false: the host has hidden it). */
bool isWindowVisible (juce::Component&);

/** For a window the user asked for: shows the top-level window containing 'component' above the others and activates
    it. Unlike bringToForeground it leaves the window's always-on-top state alone. */
void activateWindow (juce::Component& component);

/** Keeps the native surfaces (and the hosted plugin views inside them) alive when the window of a component's peer
    is destroyed before the component is. A VST3 host closing TileRack's editor first destroys the wrapper's window
    (DestroyWindow takes every child window with it) and deletes the editor only afterwards; the plugin views would
    then be gone before IPlugView::removed(). On WM_DESTROY of that window, the child windows of this module's JUCE
    peers are hidden and un-parented, so their owners can still tear them down in the right order (or re-parent them
    when the component gets a new peer). Follows the component's peer by itself. No-op elsewhere.
    onDestroy: called at the end of that, inside WM_DESTROY (don't delete the component there). */
class PeerDestroyGuard
{
public:
    explicit PeerDestroyGuard (juce::Component&, std::function<void()> onDestroy = {});
    ~PeerDestroyGuard();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE (PeerDestroyGuard)
};

} // namespace tr::ui::native
