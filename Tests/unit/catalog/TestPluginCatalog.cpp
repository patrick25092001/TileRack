// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CatalogTestUtils.h"

using namespace tr::test::catalog;
using tr::catalog::PluginCatalog;

namespace
{
    juce::Array<juce::PluginDescription> sampleDescriptions()
    {
        return { makeDescription ("Pro-Q 4", "FabFilter", "C:\\VST3\\FabFilter Pro-Q 4.vst3", 101),
                 makeDescription ("Pro-C 3", "FabFilter", "C:\\VST3\\FabFilter Pro-C 3.vst3", 102),
                 makeDescription ("Ozone 12 Maximizer", "iZotope", "C:\\VST3\\Ozone 12 Maximizer.vst3", 103),
                 makeDescription ("Ozone 12 Equalizer", "iZotope", "C:\\VST3\\Ozone 12 Equalizer.vst3", 104),
                 makeDescription ("kHs Gain", "Kilohearts", "C:\\VST3\\kHs Gain.vst3", 105),
                 makeDescription ("Serum 2", "Xfer Records", "C:\\VST3\\Serum2.vst3", 106, true),
                 makeDescription ("FabFilter Pro-Q 4", "Copycat", "C:\\VST3\\Copycat.vst3", 107),
                 makeDescription ("TileRack", "TileRack", "C:\\VST3\\TileRack.vst3", 108),
                 makeDescription ("analog", "Zeta", "C:\\VST3\\analog.vst3", 109) };
    }

    struct ChangeCounter : juce::ChangeListener
    {
        void changeListenerCallback (juce::ChangeBroadcaster*) override   { ++count; }
        int count = 0;
    };

    /** Scans 'folder' with the real scanner exe and waits for the result. */
    bool scanFolder (PluginCatalog& catalog, const juce::File& folder, bool rescanAll = false, int timeoutMs = 120000)
    {
        catalog.setSearchPathsForTesting ({ folder.getFullPathName() });
        catalog.setScannerExecutableForTesting (builtScannerExecutable());
        catalog.startScan (rescanAll);
        return catalog.waitForScanToFinish (timeoutMs);
    }

    const juce::StringArray realPluginFiles { "kHs Gain.vst3", "kHs Filter.vst3", "FabFilter Pro-Q 4.vst3" };
}

//==============================================================================
TEST_CASE ("catalog/cache/empty data directory")
{
    TempDataDir data;
    PluginCatalog catalog;

    CHECK (catalog.getPlugins().isEmpty());
    CHECK (! catalog.hasEverScanned());
    CHECK (! catalog.getScanStatus().scanning);
    CHECK (catalog.getFailedFiles().isEmpty());
    CHECK (catalog.getRecent().isEmpty());
    CHECK (! catalog.findPlugin ("Pro-Q 4").has_value());
    CHECK (! data.cacheFile().exists());   // loading never writes
}

TEST_CASE ("catalog/cache/garbage cache file is ignored")
{
    TempDataDir data;
    data.cacheFile().replaceWithText ("<<<< not xml at all");

    PluginCatalog catalog;
    CHECK (catalog.getPlugins().isEmpty());
    CHECK (! catalog.hasEverScanned());
}

TEST_CASE ("catalog/list/sorted by name and TileRack excluded")
{
    TempDataDir data;
    writeCache (data.cacheFile(), sampleDescriptions());

    PluginCatalog catalog;
    const auto names = namesOf (catalog.getPlugins());

    CHECK (catalog.hasEverScanned());
    CHECK_EQ (names.size(), sampleDescriptions().size() - 1);
    CHECK (! names.contains ("TileRack"));

    for (int i = 1; i < names.size(); ++i)
        CHECK_MSG (names[i - 1].compareIgnoreCase (names[i]) <= 0, names[i - 1] + " before " + names[i]);

    CHECK_EQ (names[0], juce::String ("analog"));   // case-insensitive order
}

