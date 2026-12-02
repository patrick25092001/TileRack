// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;
using tr::test::hasMessage;
using tr::test::countErrors;
using tr::test::countWarnings;

//======================================================================================================================
TEST_CASE ("cfg/rules/v1 syntax: bare regex is a class regex")
{
    const auto c = Config::parse ("windowrule = float, ^(Spire)$\n"
                                  "windowrule = pseudo,kiloHearts\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.windowRules.size() == 2);
    CHECK_EQ (c.windowRules[0].effect, juce::String ("float"));
    CHECK_EQ (c.windowRules[0].classRegex, juce::String ("^(Spire)$"));
    CHECK (c.windowRules[0].titleRegex.isEmpty());
    CHECK_EQ (c.windowRules[1].effect, juce::String ("pseudo"));
    CHECK_EQ (c.windowRules[1].classRegex, juce::String ("kiloHearts"));
}

TEST_CASE ("cfg/rules/v2 syntax with class, title and aliases")
{
    const auto c = Config::parse ("windowrulev2 = float, class:^(FabFilter)$, title:^(Pro-Q 4)$\n"
                                  "windowrulev2 = center, initialClass:Xfer, initialTitle:Serum\n"
                                  "windowrule = nofocus, title:.*Meter.*\n"
                                  "windowrule = Tile, CLASS:iZotope\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.windowRules.size() == 4);
    CHECK_EQ (c.windowRules[0].classRegex, juce::String ("^(FabFilter)$"));
    CHECK_EQ (c.windowRules[0].titleRegex, juce::String ("^(Pro-Q 4)$"));
    CHECK_EQ (c.windowRules[1].effect, juce::String ("center"));
    CHECK_EQ (c.windowRules[1].classRegex, juce::String ("Xfer"));
    CHECK_EQ (c.windowRules[1].titleRegex, juce::String ("Serum"));
    CHECK (c.windowRules[2].classRegex.isEmpty());
    CHECK_EQ (c.windowRules[2].titleRegex, juce::String (".*Meter.*"));
    CHECK_EQ (c.windowRules[3].effect, juce::String ("tile"));
    CHECK_EQ (c.windowRules[3].classRegex, juce::String ("iZotope"));
}

TEST_CASE ("cfg/rules/workspace and size arguments")
{
    const auto c = Config::parse ("windowrule = workspace 2 silent, class:^(iZotope)$\n"
                                  "windowrule = workspace 3, title:Ozone\n"
                                  "windowrule = workspace special, title:Tuner\n"
                                  "windowrule = workspace special:scratch silent, title:Spectrum\n"
                                  "windowrule = size 900 600, title:^(Serum 2)$\n"
                                  "windowrule = fullscreen, title:A\n"
                                  "windowrule = maximize, title:B\n"
                                  "windowrule = group, title:C\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.windowRules.size() == 8);
    CHECK_EQ (c.windowRules[0].effect, juce::String ("workspace"));
    CHECK_EQ (c.windowRules[0].args, juce::String ("2 silent"));
    CHECK_EQ (c.windowRules[1].args, juce::String ("3"));
    CHECK_EQ (c.windowRules[2].args, juce::String ("special"));
    CHECK_EQ (c.windowRules[3].args, juce::String ("special silent"));
    CHECK_EQ (c.windowRules[4].effect, juce::String ("size"));
    CHECK_EQ (c.windowRules[4].args, juce::String ("900 600"));

    const auto bad = Config::parse ("windowrule = workspace, title:A\n"
                                    "windowrule = workspace 0, title:A\n"
                                    "windowrule = workspace 2 loud, title:A\n"
                                    "windowrule = size 900, title:A\n"
                                    "windowrule = size 50% 50%, title:A\n");
    CHECK_EQ (countErrors (bad), 5);
    CHECK (bad.windowRules.empty());
}

TEST_CASE ("cfg/rules/invalid regex is an error")
{
    const auto c = Config::parse ("windowrule = float, class:^(FabFilter$\n"
                                  "windowrule = float, title:[unclosed\n"
                                  "windowrule = float, title:fine\n");

    CHECK_EQ (countErrors (c), 2);
    CHECK (hasMessage (c, 1, true, "regex"));
    CHECK (hasMessage (c, 2, true, "regex"));
    REQUIRE (c.windowRules.size() == 1);
    CHECK_EQ (c.windowRules[0].titleRegex, juce::String ("fine"));
}

TEST_CASE ("cfg/rules/regex may contain commas")
{
    const auto c = Config::parse ("windowrule = float, title:^(Pro-Q 4|Pro-C 3, Pro-L 2)$, class:a{1,3}\n"
                                  "windowrule = float, ^(x,y)$\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.windowRules.size() == 2);
    CHECK_EQ (c.windowRules[0].titleRegex, juce::String ("^(Pro-Q 4|Pro-C 3, Pro-L 2)$"));
    CHECK_EQ (c.windowRules[0].classRegex, juce::String ("a{1,3}"));
    CHECK_EQ (c.windowRules[1].classRegex, juce::String ("^(x,y)$"));
}

TEST_CASE ("cfg/rules/unsupported effects and matchers warn, missing matcher errors")
{
    const auto c = Config::parse ("windowrule = noblur, class:x\n"            // 1 warning
                                  "windowrule = opacity 0.9, class:x\n"       // 2 silent
                                  "windowrule = float, floating:1\n"          // 3 warning
                                  "windowrule = float\n"                      // 4 error
                                  "windowrule = , class:x\n");                // 5 error

    CHECK_EQ (countWarnings (c), 2);
    CHECK_EQ (countErrors (c), 2);
    CHECK (hasMessage (c, 1, false, "noblur"));
    CHECK (hasMessage (c, 3, false, "floating"));
    CHECK (hasMessage (c, 4, true));
    CHECK (hasMessage (c, 5, true));
    CHECK (c.windowRules.empty());
}

TEST_CASE ("cfg/exec-once and exec")
{
    const auto c = Config::parse ("exec-once = load FabFilter Pro-Q 4\n"
                                  "exec = routing parallel\n"
                                  "exec-once =   loadfloat Serum 2  \n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.execOnce.size() == 3);
    CHECK_EQ (c.execOnce[0], juce::String ("load FabFilter Pro-Q 4"));
    CHECK_EQ (c.execOnce[1], juce::String ("routing parallel"));
    CHECK_EQ (c.execOnce[2], juce::String ("loadfloat Serum 2"));

    CHECK (Config::parse ("exec-once =").hasErrors());
}

//======================================================================================================================
TEST_CASE ("cfg/animations/bezier lines")
{
    const auto c = Config::parse ("bezier = overshot, 0.05, 0.9, 0.1, 1.1\n"
                                  "bezier=tight,0,1,0,1\n"
                                  "bezier = default, 0.1, 0.2, 0.3, 0.4\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    const auto o = c.getBezier ("overshot");
    CHECK_NEAR (o.x0, 0.05, 1e-6);
    CHECK_NEAR (o.y0, 0.9, 1e-6);
    CHECK_NEAR (o.x1, 0.1, 1e-6);
    CHECK_NEAR (o.y1, 1.1, 1e-6);
    CHECK_NEAR (c.getBezier ("tight").y0, 1.0, 1e-6);
    CHECK_NEAR (c.getBezier ("default").x0, 0.1, 1e-6);   // may be redefined
    CHECK_NEAR (c.getBezier ("linear").y1, 1.0, 1e-6);
    CHECK_NEAR (c.getBezier ("doesNotExist").x0, 0.1, 1e-6);   // unknown -> default

    const auto bad = Config::parse ("bezier = a, 1, 2, 3\n"
                                    "bezier = b, 1, x, 3, 4\n"
                                    "bezier = , 1, 2, 3, 4\n"
                                    "bezier = c, 1, 2, 3, 4, 5\n");
    CHECK_EQ (countErrors (bad), 4);
    CHECK_EQ (bad.beziers.size(), (size_t) 2);
    CHECK_NEAR (Config().getBezier ("nope").y0, 0.75, 1e-6);
}

TEST_CASE ("cfg/animations/animation lines")
{
    const auto c = Config::parse ("bezier = quick, 0.15, 0, 0.1, 1\n"
                                  "animation = windowsIn, 1, 4.1, quick, popin 87%\n"
                                  "animation = fade, 0\n"
                                  "animation = border, off, 3, quick\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.animations.count ("windowsIn") == 1);
    const auto& in = c.animations.at ("windowsIn");
    CHECK (in.enabled);
    CHECK_NEAR (in.speed, 4.1, 1e-6);
    CHECK_EQ (in.bezier, juce::String ("quick"));
    CHECK_EQ (in.style, juce::String ("popin 87%"));
    CHECK_NEAR (in.durationMs(), 410.0, 1e-3);

    CHECK (! c.getAnimation ("fade").enabled);
    CHECK (! c.getAnimation ("border").enabled);
    CHECK_EQ ((int) c.animations.size(), 3);   // only what the file set
}

TEST_CASE ("cfg/animations/inheritance")
{
    const auto c = Config::parse ("bezier = a, 0.1, 0.2, 0.3, 0.4\n"
                                  "bezier = b, 0.1, 0.2, 0.3, 0.4\n"
                                  "animation = global, 1, 6, a\n"
                                  "animation = windows, 1, 3, b, slide\n"
                                  "animation = fade, 1, 2, a\n"
                                  "animation = workspaces, 1, 7, b, slidevert\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));

    // windowsIn/windowsOut/windowsMove -> windows
    for (auto* name : { "windowsIn", "windowsOut", "windowsMove" })
    {
        const auto a = c.getAnimation (name);
        CHECK_MSG (a.enabled && std::abs (a.speed - 3.0f) < 1e-6f && a.bezier == "b" && a.style == "slide", name);
    }

    // fadeIn/fadeOut -> fade
    CHECK_NEAR (c.getAnimation ("fadeIn").speed, 2.0, 1e-6);
    CHECK_NEAR (c.getAnimation ("fadeOut").speed, 2.0, 1e-6);
    CHECK_NEAR (c.getAnimation ("fadeLayersIn").speed, 2.0, 1e-6);

    // border/borderangle -> global
    CHECK_NEAR (c.getAnimation ("border").speed, 6.0, 1e-6);
    CHECK_EQ (c.getAnimation ("borderangle").bezier, juce::String ("a"));

    // workspaces -> global; specialWorkspace -> workspaces (as in Hyprland)
    CHECK_NEAR (c.getAnimation ("workspacesIn").speed, 7.0, 1e-6);
    CHECK_EQ (c.getAnimation ("specialWorkspace").style, juce::String ("slidevert"));

    // layers and unknown names -> global
    CHECK_NEAR (c.getAnimation ("layersIn").speed, 6.0, 1e-6);
    CHECK_NEAR (c.getAnimation ("somethingElse").speed, 6.0, 1e-6);
}

TEST_CASE ("cfg/animations/disabled parents disable children")
{
    const auto c = Config::parse ("animation = windows, 0\n"
                                  "animation = windowsIn, 1, 2, default\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.getAnimation ("windows").enabled);
    CHECK (! c.getAnimation ("windowsMove").enabled);
    CHECK (! c.getAnimation ("windowsOut").enabled);
    CHECK (c.getAnimation ("windowsIn").enabled);
    CHECK_NEAR (c.getAnimation ("windowsMove").speed, 8.0, 1e-6);   // fields still come from global
    CHECK (c.getAnimation ("fade").enabled);

    const auto off = Config::parse ("animation = global, 0");
    CHECK (! off.getAnimation ("workspaces").enabled);
    CHECK (! off.getAnimation ("border").enabled);
}

TEST_CASE ("cfg/animations/unknown names warn, unknown curves error")
{
    const auto c = Config::parse ("animation = wobble, 1, 3, default\n"
                                  "animation = windows, 1, 3, bouncy\n"
                                  "animation = fade, 1, 3, later\n"
                                  "bezier = later, 0, 0, 1, 1\n"
                                  "animation = border, 1, -2, default\n"
                                  "animation = border, maybe, 2, default\n"
                                  "animation = border, 1, 2\n");

    CHECK_EQ (countWarnings (c), 1);
    CHECK (hasMessage (c, 1, false, "wobble"));
    CHECK (hasMessage (c, 2, true, "bouncy"));
    CHECK (hasMessage (c, 5, true));
    CHECK (hasMessage (c, 6, true));
    CHECK (hasMessage (c, 7, true));
    CHECK_EQ (countErrors (c), 4);

    CHECK_EQ (c.animations.count ("windows"), (size_t) 0);    // the bad line is dropped
    CHECK_EQ (c.getAnimation ("windows").bezier, juce::String ("default"));
    CHECK_EQ (c.getAnimation ("fade").bezier, juce::String ("later"));   // defined after use: fine
    CHECK_EQ (c.animations.count ("border"), (size_t) 0);
}
