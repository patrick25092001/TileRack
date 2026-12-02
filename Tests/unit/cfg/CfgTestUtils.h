// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

#include "framework/TestFramework.h"
#include "cfg/Config.h"
#include "cfg/Paths.h"

namespace tr::test
{

/** All messages of a parse, one per line ("E 12: text" / "W 3: text"), for failure output. */
inline juce::String describeMessages (const cfg::Config& c)
{
    juce::StringArray lines;

    for (auto& m : c.messages)
        lines.add (juce::String (m.isError ? "E " : "W ") + juce::String (m.line) + ": " + m.text);

    return lines.isEmpty() ? juce::String ("(no messages)") : lines.joinIntoString (" | ");
}

inline int countErrors (const cfg::Config& c)
{
    int n = 0;

    for (auto& m : c.messages)
        n += m.isError ? 1 : 0;

    return n;
}

inline int countWarnings (const cfg::Config& c)
{
    return (int) c.messages.size() - countErrors (c);
}

/** True if some message is on 'line', has the given severity and contains 'fragment' (case-insensitive). */
inline bool hasMessage (const cfg::Config& c, int line, bool isError, const juce::String& fragment = {})
{
    for (auto& m : c.messages)
        if (m.line == line && m.isError == isError && (fragment.isEmpty() || m.text.containsIgnoreCase (fragment)))
            return true;

    return false;
}

/** A fresh temporary data directory used as cfg::getDataDirectory() while alive. */
struct ScopedDataDirectory
{
    ScopedDataDirectory()
        : dir (juce::File::getSpecialLocation (juce::File::tempDirectory)
                 .getChildFile ("TileRackCfgTest-" + juce::Uuid().toString()))
    {
        dir.createDirectory();
        cfg::setDataDirectoryOverride (dir);
    }

    ~ScopedDataDirectory()
    {
        cfg::setDataDirectoryOverride ({});
        dir.deleteRecursively();
    }

    juce::File file (const juce::String& name) const    { return dir.getChildFile (name); }

    juce::File dir;
};

} // namespace tr::test
