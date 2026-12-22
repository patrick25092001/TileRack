// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Which instances belong together: all that run in one DAW, also when it hosts plugins in helper processes.

#include <juce_core/juce_core.h>

#include <vector>

namespace tr::link
{

struct ProcessInfo
{
    std::uint32_t pid = 0, parentPid = 0;
    std::uint64_t startTime = 0;            // 0: unknown (no access)
    std::uint32_t session = 0;              // login session
    juce::String path;                      // full path of the executable; empty: unknown
};

/** Walks from a process up to the DAW that started it: a parent counts as long as it is older than its child (process
    ids are reused), runs in the same login session, and one of the two executables lies in the folder tree of the
    other, that folder being at least three levels deep ("C:\Program Files\REAPER", never "C:\Program Files").
    Returns the process it ends at; pid itself if it isn't in the list. */
std::uint32_t findHostProcess (std::uint32_t pid, const std::vector<ProcessInfo>& processes);

/** The group of this process. */
juce::String getGroupKey();

} // namespace tr::link