TEST_CASE ("catalog/find/precedence")
{
    TempDataDir data;
    const auto descs = sampleDescriptions();
    writeCache (data.cacheFile(), descs);
    PluginCatalog catalog;

    // Exact name (case-insensitive) beats "Manufacturer Name": "FabFilter Pro-Q 4" is also a plugin's exact name.
    auto r = catalog.findPlugin ("fabfilter pro-q 4");
    REQUIRE (r.has_value());
    CHECK_EQ (r->manufacturerName, juce::String ("Copycat"));

    r = catalog.findPlugin ("PRO-Q 4");
    REQUIRE (r.has_value());
    CHECK_EQ (r->manufacturerName, juce::String ("FabFilter"));

    // "Manufacturer Name".
    r = catalog.findPlugin ("iZotope Ozone 12 Equalizer");
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Ozone 12 Equalizer"));

    // fileOrIdentifier, then createIdentifierString.
    r = catalog.findPlugin ("C:\\VST3\\Serum2.vst3");
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Serum 2"));

    r = catalog.findPlugin (descs[1].createIdentifierString());
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Pro-C 3"));

    // Surrounding whitespace is ignored; empty finds nothing.
    r = catalog.findPlugin ("  kHs Gain ");
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("kHs Gain"));
    CHECK (! catalog.findPlugin ("").has_value());

    // TileRack itself is never found.
    CHECK (! catalog.findPlugin ("TileRack").has_value());
}

TEST_CASE ("catalog/find/fuzzy")
{
    TempDataDir data;
    writeCache (data.cacheFile(), sampleDescriptions());
    PluginCatalog catalog;

    auto r = catalog.findPlugin ("proq");
    REQUIRE (r.has_value());
    CHECK (r->name.endsWith ("Pro-Q 4"));

    r = catalog.findPlugin ("ozmax");
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Ozone 12 Maximizer"));

    r = catalog.findPlugin ("c3");
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Pro-C 3"));

    r = catalog.findPlugin ("serum");
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Serum 2"));

    r = catalog.findPlugin ("xfer serum");   // matches via "Manufacturer Name"
    REQUIRE (r.has_value());
    CHECK_EQ (r->name, juce::String ("Serum 2"));

    CHECK (! catalog.findPlugin ("zzzz").has_value());
    CHECK (! catalog.findPlugin ("q").has_value());              // too short to guess
    CHECK (! catalog.findPlugin ("Massive X").has_value());      // not installed: no wild guess
}

//==============================================================================
TEST_CASE ("catalog/recents/order, dedupe and limit")
{
    TempDataDir data;
    PluginCatalog catalog;
    const auto descs = sampleDescriptions();

    catalog.noteRecentlyUsed (descs[0]);
    catalog.noteRecentlyUsed (descs[1]);
    catalog.noteRecentlyUsed (descs[2]);
    catalog.noteRecentlyUsed (descs[0]);   // moves to the front, no duplicate

    const auto names = namesOf (catalog.getRecent());
    REQUIRE (names.size() == 3);
    CHECK_EQ (names[0], juce::String ("Pro-Q 4"));
    CHECK_EQ (names[1], juce::String ("Ozone 12 Maximizer"));
    CHECK_EQ (names[2], juce::String ("Pro-C 3"));

    CHECK_EQ (catalog.getRecent (2).size(), 2);
    CHECK_EQ (catalog.getRecent (0).size(), 0);
}

TEST_CASE ("catalog/recents/at most 30 stored")
{
    TempDataDir data;
    PluginCatalog catalog;

    for (int i = 0; i < 40; ++i)
        catalog.noteRecentlyUsed (makeDescription ("Plugin " + juce::String (i), "Maker", "C:\\VST3\\p" + juce::String (i) + ".vst3", 1000 + i));

    const auto recent = catalog.getRecent (100);
    REQUIRE (recent.size() == 30);
    CHECK_EQ (recent.getFirst().name, juce::String ("Plugin 39"));
    CHECK_EQ (recent.getLast().name, juce::String ("Plugin 10"));
    CHECK_EQ (catalog.getRecent().size(), 12);   // default maxItems

    PluginCatalog reloaded;
    CHECK_EQ (reloaded.getRecent (100).size(), 30);
}

