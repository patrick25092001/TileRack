// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The tiling window manager model (docs/SPEC.md section 3): workspaces, windows, focus, dwindle + master layouts,
// floating, fullscreen, pseudotiling, groups (tabbed windows), the special workspace, Hyprland dispatchers, mouse
// helpers and state. Pure logic and fully unit-tested (Tests/unit/wm); the UI only reads computePlacements().
//
// Coordinates: logical pixels in the DesktopView's local space. The "monitor" is the whole DesktopView; the desktop
// area is the monitor minus the reserved edges (the bar), like Hyprland's monitor + layer-shell exclusive zones.

#include "WmSettings.h"

#include <functional>
#include <map>
#include <memory>

namespace tr::wm
{

/** What the session knows about a plugin when it opens a window for it. */
struct WindowSpec
{
    juce::String title;                         // plugin name ("Pro-Q 4"); matched by rules as "title"
    juce::String klass;                         // manufacturer ("FabFilter"); matched by rules as "class"
    Point preferredSize;                        // natural frame size (editor + decorations); {0,0} = unknown
    bool resizable = true;                      // the plugin editor can take any size
    std::optional<WorkspaceId> workspace;       // default: the active workspace (special if it is visible)
    std::optional<bool> floating;               // overrides rules
    std::optional<bool> pseudo;                 // overrides rules / auto-pseudo
    bool focus = true;                          // focus the new window
    bool autoGroup = true;                      // false: never joins the focused window's group through
                                                // group:auto_group (a "group" window rule still applies)
    std::optional<Point> cursor;                // cursor (desktop coords) for dwindle's split side
    WindowId forcedId = kNoWindow;              // reuse an id (state restore / tests); must be unused
};

struct Window
{
    WindowId id = kNoWindow;
    WorkspaceId workspace = 1;
    juce::String title, klass;
    bool floating = false;
    bool pseudo = false;
    FullscreenMode fullscreen = FullscreenMode::none;
    Rect floatingBounds;                        // desktop coords; empty until first floated
    Point preferredSize;
    bool resizable = true;
    GroupId group = kNoGroup;
};

struct Group
{
    GroupId id = kNoGroup;
    std::vector<WindowId> members;              // tab order
    int active = 0;                             // index into members; only the active member is in the layout
};

/** Where and how the UI shows one window. */
struct Placement
{
    WindowId id = kNoWindow;
    bool visible = false;                       // false: hidden workspace, inactive group member, special hidden
    Rect frame;                                 // native frame bounds (title bar + editor), border drawn outside
    Rect cell;                                  // the tile cell the frame sits in: frame + border ring for tiled windows
                                                // (larger for pseudo), monitor/desktop for fullscreen, == frame for floating
    WorkspaceId workspace = 1;
    bool floating = false, pseudo = false, focused = false;
    FullscreenMode fullscreen = FullscreenMode::none;
    int zOrder = 0;                             // higher = above; tiled < floating < focused floating < fullscreen
    bool drawBorder = true;                     // false for fullscreen(0) and noGapsWhenOnly singles
    std::vector<WindowId> groupMembers;         // empty if not grouped (else all members, tab order)
    int groupActive = -1;
};

/** A draggable boundary between tiles (gap), from hitTestSplit. */
struct SplitHandle
{
    WorkspaceId workspace = 1;
    LayoutKind layout = LayoutKind::dwindle;
    int nodeId = -1;                            // dwindle split node, or master: -1 = mfact boundary, >= 0 stack index
    bool horizontalBoundary = false;            // true: boundary is a horizontal line, dragging changes y
    Rect box;                                   // the area the ratio applies to
    Rect gapRect;                               // the gap region (for the resize cursor)
};

struct DropTarget
{
    WindowId target = kNoWindow;                // window under the cursor (kNoWindow = empty workspace / nothing)
    DropZone zone = DropZone::none;
    Rect highlight;                             // area to highlight (half of target cell for edges, cell for center)
};

//==============================================================================
class WindowManager
{
public:
    WindowManager();
    ~WindowManager();

    //== configuration ===========================================================================================
    void setSettings (const WmSettings&);
    const WmSettings& getSettings() const noexcept;

    /** monitor = whole DesktopView bounds; reserved = edges taken by the bar (exclusive zone). */
    void setMonitor (Rect monitor, juce::BorderSize<int> reserved);
    Rect getMonitorArea() const noexcept;
    Rect getDesktopArea() const noexcept;       // monitor minus reserved

