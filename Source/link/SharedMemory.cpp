// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SharedMemory.h"

#include <random>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

namespace tr::link
{

juce::String kernelName (const juce::String& group, const juce::String& suffix)
{
    auto name = "Local\\TileRack.link." + juce::String (kProtocol) + "." + group;

    if (suffix.isNotEmpty())
        name << "." << suffix;

    return name;
}

std::uint64_t randomId()
{
    std::random_device device;      // the system's generator: two DLLs loaded in the same millisecond still differ

    for (;;)
        if (const auto id = ((std::uint64_t) device() << 32) | (std::uint64_t) device(); id != 0)
            return id;
}

#if JUCE_WINDOWS

//==============================================================================
std::unique_ptr<SharedMemory> SharedMemory::create (const juce::String& name, size_t bytes, Commit mode)
{
    const auto flags = (DWORD) (PAGE_READWRITE | (mode == Commit::onDemand ? SEC_RESERVE : SEC_COMMIT));

    std::unique_ptr<SharedMemory> memory (new SharedMemory());
    memory->handle = CreateFileMappingW (INVALID_HANDLE_VALUE, nullptr, flags,
                                         (DWORD) ((std::uint64_t) bytes >> 32), (DWORD) bytes, name.toWideCharPointer());
    memory->created = memory->handle != nullptr && GetLastError() != ERROR_ALREADY_EXISTS;

    if (memory->handle != nullptr)
        memory->view = MapViewOfFile (memory->handle, FILE_MAP_ALL_ACCESS, 0, 0, bytes);

    if (memory->view == nullptr)
        return nullptr;

    memory->numBytes = bytes;
    return memory;
}

std::unique_ptr<SharedMemory> SharedMemory::open (const juce::String& name, size_t bytes)
{
    std::unique_ptr<SharedMemory> memory (new SharedMemory());
    memory->handle = OpenFileMappingW (FILE_MAP_ALL_ACCESS, FALSE, name.toWideCharPointer());

    if (memory->handle != nullptr)
        memory->view = MapViewOfFile (memory->handle, FILE_MAP_ALL_ACCESS, 0, 0, bytes);    // fails if it is smaller

    if (memory->view == nullptr)
        return nullptr;

    if (bytes == 0)
    {
        MEMORY_BASIC_INFORMATION info {};
        bytes = VirtualQuery (memory->view, &info, sizeof (info)) != 0 ? info.RegionSize : 0;
    }

    memory->numBytes = bytes;
    return memory;
}

SharedMemory::~SharedMemory()
{
    if (view != nullptr)
        UnmapViewOfFile (view);

    if (handle != nullptr)
        CloseHandle (handle);
}

bool SharedMemory::commit (size_t offset, size_t bytes) noexcept
{
    if (view == nullptr || offset > numBytes || bytes > numBytes - offset)
        return false;

    return bytes == 0 || VirtualAlloc (static_cast<char*> (view) + offset, bytes, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

void SharedMemory::touchPages (bool writable) noexcept
{
    auto* bytes = static_cast<volatile char*> (view);

    // The interlocked add of 0 faults the page in as writable without changing what another process put there.
    for (size_t i = 0; i < numBytes; i += 4096)
    {
        if (writable)
            InterlockedExchangeAdd (reinterpret_cast<volatile LONG*> (bytes + i), 0);
        else
            (void) bytes[i];
    }
}

//==============================================================================
std::unique_ptr<LifeToken> LifeToken::create (const juce::String& name)
{
    auto* handle = CreateEventW (nullptr, TRUE, FALSE, name.toWideCharPointer());
    return handle != nullptr ? std::unique_ptr<LifeToken> (new LifeToken (handle)) : nullptr;
}

LifeToken::~LifeToken()
{
    CloseHandle (handle);
}

bool LifeToken::isAlive (const juce::String& name) noexcept
{
    if (auto* handle = OpenEventW (SYNCHRONIZE, FALSE, name.toWideCharPointer()))
    {
        CloseHandle (handle);
        return true;
    }

    return GetLastError() == ERROR_ACCESS_DENIED;       // it exists
}

//==============================================================================
ScopedNamedLock::ScopedNamedLock (const juce::String& name, int timeoutMs)
    : handle (CreateMutexW (nullptr, FALSE, name.toWideCharPointer()))
{
    if (handle != nullptr)
    {
        const auto result = WaitForSingleObject (handle, (DWORD) timeoutMs);
        locked = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
    }
}

ScopedNamedLock::~ScopedNamedLock()
{
    if (locked)
        ReleaseMutex (handle);

    if (handle != nullptr)
        CloseHandle (handle);
}

#else

std::unique_ptr<SharedMemory> SharedMemory::create (const juce::String&, size_t, Commit)  { return nullptr; }
std::unique_ptr<SharedMemory> SharedMemory::open (const juce::String&, size_t)            { return nullptr; }
SharedMemory::~SharedMemory()                                                             {}
bool SharedMemory::commit (size_t, size_t) noexcept                                       { return false; }
void SharedMemory::touchPages (bool) noexcept                                             {}

std::unique_ptr<LifeToken> LifeToken::create (const juce::String&)                        { return nullptr; }
LifeToken::~LifeToken()                                                                   {}
bool LifeToken::isAlive (const juce::String&) noexcept                                    { return false; }

ScopedNamedLock::ScopedNamedLock (const juce::String&, int)                               {}
ScopedNamedLock::~ScopedNamedLock()                                                       {}

#endif

} // namespace tr::link