TEST_CASE ("catalog/recents/persist across instances and follow the scanned list")
{
    TempDataDir data;
    const auto descs = sampleDescriptions();
    writeCache (data.cacheFile(), descs);

    {
        PluginCatalog catalog;
        catalog.noteRecentlyUsed (descs[4]);
        catalog.noteRecentlyUsed (descs[5]);
    }

    PluginCatalog catalog;
    const auto names = namesOf (catalog.getRecent());
    REQUIRE (names.size() == 2);
    CHECK_EQ (names[0], juce::String ("Serum 2"));
    CHECK_EQ (names[1], juce::String ("kHs Gain"));
    CHECK (catalog.getPlugins().size() == descs.size() - 1);   // saving recents kept the plugin list

    // A recent plugin that is no longer installed (not in a non-empty scanned list) is left out.
    catalog.noteRecentlyUsed (makeDescription ("Uninstalled", "Gone", "C:\\VST3\\gone.vst3", 999));
    CHECK (! namesOf (catalog.getRecent()).contains ("Uninstalled"));
}

TEST_CASE ("catalog/favourites/toggle and persist")
{
    TempDataDir data;
    const auto descs = sampleDescriptions();
    writeCache (data.cacheFile(), descs);

    {
        PluginCatalog catalog;
        CHECK (! catalog.isFavourite (descs[0]));
        catalog.setFavourite (descs[0], true);
        catalog.setFavourite (descs[2], true);
        catalog.setFavourite (descs[2], true);   // idempotent
        catalog.setFavourite (descs[1], false);  // removing a non-favourite is harmless
        CHECK (catalog.isFavourite (descs[0]));
        CHECK (catalog.isFavourite (descs[2]));
        CHECK (! catalog.isFavourite (descs[1]));
    }

    {
        PluginCatalog catalog;
        CHECK (catalog.isFavourite (descs[0]));
        CHECK (catalog.isFavourite (descs[2]));
        CHECK (! catalog.isFavourite (descs[3]));
        catalog.setFavourite (descs[0], false);
    }

    PluginCatalog catalog;
    CHECK (! catalog.isFavourite (descs[0]));
    CHECK (catalog.isFavourite (descs[2]));

    // The same plugin from another path (moved/reinstalled) stays a favourite.
    auto moved = descs[2];
    moved.fileOrIdentifier = "D:\\Other\\Ozone 12 Maximizer.vst3";
    CHECK (catalog.isFavourite (moved));
}

TEST_CASE ("catalog/cache/file format")
{
    TempDataDir data;
    const auto descs = sampleDescriptions();
    writeCache (data.cacheFile(), descs);

    {
        PluginCatalog catalog;
        catalog.noteRecentlyUsed (descs[0]);
        catalog.setFavourite (descs[1], true);
    }

    const auto xml = juce::parseXML (data.cacheFile());
    REQUIRE (xml != nullptr);
    CHECK (xml->hasTagName ("TILERACKCATALOG"));
    CHECK_EQ (xml->getIntAttribute ("version"), 1);
    REQUIRE (xml->getChildByName ("KNOWNPLUGINS") != nullptr);
    CHECK_EQ (xml->getChildByName ("KNOWNPLUGINS")->getNumChildElements(), descs.size());
    REQUIRE (xml->getChildByName ("RECENT") != nullptr);
    CHECK_EQ (xml->getChildByName ("RECENT")->getNumChildElements(), 1);
    REQUIRE (xml->getChildByName ("FAVOURITES") != nullptr);
    CHECK_EQ (xml->getChildByName ("FAVOURITES")->getNumChildElements(), 1);

    // The KNOWNPLUGINS element is a plain KnownPluginList.
    juce::KnownPluginList list;
    list.recreateFromXml (*xml->getChildByName ("KNOWNPLUGINS"));
    CHECK_EQ (list.getNumTypes(), descs.size());

    // Atomic write: no temp files left next to the cache.
    CHECK_EQ (data.dir.getNumberOfChildFiles (juce::File::findFiles), 1);
}

