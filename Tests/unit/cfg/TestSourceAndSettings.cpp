// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;
using tr::test::hasMessage;
using tr::test::countErrors;
using tr::test::ScopedDataDirectory;

//======================================================================================================================
TEST_CASE ("cfg/source/relative include with variables and binds")
{
    ScopedDataDirectory data;
    data.file ("colors.conf").replaceWithText ("$accent = rgba(ff0000ff)\n"
                                               "general:gaps_in = 12\n");
    data.dir.getChildFile ("sub").createDirectory();
    data.dir.getChildFile ("sub").getChildFile ("binds.conf").replaceWithText ("bind = ALT, Q, killactive\n");

    const auto c = Config::parse ("source = colors.conf\n"
                                  "source = sub/binds.conf\n"
                                  "general:col.active_border = $accent\n"
                                  "bind = ALT, W, togglefloating\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsIn, 12);
    CHECK (c.activeBorder.first() == juce::Colour (0xffff0000));
    REQUIRE (c.binds.size() == 2);
    CHECK_EQ (c.binds[0].dispatcher, juce::String ("killactive"));
    CHECK_EQ (c.binds[0].line, 2);   // the line of the source statement in the main file
    CHECK_EQ (c.sourcedFiles.size(), 2);
    CHECK (c.sourcedFiles.contains (data.file ("colors.conf").getFullPathName()));
}

TEST_CASE ("cfg/source/home directory with ~")
{
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory);

    if (! temp.isAChildOf (home))
        SKIP_TEST ("temp directory is not inside the home directory");

    ScopedDataDirectory data;   // lives in the temp dir, i.e. below home
    data.file ("home.conf").replaceWithText ("general:gaps_out = 31\n");

    const auto relative = data.file ("home.conf").getRelativePathFrom (home).replaceCharacter ('\\', '/');
    const auto c = Config::parse ("source = ~/" + relative + "\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsOut, 31);
}

TEST_CASE ("cfg/source/errors inside included files point at the source line")
{
    ScopedDataDirectory data;
    data.file ("bad.conf").replaceWithText ("general:gaps_in = 3\n"
                                            "\n"
                                            "general:gaps_out = wide\n");

    const auto c = Config::parse ("general:border_size = 4\n"
                                  "source = bad.conf\n"
                                  "general:rounding = 1\n");

    CHECK_EQ (countErrors (c), 1);
    REQUIRE (! c.messages.empty());
    CHECK_EQ (c.messages[0].line, 2);
    CHECK (c.messages[0].text.contains ("bad.conf"));
    CHECK (c.messages[0].text.contains ("line 3"));
    CHECK_EQ (c.gapsIn, 3);
    CHECK_EQ (c.gapsOut, 20);
    CHECK_EQ (c.borderSize, 4);
    CHECK_EQ (c.messages[0].line, 2);
}

TEST_CASE ("cfg/source/cycles, missing files and depth limit")
{
    ScopedDataDirectory data;
    data.file ("a.conf").replaceWithText ("general:gaps_in = 1\nsource = b.conf\n");
    data.file ("b.conf").replaceWithText ("general:gaps_out = 2\nsource = a.conf\n");

    const auto cycle = Config::parse ("source = a.conf\n");
    CHECK_EQ (countErrors (cycle), 1);
    CHECK (hasMessage (cycle, 1, true, "cycle"));
    CHECK_EQ (cycle.gapsIn, 1);
    CHECK_EQ (cycle.gapsOut, 2);

    const auto self = Config::parse ("source = tilerack.conf\n");   // the main config file itself
    CHECK (hasMessage (self, 1, true, "cycle"));

    const auto missing = Config::parse ("general:gaps_in = 7\nsource = nope.conf\n");
    CHECK (hasMessage (missing, 2, true, "not found"));
    CHECK_EQ (missing.gapsIn, 7);

    for (int i = 1; i <= 5; ++i)
        data.file ("d" + juce::String (i) + ".conf").replaceWithText ("general:gaps_in = " + juce::String (i)
                                                                     + "\nsource = d" + juce::String (i + 1) + ".conf\n");
    data.file ("d6.conf").replaceWithText ("general:gaps_in = 6\n");

    const auto deep = Config::parse ("source = d1.conf\n");
    CHECK_EQ (countErrors (deep), 1);
    CHECK (hasMessage (deep, 1, true, "deep"));
    CHECK_EQ (deep.gapsIn, 4);   // max depth 4: d1..d4 are read
}

TEST_CASE ("cfg/source/glob includes")
{
    ScopedDataDirectory data;
    data.dir.getChildFile ("conf.d").createDirectory();
    data.dir.getChildFile ("conf.d").getChildFile ("10-gaps.conf").replaceWithText ("general:gaps_in = 1\n");
    data.dir.getChildFile ("conf.d").getChildFile ("20-gaps.conf").replaceWithText ("general:gaps_in = 2\n");

    const auto c = Config::parse ("source = conf.d/*.conf\n");
    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsIn, 2);   // alphabetical order
}

