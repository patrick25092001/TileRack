// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Config.h"

// The default tilerack.conf. Kept in several raw literals because MSVC limits a single string literal to ~16 KB.
// Plain ASCII on purpose (the file is written as-is on first run).

namespace tr::cfg
{

namespace
{

const char* const header = R"conf(# ======================================================================================
#
#    _   _ _                     _
#   | |_(_) | ___ _ __ __ _  ___| | __
#   | __| | |/ _ \ '__/ _` |/ __| |/ /
#   | |_| | |  __/ | | (_| | (__|   <
#    \__|_|_|\___|_|  \__,_|\___|_|\_\
#
#   tilerack.conf - a hyprland.conf for your plugin rack
#
# ======================================================================================
#
# If you have used Hyprland, you already know this file: same syntax, same sections,
# same binds, same animation curves. TileRack hosts your VST3 plugins and tiles their
# editor windows like Hyprland tiles your terminals.
#
# * This file is shared by every TileRack instance (effect and instrument). Save it and
#   all open instances reload it instantly - no restart, just like Hyprland.
# * Mistakes never break anything: the bad line keeps its default and a red banner
#   tells you the line number. Unknown options only produce a warning.
# * Open it from inside TileRack with ALT + C (Ctrl+S saves, the banner shows errors).
# * Reset to factory defaults: delete this file, TileRack writes a fresh one.
#
# Syntax (a Hyprland subset):
#   # comment                     ## is a literal '#' inside a value
#   $var = value                  define a variable, use it later as $var
#   section { key = value }       sections nest: decoration { shadow { ... } }
#   section:key = value           inline form, e.g. general:gaps_in = 8
#   source = ~/my-binds.conf      include another file (relative to this folder)
#
# Booleans: true/false, yes/no, on/off, 1/0
# Colours:  rgba(RRGGBBAA)  rgb(RRGGBB)  0xAARRGGBB  rgba(r, g, b, 0..1)  rgb(r, g, b)
# Gradients: up to 10 colours separated by spaces, optional angle: "rgb(..) rgb(..) 45deg"
#
# Not used by TileRack (accepted silently, so you can paste bits of your hyprland.conf):
#   monitor, env, input:kb_*, decoration:blur, *opacity*, plugin, xwayland, cursor,
#   gestures, ecosystem, debug


################
### MONITORS ###
################

# There is exactly one monitor: the TileRack editor. Resize the plugin window (bottom
# right corner) and everything re-tiles. "monitor = ..." lines are ignored.


#################
### VARIABLES ###
#################

# Why ALT and not SUPER? On Windows the SUPER (Win) key belongs to the OS: Win+letter
# opens system things and a lone Win press pops up the Start menu. SUPER binds are
# accepted, but they are unreliable inside a DAW. ALT works everywhere.
# Windows also owns ALT+TAB and ALT+F4, so TileRack never binds those.
# Tools that register system-wide hotkeys (PowerToys Run and Copilot: ALT+SPACE, GPU
# overlays: ALT+F1, ALT+Z ...) get their keys before any plugin does. If a bind does
# nothing, another program owns that combo: pick a different key below.
$mainMod = ALT


#####################
### LOOK AND FEEL ###
#####################

general {
    # gaps between windows (gaps_in) and between windows and the edges (gaps_out)
    gaps_in = 5
    gaps_out = 20

    border_size = 2

    # the focused window's border (gradient + angle) and everyone else's
    col.active_border = rgba(33ccffee) rgba(00ff99ee) 45deg
    col.inactive_border = rgba(595959aa)

    # dwindle (binary splits, Hyprland's default) or master (one big window + a stack)
    layout = dwindle

    # drag the gap/border between windows to resize them
    resize_on_border = true
    # extra grab area (px) around floating windows' borders
    extend_border_grab_area = 15

    # a lone window fills the whole desktop without gaps and border
    no_gaps_when_only = false
}

decoration {
    rounding = 10

    # darken the borders and title bars of unfocused windows
    dim_inactive = false
    dim_strength = 0.15

    shadow {
        enabled = true
        range = 20
        render_power = 3
        color = rgba(1a1a1aee)
    }
}
)conf";

const char* const animationsAndLayouts = R"conf(
animations {
    enabled = true

    # Hyprland's default curves. bezier = NAME, X0, Y0, X1, Y1
    # Built in: "default" (0, 0.75, 0.15, 1) and "linear". https://easings.net helps.
    bezier = easeOutQuint, 0.23, 1, 0.32, 1
    bezier = easeInOutCubic, 0.65, 0.05, 0.36, 1
    bezier = linear, 0, 0, 1, 1
    bezier = almostLinear, 0.5, 0.5, 0.75, 1
    bezier = quick, 0.15, 0, 0.1, 1

    # animation = NAME, ONOFF, SPEED, CURVE[, STYLE]     SPEED is in ds (1 ds = 100 ms)
    # Children inherit from their parent: windowsIn/windowsOut/windowsMove -> windows -> global,
    # fadeIn/fadeOut -> fade -> global, border/borderangle -> global, workspaces -> global.
    animation = global, 1, 10, default
    animation = border, 1, 5.39, easeOutQuint
    animation = windows, 1, 4.79, easeOutQuint
    animation = windowsIn, 1, 4.1, easeOutQuint, popin 87%
    animation = windowsOut, 1, 1.49, linear, popin 87%
    animation = fade, 1, 3.03, quick
    animation = workspaces, 1, 3.5, easeOutQuint, slide

    # rotate the gradient of the focused border forever (Hyprland rice classic):
    # animation = borderangle, 1, 100, linear, loop
    # vertical workspace switching:
    # animation = workspaces, 1, 3.5, easeOutQuint, slidevert
}

# Dwindle: every new window splits the focused one in two (wiki: Dwindle Layout)
dwindle {
    # ALT + P makes a window "pseudotiled": it keeps its natural size, centred in its tile.
    # Great for plugins with fixed-size editors.
    pseudotile = yes

    # keep each split's direction once it is made (ALT + J flips it). With "no" the
    # direction follows the tile's shape on every re-layout.
    preserve_split = yes

    # 0 = new window goes where the mouse is (right/bottom without a mouse position),
    # 1 = always left/top, 2 = always right/bottom
    force_split = 0

    # the cursor's position inside the target picks the edge the new window opens on
    smart_split = false

    # 1.0 = even splits, 0.1 .. 1.9 gives the first window less/more
    default_split_ratio = 1.0

    # split side by side when width > height * this
    split_width_multiplier = 1.0
}

# Master: one (or more) big "master" windows plus a stack (wiki: Master Layout).
# Switch any workspace between dwindle and master with ALT + T.
master {
    # where new windows go: master, slave or inherit
    new_status = master
    # new stack windows go on top of the stack
    new_on_top = false
    # size of the master area (0..1)
    mfact = 0.55
    # left, right, top, bottom or center
    orientation = left
}


#############
### INPUT ###
#############

input {
    # 1 = focus follows the mouse (hover a plugin to focus it), 0 = click to focus
    follow_mouse = 1

    # Hyprland's mouse binds live on SUPER, which no app uses. Here they live on ALT, and
    # plugins use ALT + click / drag / wheel themselves (reset a knob, fine adjust ...).
    # false = the mouse binds at the end of this file only act on TileRack's own parts
    #         (title bar, border, gaps, empty desktop); inside a plugin's editor the
    #         plugin gets the click.
    # true  = Hyprland behaviour: ALT + drag anywhere moves / resizes the window.
    mouse_binds_over_plugins = false
}

binds {
    # at most one mouse-wheel bind per this many milliseconds, so one swipe on a touchpad
    # or a free-spinning wheel switches one workspace, not five
    scroll_event_delay = 300
}


############
### MISC ###
############

misc {
    # desktop colour behind the windows (the soft wallpaper glow is drawn on top of it)
    background_color = rgb(11111b)

    # your own wallpaper (png/jpg), empty = TileRack's procedural one
    wallpaper =

    # hide the logo + hint shown on an empty workspace
    disable_hyprland_logo = false
    disable_splash_rendering = false
}

# Groups: several plugins share one tile as tabs. ALT + G turns the focused window into
# a group; ALT + W / ALT + SHIFT + W switch tabs; ALT + CTRL + SHIFT + arrow moves a
# window into the neighbouring group; ALT + SHIFT + G takes it out again.
group {
    # a plugin loaded while a grouped window has the focus becomes a new tab of that
    # group (false = it splits the tile like any other window)
    auto_group = true

    groupbar {
        enabled = true
        height = 22
        col.active = rgb(33ccff)
        col.inactive = rgb(45475a)
    }
}
)conf";