// Review finding state-3: two processes share plugins.xml. Saving recents/favourites in one must not overwrite what
// the other wrote after the first one read the cache.
TEST_CASE ("catalog/cache/saving recents or favourites keeps what another process wrote meanwhile")
{
    TempDataDir data;
    const auto descs = sampleDescriptions();
    writeCache (data.cacheFile(), { descs[0], descs[1], descs[2] });

    PluginCatalog older;   // e.g. Ableton, started first
    CHECK_EQ (older.getPlugins().size(), 3);

    {
        PluginCatalog other;   // e.g. the Standalone: favourites a plugin, loads one, scans a new one
        other.setFavourite (descs[1], true);
        other.noteRecentlyUsed (descs[2]);
    }

    {
        auto xml = juce::parseXML (data.cacheFile());
        REQUIRE (xml != nullptr);
        REQUIRE (xml->getChildByName ("KNOWNPLUGINS") != nullptr);
        xml->getChildByName ("KNOWNPLUGINS")->addChildElement (descs[4].createXml().release());   // kHs Gain
        REQUIRE (xml->writeTo (data.cacheFile()));
        data.cacheFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (5));
    }

    older.noteRecentlyUsed (descs[0]);

    const auto check = [&] (const PluginCatalog& c)
    {
        CHECK (namesOf (c.getPlugins()).contains ("kHs Gain"));
        CHECK_EQ (c.getPlugins().size(), 4);
        CHECK (c.isFavourite (descs[1]));
        CHECK_EQ (namesOf (c.getRecent()).joinIntoString ("|"), juce::String ("Pro-Q 4|Ozone 12 Maximizer"));
    };

    check (older);
    check (PluginCatalog());   // and on disk

    // The same for a favourite toggled in the older process after another write.
    {
        PluginCatalog other;
        other.noteRecentlyUsed (descs[4]);
        data.cacheFile().setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::seconds (10));
    }

    older.setFavourite (descs[2], true);
    PluginCatalog fresh;
    CHECK (fresh.isFavourite (descs[1]));
    CHECK (fresh.isFavourite (descs[2]));
    CHECK_EQ (namesOf (fresh.getRecent()).joinIntoString ("|"), juce::String ("kHs Gain|Pro-Q 4|Ozone 12 Maximizer"));
}

//==============================================================================
TEST_CASE ("catalog/scanner/executable lookup")
{
    TempDataDir data;
    PluginCatalog catalog;

    // The test runner has no scanner next to it, so the data directory is the fallback location.
    CHECK_EQ (catalog.getScannerExecutable().getFileName(), juce::String ("TileRackScanner.exe"));
    CHECK (catalog.getScannerExecutable().getParentDirectory() == data.dir
            || catalog.getScannerExecutable().getParentDirectory()
                   == juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory());

    catalog.setScannerExecutableForTesting (builtScannerExecutable());
    CHECK (catalog.getScannerExecutable() == builtScannerExecutable());
    CHECK (builtScannerExecutable().existsAsFile());

    catalog.setScannerExecutableForTesting ({});
    CHECK_EQ (catalog.getScannerExecutable().getFileName(), juce::String ("TileRackScanner.exe"));
}

