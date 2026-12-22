// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "KernelObjects.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <winternl.h>
 #include <psapi.h>
 #include <intrin.h>
#endif

namespace tr::test
{

#if JUCE_WINDOWS

juce::StringArray findKernelObjects (const juce::String& containing)
{
    // The documented ways only find an object whose name is known already.
    using OpenDirectory = NTSTATUS (NTAPI*) (HANDLE*, ACCESS_MASK, OBJECT_ATTRIBUTES*);
    using QueryDirectory = NTSTATUS (NTAPI*) (HANDLE, void*, ULONG, BOOLEAN, BOOLEAN, ULONG*, ULONG*);

    struct Entry { UNICODE_STRING name, type; };

    auto* ntdll = GetModuleHandleW (L"ntdll.dll");
    const auto open = (OpenDirectory) (void*) GetProcAddress (ntdll, "NtOpenDirectoryObject");
    const auto query = (QueryDirectory) (void*) GetProcAddress (ntdll, "NtQueryDirectoryObject");
    DWORD session = 0;
    ProcessIdToSessionId (GetCurrentProcessId(), &session);

    const auto path = "\\Sessions\\" + juce::String ((int) session) + "\\BaseNamedObjects";
    const auto* wide = path.toWideCharPointer();
    UNICODE_STRING name;
    name.Buffer = const_cast<wchar_t*> (wide);
    name.Length = (USHORT) (wcslen (wide) * sizeof (wchar_t));
    name.MaximumLength = name.Length;

    OBJECT_ATTRIBUTES attributes;
    InitializeObjectAttributes (&attributes, &name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);

    HANDLE directory = nullptr;
    constexpr ACCESS_MASK directoryQuery = 1;

    if (open == nullptr || query == nullptr || open (&directory, directoryQuery, &attributes) < 0)
        return { "(the list of kernel objects can't be read)" };

    juce::StringArray result;
    std::vector<char> buffer (64 * 1024);
    ULONG context = 0, length = 0;

    for (auto restart = TRUE; query (directory, buffer.data(), (ULONG) buffer.size(), FALSE, (BOOLEAN) restart, &context, &length) >= 0; restart = FALSE)
        for (auto* e = reinterpret_cast<const Entry*> (buffer.data()); e->name.Buffer != nullptr; ++e)
            if (const juce::String s (e->name.Buffer, e->name.Length / sizeof (wchar_t)); s.contains (containing))
                result.add (s);

    CloseHandle (directory);
    return result;
}

bool isModuleLoaded (const juce::File& dll)
{
    return GetModuleHandleW (dll.getFullPathName().toWideCharPointer()) != nullptr;
}

void setProcessEnvironment (const juce::String& name, const juce::String& value)
{
    SetEnvironmentVariableW (name.toWideCharPointer(), value.isNotEmpty() ? value.toWideCharPointer() : nullptr);
}

CpuClock CpuClock::now()
{
    ULONG64 used = 0;
    QueryProcessCycleTime (GetCurrentProcess(), &used);
    return { used, __rdtsc() };
}

juce::int64 getPrivateBytes()
{
    PROCESS_MEMORY_COUNTERS_EX counters {};
    counters.cb = sizeof (counters);
    K32GetProcessMemoryInfo (GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*> (&counters), sizeof (counters));
    return (juce::int64) counters.PrivateUsage;
}

#else

juce::StringArray findKernelObjects (const juce::String&)                       { return {}; }
bool isModuleLoaded (const juce::File&)                                         { return false; }
void setProcessEnvironment (const juce::String&, const juce::String&)           {}
CpuClock CpuClock::now()                                                        { return {}; }
juce::int64 getPrivateBytes()                                                   { return 0; }

#endif

} // namespace tr::test
