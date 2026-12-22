# TileRack — specification (the contract for every area)

TileRack is a VST3 plugin (effect + instrument variants, plus a Standalone app) that **hosts other VST3 plugins and
manages their editor windows like the Hyprland tiling window manager**: dwindle/master tiling, gaps, rounded frames
with animated gradient borders, workspaces 1–9 + a special (scratchpad) workspace, floating/fullscreen/pseudotiled
windows, tabbed groups, keyboard binds, mouse binds, a waybar-like bar, a wofi-like launcher, Hyprland-style
notifications and a hot-reloaded `hyprland.conf`-style config file. Audio-wise it is a plugin rack: hosted plugins
run in a serial chain (or in parallel, or one chain per workspace), with per-plugin bypass/mix/gain, latency
compensation and reporting, sidechain and MIDI forwarding, and 64 learnable macro parameters for DAW automation.

Target: Windows 10/11 x64 VST3 hosts (Ableton Live, FL Studio, Steinberg's DAWs ...) hosting third-party VST3 plugins
from `C:\Program Files\Common Files\VST3`. Windows is the only target that must work; keep other platforms compiling
where cheap (`#if JUCE_WINDOWS`).

The public headers under `Source/` are part of this contract. Read the header of every area you touch or call.

> This document started as the build contract for TileRack's development, which was split into areas worked on in
> parallel (AI coding agents, coordinated in one session). The process parts (areas, tasks, ownership, per-task
> progress reports - sections 1, 2 and 11) describe how 1.0.0 was built; the progress reports themselves are internal
> and not part of the repository. The behaviour sections are kept up to date with the code.

---------------------------------------------------------------------------------------------------------------------

## 1. Repository layout

```
CMakeLists.txt            targets: TileRack (VST3+Standalone), TileRackInstrument (VST3), TileRackScanner (exe),
                          TileRackTests (everything), TRTest_wm / _cfg / _engine / _catalog / _link / _session (per area)
build.ps1                 full build:  powershell -ExecutionPolicy Bypass -File build.ps1 [-Target a,b]
tools/compile.ps1         compile single files in a PRIVATE build dir (no link)
tools/test.ps1            build + run one test runner in a PRIVATE build dir
external/JUCE             JUCE 8.0.15 (do not modify)    external/tools/pluginval/pluginval.exe
external/tools/mingit     portable git (only the coordinator commits; agents never run git)
Source/wm/                window-manager model (pure logic)               -> area "wm"
Source/cfg/, Source/util/ config parser, key names, bezier, paths, fuzzy  -> area "cfg"
Source/engine/            hosted plugin wrapper, rack engine, macros      -> area "engine"
Source/catalog/, Scanner/ plugin list, out-of-process scanner             -> area "catalog"
Source/link/              how instances find each other, taps between them -> area "link"
Source/session/           RackSession hub                                 -> area "session"
Source/ui/                everything visual (several areas, see 11)
Source/PluginProcessor.*, Source/PluginEditor.*                           -> area "integration"
Tests/framework/          test framework (+ FakePlugins from area engine)
Tests/unit/<area>/        tests per area
Tests/vst3/               TileRack Test Probe, a VST3 plugin that only the integration tests load
```

## 2. Conventions

* **C++20, JUCE style** (match existing files): 4-space indent, Allman braces, a space before the parenthesis of calls
  and declarations (`foo (x)`), `juce::` prefixes (no `using namespace juce` in headers), `noexcept` where cheap,
  `JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR` on classes, pimpl (`struct Impl`) as declared in the headers.
  Namespaces: `tr::wm`, `tr::cfg`, `tr::util`, `tr::engine`, `tr::catalog`, `tr` (session), `tr::ui`.
* **Threads**: everything is message-thread only unless a header says otherwise. Audio-thread code never locks a
  mutex that the message thread may hold for long, never allocates, never logs. Use `JUCE_ASSERT_MESSAGE_THREAD`
  in message-thread entry points where it helps.
* **No `JucePlugin_*` macros** anywhere (the test runners compile the plugin sources). Variant is
  `TILERACK_INSTRUMENT` (0/1).
* **Headers**: you own the headers of your area. You may ADD public members; changing or removing a declared API
  that other areas use requires a note in your progress report (section "API changes"). Never edit another area's
  files; if you are blocked by one, work around it and describe it in your report.
* **Building in parallel**: use `tools/compile.ps1 -BuildDir build\wf-<task> ...` and `tools/test.ps1 -BuildDir
  build\wf-<task> ...` with YOUR OWN build dir. Never use `build\Release` (the coordinator's). A fresh build dir
  configures JUCE once (~1-2 min) and the first link compiles JUCE (~2-4 min); later builds are incremental.
  Compile early and often; write files to disk early so work survives interruptions.
* **Tests**: `TEST_CASE ("area/topic/what")` from `Tests/framework/TestFramework.h` (CHECK, CHECK_EQ, CHECK_NEAR,
  REQUIRE, SKIP_TEST, TEST_INFO). Areas: util, cfg, wm, engine, macros, catalog, session, ui, processor, integration.
  Tests that need real plugins live in area `integration`, skip themselves if the plugin is missing, and must not
  depend on network or user interaction.
* **Progress report** (internal, not in the repository): each task recorded what was built, files, test counts,
  deviations from this spec and why, API changes and known issues.

---------------------------------------------------------------------------------------------------------------------

## 3. Window manager (Source/wm, header `wm/WindowManager.h`)

Faithful to Hyprland's behaviour where it makes sense for plugin windows. One `WindowManager` per session.

### 3.1 Geometry
* `setMonitor (monitor, reserved)`: monitor = DesktopView bounds; desktop area = monitor minus reserved (the bar).
* Layout boxes are computed on the desktop area WITHOUT gaps. Each leaf box becomes a **cell** by shrinking every side
  by `gapsOut` if that side touches the desktop-area edge (within 1 px) else by `gapsIn` (so neighbours are
  2*gapsIn apart). The **frame** (what `Placement::frame` returns, i.e. the native window) is the cell shrunk by
  `borderSize` on every side; the UI draws the border in that ring. Never return negative sizes (clamp to >= 0).
* `noGapsWhenOnly`: a workspace whose only visible window is tiled → frame = desktop area, `drawBorder = false`.
* **Pseudotiled** windows: frame = preferredSize clamped to the cell (each axis), centred in the cell.
* **Floating** windows: frame = floatingBounds (cell = frame). Clamp so >= 40 px stay inside the desktop area and size
  >= 120x80.
* **Fullscreen 0**: frame = monitor area, no border, above everything on the workspace. **Fullscreen 1 (maximize)**:
  cell = desktop area shrunk by gapsOut, frame = cell minus border. While a workspace has a fullscreen window, its
  other windows are `visible = false`.
* zOrder: tiled 0..99 (stable by id), floating 100+ (more recently focused = higher), fullscreen 1000; special
  workspace windows add 2000.

### 3.2 Dwindle (default layout)
* Binary tree per workspace. Split node: `splitTop` (true = children stacked top/bottom), `ratio` = fraction of the box
  given to child 0 (0.05..0.95), `locked` (direction fixed).
* **Direction**: when `preserveSplit == false` (and not smartSplit-locked) every split recomputes
  `splitTop = box.h * splitWidthMultiplier > box.w` on each layout. When `preserveSplit == true` the direction is set
  from that formula at creation and then only changes via togglesplit / drops. (Hyprland: togglesplit needs
  preserve_split — our default config sets preserve_split = true.)
* **Insert** (new tiled window W on workspace S): target T = S's most recently focused tiled window (or a leaf of S if
  none; W becomes root if S is empty). Replace T's leaf with a split node holding T and W. Side of W:
  `forceSplit 1` → first child (left/top); `forceSplit 2` → second; `forceSplit 0` → if a cursor is given and lies in
  T's box: the half of the box (along the split axis) containing the cursor, else second child. `smartSplit` (with a
  cursor): the triangle of T's box (between its diagonals) containing the cursor picks the edge (left/right/top/bottom)
  and locks the direction. Preselect (`layoutmsg preselect <dir>`) overrides the next insert on that workspace once.
  New split ratio = defaultSplitRatio / 2.
* **Remove**: the sibling subtree replaces the parent.
* `togglesplit` flips the focused window's parent's direction (and locks it); `swapsplit` swaps the parent's children.
* `resizeactive dx dy`: for dx, the nearest ancestor with a side-by-side split; if the window is in child 0 the
  boundary moves right by dx (window grows), else left; ratio += / -= dx / box.w (clamped). Same for dy with top/bottom
  splits. Floating: resize floatingBounds by (dx, dy). Arguments: integers (pixels), also "exact W H" for floating.