TEST_CASE ("catalog/scan/real plugins with the scanner exe")
{
    TempDataDir data;
    TempFolder folder;

    if (! copyInstalledPlugins (folder.dir, realPluginFiles))
        SKIP_TEST ("kHs Gain / kHs Filter / FabFilter Pro-Q 4 are not all installed");

    PluginCatalog catalog;
    ChangeCounter changes;
    catalog.addChangeListener (&changes);

    REQUIRE (scanFolder (catalog, folder.dir));

    const auto status = catalog.getScanStatus();
    CHECK (! status.scanning);
    CHECK_EQ (status.total, 3);
    CHECK_EQ (status.done, 3);
    CHECK_EQ (status.failed, 0);
    CHECK (catalog.hasEverScanned());
    CHECK (catalog.getFailedFiles().isEmpty());

    const auto plugins = catalog.getPlugins();
    const auto names = namesOf (plugins);
    CHECK_EQ (plugins.size(), 3);
    CHECK_EQ (names.joinIntoString ("|"), juce::String ("kHs Filter|kHs Gain|Pro-Q 4"));

    for (auto& d : plugins)
    {
        CHECK_EQ (d.pluginFormatName, juce::String ("VST3"));
        CHECK (d.manufacturerName.isNotEmpty());
        CHECK (juce::File (d.fileOrIdentifier).isAChildOf (folder.dir));
    }

    auto found = catalog.findPlugin ("proq");
    REQUIRE (found.has_value());
    CHECK_EQ (found->name, juce::String ("Pro-Q 4"));

    pumpMessages (100);
    CHECK_GT (changes.count, 0);
    catalog.removeChangeListener (&changes);
}

TEST_CASE ("catalog/scan/garbage file becomes a failed entry")
{
    TempDataDir data;
    TempFolder folder;
    folder.dir.getChildFile ("Broken Plugin.vst3").replaceWithText ("definitely not a plugin");
    folder.dir.getChildFile ("readme.txt").replaceWithText ("not even a .vst3");

    PluginCatalog catalog;
    REQUIRE (scanFolder (catalog, folder.dir));

    CHECK (catalog.getPlugins().isEmpty());
    const auto failed = catalog.getFailedFiles();
    REQUIRE (failed.size() == 1);
    CHECK (failed[0].endsWithIgnoreCase ("Broken Plugin.vst3"));
    CHECK_EQ (catalog.getScanStatus().failed, 1);
    CHECK_EQ (catalog.getScanStatus().total, 1);

    // Recorded with a reason in the cache.
    const auto xml = juce::parseXML (data.cacheFile());
    REQUIRE (xml != nullptr);
    auto* failedElement = xml->getChildByName ("FAILED");
    REQUIRE (failedElement != nullptr);
    CHECK (failedElement->getStringAttribute ("file").endsWithIgnoreCase ("Broken Plugin.vst3"));
    CHECK (failedElement->getStringAttribute ("reason").isNotEmpty());
}

TEST_CASE ("catalog/scan/incremental, rescanAll and vanished files")
{
    TempDataDir data;
    TempFolder folder;

    if (! copyInstalledPlugins (folder.dir, { "kHs Gain.vst3", "kHs Filter.vst3" }))
        SKIP_TEST ("kHs Gain / kHs Filter are not installed");

    folder.dir.getChildFile ("Broken.vst3").replaceWithText ("garbage");

    PluginCatalog catalog;
    REQUIRE (scanFolder (catalog, folder.dir));
    CHECK_EQ (catalog.getScanStatus().total, 3);
    CHECK_EQ (catalog.getPlugins().size(), 2);
    CHECK_EQ (catalog.getFailedFiles().size(), 1);

    // Nothing changed: nothing scanned (failed files are not retried either).
    REQUIRE (scanFolder (catalog, folder.dir));
    CHECK_EQ (catalog.getScanStatus().total, 0);
    CHECK_EQ (catalog.getPlugins().size(), 2);
    CHECK_EQ (catalog.getFailedFiles().size(), 1);

    // A changed file is rescanned.
    const auto gain = folder.dir.getChildFile ("kHs Gain.vst3");
    REQUIRE (gain.setLastModificationTime (juce::Time::getCurrentTime() + juce::RelativeTime::minutes (1)));
    REQUIRE (scanFolder (catalog, folder.dir));
    CHECK_EQ (catalog.getScanStatus().total, 1);
    CHECK_EQ (catalog.getPlugins().size(), 2);

    // rescanAll scans everything, including the failed file.
    REQUIRE (scanFolder (catalog, folder.dir, true));
    CHECK_EQ (catalog.getScanStatus().total, 3);
    CHECK_EQ (catalog.getScanStatus().failed, 1);
    CHECK_EQ (catalog.getPlugins().size(), 2);

    // Vanished files are removed (plugins and failed entries).
    REQUIRE (folder.dir.getChildFile ("kHs Filter.vst3").deleteFile());
    REQUIRE (folder.dir.getChildFile ("Broken.vst3").deleteFile());
    REQUIRE (scanFolder (catalog, folder.dir));
    CHECK_EQ (catalog.getScanStatus().total, 0);
    CHECK_EQ (namesOf (catalog.getPlugins()).joinIntoString ("|"), juce::String ("kHs Gain"));
    CHECK (catalog.getFailedFiles().isEmpty());
}

