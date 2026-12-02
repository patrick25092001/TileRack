// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Shared between the plugin (PluginCatalog) and TileRackScanner.exe:
//
//   TileRackScanner.exe --scan "<plugin file>" --out "<result.xml>"
//
// The scanner loads the plugin file with JUCE's VST3 format, writes
//   <TILERACKSCAN version="1" file="..."> <PLUGIN .../>* </TILERACKSCAN>
// (PluginDescription::createXml) to the out file and exits 0. Exit code 2 = bad arguments, 3 = no plugins found /
// load failure (message in the XML's "error" attribute). A crash or timeout leaves no (or an incomplete) file.

#include <juce_audio_processors/juce_audio_processors.h>

namespace tr::catalog::scanproto
{

/** Command line for the child process (the executable path is the first element). */
juce::StringArray buildCommandLine (const juce::File& scannerExe, const juce::File& pluginFile, const juce::File& outFile);

/** The scanner's main(): parses args, scans, writes the out file, returns the exit code. */
int runScanner (const juce::StringArray& argsWithoutExe);

/** Parses a result file. Returns false (with error) if missing/invalid or the scanner reported an error. */
bool readResults (const juce::File& outFile, juce::OwnedArray<juce::PluginDescription>& results, juce::String& error);

/** Writes a result file (used by runScanner; public for tests). */
bool writeResults (const juce::File& outFile, const juce::File& pluginFile,
                   const juce::OwnedArray<juce::PluginDescription>& results, const juce::String& error);

} // namespace tr::catalog::scanproto