//======================================================================================================================
TEST_CASE ("cfg/settings/toWmSettings mapping")
{
    const auto c = Config::parse ("general {\n"
                                  "    gaps_in = 7\n"
                                  "    gaps_out = 13\n"
                                  "    border_size = 3\n"
                                  "    layout = master\n"
                                  "    no_gaps_when_only = true\n"
                                  "}\n"
                                  "dwindle {\n"
                                  "    pseudotile = false\n"
                                  "    preserve_split = true\n"
                                  "    force_split = 1\n"
                                  "    default_split_ratio = 1.4\n"
                                  "    split_width_multiplier = 1.2\n"
                                  "    smart_split = true\n"
                                  "}\n"
                                  "master {\n"
                                  "    mfact = 0.7\n"
                                  "    new_status = master\n"
                                  "    new_on_top = true\n"
                                  "    orientation = right\n"
                                  "}\n"
                                  "rack:workspaces = 6\n"
                                  "windowrule = float, title:^(Spire)$\n"
                                  "windowrule = workspace 2 silent, class:^(iZotope)$\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    const auto s = c.toWmSettings();

    CHECK_EQ (s.gapsIn, 7);
    CHECK_EQ (s.gapsOut, 13);
    CHECK_EQ (s.borderSize, 3);
    CHECK (s.layout == wm::LayoutKind::master);
    CHECK_EQ (s.workspaceCount, 6);
    CHECK (s.noGapsWhenOnly);
    CHECK (! s.pseudotile);
    CHECK (s.preserveSplit);
    CHECK_EQ (s.forceSplit, 1);
    CHECK_NEAR (s.defaultSplitRatio, 1.4, 1e-6);
    CHECK_NEAR (s.splitWidthMultiplier, 1.2, 1e-6);
    CHECK (s.smartSplit);
    CHECK_NEAR (s.mfact, 0.7, 1e-6);
    CHECK_EQ (s.newStatus, juce::String ("master"));
    CHECK (s.newOnTop);
    CHECK_EQ (s.orientation, juce::String ("right"));

    REQUIRE (s.rules.size() == 2);
    CHECK_EQ (s.rules[0].effect, juce::String ("float"));
    CHECK_EQ (s.rules[0].titleRegex, juce::String ("^(Spire)$"));
    CHECK_EQ (s.rules[1].effect, juce::String ("workspace"));
    CHECK_EQ (s.rules[1].args, juce::String ("2 silent"));
    CHECK_EQ (s.rules[1].classRegex, juce::String ("^(iZotope)$"));
}

TEST_CASE ("cfg/settings/toWmSettings from defaults and clamps")
{
    const auto s = Config::defaults().toWmSettings();
    CHECK_EQ (s.gapsIn, 5);
    CHECK_EQ (s.gapsOut, 20);
    CHECK (s.layout == wm::LayoutKind::dwindle);
    CHECK_EQ (s.workspaceCount, 9);
    CHECK (s.preserveSplit);
    CHECK_EQ (s.newStatus, juce::String ("master"));
    CHECK (s.rules.empty());

    // Hyprland allows mfact 0/1; the WM range is 0.05..0.95
    CHECK_NEAR (Config::parse ("master:mfact = 1").toWmSettings().mfact, 0.95, 1e-6);
    CHECK_NEAR (Config::parse ("master:mfact = 0").toWmSettings().mfact, 0.05, 1e-6);
}
