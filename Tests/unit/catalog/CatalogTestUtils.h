// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

#include "framework/TestFramework.h"
#include "catalog/PluginCatalog.h"
#include "catalog/ScanProtocol.h"
#include "cfg/Paths.h"

#include <juce_events/juce_events.h>

namespace tr::test::catalog
{

/** A fresh temp folder that getDataDirectory() points at while this object lives (the user's real
    %APPDATA%\TileRack stays untouched). */
struct TempDataDir
{
    TempDataDir()
        : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("TileRackCatalogTest-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64())))
    {
        dir.createDirectory();
        tr::cfg::setDataDirectoryOverride (dir);
    }

    ~TempDataDir()
    {
        tr::cfg::setDataDirectoryOverride ({});
        dir.deleteRecursively();   // best effort (a loaded plugin DLL may still be locked)
    }

    juce::File cacheFile() const   { return dir.getChildFile ("plugins.xml"); }

    juce::File dir;
};

/** A temp folder for plugin files (deleted at the end, best effort). */
struct TempFolder
{
    TempFolder()
        : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                   .getChildFile ("TileRackCatalogPlugins-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64())))
    {
        dir.createDirectory();
    }

    ~TempFolder()   { dir.deleteRecursively(); }

    juce::File dir;
};

inline juce::File installedVst3Folder()
{
    return juce::File ("C:\\Program Files\\Common Files\\VST3");
}

/** The real installed plugin file, or File() if it isn't installed. */
inline juce::File findInstalledPlugin (const juce::String& fileName)
{
    for (const auto& entry : juce::RangedDirectoryIterator (installedVst3Folder(), true, "*.vst3",
                                                             juce::File::findFilesAndDirectories))
        if (entry.getFile().getFileName().equalsIgnoreCase (fileName))
            return entry.getFile();

    return {};
}

/** Copies the named installed plugins into folder; false if one is missing. */
inline bool copyInstalledPlugins (const juce::File& folder, const juce::StringArray& fileNames)
{
    for (auto& name : fileNames)
    {
        const auto src = findInstalledPlugin (name);

        if (src == juce::File())
            return false;

        const auto dest = folder.getChildFile (name);

        if (src.isDirectory() ? ! src.copyDirectoryTo (dest) : ! src.copyFileTo (dest))
            return false;
    }

    return true;
}

/** <build dir>/TileRackScanner_artefacts/Release/TileRackScanner.exe, from <build dir>/<target>_artefacts/Release/x.exe */
inline juce::File builtScannerExecutable()
{
    return juce::File::getSpecialLocation (juce::File::currentExecutableFile)
               .getParentDirectory().getParentDirectory().getParentDirectory()
               .getChildFile ("TileRackScanner_artefacts").getChildFile ("Release").getChildFile ("TileRackScanner.exe");
}

/** A Windows batch file that stands in for the scanner (e.g. "@ping -n 6 127.0.0.1 >nul" to sleep ~5 s). */
inline juce::File writeFakeScanner (const juce::File& folder, const juce::String& name, const juce::String& body)
{
    auto f = folder.getChildFile (name + ".cmd");
    f.replaceWithText (body + "\r\n");
    return f;
}

inline juce::PluginDescription makeDescription (const juce::String& name, const juce::String& manufacturer,
                                                const juce::String& file, int uid, bool instrument = false)
{
    juce::PluginDescription d;
    d.name = name;
    d.descriptiveName = name;
    d.manufacturerName = manufacturer;
    d.pluginFormatName = "VST3";
    d.fileOrIdentifier = file;
    d.uniqueId = uid;
    d.deprecatedUid = uid;
    d.isInstrument = instrument;
    d.category = instrument ? "Instrument" : "Fx";
    d.version = "1.0";
    d.numInputChannels = instrument ? 0 : 2;
    d.numOutputChannels = 2;
    return d;
}

/** Writes a plugins.xml cache holding these descriptions (as if they had been scanned). */
inline void writeCache (const juce::File& cacheFile, const juce::Array<juce::PluginDescription>& descs,
                        bool markScanned = true)
{
    juce::XmlElement root ("TILERACKCATALOG");
    root.setAttribute ("version", 1);

    if (markScanned)
        root.setAttribute ("lastScan", juce::String::toHexString (juce::Time::currentTimeMillis()));

    auto* known = root.createNewChildElement ("KNOWNPLUGINS");

    for (auto& d : descs)
        known->addChildElement (d.createXml().release());

    root.writeTo (cacheFile);
}

inline void pumpMessages (int ms)
{
    juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
}

inline juce::StringArray namesOf (const juce::Array<juce::PluginDescription>& descs)
{
    juce::StringArray names;

    for (auto& d : descs)
        names.add (d.name);

    return names;
}

} // namespace tr::test::catalog
