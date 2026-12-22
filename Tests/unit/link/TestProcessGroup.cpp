// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Which processes form one group (Source/link/ProcessGroup.h), over made-up process lists.

#include "framework/TestFramework.h"
#include "link/ProcessGroup.h"

using namespace tr::link;

namespace
{
    constexpr std::uint32_t explorer = 10, daw = 20, helper = 30, grandChild = 40;

    std::vector<ProcessInfo> list (const juce::String& dawPath, const juce::String& helperPath)
    {
        return { { explorer, 4, 100, 1, "C:\\Windows\\explorer.exe" },
                 { daw, explorer, 200, 1, dawPath },
                 { helper, daw, 300, 1, helperPath } };
    }
}

TEST_CASE ("link/group/plain DAW is its own host")
{
    const auto processes = list ("C:\\Program Files\\Ableton\\Live 12\\Program\\Live.exe", "C:\\Windows\\System32\\cmd.exe");
    CHECK_EQ (findHostProcess (daw, processes), daw);
    CHECK_EQ (findHostProcess (helper, processes), helper);           // not from the DAW's folder
    CHECK_EQ (findHostProcess (999, processes), 999u);                // unknown
    CHECK_EQ (findHostProcess (daw, {}), daw);
}

TEST_CASE ("link/group/helper processes join their DAW")
{
    // helper below the DAW's folder, also with other case and slashes
    CHECK_EQ (findHostProcess (helper, list ("C:\\Program Files\\REAPER (x64)\\reaper.exe",
                                             "c:/program files/reaper (x64)/Plugins/reaper_host64.exe")), daw);
    // same folder
    CHECK_EQ (findHostProcess (helper, list ("C:\\Program Files\\Bitwig Studio\\Bitwig Studio.exe",
                                             "C:\\Program Files\\Bitwig Studio\\BitwigPluginHost.exe")), daw);
    // the DAW below the helper's folder
    CHECK_EQ (findHostProcess (helper, list ("D:\\Audio\\Host\\bin\\x64\\host.exe", "D:\\Audio\\Host\\sandbox.exe")), daw);

    auto processes = list ("C:\\Program Files\\DAW\\daw.exe", "C:\\Program Files\\DAW\\helper\\a.exe");
    processes.push_back ({ grandChild, helper, 400, 1, "C:\\Program Files\\DAW\\helper\\deep\\b.exe" });
    CHECK_EQ (findHostProcess (grandChild, processes), daw);
}

TEST_CASE ("link/group/shared top folders never match")
{
    CHECK_EQ (findHostProcess (helper, list ("C:\\Program Files\\daw.exe", "C:\\Program Files\\Tool\\tool.exe")), helper);
    CHECK_EQ (findHostProcess (helper, list ("C:\\daw.exe", "C:\\Audio\\Host\\x\\host.exe")), helper);
    CHECK_EQ (findHostProcess (helper, list ("C:\\Program Files\\DAW\\daw.exe", "C:\\Program Files\\DAW 2\\daw.exe")), helper);
    CHECK_EQ (findHostProcess (daw, list ("C:\\Windows\\System32\\daw.exe", {})), daw);      // explorer.exe is only two levels deep
}

TEST_CASE ("link/group/reused ids, sessions, cycles and unknown parents")
{
    const juce::String dawPath ("C:\\Program Files\\DAW\\daw.exe"), helperPath ("C:\\Program Files\\DAW\\helper.exe");

    auto younger = list (dawPath, helperPath);
    younger[1].startTime = 301;                                       // the id belongs to somebody else now
    CHECK_EQ (findHostProcess (helper, younger), helper);

    auto otherSession = list (dawPath, helperPath);
    otherSession[1].session = 2;
    CHECK_EQ (findHostProcess (helper, otherSession), helper);

    auto noAccess = list ({}, helperPath);
    CHECK_EQ (findHostProcess (helper, noAccess), helper);
    noAccess = list (dawPath, helperPath);
    noAccess[1].startTime = 0;
    CHECK_EQ (findHostProcess (helper, noAccess), helper);

    auto cycle = list (dawPath, helperPath);
    cycle[1].parentPid = helper;
    cycle[1].startTime = cycle[2].startTime;
    CHECK_EQ (findHostProcess (helper, cycle), helper);
    cycle[2].parentPid = helper;
    CHECK_EQ (findHostProcess (helper, cycle), helper);
}

TEST_CASE ("link/group/own key")
{
    const auto key = getGroupKey();
    CHECK (key.isNotEmpty());
    CHECK (key.containsOnly ("0123456789abcdef-"));
    CHECK_EQ (key, getGroupKey());
}
