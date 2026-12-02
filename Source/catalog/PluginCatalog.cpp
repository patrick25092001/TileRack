// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "PluginCatalog.h"
#include "ScanProtocol.h"
#include "../cfg/Paths.h"
#include "../util/FuzzyMatch.h"

#include <limits>
#include <map>
#include <memory>
#include <optional>

#if JUCE_WINDOWS && defined (_MSC_VER)
 #include <excpt.h>
 #define TR_CATALOG_HAS_SEH 1
#else
 #define TR_CATALOG_HAS_SEH 0
#endif

namespace tr::catalog
{

namespace
{
    constexpr const char* cacheTag = "TILERACKCATALOG";
    constexpr const char* cacheFileName = "plugins.xml";
    constexpr const char* interProcessLockName = "TileRackCatalog";
    constexpr int maxParallelScanners = 4;
    constexpr int maxStoredRecents = 30;

   #if JUCE_WINDOWS
    constexpr const char* scannerFileName = "TileRackScanner.exe";
   #else
    constexpr const char* scannerFileName = "TileRackScanner";
   #endif

    /** Case-insensitive key for a file path (Windows file systems ignore case). */
    juce::String pathKey (const juce::String& path)
    {
        return juce::File (path).getFullPathName().toLowerCase();
    }

    /** TileRack's own bundles ("TileRack.vst3", "TileRack Instrument.vst3"): never load ourselves into ourselves. */
    bool isOwnBundle (const juce::File& f)
    {
        return f.getFileNameWithoutExtension().startsWithIgnoreCase ("TileRack");
    }

    bool isOwnPlugin (const juce::PluginDescription& d)
    {
        return d.manufacturerName.equalsIgnoreCase ("TileRack") || isOwnBundle (juce::File (d.fileOrIdentifier));
    }

    /** Modification time used for "is the cache up to date": for a bundle folder, the newest of the folder and its
        binaries (updating a bundle rewrites the binary but often leaves the folder's own time unchanged). */
    juce::int64 fileTimeOf (const juce::File& f)
    {
        auto t = f.getLastModificationTime().toMilliseconds();

        if (f.isDirectory())
        {
            for (const auto& entry : juce::RangedDirectoryIterator (f.getChildFile ("Contents"), true, "*",
                                                                     juce::File::findFiles))
            {
                const auto& file = entry.getFile();

                if (file.hasFileExtension (".vst3") || file.hasFileExtension (".dll") || file.getFileName() == "moduleinfo.json")
                    t = juce::jmax (t, entry.getModificationTime().toMilliseconds());
            }
        }

        return t;
    }

    juce::String sameKindKey (const juce::PluginDescription& d)
    {
        return (d.manufacturerName + "\n" + d.name).toLowerCase();
    }

    juce::String describeExitCode (juce::uint32 code)
    {
        if (code >= 0x80000000u)
            return "0x" + juce::String::toHexString ((juce::int64) code).toUpperCase();

        return juce::String ((juce::int64) code);
    }

    //==============================================================================
    struct GuardedScan
    {
        juce::AudioPluginFormat* format = nullptr;
        juce::String file;
        juce::OwnedArray<juce::PluginDescription>* results = nullptr;
        juce::String* error = nullptr;
    };

