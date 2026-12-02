# Changelog

All notable changes to TileRack are documented in this file. The format follows Keep a Changelog and the project
uses Semantic Versioning.

## 1.0.0 - 2026-12-01

Initial public release.

### Added

- **Plugins and app**: `TileRack` (VST3 audio effect with stereo in/out, an optional sidechain input and MIDI input),
  `TileRack Instrument` (VST3 instrument for MIDI tracks) and the `TileRack` Standalone app, for Windows 10/11 x64.
  Hosts 64-bit VST3 plugins.
- **Tiling window manager for plugin editors**, modelled on Hyprland: dwindle and master layouts (per workspace,
  switchable at any time), gaps, rounded frames, animated gradient borders, shadows and bezier animations.
- **Workspaces** 1-9 (configurable up to 10) and a **special workspace** (scratchpad).
- **Floating, fullscreen, maximized and pseudotiled windows**; **tabbed groups** with a group bar and automatic
  grouping of new plugins.
- **Keyboard binds** on `ALT` (`$mainMod`) for every action and **mouse binds** (`ALT` + drag to move / resize);
  drag gaps to resize splits, drag title bars to swap or insert tiles with a drop preview.
- **Launcher** with fuzzy search, recents, favourites, filters and a `>` command mode.
- **Bar** with workspaces, focused plugin, signal chain, routing, layout, latency, CPU load, host tempo, scan
  progress and buttons.
- **Rack panel** (chain order, routing, per-plugin bypass / mix / gain / latency, macros), **help overlay** listing
  every bind, and a **config editor** with syntax highlighting and a live error list.
- **Hyprland-style config file** `%APPDATA%\TileRack\tilerack.conf`: variables, nested and inline sections,
  `source` includes, binds, window rules, animations and `exec-once`; hot reloaded by every open instance; errors
  shown in a banner while the faulty lines keep their defaults.
- **Audio routing**: serial chain, parallel (delay-aligned sum) or one chain per workspace; latency compensation and
  total latency reported to the host; per-plugin bypass with crossfade, dry/wet mix and output gain; rack-wide Mix
  and Output parameters; sidechain, MIDI and transport forwarding.
- **64 macro parameters** for DAW automation, mapped to hosted plugin parameters by learning, both directions.
- **Plugin scanning** in a separate process (`TileRackScanner.exe`) with a timeout, so a crashing plugin cannot take
  the host down; cached plugin list; extra scan folders.
- **Crash guard**: a hosted plugin that crashes while processing audio is disabled and passes the dry signal.
- **Project state**: plugins and their state, layout, workspaces, groups, chain order, routing, macro mappings and
  window size are saved with the DAW project; missing plugins keep their settings; the last 10 closed plugins can be
  reopened with their settings.
- **Notifications** for loads, errors, crashes and hints.
- **Installer** (Inno Setup, unsigned) and a VST3 zip; the complete corresponding source code is published with
  each release.
