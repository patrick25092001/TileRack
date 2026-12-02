<img src="docs/images/icon.png" alt="TileRack icon" width="96" align="right">

# TileRack

**A Hyprland-style tiling plugin rack for VST3 on Windows.**

TileRack is a VST3 plugin (plus a Standalone app) that hosts your other VST3 plugins and arranges their editor
windows the way the Hyprland tiling window manager arranges application windows: every plugin you load gets its own
tile, the layout splits automatically, and you drive everything from the keyboard
(`ALT` + key), with workspaces, a scratchpad, tabbed groups, floating and fullscreen windows, a bar, a launcher and
a hot-reloaded `hyprland.conf`-style config file. Underneath it is a regular plugin rack: the hosted plugins run as
a serial chain, in parallel, or as one chain per workspace, with latency compensation, per-plugin bypass / mix /
gain, sidechain and MIDI forwarding, and 64 macro parameters your DAW can automate.

![TileRack with four plugins tiled by the dwindle layout](docs/images/tiled-dwindle.png)

*Four plugins tiled by the dwindle layout; the focused one has the cyan-to-green gradient border. The bar shows the
workspaces (2 and 3 hold more plugins), the focused plugin, the signal chain, the routing, the latency and the CPU
load.*

TileRack is free software under the GNU Affero General Public License v3.0 or later (see [Licence](#licence)).

## Contents

- [Features](#features)
- [Requirements](#requirements)
- [Installation](#installation)
- [Quick start](#quick-start)
- [Keyboard and mouse](#keyboard-and-mouse)
- [Windows, workspaces and layouts](#windows-workspaces-and-layouts)
- [Audio](#audio)
- [The config file](#the-config-file)
- [Troubleshooting](#troubleshooting)
- [Building from source](#building-from-source)
- [Licence](#licence)

## Features

- **Two plugins and an app**: `TileRack` (audio effect: stereo in/out, optional sidechain input, MIDI in),
  `TileRack Instrument` (instrument: stereo out, MIDI in, for MIDI tracks that drive hosted synths) and the
  `TileRack` Standalone app. All three share one config file.
- **Tiling**: Hyprland's **dwindle** layout (binary splits, the default) and **master** layout (one or more big
  windows plus a stack), switchable per workspace; gaps, rounded frames, animated gradient borders, shadows.
- **Workspaces 1-9** (up to 10) plus a **special workspace** (scratchpad) that you summon on top of the current one.
- **Floating**, **fullscreen**, **maximized** and **pseudotiled** windows (a pseudotiled plugin keeps its natural
  size, centred in its tile - ideal for fixed-size editors).
- **Groups**: several plugins share one tile as tabs.
- **Keyboard first**: every action is a bind in the config file; mouse binds (`ALT` + drag) move and resize windows.
  Drag the gaps to resize splits, drag title bars to swap or re-insert tiles.
- **Launcher** (wofi-like): fuzzy plugin search with recents, favourites and filters; `>` runs any command.
- **Bar** (waybar-like): workspaces, focused plugin, the signal chain, routing, layout, latency, CPU load, host
  tempo, scan progress and buttons.
- **Rack panel**: chain order (drag to reorder), routing, per-plugin bypass / mix / gain / latency, macros.
- **Config file** in Hyprland syntax, hot reloaded by every open instance, with a built-in editor (syntax
  highlighting, live error list) and a red error banner that names the line.
- **Notifications** (Hyprland-style toasts) for loads, errors, crashes and hints.
- **Window rules** (float, workspace, size, pseudo, group, ...) matched on plugin name and manufacturer, and
  `exec-once` lines that load your default plugins into every new, empty instance.
- **Out-of-process plugin scanning** (a crashing plugin cannot take your DAW down while it is being scanned) and a
  **crash guard** that switches off a plugin that crashes while processing audio.
- **Everything is saved with your project**: plugins and their state, layout, workspaces, groups, chain order,
  routing, macro mappings and the window size. Plugins that are missing on another machine keep their settings.

## Requirements

- Windows 10 or Windows 11, 64-bit (x64).
- A 64-bit host that loads VST3 plugins - or the included Standalone app.
- The plugins you want to host must be 64-bit **VST3** plugins (VST2, AU, CLAP and LV2 are not supported).
- The UI font is Cascadia Mono (part of Windows 11); without it TileRack uses Consolas. Change it with
  `rack:font`.

**What has been tested.** TileRack 1.0.0 was tested with the Standalone app on Windows 11 (including real keyboard
and mouse input and third-party VST3 plugins), with its automated test suite, and with pluginval (Tracktion's
plugin validator) at strictness level 10 on both VST3 plugins. It is expected to
work in any VST3 host on Windows - for example Ableton Live, FL Studio, Cubase, Nuendo, REAPER, Bitwig Studio and
Studio One - but these DAWs were **not** individually tested for this release. Reports are welcome.

## Installation

### Installer (recommended)

1. Download `TileRack-1.0.0-Setup-x64.exe` (and, if you want to check it, `SHA256SUMS.txt`).
2. Run it. Setup needs administrator rights because VST3 plugins live in a system folder. It installs:
   - `TileRack.vst3` and `TileRack Instrument.vst3` into `C:\Program Files\Common Files\VST3`
   - the Standalone app (`TileRack.exe` and `TileRackScanner.exe`), `README.md`, `LICENSE` and
     `THIRD_PARTY_NOTICES.md` into the program folder (default `C:\Program Files\TileRack`), with a Start-menu
     shortcut.

   You can leave out the Standalone app or either plugin on the "Select Components" page.
3. Rescan plugins in your DAW. TileRack shows up as **TileRack** (effect, vendor "TileRack") and **TileRack
   Instrument**.

**Unsigned installer / SmartScreen.** The installer is not code-signed, so Windows SmartScreen may show "Windows
protected your PC" (unknown publisher). Click **More info**, then **Run anyway** - if you trust where you downloaded
it from. To verify the download, compare its checksum with `SHA256SUMS.txt`:

```powershell
Get-FileHash .\TileRack-1.0.0-Setup-x64.exe -Algorithm SHA256
```

**A DAW that has TileRack loaded** while you install an update: Setup offers to close it first (save your project
before you continue). A silent install (`/SILENT` or `/VERYSILENT`, e.g. from a software manager) closes such a DAW
**without asking**. Add `/NOCLOSEAPPLICATIONS` to leave it running; the files it holds are then replaced when
Windows restarts:

```powershell
.\TileRack-1.0.0-Setup-x64.exe /VERYSILENT /NOCLOSEAPPLICATIONS /NORESTART
```

Uninstall from Windows Settings > Apps (or the Start-menu entry). Your settings in `%APPDATA%\TileRack` (one folder
per Windows user) are kept; delete that folder yourself if you no longer need them.

### Manual installation (zip)

`TileRack-1.0.0-VST3-x64.zip` contains the two `.vst3` bundles. Copy `TileRack.vst3` and
`TileRack Instrument.vst3` (whole folders) into `C:\Program Files\Common Files\VST3` (needs administrator rights)
or into any other folder your DAW scans for VST3 plugins, then rescan in your DAW. Keep each bundle intact: the
plugin scanner (`TileRackScanner.exe`) lives inside it, next to the plugin binary.

## Quick start

1. Insert **TileRack** on an audio track (or **TileRack Instrument** on a MIDI / instrument track) and open its
   window. You can also start the Standalone app.
2. The first time, TileRack scans your VST3 folder in the background ("Scanning your plugins (first run)"). The
   launcher fills up as the scan goes and shows its progress.
3. Click into the TileRack window so it has the keyboard, then press **`ALT + RETURN`** (or `ALT + D`) to open the
   launcher. Type part of a plugin name (fuzzy: `proq`, `c3`, `ozmax`) and press **Enter**. Load a few more: each
   one splits the focused tile.
4. Move around with **`ALT + arrow keys`**, rearrange with **`ALT + SHIFT + arrow keys`**, switch workspaces with
   **`ALT + 1..9`**. **`ALT + H`** shows every bind, **`ALT + R`** opens the rack panel, **`ALT + C`** the config.
5. Save your DAW project - TileRack saves the whole rack with it.

![The launcher with a fuzzy query](docs/images/launcher.png)

*The launcher (`ALT + RETURN`): fuzzy search with the matched characters highlighted, the filter chip (All) at the
top right and the key hints at the bottom.*

The empty-workspace splash also shows the two most important binds. If a bind does nothing, see
[Troubleshooting](#troubleshooting).

## Keyboard and mouse

`ALT` is the main modifier (`$mainMod = ALT`): on Windows the `SUPER` (Win) key belongs to the operating system.
Binds act while the TileRack window - or a plugin inside it - has the keyboard focus; keys that are not bound go to
the plugin and your DAW as usual. While a text field (launcher, config editor) is open, binds without modifiers are
ignored so you can type, and `Escape` closes the overlay.

### Default keybinds

This is the complete default set from the default `tilerack.conf`. Every bind can be changed in the config file.
`ALT + H` (or `ALT + F1`) shows the binds of your own config, grouped and filterable:

![The keybind help](docs/images/help.png)

| Keys | Action | Config (`dispatcher, args`) |
|---|---|---|
| `ALT + RETURN` | Open / close the launcher | `exec, launcher` |
| `ALT + D` | Open / close the launcher | `exec, launcher` |
| `ALT + R` | Open / close the rack panel | `exec, rack` |
| `ALT + H` | Show all keybinds (help) | `exec, help` |
| `ALT + F1` | Show all keybinds (help) | `exec, help` |
| `ALT + C` | Open the config editor | `exec, config` |
| `ALT + SHIFT + R` | Reload the config file | `reload` |
| `ALT + Q` | Close the focused plugin | `killactive` |
| `ALT + SHIFT + T` | Reopen the last closed plugin with all its settings (the last 10 are kept until the project is closed) | `reopenclosed` |
| `ALT + V` | Toggle floating | `togglefloating` |
| `ALT + F` | Fullscreen (the whole TileRack window, no gaps or border) | `fullscreen, 0` |
| `ALT + M` | Maximize (the whole desktop area, keeps gaps and border) | `fullscreen, 1` |
| `ALT + P` | Toggle pseudotile (natural size, centred in the tile) | `pseudo` |
| `ALT + J` | Flip the split direction (dwindle) | `togglesplit` |
| `ALT + T` | Switch this workspace between dwindle and master layout | `setlayout, toggle` |
| `ALT + U` | Focus the previously focused plugin | `focuscurrentorlast` |
| `ALT + B` | Bypass / un-bypass the focused plugin | `bypass` |
| `ALT + ,` (comma) | Move the focused plugin one place earlier in the audio chain | `chainmove, -1` |
| `ALT + .` (period) | Move the focused plugin one place later in the audio chain | `chainmove, +1` |
| `ALT + [` | Focus the previous plugin in chain order | `chainfocus, -1` |
| `ALT + ]` | Focus the next plugin in chain order | `chainfocus, +1` |
| `ALT + G` | Make the focused window a group / dissolve its group | `togglegroup` |
| `ALT + SHIFT + G` | Take the focused window out of its group | `moveoutofgroup` |
| `ALT + W` | Next tab of the group | `changegroupactive, f` |
| `ALT + SHIFT + W` | Previous tab of the group | `changegroupactive, b` |
| `ALT + CTRL + SHIFT + Left / Right / Up / Down` | Move the focused window into the neighbouring group | `moveintogroup, l` / `r` / `u` / `d` |
| `ALT + Left / Right / Up / Down` | Move the focus | `movefocus, l` / `r` / `u` / `d` |
| `ALT + SHIFT + Left / Right / Up / Down` | Move the focused window | `movewindow, l` / `r` / `u` / `d` |
| `ALT + CTRL + Left / Right / Up / Down` | Resize the focused window by 40 px (repeats while held, `binde`) | `resizeactive, -40 0` / `40 0` / `0 -40` / `0 40` |
| `ALT + 1` ... `ALT + 9` | Switch to workspace 1 ... 9 | `workspace, 1` ... `workspace, 9` |
| `ALT + SHIFT + 1` ... `ALT + SHIFT + 9` | Move the focused window to workspace 1 ... 9 (and follow it) | `movetoworkspace, 1` ... `movetoworkspace, 9` |
| `ALT + S` | Show / hide the special workspace (scratchpad) | `togglespecialworkspace` |
| `ALT + SHIFT + S` | Move the focused window to the special workspace | `movetoworkspace, special` |
| `ALT + wheel down` | Next occupied workspace (wraps around) | `workspace, e+1` (key `mouse_down`) |
| `ALT + wheel up` | Previous occupied workspace (wraps around) | `workspace, e-1` (key `mouse_up`) |

### Mouse binds

| Mouse | Action | Config |
|---|---|---|
| `ALT + left-drag` | Move a window: a floating window follows the mouse, a tiled one is dragged and dropped (swap or insert) | `bindm = $mainMod, mouse:272, movewindow` |
| `ALT + right-drag` | Resize a window: a floating window from the nearest corner, a tiled one by dragging its nearest splits | `bindm = $mainMod, mouse:273, resizewindow` |

Plugins use `ALT` + click / drag / wheel themselves (reset a knob, fine adjustment), so by default
(`input:mouse_binds_over_plugins = false`) the `ALT` mouse binds and `ALT` + wheel only act on TileRack's own
parts - title bars, borders, gaps, the empty desktop and the bar. Inside a plugin's editor the plugin gets the
mouse. Set it to `true` for Hyprland's behaviour (`ALT` + drag anywhere). Wheel binds fire at most once per
`binds:scroll_event_delay` milliseconds (300), so one swipe switches one workspace.

### More mouse actions (built in)

- **Focus**: hovering a plugin focuses it (`input:follow_mouse = 1`); clicking always focuses.
- **Resize splits**: drag the gap between two tiles (`general:resize_on_border`). Floating windows can be resized
  by dragging their border.
- **Title bars**: drag a tiled window's title bar to another tile - a preview shows "swap" (centre) or "insert left
  / right / above / below" (edges); `Escape` cancels. Drag a floating window's title bar to move it. Double-click a
  title bar to maximize. Buttons: bypass, float, fullscreen, close. Right-click for a menu (bypass, floating,
  pseudotile, fullscreen, maximize, move to workspace, chain order, groups, learn a macro, close).
- **Group tabs**: click a tab above the title bar to switch to it.
- **Bar**: click a workspace pill to switch (wheel over it cycles), click a plugin name in the chain to focus it,
  click the routing module to cycle the routing, click the layout module to toggle the layout; the buttons open the
  launcher, rack panel, config and help.

### Launcher keys

| Key | In the plugin list | In command mode (query starts with `>`) |
|---|---|---|
| `Enter` | Load the selected plugin | Run the command |
| `Shift + Enter` | Load it floating | |
| `Ctrl + Enter` | Load it on an empty workspace | |
| `Tab` / `Shift + Tab` | Cycle the filter (All, Effects, Instruments, Favourites) | Complete the selected command |
| `Ctrl + F` | Star / unstar the selected plugin (favourites) | |
| `Ctrl + R` | Rescan all plugins | |
| `Up` / `Down`, `Page Up` / `Page Down`, `Ctrl + Home` / `End` | Move the selection | Move the selection |
| `Escape` | Close | Close |

With an empty query the launcher lists your recently used plugins first, then everything A-Z. Type `>` to run any
dispatcher (for example `> routing parallel`, `> learn 5`, `> mix 50`); the list suggests commands and shows your
binds as examples.

## Windows, workspaces and layouts

![A workspace in the master layout](docs/images/master-layout.png)

*The master layout: one master window on the left (`master:mfact = 0.55`), the other windows stacked on the right.
Fixed-size editors are scaled down to fit their tiles (the badge in the title bar shows the scale).*

- **Dwindle** (default): each new plugin splits the focused tile in two. Where it goes depends on the mouse position
  (`dwindle:force_split = 0`), or always left/top (`1`) or right/bottom (`2`). With `preserve_split = yes` (the
  default file) a split keeps its direction; `ALT + J` flips it. `layoutmsg, preselect <dir>` picks the side of the
  next split once.
- **Master**: one (or more) master windows plus a stack (`master:mfact`, `orientation` left / right / top / bottom /
  center, `new_status` master / slave / inherit). `layoutmsg` takes `swapwithmaster`, `focusmaster`, `addmaster`,
  `removemaster`, `orientationnext`, `mfact`, `cyclenext`, `swapnext`, `rollnext` and more. Each workspace keeps
  both arrangements, so `ALT + T` switches instantly and back.
- **Workspaces**: 9 by default (`rack:workspaces`, 1-10). `ALT + 1..9` switches, `ALT + SHIFT + 1..9` moves the
  focused window (with `movetoworkspacesilent` the view stays where it is). `workspace` also takes `+1`, `-1`,
  `e+1`, `e-1` (next / previous occupied), `previous` and `empty` (the lowest empty workspace).
- **Special workspace** (scratchpad): `ALT + SHIFT + S` parks the focused plugin there, `ALT + S` shows it on top of
  the current workspace and hides it again. Handy for an analyzer or a meter you check now and then. It appears as an
  "S" pill in the bar when it holds plugins.
- **Groups** (tabs): `ALT + G` turns the focused window into a group. While a grouped window has the focus, newly
  loaded plugins join it as tabs (`group:auto_group = true`). `ALT + W` / `ALT + SHIFT + W` switch tabs,
  `ALT + CTRL + SHIFT + arrow` moves a window into the neighbouring group, `ALT + SHIFT + G` takes it out again.
  Floating windows are never grouped.
- **Floating** (`ALT + V`): the window leaves the layout and keeps its own size and position. A floating window opens
  near the centre of the desktop at the plugin's own editor size (a resizable editor at most 3/4 of the desktop
  area); `centerwindow` centres it exactly.
- **Fullscreen** (`ALT + F`) fills the whole TileRack window; **maximize** (`ALT + M`) fills the desktop area with
  gaps and border. Other windows on that workspace are hidden meanwhile; `ALT + arrow` moves fullscreen to the
  neighbour (monocle).
- **Pseudotile** (`ALT + P`): the plugin keeps its natural size, centred in its tile. Fixed-size editors start
  pseudotiled (`rack:auto_pseudo = true`).
- **How editors fit their tiles** (`rack:fit`): `auto` resizes resizable editors and centres fixed-size ones,
  `resize` always tries to resize, `center` never resizes, `scale` scales the editor to fit (sharp at 100 %, may
  blur otherwise). Plugins without their own editor get a generic parameter editor.

![A group with three tabs next to a normal tile, and a floating window on top](docs/images/groups.png)

*A group of three plugins (tabs above the title bar, the active tab highlighted) next to a normal tile, and a
floating window on top of both.*

## Audio

![The rack panel](docs/images/rack-panel.png)

*The rack panel (`ALT + R`): routing, total latency and CPU load, one row per plugin in chain order (drag grip,
workspace, bypass, mix, gain, latency) and the macros - here two parameters mapped to Macro 1 and 2. Keys: `Up` /
`Down` select, `Space` bypass, `Enter` focus, `Ctrl + Up` / `Down` move, `Tab` routing, `L` learn.*

**Routing** (bar module, rack panel, `routing` dispatcher, default `rack:routing`):

| Mode | Signal flow | Reported latency |
|---|---|---|
| `serial` | One chain: the plugins process one after another in chain order (`IN › Pro-Q › Pro-C › OUT` in the bar). | Sum of the plugins' latencies |
| `parallel` | Every plugin gets a copy of the input; the outputs are delay-aligned to the slowest plugin and summed (no normalisation). | Largest plugin latency |
| `workspaces` | One serial chain per workspace; the chains run in parallel, delay-aligned and summed. | Largest chain latency |

- **Chain order** is independent of the tile layout: reorder by dragging rows in the rack panel, with
  `ALT + ,` / `ALT + .`, or from the title-bar menu. New plugins go right after the focused one
  (`rack:insert_after_focused`).
- **Per plugin**: bypass (a short crossfade; a bypassed plugin keeps processing in the background so its latency
  stays constant), mix (wet %, the dry signal is latency-compensated) and output gain in dB - in the rack panel or
  with the `bypass`, `mix` and `gain` dispatchers. `bypass all` / `bypass none` act on every plugin.
- **Latency**: TileRack reports the total latency of the rack to your DAW, so the DAW's plugin delay compensation
  keeps the track in time. The title bars and the bar show each plugin's and the total latency.
- **TileRack's own parameters**: **Mix** (0-100 %, dry signal latency-compensated) and **Output** (-24 to +24 dB)
  for the whole rack, followed by the 64 macros.
- **Sidechain**: the effect has a sidechain input (disabled until you route something to it in your DAW). It is
  forwarded to every hosted plugin that has a sidechain input.
- **MIDI**: incoming MIDI is passed to the hosted plugins that accept MIDI; a plugin that produces MIDI passes its
  output on. Use **TileRack Instrument** on MIDI tracks to play hosted synths (the instrument has no audio input;
  in serial routing the synth's output then runs through the effects after it in the chain).
- **Transport**: tempo, play state and position are passed to the hosted plugins; the bar shows the tempo.

### Macros

TileRack exposes 64 automatable parameters, **Macro 1** ... **Macro 64**. Map one to any parameter of a hosted
plugin and your DAW can automate it; once mapped, the DAW shows it as `M<n> <plugin>: <parameter>`.

1. Start learning: the **Learn** button in the rack panel, **Learn macro from this plugin** in a title bar's
   right-click menu, or the command `learn` (next free macro) / `learn 5` (macro 5) in the launcher's `>` mode.
2. Move the parameter in the plugin's editor. It is mapped to the macro; a notification confirms it.

The mapping works both ways: moving the parameter in the plugin moves the macro, so DAW automation can be recorded
from the plugin's own UI. Clear a macro with its button in the rack panel or `unmap 5`. Mappings are saved with the
project and removed when the plugin is closed. `learn cancel` stops learning.

## The config file

`%APPDATA%\TileRack\tilerack.conf` - created with friendly comments on first run and shared by every TileRack
instance (effect, instrument and Standalone). It uses Hyprland's syntax; if you have a `hyprland.conf`, most of it
reads the same. Edit it with `ALT + C` (built-in editor: `Ctrl + S` saves, **Revert**, **Open externally**, a live
list of errors) or in any text editor. **Saving reloads every open instance immediately.** A mistake never breaks
anything: the bad line keeps its default value and a red banner names the line (click it to open the editor);
unknown options only produce a warning. Delete the file to get a fresh default one.

![The built-in config editor with a mistake and the live error list](docs/images/config-panel.png)

*The built-in config editor (`ALT + C`) with syntax highlighting. The unsaved mistake on line 69 is already listed
at the bottom; once saved, the red banner would name it too.*

### Syntax

```ini
# comment                      ## is a literal '#' inside a value
$mainMod = ALT                 # variables, used later as $mainMod
general {                      # sections, may nest: decoration { shadow { ... } }
    gaps_in = 5
}
general:gaps_out = 20          # inline form
source = ~/my-binds.conf       # include another file (relative to the config folder, ~ = your home folder)

bind = MODS, KEY, DISPATCHER[, ARGS]
binde = ...                    # repeats while the key is held
bindm = MODS, mouse:272, movewindow      # mouse drag (272 left, 273 right)
unbind = MODS, KEY             # removes earlier binds of that combo
windowrule = RULE, class:REGEX, title:REGEX
exec-once = load FabFilter Pro-Q 4
bezier = NAME, X0, Y0, X1, Y1
animation = NAME, ONOFF, SPEED, CURVE[, STYLE]
```

- **Booleans**: `true`/`false`, `yes`/`no`, `on`/`off`, `1`/`0`.
- **Colours**: `rgba(RRGGBBAA)`, `rgb(RRGGBB)`, `0xAARRGGBB`, `rgba(r, g, b, a)` (a = 0..1), `rgb(r, g, b)`.
  **Gradients**: up to 10 colours separated by spaces and an optional angle, `rgba(33ccffee) rgba(00ff99ee) 45deg`.
- **Modifiers**: `SHIFT`, `CTRL` (`CONTROL`), `ALT` (`MOD1`), `SUPER` (`WIN`, `MOD4`, `LOGO`), combined with spaces,
  `_` or `+`; may be empty. `SUPER` binds are accepted but unreliable on Windows.
- **Keys**: `A`-`Z`, `0`-`9`, `F1`-`F24`, `RETURN`/`ENTER`, `SPACE`, `TAB`, `ESCAPE`, `BACKSPACE`, `DELETE`,
  `INSERT`, `HOME`, `END`, `PAGE_UP`/`PRIOR`, `PAGE_DOWN`/`NEXT`, `left`/`right`/`up`/`down`, `comma`, `period`,
  `minus`, `equal`, `slash`, `backslash`, `semicolon`, `apostrophe`, `grave`, `bracketleft`, `bracketright`,
  `KP_0`-`KP_9`, `KP_Add`, `KP_Subtract`, `KP_Multiply`, `KP_Divide`, `KP_Enter`, `mouse:272`/`273`/`274`,
  `mouse_up`/`mouse_down` (wheel), `code:NN` (a raw Windows virtual-key code). Case does not matter.
- Several binds may share a combo (they all run, in file order).
- Hyprland options that mean nothing here (`monitor`, `env`, `input:kb_*`, `decoration:blur`, opacity, `plugin`,
  `xwayland`, `cursor`, `gestures`, `ecosystem`, `debug`, ...) are accepted silently, so you can paste parts of your
  `hyprland.conf`.

### Options

Values are those of the default file.

| Section | Key = default | Meaning |
|---|---|---|
| `general` | `gaps_in = 5`, `gaps_out = 20` | Gaps between windows / to the edges (px) |
| | `border_size = 2` | Border width (px) |
| | `col.active_border = rgba(33ccffee) rgba(00ff99ee) 45deg`, `col.inactive_border = rgba(595959aa)` | Border colours (gradients) |
| | `layout = dwindle` | `dwindle` or `master` for new workspaces |
| | `resize_on_border = true`, `extend_border_grab_area = 15` | Drag gaps / borders to resize; extra grab area around floating windows |
| | `no_gaps_when_only = false` | A lone window fills the desktop without gaps and border |
| `decoration` | `rounding = 10` | Corner radius |
| | `dim_inactive = false`, `dim_strength = 0.15` | Darken unfocused windows' borders and title bars |
| | `shadow { enabled = true, range = 20, render_power = 3, color = rgba(1a1a1aee) }` | Window shadows |
| `animations` | `enabled = true` + `bezier` / `animation` lines | Hyprland's default curves and speeds (1 = 100 ms). Names: `global`, `windows`, `windowsIn`, `windowsOut`, `windowsMove`, `fade`, `border`, `borderangle`, `workspaces` (styles `slide`, `slidevert`), `specialWorkspace`, ... (`borderangle` with style `loop` rotates the focused border forever) |
| `dwindle` | `pseudotile = yes` | Allow pseudotiling |
| | `preserve_split = yes` | Splits keep their direction (`ALT + J` flips) |
| | `force_split = 0` | 0 = by mouse position, 1 = left/top, 2 = right/bottom |
| | `smart_split = false` | The cursor's position in the tile picks the edge |
| | `default_split_ratio = 1.0` | 0.1-1.9, gives the first window less/more |
| | `split_width_multiplier = 1.0` | Split side by side when width > height × this |
| `master` | `new_status = master`, `new_on_top = false`, `mfact = 0.55`, `orientation = left` | See [layouts](#windows-workspaces-and-layouts) |
| `input` | `follow_mouse = 1` | 1 = focus follows the mouse, 0 = click to focus |
| | `mouse_binds_over_plugins = false` | `false`: mouse binds only on TileRack's own parts; `true`: everywhere |
| `binds` | `scroll_event_delay = 300` | Minimum ms between two wheel binds (0-2000) |
| `misc` | `background_color = rgb(11111b)` | Desktop colour behind the windows |
| | `wallpaper =` | Your own png/jpg (empty = built-in wallpaper); relative paths are relative to `%APPDATA%\TileRack`, `~` = home |
| | `disable_hyprland_logo = false`, `disable_splash_rendering = false` | Hide the logo and hints on an empty workspace |
| `group` | `auto_group = true` | New plugins join the focused group as tabs |
| | `groupbar { enabled = true, height = 22, col.active = rgb(33ccff), col.inactive = rgb(45475a) }` | Tab bar of groups |
| `rack` | `routing = serial` | `serial`, `parallel` or `workspaces` for new sessions |
| | `titlebars = true`, `titlebar_height = 26` | Title bars with name, latency and buttons |
| | `fit = auto` | `auto`, `resize`, `center` or `scale` |
| | `auto_pseudo = true` | Fixed-size editors start pseudotiled |
| | `insert_after_focused = true` | New plugins go after the focused one in the chain (false = at the end) |
| | `scan_paths =` | Extra VST3 folders, separated by `;` (`C:\Program Files\Common Files\VST3` is always scanned) |
| | `scan_timeout = 60` | Seconds a plugin may take to scan before it is marked as failed |
| | `crash_guard = true` | Switch off a plugin that crashes instead of taking the DAW down |
| | `workspaces = 9` | Number of workspaces (1-10) |
| | `font = Cascadia Mono` | UI font |
| `bar` | `enabled = true`, `position = top`, `height = 32` | `top` or `bottom` |
| | `modules_left = workspaces, window`, `modules_center = chain`, `modules_right = routing, latency, cpu, tempo, buttons` | Modules: `workspaces`, `window`, `chain`, `routing`, `layout`, `latency`, `cpu`, `tempo`, `scan`, `buttons` |

### Window rules

```ini
# windowrule = RULE, class:REGEX, title:REGEX      class = manufacturer, title = plugin name
windowrule = float, title:^(Spire)$
windowrule = workspace 2 silent, class:^(iZotope)$
windowrule = size 900 600, title:^(Serum 2)$
windowrule = workspace special, title:^(Ozone 12)
```

Rules: `float`, `tile`, `workspace N [silent]` (`N` may be `special`), `size W H`, `center`, `pseudo`,
`fullscreen`, `maximize`, `group`, `nofocus`. All matching rules apply, later ones win. `windowrulev2` is accepted
too.

### exec-once

`exec-once = DISPATCHER ARGS` lines run when a **new, empty** TileRack instance opens its window for the first time
(never when a project is restored), for example `exec-once = load FabFilter Pro-Q 4`. Shell commands are not run.

### Dispatchers

Usable in binds, `exec-once` and the launcher's `>` mode. Where it makes sense, a trailing `id:N` targets window
`N` instead of the focused one.

| Dispatcher | Arguments |
|---|---|
| `exec` | `launcher [query]`, `help [about]`, `rack`, `config`, `scan` |
| `load`, `loadfloat` | plugin name (fuzzy) |
| `killactive` / `closewindow`, `reopenclosed` | |
| `bypass` | (none) = toggle the focused plugin, `all`, `none` |
| `mix`, `gain` | `0..100` (%), dB |
| `routing` | `serial`, `parallel`, `workspaces`, `next` |
| `chainmove`, `chainfocus` | `+1`, `-1` (chainmove: any number of places) |
| `learn`, `unmap` | macro `1..64` (learn: optional, or `cancel`) |
| `reload`, `rescan`, `notify <text>`, `togglebar`, `closeoverlay` | |
| `movefocus`, `movewindow`, `swapwindow`, `moveintogroup` | `l`, `r`, `u`, `d` (also `left`, `right`, `up`, `down`) |
| `togglefloating`, `setfloating`, `settiled`, `pseudo`, `centerwindow`, `bringactivetotop` | |
| `fullscreen` | `0` (fullscreen) or `1` (maximize) |
| `togglesplit`, `swapsplit` | |
| `resizeactive`, `moveactive` | `dx dy` or `exact w h` / `exact x y` (moveactive: floating only) |
| `workspace` | `1..N`, `+1`, `-1`, `e+1`, `e-1`, `previous`, `empty` |
| `movetoworkspace`, `movetoworkspacesilent` | same as `workspace`, or `special` |
| `togglespecialworkspace`, `togglegroup`, `moveoutofgroup` | |
| `changegroupactive` | `f`, `b` or a tab number |
| `cyclenext` | (none) or `prev` |
| `focuswindow` | `id:N`, `title:REGEX`, `class:REGEX` |
| `focuscurrentorlast` | |
| `setlayout` | `dwindle`, `master`, `toggle` |
| `layoutmsg` | dwindle: `togglesplit`, `swapsplit`, `preselect <dir>`; master: `swapwithmaster`, `focusmaster`, `addmaster`, `removemaster`, `orientationleft` / `right` / `top` / `bottom` / `center`, `orientationnext` / `prev`, `mfact <v \| +d \| -d \| exact v>`, `cyclenext` / `cycleprev`, `swapnext` / `swapprev`, `rollnext` / `rollprev` |

## Troubleshooting

**A keybind does nothing.**
- Click into the TileRack window first: binds only work while TileRack (or a plugin inside it) has the keyboard.
- Another program may own that combo. Programs that register system-wide hotkeys get the keys before any plugin
  does: PowerToys Run and Copilot use `ALT + SPACE`, GPU overlays use `ALT + F1`, `ALT + Z` and others; Windows
  itself owns `ALT + TAB` and `ALT + F4`. TileRack's defaults avoid the common ones (that is why help is also on
  `ALT + H` and the layout toggle on `ALT + T`). Pick a different key in the config, for example:

  ```ini
  unbind = $mainMod, F1
  bind = $mainMod, F2, exec, help
  ```
- Binds also work while a plugin inside TileRack has the keyboard focus; only keys that are not bound reach the
  plugin.

**`ALT` + click / drag / wheel inside a plugin doesn't move the window.** That is on purpose: inside a plugin's
editor the plugin gets the mouse. Use the title bar, border or gaps, or set `input:mouse_binds_over_plugins = true`.

**A plugin opens too big or too small (plugins that remember their window size).** Some plugins (FabFilter's, for
example) store their editor size globally and reuse it in every host. Before TileRack closes a resizable editor it
puts it back to the plugin's own size, so your other hosts are not left with a tile-sized window. If a plugin still
comes up at an odd size, resize it once in its own UI (or in your DAW) and it remembers that size again. Inside
TileRack, `ALT + P` (pseudotile) keeps a plugin at its natural size, and `rack:fit` controls how editors fill their
tiles.

**A plugin is missing from the launcher.**
- The first scan runs in the background - wait for it to finish (the launcher shows the progress; add the `scan`
  module to the bar to see `scan n/m` there).
- Plugins installed later: press `Ctrl + R` in the launcher (or run `> rescan`). This rescans everything, including
  plugins that failed before.
- Plugins outside `C:\Program Files\Common Files\VST3`: add their folder to `rack:scan_paths`.
- Plugins that take longer than `rack:scan_timeout` seconds (60) to scan, or crash while being scanned, are marked
  as failed. Scanning runs in a separate process (`TileRackScanner.exe`), so a bad plugin cannot crash your DAW.
- Only 64-bit VST3 plugins can be hosted.

**"X crashed and was disabled".** With `rack:crash_guard = true` (the default) a plugin that crashes while
processing audio is switched off instead of taking your DAW down: its border turns red and it passes the dry signal
from then on. Save your work, then reload the project (or close the plugin and load it again) to try it again.
The crash guard only covers audio processing; a crash in a plugin's editor or while it loads can still take the
host down.

**A project opens with a "not installed" card.** The plugin isn't installed on this machine (or wasn't found). Its
settings stay in the project and are saved back unchanged, so the project is intact when you open it where the
plugin exists.

**The config shows a red banner.** Click it: the config editor opens with the errors listed. Each bad line keeps
its default. To start over, delete `%APPDATA%\TileRack\tilerack.conf`; TileRack writes a fresh default file.

**Standalone app: no sound / wrong device.** Use the **Options** button in the window's title bar > Audio/MIDI
Settings.

## Building from source

Requirements:

- Windows 10/11 x64
- Visual Studio 2022 or the Build Tools for Visual Studio 2022 with the **Desktop development with C++** workload
  (MSVC x64 and the Windows SDK). Its **C++ CMake tools for Windows** component brings CMake and Ninja; otherwise
  install CMake 3.22 or newer and Ninja yourself.
- JUCE 8.0.15. The release source archive (`TileRack-<version>-src.zip`) already contains it in `external/JUCE`, so
  it builds offline. A git clone has no `external/JUCE`: CMake then downloads JUCE 8.0.15 from GitHub by itself, which
  needs an internet connection and [Git for Windows](https://git-scm.com/download/win) (`git --version` must work in
  the shell you build from). To use a copy you already have: `-DTILERACK_JUCE_DIR=<path>`.

Build (from the repository root, in PowerShell):

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1                         # Release build of everything into build\Release
powershell -ExecutionPolicy Bypass -File build.ps1 -Target TileRack_VST3   # just some targets (comma separated)
build\Release\TileRackTests_artefacts\Release\TileRackTests.exe            # run the test suite
```

`build.ps1` finds Visual Studio with `vswhere`, sets up the x64 developer environment and runs CMake (Ninja
generator). A first build takes a few minutes on a modern machine (plus 1-2 minutes for the JUCE download) and a
build folder needs a few GB of disk space. The outputs:

- `build\Release\TileRack_artefacts\Release\VST3\TileRack.vst3`
- `build\Release\TileRackInstrument_artefacts\Release\VST3\TileRack Instrument.vst3`
- `build\Release\TileRack_artefacts\Release\Standalone\TileRack.exe`

The test suite needs no extra tools and never touches your settings in `%APPDATA%\TileRack` (it writes to
`test-output` next to the exe and to a temporary folder). It ends with a summary line; `0 failed` and exit code 0
mean success. The two `integration/vst3` tests load kiloHearts kHs Gain and FabFilter Pro-Q 4 from the VST3 folder
and report SKIP when those aren't installed. Lines that hosted plugins print to the console (for example Pro-Q 4's
`Thrift: ... TPipe::open`) are harmless. `--filter <text>` runs only matching tests, `--list` lists them.

CMake options: `TILERACK_DEV_TOOLS` (default `ON`: the demo / screenshot harness and other test hooks are compiled
in; `OFF` for release binaries), `TILERACK_BUILD_TESTS` (default `ON`), `TILERACK_JUCE_DIR`. A release build, from
a "Developer PowerShell for VS 2022" (x64):

```powershell
cmake -S . -B build\Dist -G Ninja -DCMAKE_BUILD_TYPE=Release -DTILERACK_DEV_TOOLS=OFF -DTILERACK_BUILD_TESTS=OFF
cmake --build build\Dist
```

In a git clone, add `-DTILERACK_JUCE_DIR=build/Release/_deps/juce-src` to reuse the JUCE copy the first build
downloaded instead of downloading it again.

`tools\release.ps1` builds the release packages (installer, VST3 zip, source archive and checksums in `dist\`), in
a git checkout or in an unpacked source archive (no git needed there). It packs JUCE into the source archive, so it
needs JUCE 8.0.15 in `external\JUCE`; in a git clone, get it once with
`git clone --depth 1 --branch 8.0.15 https://github.com/juce-framework/JUCE external/JUCE`. It also needs Inno
Setup 7, or Inno Setup 6.3 or later, for the installer (`installer\TileRack.iss`; `-SkipInstaller` builds the rest).
See `docs/RELEASING.md` and the comment at the top of the script for its options.

Optional checks: `tools\pluginval.ps1` runs pluginval on the built plugins (expects `pluginval.exe` in
`external\tools\pluginval`), `tools\test-release-scripts.ps1` tests the release scripts, and
`tools\test-installer.ps1` installs and uninstalls the installer in a scratch folder without admin rights.
`docs/SPEC.md` describes the design and behaviour in detail.

## Licence

Copyright (C) 2026 The TileRack authors

TileRack is free software: you can redistribute it and/or modify it under the terms of the GNU Affero General
Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option)
any later version (SPDX: `AGPL-3.0-or-later`).

Inside TileRack, the **About** button at the bottom of the keybind help (`ALT + F1`) shows the version, this
copyright and licence notice, the warranty disclaimer and where to get the source code. A bind can open it directly:
`bind = $mainMod SHIFT, F1, exec, help about`.

<img src="docs/images/about.png" alt="The About view with the licence, warranty, source and third-party notices" width="640">

TileRack is distributed in the hope that it will be useful, but **WITHOUT ANY WARRANTY**; without even the implied
warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public License in
[`LICENSE`](LICENSE) for more details.

**Source code.** Every release publishes the complete corresponding source code next to its installer, as
`TileRack-<version>-src.zip`: the TileRack sources plus the JUCE tree needed to build them, so it builds offline.
<!-- source-url -->

**Third-party software.** TileRack is built with the JUCE framework 8.0.15, used under the GNU
AGPLv3, and contains the Steinberg VST3 SDK (MIT licence) and other components that JUCE includes (zlib, libpng, the
Independent JPEG Group's JPEG library, HarfBuzz, SheenBidi, FLAC, Ogg Vorbis). Their copyright notices and licences
are in [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). This software is based in part on the work of the
Independent JPEG Group.

VST is a registered trademark of Steinberg Media Technologies GmbH. Hyprland, waybar and wofi are independent
projects that inspired TileRack's look and behaviour; TileRack is not affiliated with them. All other product names
are trademarks of their respective owners.