const char* const rackAndBar = R"conf(

############
### RACK ###
############

# TileRack's own section: everything about hosting plugins.
rack {
    # audio routing for new sessions (switch any time from the bar or with "routing next"):
    #   serial     - one chain, left to right in chain order
    #   parallel   - every plugin gets the input, outputs are latency-aligned and summed
    #   workspaces - one serial chain per workspace, the chains run in parallel
    #   wired      - your own wires, drawn in the wiring editor (ALT + N)
    routing = serial

    # hyprbars-style title bars (name, latency, bypass/float/fullscreen/close buttons)
    titlebars = true
    titlebar_height = 26

    # how plugin editors fill their tiles:
    #   auto   - resize resizable editors, centre fixed-size ones
    #   resize - always try to resize the editor to the tile
    #   center - never resize, centre the editor
    #   scale  - scale the editor to fit (sharp at 100%, can blur others)
    fit = auto

    # fixed-size editors start pseudotiled (natural size, centred in the tile)
    auto_pseudo = true

    # new plugins go right after the focused one in the chain (false = end of the chain)
    insert_after_focused = true

    # once you have your own wiring, a new plugin is spliced in after the one it follows
    # (false = it arrives without wires)
    auto_wire = true

    # all TileRack instances in the project know each other: see every rack in the wiring editor
    # and wire plugins across tracks (false = this rack keeps to itself)
    link = true

    # least delay of wires between racks, in samples (0 = automatic: one audio block)
    # raise it if the wiring editor shows such a wire as "late"
    link_latency = 0

    # extra VST3 folders, separated by ; (C:\Program Files\Common Files\VST3 is always scanned)
    # scan_paths = D:\VST3; ~/Plugins
    scan_paths =

    # seconds a plugin may take to scan before it is marked as failed
    scan_timeout = 60

    # a plugin that crashes is switched off instead of taking the DAW down
    crash_guard = true

    # number of workspaces (1..10); there is also the special workspace (ALT + S)
    workspaces = 9

    # UI font (monospace looks best)
    font = Cascadia Mono
}