TEST_CASE ("catalog/scan/TileRack bundles are skipped")
{
    TempDataDir data;
    TempFolder folder;
    folder.dir.getChildFile ("TileRack.vst3").replaceWithText ("would fail if scanned");
    folder.dir.getChildFile ("TileRack Instrument.vst3").createDirectory();
    folder.dir.getChildFile ("TileRack Instrument.vst3").getChildFile ("Contents").getChildFile ("x86_64-win")
        .getChildFile ("TileRack Instrument.vst3").create();

    PluginCatalog catalog;
    REQUIRE (scanFolder (catalog, folder.dir));
    CHECK_EQ (catalog.getScanStatus().total, 0);
    CHECK (catalog.getFailedFiles().isEmpty());
    CHECK (catalog.getPlugins().isEmpty());
    CHECK (catalog.hasEverScanned());
}

TEST_CASE ("catalog/scan/cache survives a new instance")
{
    TempDataDir data;
    TempFolder folder;

    if (! copyInstalledPlugins (folder.dir, realPluginFiles))
        SKIP_TEST ("test plugins are not installed");

    juce::StringArray namesBefore;

    {
        PluginCatalog catalog;
        REQUIRE (scanFolder (catalog, folder.dir));
        namesBefore = namesOf (catalog.getPlugins());
    }

    PluginCatalog catalog;
    CHECK (catalog.hasEverScanned());
    CHECK_EQ (namesOf (catalog.getPlugins()).joinIntoString ("|"), namesBefore.joinIntoString ("|"));

    // ... and the next incremental scan has nothing to do.
    REQUIRE (scanFolder (catalog, folder.dir));
    CHECK_EQ (catalog.getScanStatus().total, 0);
    CHECK_EQ (catalog.getPlugins().size(), 3);
}

TEST_CASE ("catalog/scan/another instance's cache is picked up at startScan")
{
    TempDataDir data;
    TempFolder folder;

    if (! copyInstalledPlugins (folder.dir, { "kHs Gain.vst3" }))
        SKIP_TEST ("kHs Gain is not installed");

    PluginCatalog first;
    CHECK (first.getPlugins().isEmpty());

    {
        PluginCatalog second;   // stands in for another process sharing the cache
        REQUIRE (scanFolder (second, folder.dir));
    }

    REQUIRE (scanFolder (first, folder.dir));
    CHECK_EQ (first.getScanStatus().total, 0);   // re-read the cache instead of scanning again
    CHECK_EQ (first.getPlugins().size(), 1);
}

TEST_CASE ("catalog/scan/createInstance of a scanned plugin")
{
    TempDataDir data;
    TempFolder folder;

    if (! copyInstalledPlugins (folder.dir, { "kHs Gain.vst3" }))
        SKIP_TEST ("kHs Gain is not installed");

    PluginCatalog catalog;
    REQUIRE (scanFolder (catalog, folder.dir));

    const auto desc = catalog.findPlugin ("kHs Gain");
    REQUIRE (desc.has_value());

    juce::String error;
    auto instance = catalog.createInstance (*desc, 48000.0, 512, error);
    REQUIRE_MSG (instance != nullptr, error);
    CHECK (error.isEmpty());
    CHECK_EQ (instance->getName(), juce::String ("kHs Gain"));
    CHECK_GT (instance->getTotalNumOutputChannels(), 0);
    instance.reset();

    auto bogus = makeDescription ("Nope", "Nobody", folder.dir.getChildFile ("Nope.vst3").getFullPathName(), 1);
    auto none = catalog.createInstance (bogus, 48000.0, 512, error);
    CHECK (none == nullptr);
    CHECK (error.isNotEmpty());
}

