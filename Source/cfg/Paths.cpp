// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Paths.h"

namespace tr::cfg
{

namespace
{
    juce::CriticalSection& overrideLock()
    {
        static juce::CriticalSection lock;
        return lock;
    }

    juce::File& overrideDirectory()
    {
        static juce::File dir;
        return dir;
    }
}

juce::File getDataDirectory()
{
    juce::File dir;

    {
        const juce::ScopedLock sl (overrideLock());
        dir = overrideDirectory();
    }

   #if TILERACK_DEV_TOOLS
    // Tests that load the finished plugins can't call setDataDirectoryOverride in them.
    if (dir == juce::File())
        if (const auto path = juce::SystemStats::getEnvironmentVariable ("TILERACK_DATA_DIR", {}); juce::File::isAbsolutePath (path))
            dir = juce::File (path);
   #endif

    if (dir == juce::File())
        dir = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("TileRack");

    if (! dir.isDirectory())
        dir.createDirectory();

    return dir;
}

juce::File getConfigFile()
{
    return getDataDirectory().getChildFile ("tilerack.conf");
}

void setDataDirectoryOverride (const juce::File& dir)
{
    const juce::ScopedLock sl (overrideLock());
    overrideDirectory() = dir;
}

} // namespace tr::cfg