###########
### BAR ###
###########

# A waybar-like bar with "islands". Modules:
#   workspaces  workspace pills (click to switch, scroll to cycle)
#   window      focused plugin name + manufacturer
#   chain       the signal chain: IN > Pro-Q 4 > Pro-C 3 > OUT (click a name to focus it)
#               (with your own wiring: how many plugins are wired, click to open the editor)
#   routing     serial / parallel / workspaces / wired (click to cycle), and how many racks the
#               project has, if there are more (click to see them all in the wiring editor)
#   layout      dwindle / master of this workspace (click to toggle)
#   latency     total latency in ms     cpu     load of the hosted plugins
#   tempo       host tempo + play state scan     plugin scan progress (only while scanning)
#   buttons     launcher, rack, config and help
bar {
    enabled = true
    position = top
    height = 32
    modules_left = workspaces, window
    modules_center = chain
    modules_right = routing, latency, cpu, tempo, buttons
}


####################
### WINDOW RULES ###
####################

# windowrule = RULE, class:REGEX, title:REGEX
#   class = plugin manufacturer, title = plugin name (regular expressions)
#   RULES: float, tile, workspace N [silent], workspace special, size W H, center,
#          pseudo, fullscreen, maximize, group, nofocus
#
# windowrule = float, title:^(Spire)$
# windowrule = workspace 2 silent, class:^(iZotope)$
# windowrule = pseudo, class:^(kiloHearts)$
# windowrule = size 900 600, title:^(Serum 2)$
# windowrule = workspace special, title:^(Ozone 12)


#################
### AUTOSTART ###
#################

# exec-once = DISPATCHER ARGS runs when a NEW, empty TileRack instance opens for the first
# time (never when a project is restored). Shell commands are not run.
#
# exec-once = load FabFilter Pro-Q 4
# exec-once = load FabFilter Pro-C 3
# exec-once = routing serial
)conf";

const char* const keybindings = R"conf(

###################
### KEYBINDINGS ###
###################

# bind = MODS, KEY, DISPATCHER[, ARGS]
#   MODS: SHIFT, CTRL, ALT, SUPER (combine with spaces: $mainMod SHIFT), may be empty
#   binde = repeats while held, bindm = mouse drag, unbind = MODS, KEY removes a bind
#   ALT + H (or ALT + F1) shows every bind.

# launcher (wofi-like), rack, wiring editor, help, config
bind = $mainMod, RETURN, exec, launcher
bind = $mainMod, D, exec, launcher
bind = $mainMod, R, exec, rack
bind = $mainMod, N, exec, wiring
# the wiring editor with the racks of all tracks
bind = $mainMod SHIFT, N, exec, wiring project
bind = $mainMod, H, exec, help
bind = $mainMod, F1, exec, help
bind = $mainMod, C, exec, config
bind = $mainMod SHIFT, R, reload

