// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "ProcessGroup.h"

#include <algorithm>
#include <map>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <tlhelp32.h>
#endif

namespace tr::link
{

namespace
{
    constexpr int kMaxGenerations = 32;

    const ProcessInfo* findProcess (const std::vector<ProcessInfo>& processes, std::uint32_t pid)
    {
        const auto it = std::find_if (processes.begin(), processes.end(), [pid] (const auto& p) { return p.pid == pid; });
        return it != processes.end() ? &*it : nullptr;
    }

    /** "c:\program files\reaper\" (lower case, one separator at the end) for the executable's folder. */
    juce::String folderOf (const juce::String& path)
    {
        auto p = path.replaceCharacter ('/', '\\').toLowerCase();

        if (p.startsWith ("\\\\?\\"))
            p = p.substring (4);

        return p.upToLastOccurrenceOf ("\\", true, false);
    }

    int levelsOf (const juce::String& folder)
    {
        return juce::StringArray::fromTokens (folder.trimCharactersAtStart ("\\").trimCharactersAtEnd ("\\"), "\\", {}).size();
    }

    bool belongTogether (const juce::String& pathA, const juce::String& pathB)
    {
        const auto a = folderOf (pathA), b = folderOf (pathB);
        return (levelsOf (a) >= 3 && b.startsWith (a)) || (levelsOf (b) >= 3 && a.startsWith (b));
    }
}

std::uint32_t findHostProcess (std::uint32_t pid, const std::vector<ProcessInfo>& processes)
{
    const auto* current = findProcess (processes, pid);

    for (int i = 0; current != nullptr && i < kMaxGenerations; ++i)
    {
        const auto* parent = findProcess (processes, current->parentPid);

        if (parent == nullptr || parent == current
            || parent->startTime == 0 || parent->startTime >= current->startTime
            || parent->session != current->session
            || parent->path.isEmpty() || current->path.isEmpty()
            || ! belongTogether (parent->path, current->path))
            break;

        current = parent;
    }

    return current != nullptr ? current->pid : pid;
}

#if JUCE_WINDOWS

namespace
{
    ProcessInfo describeProcess (std::uint32_t pid, std::uint32_t parentPid)
    {
        ProcessInfo info;
        info.pid = pid;
        info.parentPid = parentPid;

        DWORD session = 0;
        ProcessIdToSessionId (pid, &session);
        info.session = session;

        if (auto* handle = OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
        {
            FILETIME created {}, exited {}, kernel {}, user {};

            if (GetProcessTimes (handle, &created, &exited, &kernel, &user))
                info.startTime = ((std::uint64_t) created.dwHighDateTime << 32) | created.dwLowDateTime;

            std::vector<wchar_t> path (32768);
            auto length = (DWORD) path.size();

            if (QueryFullProcessImageNameW (handle, 0, path.data(), &length))
                info.path = juce::String (path.data(), (size_t) length);

            CloseHandle (handle);
        }

        return info;
    }
}

juce::String getGroupKey()
{
    const auto self = (std::uint32_t) GetCurrentProcessId();
    std::map<std::uint32_t, std::uint32_t> parents;

    if (auto* snapshot = CreateToolhelp32Snapshot (TH32CS_SNAPPROCESS, 0); snapshot != INVALID_HANDLE_VALUE)
    {
        PROCESSENTRY32W entry {};
        entry.dwSize = sizeof (entry);

        for (auto ok = Process32FirstW (snapshot, &entry); ok; ok = Process32NextW (snapshot, &entry))
            parents[entry.th32ProcessID] = entry.th32ParentProcessID;

        CloseHandle (snapshot);
    }

    // Only this process and its ancestors matter.
    std::vector<ProcessInfo> processes;

    for (auto pid = self; (int) processes.size() < kMaxGenerations && findProcess (processes, pid) == nullptr;)
    {
        const auto parent = parents.find (pid);
        processes.push_back (describeProcess (pid, parent != parents.end() ? parent->second : 0));

        if (parent == parents.end() || parent->second == 0)
            break;

        pid = parent->second;
    }

    // With the start time, because a helper process may outlive its DAW and the id may be given to a new one.
    const auto host = findHostProcess (self, processes);
    const auto* info = findProcess (processes, host);
    return juce::String (host) + "-" + juce::String::toHexString ((juce::int64) (info != nullptr ? info->startTime : 0));
}

#else

juce::String getGroupKey()      { return {}; }

#endif

} // namespace tr::link
