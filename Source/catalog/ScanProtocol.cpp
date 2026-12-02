// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "ScanProtocol.h"

#if JUCE_WINDOWS && defined (_MSC_VER)
 #include <excpt.h>
 #define TR_SCANPROTO_HAS_SEH 1
#else
 #define TR_SCANPROTO_HAS_SEH 0
#endif

namespace tr::catalog::scanproto
{

namespace
{
    constexpr const char* rootTag = "TILERACKSCAN";
    constexpr int protocolVersion = 1;

    struct ScanJob
    {
        juce::String file;
        juce::OwnedArray<juce::PluginDescription>* results = nullptr;
        juce::String* error = nullptr;
    };

    void scanCatchingExceptions (ScanJob* job)
    {
        try
        {
            juce::VST3PluginFormat format;
            format.findAllTypesForFile (*job->results, job->file);
        }
        catch (const std::exception& e)
        {
            *job->error = "exception while scanning: " + juce::String (e.what());
        }
        catch (...)
        {
            *job->error = "exception while scanning";
        }
    }

   #if TR_SCANPROTO_HAS_SEH
    // No C++ objects with destructors in here: MSVC doesn't allow __try in such functions.
    unsigned long scanWithCrashGuard (ScanJob* job)
    {
        __try
        {
            scanCatchingExceptions (job);
            return 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return (unsigned long) GetExceptionCode();
        }
    }
   #endif

    juce::String argumentValue (const juce::StringArray& args, const juce::String& flag)
    {
        const auto index = args.indexOf (flag);

        if (index < 0 || index + 1 >= args.size())
            return {};

        return args[index + 1].unquoted().trim();
    }
}

juce::StringArray buildCommandLine (const juce::File& scannerExe, const juce::File& pluginFile, const juce::File& outFile)
{
    return { scannerExe.getFullPathName(),
             "--scan", pluginFile.getFullPathName(),
             "--out", outFile.getFullPathName() };
}

int runScanner (const juce::StringArray& argsWithoutExe)
{
    const auto pluginPath = argumentValue (argsWithoutExe, "--scan");
    const auto outPath = argumentValue (argsWithoutExe, "--out");

    if (pluginPath.isEmpty() || outPath.isEmpty() || ! juce::File::isAbsolutePath (outPath)
         || ! juce::File::isAbsolutePath (pluginPath))
        return 2;

    const juce::File pluginFile (pluginPath);
    const juce::File outFile (outPath);
    juce::OwnedArray<juce::PluginDescription> results;
    juce::String error;

    if (! pluginFile.exists())
    {
        error = "file not found";
    }
    else
    {
        ScanJob job { pluginFile.getFullPathName(), &results, &error };

       #if TR_SCANPROTO_HAS_SEH
        if (const auto code = scanWithCrashGuard (&job); code != 0)
        {
            results.clear (false);   // may point into a broken heap; leaking is the safe choice in a dying process
            error = "plugin crashed while scanning (exception 0x"
                      + juce::String::toHexString ((juce::int64) code).toUpperCase() + ")";
        }
       #else
        scanCatchingExceptions (&job);
       #endif
    }

    if (error.isEmpty() && results.isEmpty())
        error = "no plugins found (not a valid VST3 or it failed to load)";

    if (error.isNotEmpty())
        results.clear();

    if (! writeResults (outFile, pluginFile, results, error))
        return 2;

    return error.isEmpty() ? 0 : 3;
}

bool readResults (const juce::File& outFile, juce::OwnedArray<juce::PluginDescription>& results, juce::String& error)
{
    if (! outFile.existsAsFile())
    {
        error = "the scanner wrote no result";
        return false;
    }

    const auto xml = juce::parseXML (outFile);

    if (xml == nullptr || ! xml->hasTagName (rootTag))
    {
        error = "the scanner's result is incomplete or invalid";
        return false;
    }

    if (xml->getIntAttribute ("version", 0) < 1)
    {
        error = "the scanner's result has an unknown version";
        return false;
    }

    if (const auto reported = xml->getStringAttribute ("error"); reported.isNotEmpty())
    {
        error = reported;
        return false;
    }

    int added = 0;

    for (auto* e : xml->getChildWithTagNameIterator ("PLUGIN"))
    {
        auto desc = std::make_unique<juce::PluginDescription>();

        if (desc->loadFromXml (*e) && desc->name.isNotEmpty())
        {
            results.add (desc.release());
            ++added;
        }
    }

    if (added == 0)
    {
        error = "no plugins found";
        return false;
    }

    error.clear();
    return true;
}

bool writeResults (const juce::File& outFile, const juce::File& pluginFile,
                   const juce::OwnedArray<juce::PluginDescription>& results, const juce::String& error)
{
    juce::XmlElement root (rootTag);
    root.setAttribute ("version", protocolVersion);
    root.setAttribute ("file", pluginFile.getFullPathName());

    if (error.isNotEmpty())
        root.setAttribute ("error", error);

    for (auto* desc : results)
        if (desc != nullptr)
            root.addChildElement (desc->createXml().release());

    outFile.getParentDirectory().createDirectory();

    // Written to a temporary sibling and moved into place, so a reader never sees a half-written file.
    juce::TemporaryFile temp (outFile);

    if (! root.writeTo (temp.getFile()))
        return false;

    return temp.overwriteTargetFileWithTemporary();
}

} // namespace tr::catalog::scanproto