# windows. Closing a plugin is not final: mainMod + SHIFT + T reopens the last closed
# one with all its settings (the last 10 are kept until the project is closed).
bind = $mainMod, Q, killactive
bind = $mainMod SHIFT, T, reopenclosed
bind = $mainMod, V, togglefloating
bind = $mainMod, F, fullscreen, 0
bind = $mainMod, M, fullscreen, 1
bind = $mainMod, P, pseudo
bind = $mainMod, J, togglesplit
bind = $mainMod, T, setlayout, toggle
bind = $mainMod, U, focuscurrentorlast

# audio: bypass the focused plugin, move it / focus along the chain
bind = $mainMod, B, bypass
bind = $mainMod, comma, chainmove, -1
bind = $mainMod, period, chainmove, +1
bind = $mainMod, bracketleft, chainfocus, -1
bind = $mainMod, bracketright, chainfocus, +1

# groups (tabs)
bind = $mainMod, G, togglegroup
bind = $mainMod SHIFT, G, moveoutofgroup
bind = $mainMod, W, changegroupactive, f
bind = $mainMod SHIFT, W, changegroupactive, b

# move the focused window into the neighbour's group with mainMod + CTRL + SHIFT + arrow keys
bind = $mainMod CTRL SHIFT, left, moveintogroup, l
bind = $mainMod CTRL SHIFT, right, moveintogroup, r
bind = $mainMod CTRL SHIFT, up, moveintogroup, u
bind = $mainMod CTRL SHIFT, down, moveintogroup, d

# move focus with mainMod + arrow keys
bind = $mainMod, left, movefocus, l
bind = $mainMod, right, movefocus, r
bind = $mainMod, up, movefocus, u
bind = $mainMod, down, movefocus, d

# move windows with mainMod + SHIFT + arrow keys
bind = $mainMod SHIFT, left, movewindow, l
bind = $mainMod SHIFT, right, movewindow, r
bind = $mainMod SHIFT, up, movewindow, u
bind = $mainMod SHIFT, down, movewindow, d

# resize with mainMod + CTRL + arrow keys (repeats while held)
binde = $mainMod CTRL, left, resizeactive, -40 0
binde = $mainMod CTRL, right, resizeactive, 40 0
binde = $mainMod CTRL, up, resizeactive, 0 -40
binde = $mainMod CTRL, down, resizeactive, 0 40

# switch workspaces with mainMod + [1-9]
bind = $mainMod, 1, workspace, 1
bind = $mainMod, 2, workspace, 2
bind = $mainMod, 3, workspace, 3
bind = $mainMod, 4, workspace, 4
bind = $mainMod, 5, workspace, 5
bind = $mainMod, 6, workspace, 6
bind = $mainMod, 7, workspace, 7
bind = $mainMod, 8, workspace, 8
bind = $mainMod, 9, workspace, 9

# move the focused window to a workspace with mainMod + SHIFT + [1-9]
bind = $mainMod SHIFT, 1, movetoworkspace, 1
bind = $mainMod SHIFT, 2, movetoworkspace, 2
bind = $mainMod SHIFT, 3, movetoworkspace, 3
bind = $mainMod SHIFT, 4, movetoworkspace, 4
bind = $mainMod SHIFT, 5, movetoworkspace, 5
bind = $mainMod SHIFT, 6, movetoworkspace, 6
bind = $mainMod SHIFT, 7, movetoworkspace, 7
bind = $mainMod SHIFT, 8, movetoworkspace, 8
bind = $mainMod SHIFT, 9, movetoworkspace, 9

# special workspace (scratchpad): park a plugin there, summon it with mainMod + S
bind = $mainMod, S, togglespecialworkspace
bind = $mainMod SHIFT, S, movetoworkspace, special

# scroll through existing workspaces with mainMod + scroll
bind = $mainMod, mouse_down, workspace, e+1
bind = $mainMod, mouse_up, workspace, e-1

# move/resize windows with mainMod + LMB/RMB and dragging
bindm = $mainMod, mouse:272, movewindow
bindm = $mainMod, mouse:273, resizewindow
)conf";

} // namespace

juce::String Config::defaultConfigText()
{
    juce::String text;
    text << header << animationsAndLayouts << rackAndBar << keybindings;
    return text;
}

} // namespace tr::cfg