TEST_CASE ("catalog/scan/in-process fallback when the scanner is missing")
{
    TempDataDir data;
    TempFolder folder;

    if (! copyInstalledPlugins (folder.dir, { "kHs Gain.vst3" }))
        SKIP_TEST ("kHs Gain is not installed");

    folder.dir.getChildFile ("Junk.vst3").replaceWithText ("junk");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (folder.dir.getChildFile ("NoSuchScanner.exe"));
    catalog.startScan();

    // Called on the message thread: it runs the queued in-process jobs itself.
    REQUIRE (catalog.waitForScanToFinish (60000));
    CHECK_EQ (namesOf (catalog.getPlugins()).joinIntoString ("|"), juce::String ("kHs Gain"));
    CHECK_EQ (catalog.getFailedFiles().size(), 1);
    pumpMessages (50);   // leftover posted messages find nothing to do
}

TEST_CASE ("catalog/scan/in-process fallback via the message loop")
{
    TempDataDir data;
    TempFolder folder;
    folder.dir.getChildFile ("Junk A.vst3").replaceWithText ("junk");
    folder.dir.getChildFile ("Junk B.vst3").replaceWithText ("junk");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (folder.dir.getChildFile ("NoSuchScanner.exe"));
    catalog.startScan();

    const auto end = juce::Time::getMillisecondCounter() + 20000;

    while (catalog.getScanStatus().scanning && juce::Time::getMillisecondCounter() < end)
        pumpMessages (20);

    CHECK (! catalog.getScanStatus().scanning);
    CHECK_EQ (catalog.getFailedFiles().size(), 2);
    CHECK_EQ (catalog.getScanStatus().done, 2);
}

//==============================================================================
TEST_CASE ("catalog/scan/timeout kills the scanner")
{
    TempDataDir data;
    TempFolder folder;
    folder.dir.getChildFile ("Slow.vst3").replaceWithText ("x");
    const auto fake = writeFakeScanner (folder.dir, "sleepy", "@ping -n 6 127.0.0.1 >nul");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (fake);
    catalog.setScanTimeoutSeconds (1);

    const auto start = juce::Time::getMillisecondCounterHiRes();
    catalog.startScan();
    REQUIRE (catalog.waitForScanToFinish (20000));
    const auto elapsed = juce::Time::getMillisecondCounterHiRes() - start;

    CHECK_LT (elapsed, 4000.0);
    REQUIRE (catalog.getFailedFiles().size() == 1);
    CHECK_EQ (catalog.getScanStatus().failed, 1);

    const auto xml = juce::parseXML (data.cacheFile());
    REQUIRE (xml != nullptr && xml->getChildByName ("FAILED") != nullptr);
    CHECK (xml->getChildByName ("FAILED")->getStringAttribute ("reason").containsIgnoreCase ("timed out"));
}

TEST_CASE ("catalog/scan/crashing scanner is recorded as failed")
{
    TempDataDir data;
    TempFolder folder;
    folder.dir.getChildFile ("Crashy.vst3").replaceWithText ("x");
    const auto fake = writeFakeScanner (folder.dir, "crashy", "@exit /b 5");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (fake);
    catalog.startScan();
    REQUIRE (catalog.waitForScanToFinish (20000));

    REQUIRE (catalog.getFailedFiles().size() == 1);
    const auto xml = juce::parseXML (data.cacheFile());
    REQUIRE (xml != nullptr && xml->getChildByName ("FAILED") != nullptr);
    const auto reason = xml->getChildByName ("FAILED")->getStringAttribute ("reason");
    CHECK_MSG (reason.containsIgnoreCase ("crashed") && reason.contains ("5"), reason);
}

