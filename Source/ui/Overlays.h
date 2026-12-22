// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Overlay panels shown above the plugin windows (docs/SPEC.md 8.6): the wofi-style launcher, the keybind cheat
// sheet, the rack (signal chain + macros) panel, the wiring editor and the config editor. Each panel lives in an
// OverlayHost, whose content sits in its own native child window raised above every frame.

#include "EmbeddedSurface.h"
#include "Theme.h"
#include "../session/RackSession.h"

namespace tr::ui
{

class OverlayPanel : public juce::Component
{
public:
    /** Bounds within the desktop area (DesktopView coordinates) - usually centred. */
    virtual juce::Rectangle<int> getPreferredBounds (juce::Rectangle<int> desktopArea) const = 0;
    /** Called once the panel is on screen (grab keyboard focus here). */
    virtual void panelOpened() {}
    /** True while Escape has something to do inside the panel (cancel a drag, close a menu): the editor then passes the
        key on instead of closing the panel. */
    virtual bool wantsEscapeKey() const { return false; }
    /** Escape etc. */
    std::function<void()> requestClose;
    /** Run a dispatcher (the editor routes it to the session / UI). */
    std::function<void (const juce::String& dispatcher, const juce::String& args)> dispatch;
};

/** Owns the active panel and its native surface. The editor positions the host at the panel's preferred bounds. */
class OverlayHost : public juce::Component
{
public:
    OverlayHost();
    ~OverlayHost() override;

    void show (std::unique_ptr<OverlayPanel>, const juce::String& name);
    void close();
    bool isOpen() const noexcept;
    juce::String getOpenName() const;       // "launcher", "help", "rack", "wiring", "config" or ""
    OverlayPanel* getPanel() const noexcept;

    std::function<void()> onClosed;

    void resized() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

//==============================================================================
/** wofi/rofi-style plugin launcher: fuzzy search over the catalog, recents first, Tab cycles All / Effects /
    Instruments / Favourites, Enter loads tiled, Shift+Enter floating, Ctrl+Enter onto a new empty workspace,
    Ctrl+F toggles favourite, ">" prefix runs dispatchers ("> togglesplit"), Escape closes. Shows scan progress and
    offers "Rescan" when the list is empty. A query that starts with @RACK loads into that rack of the project. */
std::unique_ptr<OverlayPanel> createLauncherPanel (RackSession&, const Theme&, const juce::String& initialQuery = {});

/** Keybind cheat sheet generated from the config's binds, grouped (focus / move / workspaces / rack / layout), with
    an About view (version, licence, no warranty, source, third-party credits). view "about" opens on the About view
    ("exec help about"). */
std::unique_ptr<OverlayPanel> createHelpPanel (RackSession&, const Theme&, const juce::String& view = {});

/** Signal chain editor: routing selector, rows in chain order (drag to reorder, bypass, mix, gain, latency,
    workspace badge, focus on click), totals, and the macro list (mapping, learn, clear). */
std::unique_ptr<OverlayPanel> createRackPanel (RackSession&, const Theme&);

/** Node editor for the signal flow ("exec wiring"): every plugin is a box with ports, wires are dragged between them.
    Shows what is heard now; editing in a classic routing mode turns it into the user's own wiring (Routing::wired).
    view: "project" shows all racks of the project as lanes, with the wires between them ("exec wiring project"), "rack"
    this one, "" what was shown last. */
std::unique_ptr<OverlayPanel> createWiringPanel (RackSession&, const Theme&, const juce::String& view = {});
/** Switches an open wiring editor to that view; false if it shows it already. */
bool showWiringView (OverlayPanel&, const juce::String& view);

/** Text editor for tilerack.conf with syntax colouring; Ctrl+S saves + reloads, shows parse errors live. */
std::unique_ptr<OverlayPanel> createConfigPanel (RackSession&, const Theme&);

} // namespace tr::ui
