// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The list of installed plugins (docs/SPEC.md section 6): cached in %APPDATA%\TileRack\plugins.xml, scanned in the
// background by launching TileRackScanner.exe once per .vst3 file (so a crashing plugin can't take the DAW down),
// with an in-process fallback when the scanner is missing. Shared by every TileRack instance in the process:
// use juce::SharedResourcePointer<tr::catalog::PluginCatalog>.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_events/juce_events.h>

namespace tr::catalog
{

struct ScanStatus
{
    bool scanning = false;
    int done = 0;                       // files finished in the current/last scan
    int total = 0;                      // files to scan in the current/last scan
    int failed = 0;                     // crashed / timed out / no plugins found
    juce::String current;               // file name being scanned
};

class PluginCatalog : public juce::ChangeBroadcaster    // change messages arrive on the message thread
{
public:
    PluginCatalog();                    // loads the cache; does not scan
    ~PluginCatalog() override;          // cancels a running scan and waits for it

    juce::AudioPluginFormatManager& getFormatManager();

    /** Every known plugin except TileRack itself, sorted by name (case-insensitive). */
    juce::Array<juce::PluginDescription> getPlugins() const;
    bool hasEverScanned() const;

    /** Exact name (case-insensitive) > "Manufacturer Name" > fileOrIdentifier/createIdentifierString > best fuzzy
        match with a decent score. */
    std::optional<juce::PluginDescription> findPlugin (const juce::String& nameOrIdentifier) const;

    /** Scans the default VST3 folder plus extra folders in the background. rescanAll = false only scans files that
        are new or changed since the cache was written (failed files are retried only when rescanAll). */
    void startScan (bool rescanAll = false);
    void cancelScan();
    ScanStatus getScanStatus() const;
    void setExtraSearchPaths (const juce::StringArray& folders);
    void setScanTimeoutSeconds (int);

    /** Message thread. nullptr + error message on failure. */
    std::unique_ptr<juce::AudioPluginInstance> createInstance (const juce::PluginDescription&, double sampleRate,
                                                               int blockSize, juce::String& error);

    //== recents & favourites (persisted next to the cache) ======================================================
    void noteRecentlyUsed (const juce::PluginDescription&);
    juce::Array<juce::PluginDescription> getRecent (int maxItems = 12) const;
    void setFavourite (const juce::PluginDescription&, bool);
    bool isFavourite (const juce::PluginDescription&) const;

    //== diagnostics / tests =====================================================================================
    juce::File getScannerExecutable() const;   // next to the plugin binary or in the data directory; may not exist
    juce::StringArray getFailedFiles() const;
   #if TILERACK_DEV_TOOLS
    void setSearchPathsForTesting (const juce::StringArray& folders);   // replaces the default folder
    void setScannerExecutableForTesting (const juce::File&);
   #endif
    /** Blocks until the current scan finishes or timeoutMs passes (tests). Pumps nothing: results are merged on the
        scan thread under a lock; listeners are notified asynchronously. */
    bool waitForScanToFinish (int timeoutMs);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginCatalog)
};

} // namespace tr::catalog