    void scanCatchingExceptions (GuardedScan* job)
    {
        try
        {
            job->format->findAllTypesForFile (*job->results, job->file);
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

   #if TR_CATALOG_HAS_SEH
    // No C++ objects with destructors in here: MSVC doesn't allow __try in such functions.
    unsigned long scanWithCrashGuard (GuardedScan* job)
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

    /** Scans one file in this process (the fallback when TileRackScanner.exe is missing). */
    void scanInProcess (juce::AudioPluginFormat& format, const juce::String& file,
                        juce::OwnedArray<juce::PluginDescription>& results, juce::String& error)
    {
        GuardedScan job { &format, file, &results, &error };

       #if TR_CATALOG_HAS_SEH
        if (const auto code = scanWithCrashGuard (&job); code != 0)
        {
            results.clear (false);
            error = "plugin crashed while scanning (exception 0x"
                      + juce::String::toHexString ((juce::int64) code).toUpperCase() + ")";
        }
       #else
        scanCatchingExceptions (&job);
       #endif

        if (error.isEmpty() && results.isEmpty())
            error = "no plugins found (not a valid VST3 or it failed to load)";
    }

    //==============================================================================
    /** One file handed to the message thread for an in-process scan. Shared with the posted message, so it stays
        valid if the catalog cancels or goes away first. */
    struct InProcessJob
    {
        juce::String file;
        juce::OwnedArray<juce::PluginDescription> results;
        juce::String error;
        juce::WaitableEvent done;
    };

    /** Runs in-process jobs on the message thread. Outlives the catalog if a message is still queued. */
    struct InProcessRunner
    {
        void post (std::shared_ptr<InProcessJob> job, std::shared_ptr<InProcessRunner> self)
        {
            {
                const juce::ScopedLock sl (lock);
                pending = std::move (job);
            }

            juce::MessageManager::callAsync ([self] { self->runPending(); });
        }

        void cancelPending()
        {
            const juce::ScopedLock sl (lock);
            pending.reset();
        }

        bool hasPending() const
        {
            const juce::ScopedLock sl (lock);
            return pending != nullptr;
        }

        /** Message thread. Runs the queued job, if any. */
        void runPending()
        {
            std::shared_ptr<InProcessJob> job;

            {
                const juce::ScopedLock sl (lock);
                job = std::move (pending);
                pending.reset();
            }

            if (job == nullptr)
                return;

            scanInProcess (format, job->file, job->results, job->error);
            job->done.signal();
        }

        juce::VST3PluginFormat format;
        juce::CriticalSection lock;
        std::shared_ptr<InProcessJob> pending;
    };

    //==============================================================================
    /** One scanned .vst3 file. */
    struct FileRecord
    {
        juce::String path;
        juce::int64 time = 0;                           // fileTimeOf() when it was scanned
        juce::Array<juce::PluginDescription> plugins;
        juce::String failReason;                        // non-empty = failed (crash, timeout, no plugins)
    };

    struct FavouriteEntry
    {
        juce::String identifier, kindKey;
    };
}

//==============================================================================
struct PluginCatalog::Impl : private juce::Thread
{
    explicit Impl (PluginCatalog& o)
        : juce::Thread ("TileRack plugin scan"),
          owner (o),
          cacheFile (cfg::getDataDirectory().getChildFile (cacheFileName))
    {
        formatManager.addFormat (std::make_unique<juce::VST3PluginFormat>());
        loadCache();
    }

    ~Impl() override
    {
        cancel();
        signalThreadShouldExit();
        notify();
        stopThread (30000);
        runner->cancelPending();
    }

    //==============================================================================
    // Cache

    void loadCache()
    {
        std::unique_ptr<juce::XmlElement> xml;

        {
            juce::InterProcessLock ipl (interProcessLockName);
            const bool locked = ipl.enter (3000);

            if (cacheFile.existsAsFile())
                xml = juce::parseXML (cacheFile);

            const juce::ScopedLock sl (lock);
            cacheTimeSeen = cacheFile.getLastModificationTime();

            if (locked)
                ipl.exit();
        }

        if (xml == nullptr || ! xml->hasTagName (cacheTag))
            return;

        auto data = parseCacheXml (*xml);

        const juce::ScopedLock sl (lock);
        files = std::move (data.files);
        recents = std::move (data.recents);
        favourites = std::move (data.favourites);
        lastScanTime = data.lastScanTime;
        rebuildSortedList();
    }

    struct CacheData
    {
        std::map<juce::String, FileRecord> files;
        juce::Array<juce::PluginDescription> recents;
        std::vector<FavouriteEntry> favourites;
        juce::int64 lastScanTime = 0;
    };

    static CacheData parseCacheXml (const juce::XmlElement& xml)
    {
        std::map<juce::String, FileRecord> newFiles;
        juce::Array<juce::PluginDescription> newRecents;
        std::vector<FavouriteEntry> newFavourites;

        if (auto* known = xml.getChildByName ("KNOWNPLUGINS"))
        {
            for (auto* e : known->getChildWithTagNameIterator ("PLUGIN"))
            {
                juce::PluginDescription d;

                if (! d.loadFromXml (*e) || d.name.isEmpty())
                    continue;

                const auto scanFile = e->getStringAttribute ("trScanFile", d.fileOrIdentifier);
                auto& rec = newFiles[pathKey (scanFile)];
                rec.path = scanFile;
                rec.time = e->hasAttribute ("trScanTime") ? e->getStringAttribute ("trScanTime").getHexValue64()
                                                          : d.lastFileModTime.toMilliseconds();
                rec.plugins.add (d);
            }
        }

        for (auto* e : xml.getChildWithTagNameIterator ("FAILED"))
        {
            const auto file = e->getStringAttribute ("file");

            if (file.isEmpty())
                continue;

            auto& rec = newFiles[pathKey (file)];

            if (! rec.plugins.isEmpty())
                continue;

            rec.path = file;
            rec.time = e->getStringAttribute ("time").getHexValue64();
            rec.failReason = e->getStringAttribute ("reason", "failed");
        }

        if (auto* recent = xml.getChildByName ("RECENT"))
        {
            for (auto* e : recent->getChildWithTagNameIterator ("PLUGIN"))
            {
                juce::PluginDescription d;

                if (d.loadFromXml (*e) && d.name.isNotEmpty() && newRecents.size() < maxStoredRecents)
                    newRecents.add (d);
            }
        }

        if (auto* favs = xml.getChildByName ("FAVOURITES"))
            for (auto* e : favs->getChildWithTagNameIterator ("ITEM"))
                newFavourites.push_back ({ e->getStringAttribute ("id"),
                                           (e->getStringAttribute ("manufacturer") + "\n"
                                              + e->getStringAttribute ("name")).toLowerCase() });

        return { std::move (newFiles), std::move (newRecents), std::move (newFavourites),
                 xml.getStringAttribute ("lastScan").getHexValue64() };
    }

    std::unique_ptr<juce::XmlElement> createCacheXml() const
    {
        auto xml = std::make_unique<juce::XmlElement> (cacheTag);
        xml->setAttribute ("version", 1);

        const juce::ScopedLock sl (lock);

        if (lastScanTime != 0)
            xml->setAttribute ("lastScan", juce::String::toHexString (lastScanTime));

        auto* known = xml->createNewChildElement ("KNOWNPLUGINS");

        for (auto& [key, rec] : files)
        {
            for (auto& d : rec.plugins)
            {
                auto e = d.createXml();
                e->setAttribute ("trScanFile", rec.path);
                e->setAttribute ("trScanTime", juce::String::toHexString (rec.time));
                known->addChildElement (e.release());
            }
        }

        auto* recent = xml->createNewChildElement ("RECENT");

        for (auto& d : recents)
            recent->addChildElement (d.createXml().release());

        auto* favs = xml->createNewChildElement ("FAVOURITES");

        for (auto& f : favourites)
        {
            auto* e = favs->createNewChildElement ("ITEM");
            e->setAttribute ("id", f.identifier);
            e->setAttribute ("manufacturer", f.kindKey.upToFirstOccurrenceOf ("\n", false, false));
            e->setAttribute ("name", f.kindKey.fromFirstOccurrenceOf ("\n", false, false));
        }

        for (auto& [key, rec] : files)
        {
            if (rec.failReason.isEmpty())
                continue;

            auto* e = xml->createNewChildElement ("FAILED");
            e->setAttribute ("file", rec.path);
            e->setAttribute ("reason", rec.failReason);
            e->setAttribute ("time", juce::String::toHexString (rec.time));
        }

        return xml;
    }

    /** Any thread. Temp file + replace under the inter-process lock. 'change' (run with 'lock' held) is applied to the
        catalog right before it is written.

        Another process sharing the cache (a second DAW, the Standalone) may have written it since this one read it.
        Writing our older copy would drop its scan results, favourites and recents, so its data is merged first, under
        the same inter-process lock: recents and favourites always come from the file (every change to them is
        saved at once, so the file's are the newest), the scanned plugins too unless our own scan is running (that
        scan's results are about to be written and are newer). */
    bool saveCache (const std::function<void()>& change = nullptr)
    {
        const juce::ScopedLock saveLock (saveMutex);

        juce::InterProcessLock ipl (interProcessLockName);
        const bool locked = ipl.enter (3000);

        juce::Time seen;

        {
            const juce::ScopedLock sl (lock);
            seen = cacheTimeSeen;
        }

        bool pluginsChanged = false;

        if (cacheFile.existsAsFile() && cacheFile.getLastModificationTime() != seen)
        {
            if (const auto disk = juce::parseXML (cacheFile); disk != nullptr && disk->hasTagName (cacheTag))
            {
                auto data = parseCacheXml (*disk);
                const juce::ScopedLock sl (lock);
                recents = std::move (data.recents);
                favourites = std::move (data.favourites);

                if (! threadActive)
                {
                    files = std::move (data.files);
                    lastScanTime = data.lastScanTime;
                    rebuildSortedList();
                    pluginsChanged = true;
                }
            }
        }

        if (change != nullptr)
        {
            const juce::ScopedLock sl (lock);
            change();
        }

        const auto xml = createCacheXml();

        cacheFile.getParentDirectory().createDirectory();
        juce::TemporaryFile temp (cacheFile);
        bool ok = xml->writeTo (temp.getFile()) && temp.overwriteTargetFileWithTemporary();

        {
            const juce::ScopedLock sl (lock);
            cacheTimeSeen = cacheFile.getLastModificationTime();
        }

        if (locked)
            ipl.exit();

        if (pluginsChanged)
            owner.sendChangeMessage();

        return ok;
    }

    void reloadCacheIfChangedElsewhere()
    {
        juce::Time seen;

        {
            const juce::ScopedLock sl (lock);

            if (threadActive)   // our own running scan writes the file when it ends; don't swap the data under it
                return;

            seen = cacheTimeSeen;
        }

        if (cacheFile.existsAsFile() && cacheFile.getLastModificationTime() != seen)
            loadCache();
    }

    /** Call with 'lock' held. */
    void rebuildSortedList()
    {
        sortedPlugins.clearQuick();

        for (auto& [key, rec] : files)
            for (auto& d : rec.plugins)
                if (! isOwnPlugin (d))
                    sortedPlugins.add (d);

        std::stable_sort (sortedPlugins.begin(), sortedPlugins.end(),
                          [] (const juce::PluginDescription& a, const juce::PluginDescription& b)
                          {
                              if (const auto c = a.name.compareIgnoreCase (b.name); c != 0)
                                  return c < 0;

                              return a.manufacturerName.compareIgnoreCase (b.manufacturerName) < 0;
                          });
    }

    //==============================================================================
    // Scanning

    void requestScan (bool rescanAll)
    {
        reloadCacheIfChangedElsewhere();

        bool needsStart = false;

        {
            const juce::ScopedLock sl (lock);
            pendingRequest = true;
            pendingRescanAll = pendingRescanAll || rescanAll;

            if (! threadActive)
            {
                threadActive = true;
                needsStart = true;
                status = {};
            }

            status.scanning = true;
        }

        if (needsStart)
        {
            // The previous thread cleared threadActive just before returning: let it finish leaving run().
            waitForThreadToExit (-1);
            startThread();
        }

        owner.sendChangeMessage();
    }

    void cancel()
    {
        {
            const juce::ScopedLock sl (lock);
            pendingRequest = false;
            pendingRescanAll = false;
        }

        ++cancelGeneration;
        notify();
        runner->cancelPending();
    }

    /** The current pass was cancelled (cancelScan) or the catalog is going away. */
    bool shouldStop (int passGeneration) const
    {
        return threadShouldExit() || cancelGeneration.load() != passGeneration;
    }

    void run() override
    {
        for (;;)
        {
            bool rescanAll = false;

            {
                const juce::ScopedLock sl (lock);

                if (! pendingRequest || threadShouldExit())
                {
                    pendingRequest = false;
                    pendingRescanAll = false;
                    threadActive = false;
                    status.scanning = false;
                    status.current.clear();
                    break;
                }

                rescanAll = pendingRescanAll;
                pendingRequest = false;
                pendingRescanAll = false;
            }

            runScanPass (rescanAll);
        }

        owner.sendChangeMessage();
    }

    juce::FileSearchPath getSearchPath() const
    {
        const juce::ScopedLock sl (lock);
        juce::FileSearchPath path;

        if (testSearchPaths.has_value())
        {
            for (auto& p : *testSearchPaths)
                path.add (juce::File (p));
        }
        else
        {
            path = juce::VST3PluginFormat().getDefaultLocationsToSearch();

            for (auto& p : extraSearchPaths)
                if (juce::File::isAbsolutePath (p))
                    path.addIfNotAlreadyThere (juce::File (p));
        }

        path.removeNonExistentPaths();
        path.removeRedundantPaths();
        return path;
    }

    void runScanPass (bool rescanAll)
    {
        const int generation = cancelGeneration.load();
        juce::VST3PluginFormat format;
        const auto found = format.searchPathsForPlugins (getSearchPath(), true, false);

        struct Todo
        {
            juce::String path;
            juce::int64 time;
        };

        std::vector<Todo> todo;
        std::map<juce::String, bool> present;

        {
            const juce::ScopedLock sl (lock);

            for (auto& path : found)
            {
                const juce::File f (path);

                if (isOwnBundle (f))
                    continue;

                const auto key = pathKey (path);

                if (present.count (key) != 0)
                    continue;

                present[key] = true;
                const auto time = fileTimeOf (f);

                if (! rescanAll)
                    if (auto it = files.find (key); it != files.end() && it->second.time == time)
                        continue;

                todo.push_back ({ f.getFullPathName(), time });
            }

            bool removed = false;

            for (auto it = files.begin(); it != files.end();)
            {
                if (present.count (it->first) == 0)
                {
                    it = files.erase (it);
                    removed = true;
                }
                else
                {
                    ++it;
                }
            }

            if (removed)
                rebuildSortedList();

            status.scanning = true;
            status.total = (int) todo.size();
            status.done = 0;
            status.failed = 0;
            status.current.clear();
        }

        owner.sendChangeMessage();

        const auto exe = getScannerExecutable();

        if (exe.existsAsFile())
            scanWithChildProcesses (exe, todo, generation);
        else
            scanOnMessageThread (todo, generation);

        const bool completed = ! shouldStop (generation);

        {
            const juce::ScopedLock sl (lock);

            if (completed)
                lastScanTime = juce::Time::currentTimeMillis();

            status.current.clear();
        }

        saveCache();
        owner.sendChangeMessage();
    }

    template <typename TodoList>
    void scanWithChildProcesses (const juce::File& exe, const TodoList& todo, int generation)
    {
        struct Slot
        {
            std::unique_ptr<juce::ChildProcess> process;
            juce::String path;
            juce::int64 time = 0;
            juce::File outFile;
            double startMs = 0.0;
        };

        const auto tempDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getChildFile ("TileRackScan-" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt64()));
        tempDir.createDirectory();

        std::vector<Slot> slots;
        size_t next = 0;
        int counter = 0;

        while (next < todo.size() || ! slots.empty())
        {
            if (shouldStop (generation))
                break;

            while (next < todo.size() && (int) slots.size() < maxParallelScanners)
            {
                const auto& item = todo[next++];
                Slot slot;
                slot.path = item.path;
                slot.time = item.time;
                slot.outFile = tempDir.getChildFile ("result-" + juce::String (++counter) + ".xml");
                slot.process = std::make_unique<juce::ChildProcess>();
                slot.startMs = juce::Time::getMillisecondCounterHiRes();

                setCurrent (item.path);

                // No stdout/stderr pipes: plugins that print can never fill a pipe and block the scanner.
                if (! slot.process->start (scanproto::buildCommandLine (exe, juce::File (item.path), slot.outFile), 0))
                {
                    finishFile (item.path, item.time, {}, "could not start " + exe.getFileName());
                    continue;
                }

                slots.push_back (std::move (slot));
            }

            const auto timeoutMs = 1000.0 * (double) juce::jmax (1, timeoutSeconds.load());

            for (auto it = slots.begin(); it != slots.end();)
            {
                auto& slot = *it;

                if (slot.process->isRunning())
                {
                    if (juce::Time::getMillisecondCounterHiRes() - slot.startMs > timeoutMs)
                    {
                        slot.process->kill();
                        finishFile (slot.path, slot.time, {},
                                    "timed out after " + juce::String (juce::roundToInt (timeoutMs / 1000.0)) + " s");
                        slot.outFile.deleteFile();
                        it = slots.erase (it);
                        continue;
                    }

                    ++it;
                    continue;
                }

                const auto exitCode = slot.process->getExitCode();
                juce::OwnedArray<juce::PluginDescription> results;
                juce::String error;

                if (scanproto::readResults (slot.outFile, results, error))
                {
                    finishFile (slot.path, slot.time, results, {});
                }
                else
                {
                    if (! slot.outFile.existsAsFile())
                        error = "the scanner crashed (exit code " + describeExitCode (exitCode) + ")";

                    finishFile (slot.path, slot.time, {}, error);
                }

                slot.outFile.deleteFile();
                it = slots.erase (it);
            }

            if (! slots.empty() || next < todo.size())
                wait (15);
        }

        for (auto& slot : slots)
            slot.process->kill();

        slots.clear();
        tempDir.deleteRecursively();
    }

    template <typename TodoList>
    void scanOnMessageThread (const TodoList& todo, int generation)
    {
        for (auto& item : todo)
        {
            if (shouldStop (generation))
                return;

            setCurrent (item.path);

            auto job = std::make_shared<InProcessJob>();
            job->file = item.path;
            runner->post (job, runner);

            while (! job->done.wait (50))
            {
                if (shouldStop (generation))
                {
                    runner->cancelPending();
                    return;
                }
            }

            finishFile (item.path, item.time, job->results, job->error);
        }
    }

    void setCurrent (const juce::String& path)
    {
        {
            const juce::ScopedLock sl (lock);
            status.current = juce::File (path).getFileName();
        }

        owner.sendChangeMessage();
    }

    void finishFile (const juce::String& path, juce::int64 time,
                     const juce::OwnedArray<juce::PluginDescription>& results, const juce::String& error)
    {
        {
            const juce::ScopedLock sl (lock);
            FileRecord rec;
            rec.path = path;
            rec.time = time;

            for (auto* d : results)
                rec.plugins.add (*d);

            if (rec.plugins.isEmpty())
                rec.failReason = error.isNotEmpty() ? error : juce::String ("no plugins found");

            if (rec.failReason.isNotEmpty())
                ++status.failed;

            files[pathKey (path)] = std::move (rec);
            ++status.done;

            rebuildSortedList();
        }

        owner.sendChangeMessage();
    }

    //==============================================================================
    juce::File getScannerExecutable() const
    {
        {
            const juce::ScopedLock sl (lock);

            if (scannerOverride != juce::File())
                return scannerOverride;
        }

        const auto nextToModule = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                                      .getSiblingFile (scannerFileName);

        if (nextToModule.existsAsFile())
            return nextToModule;

        return cfg::getDataDirectory().getChildFile (scannerFileName);
    }

    bool waitForScanToFinish (int timeoutMs)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + timeoutMs;
        const auto* mm = juce::MessageManager::getInstanceWithoutCreating();
        const bool onMessageThread = mm != nullptr && mm->isThisTheMessageThread();

        for (;;)
        {
            {
                const juce::ScopedLock sl (lock);

                if (! status.scanning && ! threadActive)
                    return true;
            }

            if (juce::Time::getMillisecondCounterHiRes() >= end)
                return false;

            // The in-process fallback needs the message thread, which is blocked in here: run its job directly.
            if (onMessageThread && runner->hasPending())
                runner->runPending();
            else
                juce::Thread::sleep (5);
        }
    }