TEST_CASE ("catalog/scan/runs up to 4 scanners in parallel")
{
    TempDataDir data;
    TempFolder folder;

    for (int i = 0; i < 4; ++i)
        folder.dir.getChildFile ("P" + juce::String (i) + ".vst3").replaceWithText ("x");

    // Each fake scan takes ~2 s and writes nothing (-> failed). Serial would take ~8 s.
    const auto fake = writeFakeScanner (folder.dir, "slow", "@ping -n 3 127.0.0.1 >nul");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (fake);

    const auto start = juce::Time::getMillisecondCounterHiRes();
    catalog.startScan();
    REQUIRE (catalog.waitForScanToFinish (30000));
    const auto elapsed = juce::Time::getMillisecondCounterHiRes() - start;

    CHECK_EQ (catalog.getScanStatus().done, 4);
    CHECK_EQ (catalog.getFailedFiles().size(), 4);
    CHECK_MSG (elapsed < 5500.0, juce::String (elapsed) + " ms");
}

TEST_CASE ("catalog/scan/cancelScan stops promptly")
{
    TempDataDir data;
    TempFolder folder;

    for (int i = 0; i < 12; ++i)
        folder.dir.getChildFile ("P" + juce::String (i) + ".vst3").replaceWithText ("x");

    const auto fake = writeFakeScanner (folder.dir, "forever", "@ping -n 30 127.0.0.1 >nul");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (fake);
    catalog.startScan();

    juce::Thread::sleep (300);
    CHECK (catalog.getScanStatus().scanning);
    CHECK_EQ (catalog.getScanStatus().total, 12);

    const auto start = juce::Time::getMillisecondCounterHiRes();
    catalog.cancelScan();
    REQUIRE (catalog.waitForScanToFinish (5000));
    CHECK_LT (juce::Time::getMillisecondCounterHiRes() - start, 1500.0);

    CHECK (! catalog.getScanStatus().scanning);
    CHECK_EQ (catalog.getScanStatus().done, 0);
    CHECK (! catalog.hasEverScanned());       // an interrupted scan doesn't count
    CHECK (catalog.getFailedFiles().isEmpty());   // killed files aren't blamed; they're retried next time
}

TEST_CASE ("catalog/scan/startScan during a scan queues another pass")
{
    TempDataDir data;
    TempFolder folder;
    folder.dir.getChildFile ("A.vst3").replaceWithText ("x");
    const auto fake = writeFakeScanner (folder.dir, "crashy", "@exit /b 7");

    PluginCatalog catalog;
    catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
    catalog.setScannerExecutableForTesting (fake);
    catalog.startScan();
    catalog.startScan (true);
    REQUIRE (catalog.waitForScanToFinish (20000));
    CHECK (! catalog.getScanStatus().scanning);
    CHECK_EQ (catalog.getFailedFiles().size(), 1);

    // Cancel, then a new request right away still runs.
    catalog.cancelScan();
    catalog.startScan (true);
    REQUIRE (catalog.waitForScanToFinish (20000));
    CHECK_EQ (catalog.getScanStatus().total, 1);
    CHECK_EQ (catalog.getScanStatus().done, 1);
}

TEST_CASE ("catalog/scan/destroying the catalog during a scan")
{
    TempDataDir data;
    TempFolder folder;

    for (int i = 0; i < 6; ++i)
        folder.dir.getChildFile ("P" + juce::String (i) + ".vst3").replaceWithText ("x");

    const auto fake = writeFakeScanner (folder.dir, "forever", "@ping -n 30 127.0.0.1 >nul");
    const auto start = juce::Time::getMillisecondCounterHiRes();

    {
        PluginCatalog catalog;
        catalog.setSearchPathsForTesting ({ folder.dir.getFullPathName() });
        catalog.setScannerExecutableForTesting (fake);
        catalog.startScan();
        juce::Thread::sleep (200);
    }

    CHECK_LT (juce::Time::getMillisecondCounterHiRes() - start, 2000.0);
}