* `movewindow <dir>`: N = neighbour in dir (3.5). If N exists: remove W, then insert W splitting N's leaf with W on the
  `dir` side (so `[N | W]` + `movewindow l` → `[W | N]`). If no neighbour: W becomes a child of a new root split with W
  on the `dir` edge (move to the workspace edge). Floating W: move by 50 px in dir.
* `swapwindow <dir>`: swap leaf ids of W and N.
* Mouse: `hitTestSplit (p, tol)` finds the deepest split whose child boundary is within tol of p (inside the box's
  extent along the boundary); `dragSplit` sets ratio = (p - box.start) / box.size (clamped).

### 3.3 Master layout
* Per workspace: ordered window list; the first `nMasters` (>= 1, default 1) are masters; per-window size weights
  (default 1) inside each column.
* Orientation left: masters column on the left with width `mfact * W` (full width if no slaves), stacked vertically;
  slaves column on the right. right: mirrored. top/bottom: rows. center: masters in the middle (`mfact * W`), slaves
  alternate right/left columns (1 slave → behaves like left).
* New windows: `newStatus master` → index 0; `slave` → end (or right after the masters if newOnTop); `inherit` →
  master if the focused window is a master.
* `layoutmsg`: swapwithmaster [master|child|auto], focusmaster, addmaster, removemaster, orientationleft/right/top/
  bottom/center, orientationnext/prev, mfact <v | +d | -d | exact v>, cyclenext/cycleprev (focus), swapnext/swapprev,
  rollnext/rollprev. Unknown messages → error. (Dwindle accepts layoutmsg togglesplit, swapsplit, preselect <dir>.)
* `resizeactive dx`: changes mfact (sign depends on orientation and whether the window is a master); dy changes the
  window's weight in its column. `movewindow`/`swapwindow`: swap with the neighbour in that direction.
* Split drag: the master/slave boundary changes mfact; a boundary between two stacked windows moves weight between them.
* Both a dwindle tree and a master list are maintained for every workspace at all times (same membership), so
  `setlayout dwindle|master|toggle` switches instantly and each layout keeps its arrangement.

### 3.4 Dispatchers (WindowManager::dispatch)
Arguments are trimmed; directions accept l/r/u/d/left/right/up/down/t/b. Unless noted, they act on the focused window
and do nothing (handled, unchanged) if there is none.

| dispatcher | args | behaviour |
|---|---|---|
| movefocus | dir | focus the neighbour (3.5); in a fullscreen workspace the neighbour becomes fullscreen instead (monocle) |
| movewindow / swapwindow | dir | 3.2 / 3.3 |
| togglefloating, setfloating, settiled | | floating ↔ tiled. Floating: last floatingBounds or preferred/default size centred in the desktop area. Tiled again: inserted like a new window (target = most recent tiled). Grouped windows leave their group first |
| fullscreen | 0 \| 1 (default 0) | toggle that mode; another fullscreen window on the workspace exits first |
| pseudo | | toggle pseudo (needs settings.pseudotile) |
| togglesplit, swapsplit | | dwindle 3.2 |
| resizeactive | dx dy \| exact w h | 3.2 / 3.3 |
| moveactive | dx dy \| exact x y | floating only |
| centerwindow | | floating only |
| workspace | N \| +1 \| -1 \| e+1 \| e-1 \| previous \| empty | N in 1..count; ±1 relative by id clamped; e±1 next/prev OCCUPIED workspace with wrap-around; previous = last active; empty = lowest empty id. Hides the special workspace. Focus → that workspace's most recently focused window |
| movetoworkspace / movetoworkspacesilent | N \| special \| (same forms as workspace) | moves the focused window (whole group if grouped); non-silent follows it, silent keeps the current workspace (focus falls back) |
| togglespecialworkspace | | show/hide the special workspace (shown on top of the active workspace, whose windows become invisible while it shows) |
| togglegroup | | ungrouped → new group of one; grouped → dissolve (members re-inserted next to the active one, tab order) |
| changegroupactive | f \| b \| N (1-based) | switch the active tab (the layout leaf id is replaced) and focus it |
| moveintogroup | dir | move the focused window into the group of the neighbour in dir (grouping the neighbour first if needed) |
| moveoutofgroup | | the window leaves its group and is inserted next to the group's tile |
| cyclenext | [prev] | focus next/prev visible window of the workspace (layout order, then floating) |
| focuswindow | id:N \| title:regex \| class:regex | focus that window (switching workspace) |
| focuscurrentorlast | | focus the previously focused window |
| bringactivetotop | | raise a floating window |
| layoutmsg | message | 3.2 / 3.3 |
| setlayout | dwindle \| master \| toggle | this workspace's layout |

Groups: a group's active member is the only member in the layouts; all members share its frame; inactive members are
`visible = false`. Closing the active member activates the next one (or previous). Focusing an inactive member makes
it active. Floating windows are never grouped.

### 3.5 Neighbours (movefocus, movewindow, swapwindow, moveintogroup)
Among the visible windows of the visible workspace (special if shown), excluding W: candidates whose frame lies
entirely beyond W's edge in that direction (e.g. left: cand.right <= W.left + 2) and overlap W on the perpendicular
axis (if none overlap, accept all beyond the edge). Pick the smallest edge distance, then the largest perpendicular
overlap, then the smallest centre distance, then the most recently focused.