    /** The mouse position in desktop coordinates (nullopt: not over the desktop). The UI keeps it up to date; a
        window that gets tiled on the visible workspace without its own WindowSpec::cursor (a loaded plugin, settiled,
        togglefloating) uses it for dwindle's force_split 0 / smart_split. Not a state change (no onChange). */
    void setCursorPosition (std::optional<Point>) noexcept;
    std::optional<Point> getCursorPosition() const noexcept;

    //== windows =================================================================================================
    /** Applies window rules, inserts into the target workspace's layouts (or floats it) and focuses it if asked. */
    WindowId createWindow (const WindowSpec&);

    /** Removes the window everywhere (layouts, group, focus history). Focus falls back to the most recently focused
        window on the same workspace. Returns false for unknown ids. */
    bool closeWindow (WindowId);

    const Window* getWindow (WindowId) const;
    std::vector<WindowId> getWindowIds() const;                     // ascending id order
    std::vector<WindowId> getWindowsOnWorkspace (WorkspaceId) const;
    int getNumWindows() const;
    const Group* getGroup (GroupId) const;

    void setTitle (WindowId, const juce::String& title);
    /** The editor's natural size changed (plugin resized itself / zoom). Affects pseudo and floating windows. */
    void setPreferredSize (WindowId, Point size, bool resizable);

    //== workspaces & focus ======================================================================================
    WorkspaceId getActiveWorkspace() const noexcept;
    WorkspaceId getPreviousWorkspace() const noexcept;
    bool isSpecialVisible() const noexcept;
    /** Workspaces holding at least one window, ascending; kSpecialWorkspace (if occupied) comes first. */
    std::vector<WorkspaceId> getOccupiedWorkspaces() const;
    LayoutKind getLayout (WorkspaceId) const;

    WindowId getFocusedWindow() const noexcept;
    /** Focuses a window; switches to its workspace (or shows special) if needed, raises floating windows, and if it
        is an inactive group member makes it the active member. */
    void focusWindow (WindowId);
    /** Most recent first, all workspaces. */
    std::vector<WindowId> getFocusHistory() const;

    //== dispatchers =============================================================================================
    struct DispatchResult
    {
        bool handled = false;                   // the dispatcher name belongs to the window manager
        bool changed = false;                   // state changed (layout needs refresh)
        juce::String error;                     // bad arguments etc. (handled stays true)
    };

    /** Hyprland dispatchers (docs/SPEC.md 3.4): movefocus, movewindow, swapwindow, togglefloating, setfloating,
        settiled, fullscreen, pseudo, togglesplit, swapsplit, resizeactive, moveactive, centerwindow, workspace,
        movetoworkspace, movetoworkspacesilent, togglespecialworkspace, togglegroup, changegroupactive, moveintogroup,
        moveoutofgroup, cyclenext, focuscurrentorlast, bringactivetotop, layoutmsg, setlayout. Unknown names return
        handled == false (the session handles killactive, load, bypass, ...). */
    DispatchResult dispatch (const juce::String& dispatcher, const juce::String& args);

    //== layout output ===========================================================================================
    /** One entry per window (hidden ones too, with visible == false), sorted by zOrder ascending. */
    std::vector<Placement> computePlacements() const;
    std::optional<Placement> getPlacement (WindowId) const;

    //== mouse helpers (desktop coordinates) =====================================================================
    /** Topmost visible window whose frame (grown by tolerance) contains p. */
    WindowId windowAt (Point p, int tolerance = 0) const;
    /** A gap between two tiled windows of the visible workspace within tolerance of p. */
    std::optional<SplitHandle> hitTestSplit (Point p, int tolerance) const;
    /** Moves the boundary so it follows p (ratios clamped to 0.05..0.95). */
    void dragSplit (const SplitHandle&, Point p);

    /** For dragging a tiled window: target under p and zone (outer 30% of each edge = that edge, else center). */
    DropTarget computeDropTarget (WindowId dragged, Point p) const;
    /** center: swap; edge: remove dragged and re-insert it on that side of the target. Floating targets ignored. */
    bool dropWindow (WindowId dragged, const DropTarget&);

    /** Floating move/resize (clamped so at least 40 px stay inside the desktop area). */
    void setFloatingBounds (WindowId, Rect);

    //== state ===================================================================================================
    juce::ValueTree toValueTree() const;
    /** Replaces the whole model (window ids preserved). Unknown/invalid entries are skipped. */
    void fromValueTree (const juce::ValueTree&);
    void clear();

    //== change tracking =========================================================================================
    /** Incremented on every state change. */
    std::uint64_t getRevision() const noexcept;
    /** Called synchronously after every change (from any mutating call). */
    std::function<void()> onChange;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WindowManager)
};

} // namespace tr::wm
