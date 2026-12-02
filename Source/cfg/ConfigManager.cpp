// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "ConfigManager.h"
#include "Paths.h"

namespace tr::cfg
{

namespace
{
    struct FileStamp
    {
        juce::Time modified;
        juce::int64 size = -1;
        bool exists = false;
        juce::String matches;                   // glob patterns: the matching file names

        /** path is a file, or a glob pattern (full path whose file name has * or ?). */
        static FileStamp of (const juce::String& path)
        {
            const juce::File f (path);
            FileStamp s;

            if (f.getFileName().containsAnyOf ("*?"))
            {
                juce::StringArray names;

                for (const auto& entry : juce::RangedDirectoryIterator (f.getParentDirectory(), false, f.getFileName(),
                                                                         juce::File::findFiles))
                    names.add (entry.getFile().getFileName());

                names.sort (true);
                s.exists = true;
                s.matches = names.joinIntoString ("\n");
                return s;
            }

            s.exists = f.existsAsFile();

            if (s.exists)
            {
                s.modified = f.getLastModificationTime();
                s.size = f.getSize();
            }

            return s;
        }

        bool operator== (const FileStamp& o) const
        {
            return exists == o.exists && modified == o.modified && size == o.size && matches == o.matches;
        }
    };
}

struct ConfigManager::Impl
{
    Config config;
    juce::File file;
    juce::String text;
    std::map<juce::String, FileStamp> stamps;     // the config file + every sourced file / watched source target
    int missingPolls = 0;                         // consecutive polls that found the config file missing
    bool testing = false;
    std::function<void()> afterReadHook;
    juce::ListenerList<Listener> listeners;

    static bool writeDefault (const juce::File& f)
    {
        f.getParentDirectory().createDirectory();
        return f.replaceWithText (Config::defaultConfigText());
    }

    juce::StringArray watchedPaths() const
    {
        juce::StringArray paths;
        paths.add (file.getFullPathName());
        paths.addArray (config.sourcedFiles);
        paths.addArray (config.watchedSources);
        paths.removeDuplicates (true);
        return paths;
    }

    void load()
    {
        if (! file.existsAsFile())
            writeDefault (file);

        // The stamps are taken BEFORE the files are read: a save that finishes while they are being read (e.g. an
        // editor that truncates first and writes second) then differs from the stamp and reloads on the next poll,
        // instead of leaving the half-written text parsed for good. Files first sourced by this read are stamped
        // after it (there is no earlier stamp for them).
        std::map<juce::String, FileStamp> before;

        for (auto& path : watchedPaths())
            before[path] = FileStamp::of (path);

        juce::String loaded;
        bool ok = false;

        {
            juce::FileInputStream in (file);

            if (in.openedOk())
            {
                loaded = in.readEntireStreamAsString();
                ok = true;
            }
        }

        text = ok ? loaded : Config::defaultConfigText();
        config = Config::parse (text);

        if (! ok)
            config.messages.insert (config.messages.begin(),
                                    { 0, "Can't read " + file.getFullPathName() + " - using the built-in defaults", true });

        if (afterReadHook != nullptr)
            afterReadHook();

        stamps.clear();

        for (auto& path : watchedPaths())
        {
            const auto it = before.find (path);
            stamps[path] = it != before.end() ? it->second : FileStamp::of (path);
        }
    }

    bool anyFileChanged() const
    {
        for (auto& [path, stamp] : stamps)
            if (! (FileStamp::of (path) == stamp))
                return true;

        return false;
    }
};

ConfigManager::ConfigManager()
    : impl (std::make_unique<Impl>())
{
    impl->file = getConfigFile();
    impl->load();
    startTimer (1000);
}

ConfigManager::~ConfigManager()
{
    stopTimer();
}

const Config& ConfigManager::get() const noexcept
{
    return impl->config;
}

juce::File ConfigManager::getFile() const
{
    return impl->file;
}

juce::String ConfigManager::getText() const
{
    return impl->text;
}

void ConfigManager::reload()
{
    if (impl->testing)
        impl->config = Config::parse (impl->text);
    else
        impl->load();

    impl->listeners.call ([this] (Listener& l) { l.configReloaded (impl->config); });
}

bool ConfigManager::save (const juce::String& newText)
{
    if (impl->testing)
    {
        impl->text = newText;
        reload();
        return true;
    }

    impl->file.getParentDirectory().createDirectory();

    if (! impl->file.replaceWithText (newText))
        return false;

    reload();
    return true;
}

#if TILERACK_DEV_TOOLS
void ConfigManager::setTextForTesting (const juce::String& newText)
{
    stopTimer();
    impl->testing = true;
    impl->text = newText;
    impl->config = Config::parse (newText);
}

void ConfigManager::pollForTesting()
{
    timerCallback();
}

void ConfigManager::setAfterReadHookForTesting (std::function<void()> hook)
{
    impl->afterReadHook = std::move (hook);
}
#endif

void ConfigManager::addListener (Listener* l)
{
    impl->listeners.add (l);
}

void ConfigManager::removeListener (Listener* l)
{
    impl->listeners.remove (l);
}

void ConfigManager::timerCallback()
{
    if (impl->testing)
        return;

    // Editors that save by delete + rename leave the file missing for a moment: wait one more poll before load()
    // writes a fresh default file (keeping the current config meanwhile).
    if (! impl->file.existsAsFile())
    {
        if (++impl->missingPolls < 2)
            return;
    }
    else
    {
        impl->missingPolls = 0;
    }

    if (impl->anyFileChanged())
        reload();
}

} // namespace tr::cfg
