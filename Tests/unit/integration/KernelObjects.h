// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// What the integration tests ask Windows about this process.

#include <juce_core/juce_core.h>

namespace tr::test
{

/** The names of all kernel objects (shared memory, events, mutexes) of the login session that contain the text, without
    "Local\". They exist as long as anybody holds a handle. */
juce::StringArray findKernelObjects (const juce::String& containing);

bool isModuleLoaded (const juce::File& dll);

/** For this process and all DLLs that are loaded later; empty = removed. */
void setProcessEnvironment (const juce::String& name, const juce::String& value);

/** Processor time of all threads of this process and the time that passes, both in cycles of the time stamp counter (the usual
    process times are only counted in steps of 16 ms). */
struct CpuClock
{
    std::uint64_t used = 0, passed = 0;
    static CpuClock now();
};

/** Memory that this process has claimed (committed), shared memory not included, in bytes. */
juce::int64 getPrivateBytes();

} // namespace tr::test
