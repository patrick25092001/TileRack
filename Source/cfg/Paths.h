// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Where TileRack keeps its files (shared by every instance and both plugin variants).

#include <juce_core/juce_core.h>

namespace tr::cfg
{

/** %APPDATA%\TileRack (created on demand). Tests may redirect it with setDataDirectoryOverride or, for
    plugins built with TILERACK_DEV_TOOLS, from outside with the environment variable TILERACK_DATA_DIR (an absolute path). */
juce::File getDataDirectory();

/** getDataDirectory()/tilerack.conf */
juce::File getConfigFile();

/** Redirects getDataDirectory() (tests only; empty File = back to the default). */
void setDataDirectoryOverride (const juce::File&);

} // namespace tr::cfg
