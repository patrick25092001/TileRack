// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The kernel objects behind the instance link: named shared memory, "is it still there" tokens and a short lock. All
// names live in the user's session (Local\) and vanish with the last process that holds them, so nothing has to be
// cleaned up after a crash. On other systems than Windows nothing is available and the link stays off.

#include <juce_core/juce_core.h>

#include <memory>

namespace tr::link
{

/** Version of everything that lies in shared memory. Part of every name: versions never see each other. */
constexpr int kProtocol = 1;

/** "Local\TileRack.link.<protocol>.<group>[.<suffix>]" */
juce::String kernelName (const juce::String& group, const juce::String& suffix = {});

/** A number that is unique for all practical purposes, never 0. */
std::uint64_t randomId();

//==============================================================================
class SharedMemory
{
public:
    enum class Commit
    {
        all,        // every page is usable (and paid for) at once
        onDemand    // pages must be made usable with commit() by whoever writes them first
    };

    /** Creates the named memory (zeroed) or attaches to the one that exists. nullptr if that isn't possible. */
    static std::unique_ptr<SharedMemory> create (const juce::String& name, size_t bytes, Commit = Commit::all);

    /** Attaches to existing memory only, all of it if bytes is 0. nullptr if it doesn't exist or is smaller. */
    static std::unique_ptr<SharedMemory> open (const juce::String& name, size_t bytes);

    ~SharedMemory();

    void* data() const noexcept         { return view; }
    size_t size() const noexcept        { return numBytes; }
    bool wasCreated() const noexcept    { return created; }     // false: it existed before

    /** Commit::onDemand: makes a range usable for everybody. Cheap if it already is. */
    bool commit (size_t offset, size_t bytes) noexcept;

    /** Touches every page, so the audio thread never meets one that isn't mapped yet. */
    void touchPages (bool writable) noexcept;

private:
    SharedMemory() = default;

    void* handle = nullptr;
    void* view = nullptr;
    size_t numBytes = 0;
    bool created = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SharedMemory)
};

//==============================================================================
/** Exists exactly as long as its owner: gone when the owner destroys it or its process ends in whatever way. */
class LifeToken
{
public:
    static std::unique_ptr<LifeToken> create (const juce::String& name);
    ~LifeToken();

    /** Independent of what the owner's threads do. */
    static bool isAlive (const juce::String& name) noexcept;

private:
    explicit LifeToken (void* h) : handle (h) {}
    void* handle = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LifeToken)
};

//==============================================================================
/** A lock between processes, for short work on the message thread. Freed by the system if its holder dies. */
class ScopedNamedLock
{
public:
    ScopedNamedLock (const juce::String& name, int timeoutMs);
    ~ScopedNamedLock();

    bool isLocked() const noexcept      { return locked; }

private:
    void* handle = nullptr;
    bool locked = false;

    JUCE_DECLARE_NON_COPYABLE (ScopedNamedLock)
};

} // namespace tr::link