    //==============================================================================
    PluginCatalog& owner;
    const juce::File cacheFile;
    juce::AudioPluginFormatManager formatManager;
    std::shared_ptr<InProcessRunner> runner = std::make_shared<InProcessRunner>();

    mutable juce::CriticalSection lock;     // guards everything below
    juce::CriticalSection saveMutex;
    std::map<juce::String, FileRecord> files;     // key: pathKey (scanned file)
    juce::Array<juce::PluginDescription> sortedPlugins;
    juce::Array<juce::PluginDescription> recents;
    std::vector<FavouriteEntry> favourites;
    juce::int64 lastScanTime = 0;
    juce::Time cacheTimeSeen;
    ScanStatus status;
    bool pendingRequest = false, pendingRescanAll = false, threadActive = false;
    juce::StringArray extraSearchPaths;
    std::optional<juce::StringArray> testSearchPaths;
    juce::File scannerOverride;
    std::atomic<int> timeoutSeconds { 60 };
    std::atomic<int> cancelGeneration { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Impl)
};

//==============================================================================
PluginCatalog::PluginCatalog()
    : impl (std::make_unique<Impl> (*this))
{
}

PluginCatalog::~PluginCatalog()
{
    impl.reset();
}

juce::AudioPluginFormatManager& PluginCatalog::getFormatManager()
{
    return impl->formatManager;
}

juce::Array<juce::PluginDescription> PluginCatalog::getPlugins() const
{
    const juce::ScopedLock sl (impl->lock);
    return impl->sortedPlugins;
}

bool PluginCatalog::hasEverScanned() const
{
    const juce::ScopedLock sl (impl->lock);
    return impl->lastScanTime != 0;
}

std::optional<juce::PluginDescription> PluginCatalog::findPlugin (const juce::String& nameOrIdentifier) const
{
    const auto query = nameOrIdentifier.trim();

    if (query.isEmpty())
        return std::nullopt;

    const auto plugins = getPlugins();

    for (auto& d : plugins)
        if (d.name.equalsIgnoreCase (query))
            return d;

    for (auto& d : plugins)
        if ((d.manufacturerName + " " + d.name).equalsIgnoreCase (query))
            return d;

    for (auto& d : plugins)
        if (d.fileOrIdentifier.equalsIgnoreCase (query) || d.createIdentifierString().equalsIgnoreCase (query))
            return d;

    // Fuzzy: the best score over the name and "Manufacturer Name", accepted only when it averages a solid score per
    // pattern character (a scattered subsequence through a long name scores low and is rejected).
    int patternChars = 0;

    for (auto c : query)
        if (! juce::CharacterFunctions::isWhitespace (c))
            ++patternChars;

    if (patternChars < 2)
        return std::nullopt;

    const int minScore = patternChars * 10;
    int bestScore = 0, bestIndex = -1;

    for (int i = 0; i < plugins.size(); ++i)
    {
        const auto& d = plugins.getReference (i);
        const auto byName = util::fuzzyMatch (query, d.name);
        const auto byFullName = util::fuzzyMatch (query, d.manufacturerName + " " + d.name);
        int score = std::numeric_limits<int>::min();

        if (byName.matched)
            score = byName.score;

        if (byFullName.matched)
            score = juce::jmax (score, byFullName.score - 4);   // slightly prefer matches inside the name itself

        if (score < minScore)
            continue;

        if (bestIndex < 0 || score > bestScore
             || (score == bestScore && d.name.length() < plugins.getReference (bestIndex).name.length()))
        {
            bestScore = score;
            bestIndex = i;
        }
    }

    if (bestIndex >= 0)
        return plugins[bestIndex];

    return std::nullopt;
}

void PluginCatalog::startScan (bool rescanAll)
{
    impl->requestScan (rescanAll);
}

void PluginCatalog::cancelScan()
{
    impl->cancel();
}

ScanStatus PluginCatalog::getScanStatus() const
{
    const juce::ScopedLock sl (impl->lock);
    return impl->status;
}

void PluginCatalog::setExtraSearchPaths (const juce::StringArray& folders)
{
    const juce::ScopedLock sl (impl->lock);
    impl->extraSearchPaths = folders;
}

void PluginCatalog::setScanTimeoutSeconds (int seconds)
{
    impl->timeoutSeconds = juce::jlimit (1, 3600, seconds);
}

std::unique_ptr<juce::AudioPluginInstance> PluginCatalog::createInstance (const juce::PluginDescription& desc,
                                                                          double sampleRate, int blockSize,
                                                                          juce::String& error)
{
    JUCE_ASSERT_MESSAGE_THREAD
    error.clear();

    auto instance = impl->formatManager.createPluginInstance (desc, sampleRate, blockSize, error);

    if (instance == nullptr && error.isEmpty())
        error = "Could not load " + desc.name;

    if (instance != nullptr)
        error.clear();

    return instance;
}

//==============================================================================
void PluginCatalog::noteRecentlyUsed (const juce::PluginDescription& desc)
{
    // Applied inside saveCache, on top of what another process may have written meanwhile (review finding state-3).
    impl->saveCache ([this, &desc]
    {
        auto& recents = impl->recents;
        const auto id = desc.createIdentifierString();
        const auto kind = sameKindKey (desc);

        recents.removeIf ([&] (const juce::PluginDescription& d)
                          {
                              return d.createIdentifierString() == id || sameKindKey (d) == kind;
                          });

        recents.insert (0, desc);

        while (recents.size() > maxStoredRecents)
            recents.removeLast();
    });
}

juce::Array<juce::PluginDescription> PluginCatalog::getRecent (int maxItems) const
{
    const juce::ScopedLock sl (impl->lock);
    juce::Array<juce::PluginDescription> result;
    const auto& known = impl->sortedPlugins;

    for (auto& r : impl->recents)
    {
        if (result.size() >= maxItems)
            break;

        const auto id = r.createIdentifierString();
        const auto kind = sameKindKey (r);
        const juce::PluginDescription* match = nullptr;

        for (auto& d : known)
            if (d.createIdentifierString() == id)
                match = &d;

        if (match == nullptr)
            for (auto& d : known)
                if (sameKindKey (d) == kind)
                    match = &d;

        if (match != nullptr)
            result.add (*match);
        else if (known.isEmpty())
            result.add (r);   // nothing scanned (yet): trust what was stored
    }

    return result;
}

void PluginCatalog::setFavourite (const juce::PluginDescription& desc, bool shouldBeFavourite)
{
    impl->saveCache ([this, &desc, shouldBeFavourite]
    {
        auto& favs = impl->favourites;
        const auto id = desc.createIdentifierString();
        const auto kind = sameKindKey (desc);

        favs.erase (std::remove_if (favs.begin(), favs.end(),
                                    [&] (const FavouriteEntry& f) { return f.identifier == id || f.kindKey == kind; }),
                    favs.end());

        if (shouldBeFavourite)
            favs.push_back ({ id, kind });
    });

    sendChangeMessage();
}

bool PluginCatalog::isFavourite (const juce::PluginDescription& desc) const
{
    const juce::ScopedLock sl (impl->lock);
    const auto id = desc.createIdentifierString();
    const auto kind = sameKindKey (desc);

    for (auto& f : impl->favourites)
        if (f.identifier == id || f.kindKey == kind)
            return true;

    return false;
}

//==============================================================================
juce::File PluginCatalog::getScannerExecutable() const
{
    return impl->getScannerExecutable();
}

juce::StringArray PluginCatalog::getFailedFiles() const
{
    const juce::ScopedLock sl (impl->lock);
    juce::StringArray result;

    for (auto& [key, rec] : impl->files)
        if (rec.failReason.isNotEmpty())
            result.add (rec.path);

    return result;
}

#if TILERACK_DEV_TOOLS
void PluginCatalog::setSearchPathsForTesting (const juce::StringArray& folders)
{
    const juce::ScopedLock sl (impl->lock);
    impl->testSearchPaths = folders;
}

void PluginCatalog::setScannerExecutableForTesting (const juce::File& exe)
{
    const juce::ScopedLock sl (impl->lock);
    impl->scannerOverride = exe;
}
#endif

bool PluginCatalog::waitForScanToFinish (int timeoutMs)
{
    return impl->waitForScanToFinish (timeoutMs);
}

} // namespace tr::catalog
