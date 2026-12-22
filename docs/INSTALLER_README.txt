TileRack - a tiling window manager for VST3 plugins
====================================================

TileRack hosts other VST3 plugins and tiles their editor windows like
a tiling window manager: workspaces, floating and fullscreen windows,
tabbed groups, keyboard shortcuts and a plain-text configuration file.
Audio-wise it is a plugin rack (serial or parallel chains or your own
wiring, also between the tracks of a project, per-plugin bypass/mix/
gain, latency compensation, sidechain and MIDI forwarding, 64 macro
parameters for DAW automation).


WHAT GETS INSTALLED
-------------------

Choose the parts you want on the "Select Components" page:

  TileRack (VST3 effect)
      -> C:\Program Files\Common Files\VST3\TileRack.vst3
  TileRack Instrument (VST3 instrument)
      -> C:\Program Files\Common Files\VST3\TileRack Instrument.vst3
  Standalone app (TileRack.exe and its plugin scanner)
      -> the program folder you choose (default:
         C:\Program Files\TileRack), with a Start-menu shortcut

The licence (LICENSE), the third-party notices
(THIRD_PARTY_NOTICES.md) and the user guide (README.md) are always
placed in the program folder.

Older TileRack bundles in the VST3 folder are replaced. If a DAW
still has TileRack loaded, Setup offers to close it first (save your
project before you continue).

Silent installs (/SILENT or /VERYSILENT, e.g. from a software
manager) close such a DAW WITHOUT asking. Add /NOCLOSEAPPLICATIONS
to leave it running; Setup then replaces the files the DAW holds
when Windows restarts.

After installing, open your DAW and rescan its plugins. Insert
TileRack on a track, click into its window and press ALT + RETURN to
load a plugin; ALT + H lists every keyboard shortcut. README.md in
the program folder explains everything else.


REQUIREMENTS
------------

  - Windows 10 or Windows 11, 64-bit
  - A 64-bit VST3 host (DAW) for the plugin versions


YOUR SETTINGS
-------------

TileRack keeps its configuration (tilerack.conf), its plugin list and
the Standalone app's settings in %APPDATA%\TileRack (one folder per
Windows user). Upgrading and uninstalling never touch them: to remove
them, delete that folder yourself after uninstalling. Your projects
keep their TileRack racks in any case: they are saved inside the DAW
project.


UNSIGNED INSTALLER
------------------

This installer may not be code-signed. Windows SmartScreen can then
warn about an "unknown publisher"; choose "More info" and "Run anyway"
if you trust where you downloaded it from. Compare the file's SHA-256
checksum with the SHA256SUMS.txt file published next to it.


LICENCE AND SOURCE CODE
-----------------------

Copyright (C) 2026 The TileRack authors

TileRack is free software: you can redistribute it and/or modify it
under the terms of the GNU Affero General Public License as published
by the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

TileRack is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
Affero General Public License (shown on the previous page of this
Setup and installed as the LICENSE file) for more details.

The complete corresponding source code of this release, including the
JUCE framework needed to build it, is published next to this
installer as TileRack-<version>-src.zip.

TileRack is built with the JUCE framework (used under the GNU AGPLv3)
and the Steinberg VST3 SDK (MIT licence). VST is a registered
trademark of Steinberg Media Technologies GmbH. See
THIRD_PARTY_NOTICES.md in the program folder for all notices.