### 3.6 Rules, creation, focus
* createWindow: evaluate `settings.rules` in order (all matching rules apply; later ones override earlier):
  `float`, `tile`, `workspace N [silent]` (N may be `special`), `size W H` (floating size), `center`, `pseudo`,
  `fullscreen`, `maximize`, `group` (join the focused window's group on that workspace), `nofocus`. Spec fields
  (floating/pseudo/workspace) override rules. Default workspace = active (special if visible). With
  `settings.autoGroup` (Hyprland's group:auto_group, default true) a new tiled window also joins the focused window's
  group when that window is grouped, tiled and on the target workspace (`spec.autoGroup = false` opts out; the
  `group` rule still applies).
* A floating window without bounds of its own opens centred at its preferred size (none: `defaultFloatingSize`). A
  resizable window's preferred size is capped at 3/4 of the desktop area per axis, because a resizable editor's
  natural size can be the last tile it had (plugins such as FabFilter's remember their window size).
* Dwindle's force_split 0 / smart_split use `spec.cursor`, else the last position the UI reported with
  `setCursorPosition` (only for windows tiled on the visible workspace: new windows, settiled, togglefloating).
* A new window on a workspace with a fullscreen window ends that fullscreen. It is focused when `spec.focus`, no
  `nofocus` rule and its workspace is visible (a non-silent workspace rule switches to it).
* Focus history: most-recent-first list over all windows. closeWindow → focus the most recent remaining window on the
  same (visible) workspace, else none. Switching workspace focuses that workspace's most recent window.

### 3.7 Drag & drop
`computeDropTarget (dragged, p)`: the topmost visible TILED window other than `dragged` whose cell contains p; zone =
the edge whose normalised distance from p is < 0.3 (closest wins), else center; highlight = cell (center) or the
cell's half on that side. `dropWindow`: center → swap; edge → remove dragged and insert it splitting the target, on
that side, direction locked accordingly (master layout: edges insert before/after the target in the list).

### 3.8 State
`toValueTree()` stores windows (all fields), groups, per workspace: layout kind, dwindle tree (nested nodes with
splitTop/ratio/locked), master list + nMasters + mfact + orientation + weights, active/previous workspace, special
visibility, focus history, next ids. `fromValueTree` restores exactly (round trip must be lossless; test it).

---------------------------------------------------------------------------------------------------------------------

## 4. Config (Source/cfg, header `cfg/Config.h`)

(In builds with `TILERACK_DEV_TOOLS` the environment variable `TILERACK_DATA_DIR`, an absolute path, replaces the folder
`%APPDATA%\TileRack` with everything in it: for tests that load the finished plugins.)

File: `%APPDATA%\TileRack\tilerack.conf` (created from `Config::defaultConfigText()` on first run; shared by all
instances; hot-reloaded by `ConfigManager` when the file changes; a red banner shows errors).

### 4.1 Syntax (Hyprland subset)
* `#` starts a comment to end of line (`##` = a literal `#`). Blank lines ignored. Whitespace around tokens ignored.
* `$name = value` defines a variable; `$name` in later values is substituted (longest names first). Unknown `$x` → error.
* `section { ... }` with nesting (`decoration { shadow { enabled = true } }`), and the inline form
  `section:sub:key = value` (`general:gaps_in = 8`). Unbalanced braces → error.
* Keywords valid at any level: `bind`, `binde`, `bindm` (other bind flag letters like `bindl`, `bindr`, `bindel` are
  accepted and treated as `bind`, or `binde` if they contain `e`), `unbind = MODS, key`, `windowrule`,
  `windowrulev2`, `exec-once`, `exec` (treated as exec-once), `bezier`, `animation`, `source = path` (include, relative
  to the config folder, `~` = user home; max depth 4, cycles → error). Silently ignored: `monitor`, `env`, `input:kb_*`,
  `decoration:blur*`, `*opacity*`, `plugin` sections, `xwayland`, `cursor`, `gestures`, `ecosystem`, `debug`.
* Unknown keys → warning; malformed values → error (line kept at default).

### 4.2 Keys (section:key = Config field, default)
general: gaps_in=5, gaps_out=20, border_size=2, col.active_border="rgba(33ccffee) rgba(00ff99ee) 45deg",
col.inactive_border="rgba(595959aa)", layout=dwindle, resize_on_border=true, extend_border_grab_area=15,
no_gaps_when_only=false (also accepted under dwindle: and master:) ·
decoration: rounding=10, dim_inactive (bool) + dim_strength (0..1) → inactiveDim, shadow { enabled, range,
render_power, color } (legacy drop_shadow, shadow_range, shadow_render_power, col.shadow accepted) ·
animations: enabled, + bezier/animation lines · dwindle: pseudotile, preserve_split, force_split, default_split_ratio,
split_width_multiplier, smart_split · master: mfact, new_status, new_on_top, orientation · input: follow_mouse (0/1;
2/3 → 1), mouse_binds_over_plugins=false (TileRack) · binds: scroll_event_delay=300 (ms, 0..2000) · misc:
background_color, wallpaper (TileRack), disable_hyprland_logo / disable_splash_rendering (→ showSplash
= false) · group: auto_group=true, groupbar { enabled, height, col.active, col.inactive } · rack: routing (serial, parallel, workspaces, wired),
titlebars, titlebar_height, fit, auto_pseudo, insert_after_focused, auto_wire=true, link=true, link_latency=0 (samples, 0..65536, 0 = automatic), scan_paths (separated by `;` or `,`), scan_timeout, crash_guard, workspaces
(1..10), font · bar: enabled, position, height, modules_left, modules_center, modules_right (comma separated).

Colours: `rgba(RRGGBBAA)`, `rgb(RRGGBB)`, `0xAARRGGBB`, `rgba(r, g, b, a)` (a = 0..1), `rgb(r, g, b)`. Gradients: up
to 10 colours separated by spaces, optional trailing `NNdeg`.

### 4.3 Binds
`bind = MODS, KEY, DISPATCHER[, ARGS]` — MODS may be empty; everything after the third comma is ARGS (may contain
commas). Modifier names: SHIFT, CTRL/CONTROL, ALT/MOD1, SUPER/WIN/MOD4/LOGO, combined with spaces, `_` or `+`.
Keys per `cfg/KeyNames.h`. `bindm = MODS, mouse:272, movewindow` / `mouse:273, resizewindow`. Mouse wheel:
`bind = $mainMod, mouse_down, workspace, e+1`. Dispatcher names are lower-cased. Several binds may share a combo (all
run, in file order); `unbind` removes earlier ones. Unknown keys / modifiers → error.

**Why ALT**: on Windows the SUPER key is owned by the OS (Start menu, Win+letter shortcuts), so the default
`$mainMod = ALT`. SUPER binds are accepted but documented as unreliable.

### 4.4 Rules, animations, exec-once
* `windowrule = RULE, PARAMS` and `windowrulev2 = RULE, PARAMS`: PARAMS are comma-separated matchers `class:REGEX`,
  `title:REGEX` (`initialClass`/`initialTitle` accepted as aliases); a param without a known prefix is a class regex
  (v1 syntax). RULE is one of the effects in 3.6 (with its arguments, e.g. `workspace 2 silent`, `size 900 600`).
  class = plugin manufacturer, title = plugin name. Invalid regex → error.
* `bezier = NAME, X0, Y0, X1, Y1`; built-ins: `default` (0.0, 0.75, 0.15, 1.0) and `linear`.
* `animation = NAME, ONOFF, SPEED, CURVE[, STYLE]` (speed in ds, 1 ds = 100 ms; ONOFF 0 may omit the rest). Known
  names: global, windows, windowsIn, windowsOut, windowsMove, layers, layersIn, layersOut, fade, fadeIn, fadeOut,
  fadeSwitch, fadeShadow, fadeDim, fadeLayers, fadeLayersIn, fadeLayersOut, border, borderangle, workspaces,
  workspacesIn, workspacesOut, specialWorkspace, specialWorkspaceIn, specialWorkspaceOut. Unknown name → warning.
  getAnimation resolves inheritance (see header); `global` defaults to {on, 8, default}.
* `exec-once = DISPATCHER ARGS` (e.g. `exec-once = load FabFilter Pro-Q 4`): TileRack runs these as dispatcher lines
  when a NEW, empty instance first opens its editor (never when a project is restored). Shell commands are NOT run.

### 4.5 Default config text (Config::defaultConfigText)
A complete, friendly, commented file in Hyprland's style that a Hyprland user recognises instantly. Must contain:
`$mainMod = ALT`; general (gaps 5/20, border 2, the cyan→green 45deg gradient, layout dwindle, resize_on_border);
decoration (rounding 10, shadow block); animations (Hyprland's current default beziers easeOutQuint / easeInOutCubic /
linear / almostLinear / quick, and animations global 10 default, border 5.39 easeOutQuint, windows 4.79 easeOutQuint,
windowsIn 4.1 easeOutQuint popin 87%, windowsOut 1.49 linear popin 87%, fade 3.03 quick, workspaces 3.5 easeOutQuint
slide); dwindle (pseudotile yes, preserve_split yes); master (new_status master); input (follow_mouse 1); misc; group;
rack and bar sections with all keys and explanations; commented example window rules
(`# windowrule = float, title:^(Spire)$`, `# windowrule = workspace 2 silent, class:^(iZotope)$`); commented exec-once
example; and these binds:

```
bind = $mainMod, RETURN, exec, launcher        bind = $mainMod, D, exec, launcher
bind = $mainMod, Q, killactive                 bind = $mainMod, V, togglefloating
bind = $mainMod, F, fullscreen, 0              bind = $mainMod, M, fullscreen, 1
bind = $mainMod, P, pseudo                     bind = $mainMod, J, togglesplit
bind = $mainMod, B, bypass                     bind = $mainMod, R, exec, rack
bind = $mainMod, H, exec, help                 bind = $mainMod, F1, exec, help
bind = $mainMod, C, exec, config               bind = $mainMod SHIFT, T, reopenclosed
bind = $mainMod, N, exec, wiring               bind = $mainMod SHIFT, N, exec, wiring project
bind = $mainMod, G, togglegroup                bind = $mainMod, W, changegroupactive, f
bind = $mainMod SHIFT, W, changegroupactive, b bind = $mainMod SHIFT, G, moveoutofgroup
bind = $mainMod CTRL SHIFT, arrows, moveintogroup, l/r/u/d   (four binds)
bind = $mainMod, S, togglespecialworkspace     bind = $mainMod SHIFT, S, movetoworkspace, special
bind = $mainMod, T, setlayout, toggle          bind = $mainMod, U, focuscurrentorlast
bind = $mainMod, arrows, movefocus, l/r/u/d                  (four binds)
bind = $mainMod SHIFT, arrows, movewindow, l/r/u/d           (four binds)
bind = $mainMod CTRL, arrows, resizeactive, -40 0 / 40 0 / 0 -40 / 0 40   (binde)
bind = $mainMod, 1..9, workspace, 1..9         bind = $mainMod SHIFT, 1..9, movetoworkspace, 1..9
bind = $mainMod, comma, chainmove, -1          bind = $mainMod, period, chainmove, +1
bind = $mainMod, bracketleft, chainfocus, -1   bind = $mainMod, bracketright, chainfocus, +1
bind = $mainMod, mouse_down, workspace, e+1    bind = $mainMod, mouse_up, workspace, e-1
bind = $mainMod SHIFT, R, reload
bindm = $mainMod, mouse:272, movewindow        bindm = $mainMod, mouse:273, resizewindow
```
Do NOT bind ALT+TAB / ALT+F4 / ALT+SPACE-system things beyond the above (Windows owns ALT+TAB and ALT+F4).
ALT+SPACE is also the global hotkey of PowerToys Run / Copilot, and ALT+F1 of NVIDIA App (a registered global hotkey
never reaches the plugin), hence setlayout on ALT+T and ALT+H as the help bind the empty-workspace splash shows; the
"Why ALT" comment says that system-wide hotkey tools take precedence.
`Config::defaults()` must parse the default text with zero errors and zero warnings (test it).

---------------------------------------------------------------------------------------------------------------------

## 5. Engine (Source/engine)

### 5.1 HostedPlugin
* Bus negotiation in `prepare`, first layout the plugin accepts (`checkBusesLayoutSupported` / `setBusesLayout`):
  (a) main in stereo + out stereo, a second input bus enabled as stereo sidechain only if the plugin has one and
  sidechainChannels > 0, every other bus disabled; (b) same with mono sidechain / no sidechain; (c) mono in → stereo
  out; (d) mono in → mono out; (e) instruments: no input (or disabled), stereo out; (f) whatever the plugin has now.
  Record the channel mapping (main in/out channel ranges, sidechain range) for process.
* `process`: one preallocated scratch buffer with max(totalIn, totalOut) channels. Fill main input from io (mono input:
  (L+R)/2), sidechain channels from the sidechain buffer (or silence), other channels zero; `processBlock`; take main
  output (mono → both channels). Then output trim (smoothed), dry/wet against the dry input delayed by the plugin's
  latency (smoothed mix), bypass crossfade ~10 ms between that result and the delayed dry. Fully bypassed (after the
  fade) the plugin is still processed (keeps it warm and its latency constant) — unless crashed.
* MIDI: plugins that accept MIDI get the incoming buffer; if `producesMidi()` the plugin's output replaces it.
* Crash guard (Windows, default on): `processBlock` runs inside an SEH `__try` in a separate function without C++
  objects needing unwinding; on an exception the plugin is marked crashed (atomic), outputs the delayed dry signal
  from then on, and is never processed again.
* Latency: `refreshLatency` reads `getLatencySamples()`. Sanity clamp 0..(2 s). The dry delay line capacity is
  allocated in prepare/refreshLatency (message thread only, while the engine guarantees the audio thread isn't using
  this plugin — see 5.2).
* Listens to `audioProcessorChanged` (latency changes) → posts to the message thread → `onLatencyMaybeChanged`.

### 5.2 RackEngine
* Thread safety: the audio thread takes a `juce::SpinLock` with try-lock at the start of `process`; if it fails it
  outputs the input unchanged (FX) / silence (instrument) for that block. The message thread holds the lock ONLY for
  short pointer/list swaps (never while preparing, releasing or destroying plugins, never while allocating big
  buffers): prepare new things outside, swap under the lock, destroy old things outside after the swap. Bypass/mix/gain
  are atomics. (A lock-free plan with a hazard pointer is acceptable instead if it keeps the same guarantees.)
* Routing serial: io flows through the plugins in chain order. parallel: every plugin gets a copy of the input (and of
  the MIDI); outputs are delay-compensated to the longest latency and summed (no normalisation). workspaces: plugins
  grouped by workspace (ascending id), each group serial, groups compensated and summed. Total latency: serial = sum;
  parallel = max; workspaces = max of group sums. An empty rack passes audio through (latency 0).
* Instrument variant (mainInputChannels 0): io starts silent.
* Any block size: chunk to maxBlockSize (split MIDI by sample position). Play head forwarded per block via
  `instance.setPlayHead`. Non-realtime flag forwarded (`setNonRealtime`) when it changes.
* Routing wired: a directed acyclic graph, the **custom wiring** (`engine/Wiring.h`), instead of chains.
  - Nodes: `in` (main input + host MIDI), `sc` (host sidechain bus, FX variant only), `id:N` (a plugin), `out`. Wires:
    `audio` (audio out → main in), `sidechain` (audio out → sidechain in), `midi` (MIDI out → MIDI in; `out` has none).
    Several wires into one port are summed (MIDI merged); an output feeds any number of inputs. No duplicates, no
    self-connections, no loops (all three types count, they share one processing order).
  - The custom wiring is kept in every routing mode and heard only in wired. `setRouting (wired)` without one creates
    it from the mode being left, so the sound doesn't change. The **effective wiring** is what is heard: the custom one
    in wired mode, else the one the classic mode amounts to (`Wiring::implied`, computed, never stored). Wired mode
    without a custom wiring (after `clearCustomWiring`) plays like serial.
  - `setWiring` drops impossible wires and returns false if there were any. `addPlugin` / `removePlugin` never change
    the custom wiring. A wired id without a plugin (missing placeholder) passes audio and MIDI through.
  - Rendering: every plugin once per block in topological order, also when it doesn't reach `out`. No audio wire in →
    silence; nothing wired into `out` → silence.
  - Latency: arrival (n) = the longest path from the inputs to n over audio and sidechain wires; every wire is delayed
    by arrival (to) − out (from), so sidechains are aligned with the main signal too (the classic modes feed the host's
    sidechain undelayed). Total = arrival (out). MIDI is not delayed. An unchanged wire keeps its delay line across a
    rebuild; a new wire, or one whose delay changed, fades in over ~10 ms. Removing a MIDI wire, also by switching to
    a classic mode, sends all-notes-off to the plugin it fed.
  - Sidechain on demand: a wire into a plugin's sidechain works without a host sidechain (and in the instrument
    variant). The plugin is then re-prepared with the bus enabled while the published plan passes it through (a short
    gap in that plugin). If it refuses the bus it loses that port; the custom wiring keeps the wire, the effective one
    doesn't show it.
* Remote nodes (`engine/Remote.h`, for linked racks, 5.5): `NodeRef::remote (instance, node)`, text
  `@0123456789abcdef/id:3`, is a node of another rack and may only be the source of a wire. `setRemoteSources` gives
  the engine an object per remote node that delivers its audio and MIDI; `getLatency()` of it counts like the output
  latency of a local node, so the rack's other branches are delayed to match and the total rises. No object = silence,
  latency 0. MIDI from another rack lags like its audio, and local MIDI into the same node is delayed to match.
  `setTaps` gives it a sink per local node (`in`, `sc`, `id:N`, `out`) that gets the node's output in every routing
  mode. `getNodeLatency (node)` = samples by which a node's output lags the rack's input. Shared pointers are released
  on the message thread, after the audio thread has let go.
* `getLoad`: `juce::AudioProcessLoadMeasurer` or equivalent, smoothed.
* `onLatencyChanged` fires on the message thread when the total changes (after add/remove/reorder/routing/latency).

### 5.3 Fake plugins for tests (Tests/framework/FakePlugins.h/.cpp, written by the engine task)
`tr::test::FakePlugin : juce::AudioPluginInstance` configurable via a Spec: name, manufacturer, latency (pure delay),
gain, instrument (sine at the last MIDI note, no input bus), sidechain bus (adds sidechain * scGain), midiOut
(transposes notes +12), mono (mono buses), numParameters, hasEditor=false, crashOnProcess (null write, for the crash
guard test). Plus `std::unique_ptr<FakePlugin> makeFake (Spec)` and a `FakeInstanceFactory` (implements
RackSession::InstanceFactory: maps description names to Specs) for session tests.

### 5.4 MacroBank
* 64 parameters `macro_01`..`macro_64`, range 0..1, default 0. Name "Macro N" when unmapped, "M<N> <plugin>: <param>"
  when mapped (getName override, truncated to the host's max length); `owner.updateHostDisplay
  (ChangeDetails().withParameterInfoChanged (true))` after mapping changes.
* Audio → hosted: `pushToHostedParameters` (audio thread) compares each mapped macro's value with the last pushed
  value and calls `hostedParam->setValue (v)` (lock-free in JUCE's VST3 host) when it changed by > 1e-6.
* Hosted → macro: one `juce::AudioProcessorListener` per hosted instance (attached in `pluginsChanged`):
  `audioProcessorParameterChanged` for a mapped parameter (message thread) → `macro->setValueNotifyingHost (v)` and
  record it as last pushed (no echo). Learn: the first gesture begin / value change on any hosted parameter while
  learning maps it and ends learn (`onMappingChanged`). Ignore changes that arrive on non-message threads for learn.
* State: mappings by (macro, window id, parameter index, cached name). Unmapped on window close.

---------------------------------------------------------------------------------------------------------------------

### 5.5 Instance link (Source/link, `tr::link`)
Lets the TileRack instances of a DAW find each other and pass audio and MIDI. Effect and instrument are different DLLs and
some DAWs use helper processes, so instances share nothing but **named shared memory**
(`Local\TileRack.link.<protocol>.<group>...`): no pointers, no JUCE types, no network, no threads of its own.
* **Group** = the DAW process. A helper process belongs to its parent if the parent is older and one of both executables
  lies in the other's install folder (at least 3 levels deep). Projects open in the same DAW process are one group.
* `Hub` (message thread, polls at ~10 Hz, ~30 Hz on request): registry (128 instances), one snapshot text per instance
  (512 KB), mailbox with replies (64 KB per message; not accepted within ~2 s → error, so it didn't happen).
* `TapWriter` / `TapReader`: one ring (2^17 samples, stereo + MIDI) per tapped node, any number of readers, lock-free, no
  allocation or system call on the audio thread.
* **Timing**: hosts run tracks in any order and some ahead of time, so a reader delivers the signal delayed by exactly
  D = max (both sides' maximum block size, `rack:link_latency`). Both sides are aligned by the host's sample position;
  a changed offset is taken only when several blocks confirm it. Missing data fades to silence. States: active, waiting
  (no data), late (too late for D). Offline a reader waits up to ~20 ms per block. Different sample rates: waiting.

## 6. Catalog (Source/catalog, Scanner/)

* `PluginCatalog` uses a `juce::AudioPluginFormatManager` with `juce::VST3PluginFormat` only. Cache file
  `getDataDirectory()/plugins.xml`: `<TILERACKCATALOG version="1">` with the KnownPluginList XML, `<RECENT>`,
  `<FAVOURITES>`, `<FAILED file=.. reason=..>`. Written atomically (temp file + replace) under a
  `juce::InterProcessLock ("TileRackCatalog")`; re-read at startScan if another process updated it.
* Scan thread: list `.vst3` files (`VST3PluginFormat::searchPathsForPlugins`, recursive) in the default folder
  (`C:\Program Files\Common Files\VST3`) + extra paths; skip TileRack's own bundles; skip up-to-date files unless
  rescanAll; remove entries whose files vanished. Up to 4 scanner processes in parallel (`juce::ChildProcess`, make
  sure no console window flashes — use the right creation flags or a GUI-subsystem scanner), each with the timeout;
  results via the scan protocol (ScanProtocol.h); crashes/timeouts recorded as failed. Progress + ChangeBroadcaster.
* Scanner executable lookup: next to the current module (`File::currentExecutableFile` is the plugin DLL inside the
  bundle; the build copies `TileRackScanner.exe` there), then `getDataDirectory()`. Missing → in-process scan of each
  file on the message thread (via `MessageManager::callAsync`, one file per message so the UI stays responsive).
* `findPlugin` and recents/favourites per the header. Recents: most recent first, max 30 stored.
* `createInstance` on the message thread via the format manager.
* Scanner exe (`Scanner/ScannerMain.cpp`): `int main (argc, argv)` with `juce::ScopedJuceInitialiser_GUI`, calls
  `scanproto::runScanner`. No UI, no message boxes; must survive plugins that print to stdout.

## 6.3 Fuzzy matching (Source/util/FuzzyMatch, written by the cfg task)
Per the header. Tests: ranking examples ("proq" → "Pro-Q 4" first; "ozmax" → "Ozone 12 Maximizer"; "c3" → "Pro-C 3").

---------------------------------------------------------------------------------------------------------------------

## 7. Session (Source/session, header `session/RackSession.h`)

### 7.1 Responsibilities
Owns WindowManager + RackEngine, `juce::SharedResourcePointer<cfg::ConfigManager>` and
`juce::SharedResourcePointer<catalog::PluginCatalog>`, the macro bank pointer, missing-plugin placeholders, listeners,
notifications, transport info, crash watch (a timer posts "X crashed and was disabled" once per plugin).

* Applies config: `wm.setSettings (config.toWmSettings())`, crash guard to plugins, catalog extra paths + timeout;
  posts "Config reloaded" (success) or "Config: N error(s)" (error); listeners' `configChanged`.
* WM `onChange` → keeps engine workspace membership in sync (Routing::workspaces) → listeners' `layoutChanged`.
  Listeners always get `windowAdded (id)` BEFORE the first `layoutChanged` that contains that window (suppress WM
  notifications during load/close and send one `layoutChanged` at the end).

### 7.2 Session dispatchers
Optional trailing `id:N` targets window N instead of the focused one where it makes sense.

| dispatcher | args | behaviour |
|---|---|---|
| killactive / closewindow | [id:N] | closeWindow; the plugin (description, state, workspace, floating bounds, chain position, bypass/mix/gain) is kept in a ring of the last 10 closed plugins and a notification names the reopen bind |
| reopenclosed | | recreate the most recently closed plugin from that ring (nothing left → a hint); it only rejoins the focused group (auto_group) if it was a tab when it was closed |
| load / loadfloat | name | `catalog.findPlugin` → loadPlugin (loadfloat: floating); not found → error notification |
| bypass | [all \| none \| id:N] | toggle bypass of focused / bypass all / un-bypass all |
| mix | 0..100 [id:N] | wet % |
| gain | dB [id:N] | output trim |
| routing | serial \| parallel \| workspaces \| wired \| next \| prev | engine routing (stored in the project state); next / prev cycle in this order |
| wire | FROM TO [audio \| sidechain \| midi] | add a wire (default audio); nodes: in, sc, out, id:N, focused, or @RACK/NODE in another rack (7.5); separated by spaces or commas |
| unwire | FROM TO [audio \| sidechain \| midi \| all] | remove the wires between two nodes (default all) |
| wiring | reset \| clear \| arrange | reset: custom wiring = the serial chain; clear: no wires at all; arrange: forget the node positions |
| wiring | set WIRES\|none, restore MODE [WIRES], place NODE X Y\|auto [NODE X Y ...], lane N\|auto | for the wiring editor: the whole wiring as text (`in>id:3:audio @…/id:2>id:3:sidechain`), wiring + routing mode (undo), a node's position, the rack's place in the "All tracks" view |
| on | @RACK DISPATCHER ARGS | run a dispatcher in another rack (7.5) |
| rackname | [TEXT] | the rack's own name; nothing = automatic |
| showplugin | id:N [HWND] | show a plugin's editor: in the TileRack editor if it is open, else as a pop-out (8.11) above that window; → listeners' uiCommand |
| chainmove | +1 \| -1 \| N [id:N] | move in chain by delta |
| chainorder | id,id,... | full order (from the rack panel) |
| chainfocus | +1 \| -1 | focus next/previous plugin in chain order |
| learn | [macro 1..64 \| cancel] | MacroBank learn (notification tells the user to touch a parameter) |
| unmap | macro 1..64 | clear a macro mapping |
| reload | | ConfigManager::reload |
| rescan | | catalog full rescan |
| notify | text | post an info notification |
| exec | launcher \| help \| rack \| wiring \| config \| scan \| ... | `scan` = rescan; everything else → listeners' uiCommand ("exec", arg) |

`wire`, `unwire` and `wiring` edit through `editWiring` (7.3), so they switch the routing to wired. An unknown node, a
missing port, a loop, an existing wire (`wire`) or no matching wire (`unwire`) → error notification, no change.

Anything else → `wm.dispatch`; if the WM doesn't know it → listeners' `uiCommand (dispatcher, args)`; if nobody
handles it → error notification "Unknown dispatcher 'x'". Errors from the WM → error notification.

### 7.3 Loading & closing
loadPlugin: instance (factory or catalog, with the engine's sample rate/block size, or 48000/512 if unprepared) →
`HostedPlugin` → `wm.createWindow` (title = description name, klass = manufacturer, preferred size/resizable from
options, auto-pseudo per config when `!resizable`) → `engine.addPlugin (id, plugin, chainIndex)` (chainIndex -1 →
after the focused plugin if insertAfterFocused, else end) → macros.pluginsChanged → recents → listeners
windowAdded, layoutChanged, chainChanged → success notification "Loaded <name>". Slow instantiation is expected.
closeWindow per header order.

**Wiring.** `editWiring (fn)` hands fn a copy of the effective wiring; if fn returns true the result becomes the custom
wiring, the routing becomes wired and listeners get one chainChanged. An edit in a classic mode therefore starts from
what is heard. While a custom wiring exists, in whatever routing mode, the session keeps it complete:
* Loading (`rack:auto_wire`, default true): the plugin is spliced in after the plugin it follows in the chain and takes
  over its outgoing audio wires; without such a predecessor or such wires it goes between everything that fed `out` and
  `out`. An instrument is only added to `out`. MIDI from the predecessor if it produces MIDI, else from `in`; sidechain
  from `sc` if the host feeds one. auto_wire = false: it arrives without wires; in wired mode the "Loaded"
  notification says so.
* Closing (also a missing placeholder): what fed the plugin is wired to what it fed. The closed-plugin ring keeps its
  wires, those bridge wires and its node position; `reopenclosed` restores the wires whose other end still exists and
  removes the bridges they replace.
* closeAllWindows and setState start without a custom wiring; the routing mode stays wired after closeAllWindows.
* `getWiringSnapshot` / `restoreWiringSnapshot` (routing + custom wiring) are for undo in the editor.

### 7.4 State
`juce::ValueTree ("TILERACK")` → XML → `copyXmlToBinary`. Attributes: version=1, variant (fx|instrument),
editorW, editorH, routing. Children: the WM tree, `<CHAIN order="..."/>`, `<PLUGINS>` with one
`<PLUGIN window=.. bypass mix gain>` holding the PluginDescription XML and `<STATE>` base64 of the plugin state, the
MacroBank tree; `<WIRING><WIRE from="in" to="id:3" type="audio"/>…</WIRING>` if there is a custom wiring (whatever the
routing); `<WIRENODES><NODE ref="id:3" x=.. y=../>…` for the node positions of the wiring editor. States without these
two load as before, impossible wires are dropped. Missing plugins keep their saved description + state + settings and are written back unchanged.
setState: closeAllWindows, restore WM, instantiate every plugin (failures → missing placeholders, one summary error
notification), restore engine order/routing, macros, then windowAdded for all + layoutChanged + chainChanged. Windows
in the WM tree without a PLUGIN entry are closed. Unknown/newer versions: best effort, never crash on garbage input.
`version` is the state format (`kStateVersion` in RackSession.cpp; every build so far wrote 1; a tree without it is
read as 1). A newer format loads best effort with a warning toast; an older one is converted by `migrateState` first.
The processor wraps it in `<TILERACKPLUGIN version="1" mix output>` with the session state base64 in `<SESSION>`.
`Tests/unit/session/LegacyStates.h` holds frozen states written by earlier builds: they must keep loading.

### 7.5 Linked racks (`session/LinkedRacks.h`, `session/SessionLink.*`)
All instances of a project know each other (5.5) while `rack:link` is on. The processor calls `startLink`; a session
without it is on its own.
* **Identity**: a random 64 bit id, saved with the project (`<LINK>`, with the own name and the lane). A duplicated track
  gets a new id and also answers to the old one, unless that rack is there. An instance in use that loads a state keeps
  its id. Name for display: `rackname`, else the host's track name (`updateTrackProperties`, also the colour), else
  "Rack N". RACK in a dispatcher is an id or a unique name in any case, `@"Drum Bus"/id:2` with spaces.
* **Snapshot**: every rack publishes itself (`RackInfo`: name, colour, routing, nodes, latencies, effective and custom
  wiring, states of its incoming wires), collected, never while a state is restored. `getLinkedRacks()` = all racks
  including this one, by lane, then by when they joined; `linkChanged` → listeners.
* **Commands**: `dispatchTo (rack, line, reply)` and `on`. Allowed in another rack: wire, unwire, wiring, routing, bypass,
  mix, gain, load, killactive / closewindow with id:N, reopenclosed, rackname, showplugin. They act like the same
  line typed there; errors go back to the sender.
* **Cross wires** (source `@RACK/NODE`) belong to the receiving rack: its wiring, its project state. With a remote TO,
  `wire` / `unwire` are forwarded there. The sending rack taps exactly the nodes others listen to. States: active,
  waiting, late, missing, loop, off. A closed source plugin or rack leaves the wire in place, silent; reopening
  reconnects it. In a classic routing mode stored cross wires are neither heard nor tapped.
* **Loops** through several racks are refused (`LinkGraph`). If one arises anyway (two edits at once, a loaded project),
  every rack works out the same victim: of the loop's cross wires, what the receiver with the highest id takes from
  that node is silenced until the loop is gone.
* The processor reports an infinite tail while cross wires come in and tells the host that the project changed
  (`onProjectChanged`) after edits of the wiring, the name or by another rack.

---------------------------------------------------------------------------------------------------------------------

## 8. UI (Source/ui)

### 8.1 Native surfaces (EmbeddedSurface)
Hosted editors are native child windows, so every visual element that must appear above or be clipped against them is
an `EmbeddedSurface` (own child HWND, see header). Implementation (Windows): the content component is
`addToDesktop (0)`-ed (JUCE peer), its HWND wrapped with `HWNDComponent::setHWND` (JUCE re-parents it into the editor
peer as WS_CHILD and keeps it positioned at this component's area, DPI-correct). `setCornerRadius` applies
`SetWindowRgn (CreateRoundRectRgn …)` in physical pixels after every resize. Content peers should use the software
renderer (`peer->setCurrentRenderingEngine (0)`) unless proven fine with Direct2D + regions. Z-order via
`SetWindowPos (HWND_TOP / HWND_BOTTOM / after)` with SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE. Destructor: hide, detach
(`setHWND (nullptr)` happens in HWNDComponent), `content.removeFromDesktop()`.

### 8.2 DesktopView (the monitor)
* Covers the whole editor; the Bar is a lightweight sibling above it; `setReservedArea` = bar edge.
* Paints: wallpaper (config image cover-fit, else procedural: background colour + soft radial glows in the two accent
  colours at low alpha + a faint vignette; cached Image, regenerated on resize) → for each visible placement in zOrder:
  shadow (if enabled) and border ring (active gradient for the focused window, inactive otherwise; `inactiveDim`
  darkens inactive borders; crashed/missing windows use the error colour). Borders animate: colour crossfade over the
  `border` animation; gradient angle sweep over `borderangle` (style `loop` = continuous rotation at ~30 fps).
  Empty visible workspace + showSplash: centred "tilerack" logo (gradient text) and two hint lines built from the
  actual binds (e.g. "ALT + RETURN  open the launcher", "ALT + F1  keybinds").
* Frames: one `EmbeddedSurface` + `FrameContent` per window (created in windowAdded/syncAllWindows, destroyed in
  windowAboutToClose BEFORE the session destroys the plugin). Hidden placements → `setVisible (false)`.
* Animations (cfg::Bezier with the resolved AnimationDef; disabled → instant): `windowsMove` when placements change,
  `windowsIn` (style `popin N%`: start at N% of the target size, centred) for new windows, `windowsOut`: the frame is
  destroyed immediately (editor must die) but its border ring shrinks/fades out, `workspaces` style `slide` /
  `slidevert` (old workspace's frames move out by the monitor width/height, new ones in; direction by workspace id).
  A frame's animated rect may extend beyond the monitor: the native surface gets the intersection with the monitor
  area and `FrameContent::setVirtualFrame` gets the full rect relative to the surface, so content slides instead of
  squashing. `fitEditor` runs once at the start of a move with the TARGET size (so plugin UIs re-layout once), and
  again when the animation ends if the final size differs. Ticks via `juce::VBlankAttachment` or a 60 Hz timer only
  while something animates.
* Z-order: after a layout, restack the frame surfaces by zOrder (bottom → top) and then call `onRestacked` so the
  editor re-raises overlays and notifications.
* Mouse: hover a gap → `hitTestSplit (p, gapsIn + borderSize + 3)` → resize cursor; drag → `wm.dragSplit` live
  (no animation), `fitEditor` throttled to ~10 Hz plus once on mouse up. `resizeOnBorder`: dragging within
  `extendBorderGrabArea` of a floating frame's border resizes it. Title bar drag (FrameContent callbacks): floating →
  move live; tiled → drag & drop with a **drop preview** surface (an `EmbeddedSurface` card in the accent colour at
  ~35% brightness with a 2 px accent border, an arrow icon and "swap" / "insert left" text, raised to top) at the
  highlight rect; release → `wm.dropWindow`; Escape cancels. Title double-click → `fullscreen 1`.
* `beginMouseBind`: movewindow / resizewindow semantics per header; poll `InputHook::isMouseButtonDown` +
  `getMouseScreenPosition` at 60 Hz until release (no mouse capture needed).
* Focus follows mouse (`followMouse == 1`): 30 Hz poll; when the mouse is over a visible frame that isn't focused and
  no button is down and no overlay is active → `wm.focusWindow` (WM focus only, no Win32 focus change). Click to focus
  always works (`activated` callback + `focusWindowAtScreenPos` from the hook).

### 8.3 FrameContent (hyprbars-style decorations + editor)
* Title bar (if `titlebars`), height titlebarHeight: background `surface` (focused: a 2 px gradient line at the bottom
  in the active border gradient), left: status dot (accent focused / textFaint / `bypassed` colour / error), plugin name
  (font 13 bold) + manufacturer (textDim, 12), right: latency badge ("4.2 ms", only if > 0), icon buttons (22 px,
  hover circle): bypass (power; lit `bypassed` colour when bypassed), float, fullscreen (maximize), close (red hover).
  Right-click → PopupMenu: Bypass, Floating, Pseudotile, Fullscreen, Maximize, Move to workspace ▸ (1..N, special),
  Chain ▸ (earlier, later), Group ▸ (toggle group, move out of group), Learn macro from this plugin, Close.
  Buttons dispatch with `id:N` arguments where the dispatcher supports them; WM dispatchers act on the focused window,
  so `activated` (focus) runs first on any mouse down.
* Group bar (if grouped + groupbar enabled): equal-width tabs above the title bar; active tab filled with groupActive,
  inactive with groupInactive; click → `changegroupactive, <1-based index>`.
* Body: `surfaceAlt`; the hosted editor per fit mode (header); a missing plugin shows a card (warning icon, "<name> is
  not installed", "Its settings are kept in the project"); no GUI → `juce::GenericAudioProcessorEditor`.
* Natural size = editor size right after creation; plugin-initiated resizes (outside our own fit call) update it and
  fire `naturalSizeChanged` (DesktopView → `wm.setPreferredSize`).
* Before a hosted editor is deleted (any path: frame closed, plugin unloaded, session reset, TileRack's editor closed),
  a resizable plugin editor (not the generic editor) is hidden and put back to its natural size at content scale 1,
  so plugins that remember their editor size globally (FabFilter: registry, written on every resize) keep their own
  size in other hosts instead of a tile size. Skipped when the plugin crashed or its window is already gone.
  Several editors of the same plugin (PluginDescription identifier) share one process-wide own size: an editor that
  opens at the current size of a live sibling (the plugin's remembered tile size) takes the shared own size as its
  natural size, plugin-initiated resizes update it, and closing restores it, so whichever closes last leaves it.
* Put pure fit math in `ui/FitMath.h` (a function from (area, natural size, resizable, mode) to target editor bounds +
  scale) so it is unit-testable (Tests/unit/ui).

### 8.4 Theme & icons (`ui/Theme.h`)
`Theme::fromConfig`: geometry from config; accent/accent2 = first two active-border colours; groupbar colours;
background = misc:background_color. Fonts: `juce::FontOptions (fontName, h, style)` with fallback to "Consolas" if the
typeface isn't installed (check once). Icons: clean 1.6 px rounded strokes, drawn from paths in a unit box.

### 8.5 Bar (waybar look)
Translucent `barBackground` strip (top or bottom per config) over the wallpaper; modules are pill "islands"
(`moduleBackground`, radius = height/2, 6 px apart, 8 px margin). Font 13. Modules:
workspaces (pills for 1..max(5, highest occupied, active); active = gradient-filled pill with dark text; occupied =
text + small dot; empty = textFaint; special "S" pill when occupied (accent outline when visible); click → workspace N;
wheel → e±1) · window (instrument/plugin icon + focused title bold + manufacturer dim; "desktop" when none) · chain
(`IN › Pro-Q 4 › Pro-C 3 › OUT` for serial, `IN ⇉ 3 parallel ⇉ OUT`, per-workspace `ws1: 2 › ws2: 1`, wired
`IN ⇢ 3 wired ⇢ OUT`, or `2/3 wired` if a plugin has no wires, the tooltip names it; click → `exec wiring`; bypassed names
dimmed with a strike line; focused one accent; click a name → `focuswindow id:N`; overflow "+N") · routing (icon +
label, click → `routing next`; with other racks in the project also "3 racks", narrow "3": click → `exec wiring project`,
the tooltip lists them) · layout (dwindle/master icon, click → `setlayout toggle`) · latency ("12.4 ms", tooltip
samples) · cpu ("cpu 3%") · tempo ("♩ 128.0", "▶" when playing) · scan (only while scanning: "scan 37/180") · buttons
(+ launcher, rack, gear config, ? help). Hover = surfaceHover. Refresh timer 10 Hz for live values.

### 8.6 Overlays
`OverlayHost` = lightweight placeholder holding one EmbeddedSurface whose content is the panel; corner radius =
theme.rounding; raised to top; the editor positions it at `panel->getPreferredBounds (desktopArea)`. The panel draws
its own 2 px active-gradient border inside its bounds.
* Launcher (~620 x 480, centred at 1/3 height): search field (no border, font 16, placeholder "Search plugins…  (> for
  commands)"), filter chip (All / Effects / Instruments / Favourites, Tab cycles), rows 34 px (icon, name with matched
  characters in accent, manufacturer dim, right: "Instrument"/"FX" + star), selected row highlighted with an accent
  bar; footer with key hints; empty query shows Recents then everything A-Z; ">" mode fuzzy-matches dispatcher names
  (list of known dispatchers + the config's binds as examples) and runs the typed line. Up/Down/PageUp/PageDown/Enter
  /Shift+Enter/Ctrl+Enter/Tab/Ctrl+F/Escape as in the header. Scan progress / "No plugins yet — press Ctrl+R to scan".
  Enter → `dispatch ("load", identifier)` with the exact name (or the description's createIdentifierString) — the
  session resolves it via findPlugin.
  `exec launcher @RACK [query]`: a strip below the header names the target rack (track colour, plugin count); Enter, with
  or without modifiers, loads into that rack (`dispatchTo`) and goes on to `exec wiring project`. The launcher follows the rack if it is
  renamed; if it isn't there or the name isn't unique the strip says so and nothing is loaded. Commands run here.
* Help: "Keybinds" title, grouped two-column list (combo pill + description from the dispatcher), mouse binds, config
  file path; scrollable; Escape closes. An "About" footer button (or `exec help about`) switches to the About view:
  version, copyright and the AGPL "Appropriate Legal Notices" (licence, no warranty, where the source is, JUCE / VST3
  SDK credits, Steinberg trademark) from `Source/AppInfo.{h,cpp}`.
* Rack panel (~760 x 70% height): routing segmented control (Serial, Parallel, Workspaces, Wired; segments as wide as
  their labels), a "Wiring…" button (or W) → `exec wiring`, one line describing the mode (wired: the list order doesn't
  change the sound), totals (latency, load), rows in chain order: drag grip
  (drag to reorder → `chainorder`), index, name (click → focuswindow), workspace badge, bypass toggle, mix slider,
  gain slider, latency; macros section: mapped macros with clear buttons + "Learn" button (`learn`) + hint text.
  Refreshes on chainChanged (the editor forwards) and a 4 Hz timer.
* Wiring editor: 8.10.
* Config panel (~80% of the desktop): `juce::CodeEditorComponent` + a custom `CodeTokeniser` (comments, section
  names, keys, `$variables`, numbers, colours, keywords like bind/animation); header with file path and buttons Save
  (Ctrl+S), Revert, Open externally; footer listing parse errors/warnings of the CURRENT text (debounced 300 ms).

### 8.7 Input & binds (editor)
The editor implements `InputHook::Handler`:
* Key: every bind (type bind/binde; binde also on repeat) with exact `mods` and `keyCode` runs its dispatcher
  (`runDispatcher`). Swallow when at least one bind matched. When an overlay with a text field is open, binds without
  modifiers are ignored (so typing works); Escape closes the overlay.
* Mouse down: a `bindm` with exact mods + button over a window → `desktop.beginMouseBind` and swallow; otherwise
  click-to-focus (`focusWindowAtScreenPos`) and, if an overlay is open and the click is outside it, close the overlay
  (not swallowed).
* Wheel: binds on mouse_up/mouse_down with exact mods → dispatch, swallow.
* `keyPressed` (JUCE) handles the same binds as a fallback when no hook is active.

### 8.8 Notifications
Toasts: top-right of the desktop area (margin gapsOut), 360 px wide, stacked (max 4, newest on top), each a native
surface (or one surface sized to the stack): `surface` background, 4 px left stripe in the kind colour
(info = accent, success, warning, error), icon, wrapped text (font 13); slide in from the right over 150 ms; click to
dismiss; auto-dismiss after durationMs. Config error banner: full desktop width at the top of the desktop area, error
colour background, "Config error (line N): message  (+K more)"; click → `exec config`.

### 8.9 DPI
Our machine runs at 100 %. Follow JUCE's own patterns (8.1) so 125-200 % work too; never mix physical and logical
coordinates; content components inside surfaces use the theme sizes directly (JUCE scales per peer).

### 8.10 Wiring editor (`ui/WiringPanel.cpp`, `exec wiring`, ALT + N)
An overlay panel (~92 % of the desktop) that shows the effective wiring (5.2) as a graph and edits it through
`RackSession::editWiring` (7.3), so the first edit in a classic mode switches to wired. Geometry, auto-layout, wire
routing and the view maths are pure functions in `ui/WiringLayout.*` (canvas units, 1 unit = 1 px at 100 %).
* Nodes: IN, SIDECHAIN (FX variant), OUT and one box per plugin or missing placeholder. Inputs on the left edge, outputs
  on the right: audio = filled circle, sidechain = ring, MIDI = small square. Nodes without a saved position are placed
  by the auto-layout. The first node drag saves the positions of all nodes with the project (WIRENODES, 7.4), Arrange
  forgets them.
* Wire drag: from any port, either direction. Legal ports are highlighted; the wire takes the port under the mouse, else
  the nearest legal one within 28 px, else the matching port of the node under the mouse. A refused drop shows
  `canConnect`'s reason in the status line. From an input with exactly one wire the drag picks that wire up (Ctrl: starts
  another one): dropped on a port it is re-plugged, on empty canvas removed.
* Node drag: moves the node and snaps level with a neighbour. A plugin without audio wires dropped on an audio wire is
  spliced into it.
* Click selects a wire or node; double-click removes a wire / shows a plugin (`focuswindow id:N`, closes the panel); a
  click on the bypass dot toggles bypass. Context menus: wire (Disconnect), port (Connect to ▸, Disconnect from ▸,
  Disconnect all), node (Bypass, Show plugin, Disconnect, Close plugin), canvas (Add plugin, Undo, Redo, Arrange, Fit).
* View: drag empty canvas or the middle button = pan, wheel / Shift+wheel = scroll, Ctrl+wheel = zoom 40..160 %. Opens
  fitted to all nodes.
* Header: routing mode selector, Add plugin, Arrange, Fit, Reset (one chain in rack order; only in
  wired mode). Below 470 px content height header and mode selector share one row. A status line above the
  footer describes what is hovered, selected or dragged, and warns when nothing is wired to OUT.
* Keys: Del / Backspace remove (a node: disconnect, never close), Ctrl+Z, Ctrl+Shift+Z / Ctrl+Y undo / redo (100 steps;
  also node moves, Arrange, Reset and the mode selector; dropped when a plugin is added or closed), Tab / Shift+Tab select, Enter show plugin, B bypass, F fit, A arrange,
  Escape cancels a drag or closes the menu (`OverlayPanel::wantsEscapeKey`), else closes the panel.
* **All tracks** (switch in the header, key T, `exec wiring project`, ALT + SHIFT + N; `exec wiring` takes the
  view shown last, kept while the instance lives, `exec wiring rack` this rack; `exec wiring project` closes the panel if that view is
  shown already): every linked rack (7.5) as a lane, stacked, with the track's name, colour, routing, plugin count and latency and its own
  IN … OUT graph. All of the above works in every lane; other racks are edited with `dispatchTo`, shown at once and
  taken back if the rack refuses. Lane title: drag = reorder (`wiring lane`), chevron = collapse, double-click = rename
  (`rackname`), "+" = `exec launcher @RACK`, menu (routing, reset, arrange).
  Undo covers wires, routing and node positions of all lanes, not their order, names or collapsing.
* Cross wires run from any output, here also from OUT, to an input in another lane. Hover shows both ends and the
  added latency; waiting, late, missing and loop are marked at the wire. "This rack" shows incoming ones as source chips at the left
  edge and outgoing ones as a mark at the port. Double-click on another rack's plugin → `showplugin` there (8.11).

### 8.11 Pop-outs (`ui/PopoutWindows.*`, `showplugin`)
A hosted plugin's editor in a native window, for when this instance's TileRack editor is closed. Owned by the processor.
* Each window is a FrameContent (8.3) without title and group bar, so fit, content scale, scroll strips, natural size and its
  restoring are the same. Title "Pro-Q 4 — Drums"; opens at the natural size (at most the screen); resizable if the
  plugin is; follows a plugin that resizes itself. One per plugin: asked again, it comes to the front.
* Owner (GWLP_HWNDPARENT) = the top-level window of the HWND in the command, so it stays above it. Windows destroys
  it with its owner: `PeerDestroyGuard` saves the plugin's view and the pop-out is closed properly right after. First place:
  the middle of the owner, further ones shifted; later where it was when it closed (kept while the instance lives).
* A plugin can have one editor only: opening the TileRack editor closes all pop-outs, and while it is open `showplugin`
  focuses the plugin there, closes the overlay and brings that window to the front (an error if the host has hidden it).
  They also close with the plugin and the instance.

---------------------------------------------------------------------------------------------------------------------

## 9. Processor, editor, harness (integration)

* Buses: FX = main in (stereo, mono allowed) + main out (stereo, mono allowed, same as in) + sidechain in (stereo,
  disabled by default, mono allowed). Instrument = main out stereo (mono allowed), no inputs. MIDI in for both.
* Parameters (in this order): `mix` "Mix" 0..100 % (default 100, latency-compensated against the dry input),
  `output` "Output" -24..+24 dB (default 0), then the 64 macros. Values saved in the state.
* processBlock: denormals off; clear extra outputs; stereo working copy for mono layouts (preallocated in
  prepareToPlay); master dry copy delayed by the total latency (delay line with 2 s capacity allocated in
  prepareToPlay); session.process; mix + output gain (smoothed). setLatencySamples on prepare and from
  session.onLatencyChanged (message thread). Tail = max of hosted plugins' tails (cached on chain changes), infinite while
  wires from other racks come in.
* Editor: default 1600 x 900 (or the saved size), resizable with a corner, limits 720x420 .. 7680x4320, stores its
  size in the session. Children: DesktopView (fills), Bar (top/bottom strip), NotificationLayer, OverlayHost. Theme
  from the config (rebuilt on configChanged). Session listener → forwards (8.x). On first show: start a catalog scan
  if it never scanned ("Scanning plugins… (first run)" notification); `session.runExecOnceIfNeeded()` shortly after.
  `runDispatcher`: exec launcher|help|rack|wiring|config → overlays, exec scan → rescan, togglebar, closeoverlay; else
  session.dispatch.
* Demo / screenshot harness (`ui/DemoScript.{h,cpp}`, owned by the editor; dev builds only: CMake option
  `TILERACK_DEV_TOOLS` (default ON) - release builds (OFF) compile it, the fit traces and the `*ForTesting` hooks out;
  the test runners always have them): if the environment variable
  `TILERACK_DEMO` names a script file, run it line by line after the editor is visible: `load <name>`,
  `loadfloat <name>`, `dispatch <dispatcher> [args]`, `wait <ms>`, `settle` (wait until no animation, max 3 s),
  `size <w> <h>` (resize the editor/top-level window), `overlay launcher [query] | help | rack | wiring | config | close`,
  `wiredrag <node>:<port> -> <node>:<port>` and `wiremove <node> <dx> <dy>` (real mouse drags in the wiring editor; nodes of other racks as `Drums/Pro-Q 4:out`),
  `shot <file.png>` (`native::captureWindowOnScreen` of the top-level window, saved in `TILERACK_DEMO_OUT` or next to
  the script), `log <text>` (appends to demo.log), `reset` (close every window — the Standalone restores its last
  state on launch, so demo scripts start with `reset`), `quit` (JUCEApplicationBase::quit if standalone). Unknown
  lines are logged. Lines starting with `#` are comments. Used to verify the UI visually with the Standalone app:
  `tools/demo.ps1 -Script docs\demo\<name>.txt` (exists; sets TILERACK_DEMO / TILERACK_DEMO_OUT, waits for exit).
* `tools/pluginval.ps1` (exists): runs pluginval strictness 10 on both built VST3 bundles (`-BuildDir build\Dist` for
  the release build).

---------------------------------------------------------------------------------------------------------------------

## 10. Visual design language

Hyprland "rice" on a dark catppuccin-mocha palette (see Theme.h): crisp 2 px cyan→green 45° gradient borders on the
focused window, grey on others; 10 px rounding; 5/20 px gaps that show a softly glowing wallpaper; a translucent bar
with rounded islands; monospace UI text (Cascadia Mono, installed on Windows 11); small, precise icons; restrained
colour (accent only for focus/selection/active state); motion that is quick and eased (easeOutQuint), never bouncy
except the popin. Everything must look intentional at 1600x900 and still work at 900x560. No third-party branding
(no Hyprland logo); the product name is "TileRack" (logo text "tilerack").

---------------------------------------------------------------------------------------------------------------------

## 11. Tasks, ownership, dependencies

| task | owns | depends on |
|---|---|---|
| wm | Source/wm/* (DwindleTree/MasterLayout helpers are yours), Tests/unit/wm/* | — |
| cfg | Source/cfg/* (Paths.cpp exists), Source/util/*, Tests/unit/cfg/*, Tests/unit/util/* | — |
| engine | Source/engine/*, Tests/framework/FakePlugins.*, Tests/unit/engine/* (macros tests too) | — |
| catalog | Source/catalog/*, Scanner/*, Tests/unit/catalog/* | — |
| surfaces | ui/Theme.cpp (+ icons), ui/EmbeddedSurface.cpp, ui/NativeWindowing.cpp, ui/InputHook.cpp, ui/FrameContent.cpp, ui/FitMath.h, Tests/unit/ui/* | — (compile against headers) |
| session | Source/session/*, Tests/unit/session/* | wm, cfg, engine, catalog |
| bar | ui/Bar.cpp, ui/NotificationLayer.cpp | — (headers) |
| overlays | ui/Overlays.cpp, ui/Launcher.cpp, ui/HelpPanel.cpp, ui/RackPanel.cpp, ui/ConfigPanel.cpp (+ tokeniser) | — (headers) |
| desktop | ui/DesktopView.cpp (+ ui/Animator.*, ui/Wallpaper.*, ui/DropPreview.* as you like), Tests/unit/ui/TestAnimator*.cpp | surfaces, session |
| integration | docs/demo/*.txt (PluginProcessor.cpp, PluginEditor.cpp, ui/DemoScript.*, tools/pluginval.ps1, tools/demo.ps1 and docs/demo/basic.txt already exist — written by the coordinator and compiling; adjust as needed); then full build + tests + pluginval + demo screenshots + fixes anywhere (noting them) | all |

UI tasks without dependencies compile their own files with `tools/compile.ps1 -Target TileRack` (headers suffice) and
cannot link until integration; keep code obviously correct, follow the headers exactly, and leave a list of things
to verify visually in the report.
