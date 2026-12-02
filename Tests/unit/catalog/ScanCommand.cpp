// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// TRTest_catalog --scan [folder]: a real scan with TileRackScanner.exe into a temp data directory (the user's
// %APPDATA%\TileRack is untouched). Prints every plugin, the failed files with their reasons, and the time taken.

#include "CatalogTestUtils.h"

#include <cstdio>

namespace
{
    void printLine (const juce::String& text)
    {
        std::fputs ((text + "\n").toRawUTF8(), stdout);
        std::fflush (stdout);
    }
}

TEST_COMMAND ("--scan", "[folder]  scan the default VST3 folder (or folder) into a temp data dir and print the results")
{
    using namespace tr::test::catalog;

    TempDataDir data;
    tr::catalog::PluginCatalog catalog;

    const auto scanner = builtScannerExecutable();

    if (scanner.existsAsFile())
        catalog.setScannerExecutableForTesting (scanner);
    else
        printLine ("TileRackScanner.exe not found at " + scanner.getFullPathName() + " - scanning in-process");

    if (args.size() > 0)
    {
        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (args[0].unquoted());

        if (! folder.isDirectory())
        {
            printLine ("Not a folder: " + folder.getFullPathName());
            return 2;
        }

        catalog.setSearchPathsForTesting ({ folder.getFullPathName() });
        printLine ("Scanning " + folder.getFullPathName());
    }
    else
    {
        printLine ("Scanning the default VST3 locations: "
                     + juce::VST3PluginFormat().getDefaultLocationsToSearch().toString());
    }

    const auto start = juce::Time::getMillisecondCounterHiRes();
    catalog.startScan (true);

    int lastDone = -1;

    while (! catalog.waitForScanToFinish (1000))
    {
        const auto s = catalog.getScanStatus();

        if (s.done != lastDone)
        {
            printLine ("  " + juce::String (s.done) + "/" + juce::String (s.total) + "  " + s.current);
            lastDone = s.done;
        }
    }

    const auto seconds = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
    const auto status = catalog.getScanStatus();
    const auto plugins = catalog.getPlugins();

    printLine ({});
    printLine ("Plugins:");

    for (auto& d : plugins)
        printLine ("  " + d.name.paddedRight (' ', 32) + " " + d.manufacturerName.paddedRight (' ', 24)
                     + (d.isInstrument ? " instrument" : " fx        ") + "  " + d.fileOrIdentifier);

    printLine ({});
    printLine ("Failed files:");

    if (const auto xml = juce::parseXML (data.cacheFile()))
        for (auto* e : xml->getChildWithTagNameIterator ("FAILED"))
            printLine ("  " + e->getStringAttribute ("file") + "  ->  " + e->getStringAttribute ("reason"));

    printLine ({});
    printLine (juce::String (plugins.size()) + " plugins from " + juce::String (status.total) + " files, "
                 + juce::String (status.failed) + " failed, in " + juce::String (seconds, 1) + " s");
    return 0;
}
