// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;
using tr::test::hasMessage;
using tr::test::countErrors;
using tr::test::countWarnings;

TEST_CASE ("cfg/syntax/comments and literal ##")
{
    const auto c = Config::parse ("# a comment\n"
                                  "general:gaps_in = 7   # trailing comment\n"
                                  "   # indented comment\n"
                                  "########################\n"
                                  "### LOOK AND FEEL ###\n"
                                  "$hash = a##b # real comment\n"
                                  "general:gaps_out = 3#no space before the comment\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsIn, 7);
    CHECK_EQ (c.gapsOut, 3);
    CHECK_EQ (c.variables.at ("$hash"), juce::String ("a#b"));
}

TEST_CASE ("cfg/syntax/nested sections")
{
    const auto c = Config::parse ("decoration {\n"
                                  "    rounding = 4\n"
                                  "    shadow {\n"
                                  "        enabled = false\n"
                                  "        range = 33\n"
                                  "        render_power = 2\n"
                                  "        color = rgba(10203040)\n"
                                  "    }\n"
                                  "    dim_inactive = true\n"
                                  "}\n"
                                  "group {\n"
                                  "  groupbar {\n"
                                  "    height = 30\n"
                                  "  }\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_NEAR (c.rounding, 4.0, 1e-6);
    CHECK (! c.shadowEnabled);
    CHECK_EQ (c.shadowRange, 33);
    CHECK_EQ (c.shadowRenderPower, 2);
    CHECK (c.shadowColour == juce::Colour ((juce::uint8) 0x10, (juce::uint8) 0x20, (juce::uint8) 0x30, (juce::uint8) 0x40));
    CHECK_NEAR (c.inactiveDim, 0.5, 1e-6);   // Hyprland's default dim_strength
    CHECK_EQ (c.groupbarHeight, 30);
}

TEST_CASE ("cfg/syntax/inline a:b:c keys and mixed forms")
{
    const auto c = Config::parse ("decoration:shadow:range = 44\n"
                                  "general:col.active_border = rgb(ff0000)\n"
                                  "decoration {\n"
                                  "    shadow:render_power = 4\n"
                                  "}\n"
                                  "group:groupbar:enabled = false\n"
                                  "dwindle:pseudotile = no\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.shadowRange, 44);
    CHECK_EQ (c.shadowRenderPower, 4);
    CHECK (c.activeBorder.first() == juce::Colour (0xffff0000));
    CHECK (! c.groupbarEnabled);
    CHECK (! c.pseudotile);
}

TEST_CASE ("cfg/syntax/group:auto_group, input:mouse_binds_over_plugins and binds:scroll_event_delay are read")
{
    const auto c = Config::parse ("group {\n"
                                  "    auto_group = false\n"
                                  "}\n"
                                  "input:mouse_binds_over_plugins = true\n"
                                  "binds {\n"
                                  "    scroll_event_delay = 120\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.autoGroup);
    CHECK (! c.toWmSettings().autoGroup);
    CHECK (c.mouseBindsOverPlugins);
    CHECK_EQ (c.scrollEventDelayMs, 120);

    const auto d = Config::parse ({});
    CHECK (d.autoGroup);
    CHECK (d.toWmSettings().autoGroup);
    CHECK (! d.mouseBindsOverPlugins);
    CHECK_EQ (d.scrollEventDelayMs, 300);
}

TEST_CASE ("cfg/syntax/one-line sections")
{
    const auto c = Config::parse ("decoration { shadow { enabled = false } }\n"
                                  "general { gaps_in = 9 }\n"
                                  "general:gaps_out = 11\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.shadowEnabled);
    CHECK_EQ (c.gapsIn, 9);
    CHECK_EQ (c.gapsOut, 11);
}

TEST_CASE ("cfg/syntax/legacy shadow keys")
{
    const auto c = Config::parse ("decoration {\n"
                                  "    drop_shadow = no\n"
                                  "    shadow_range = 7\n"
                                  "    shadow_render_power = 1\n"
                                  "    col.shadow = 0x66000000\n"
                                  "    shadow_offset = 0 5\n"
                                  "    col.shadow_inactive = 0x22000000\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.shadowEnabled);
    CHECK_EQ (c.shadowRange, 7);
    CHECK_EQ (c.shadowRenderPower, 1);
    CHECK (c.shadowColour == juce::Colour (0x66000000));
}

TEST_CASE ("cfg/syntax/ignored Hyprland sections stay silent")
{
    const auto c = Config::parse ("monitor = ,preferred,auto,1\n"
                                  "monitor = DP-1, 2560x1440@144, 0x0, 1\n"
                                  "env = XCURSOR_SIZE,24\n"
                                  "input {\n"
                                  "    kb_layout = us\n"
                                  "    kb_options = caps:escape\n"
                                  "    sensitivity = 0\n"
                                  "    touchpad {\n"
                                  "        natural_scroll = false\n"
                                  "    }\n"
                                  "}\n"
                                  "decoration {\n"
                                  "    active_opacity = 1.0\n"
                                  "    inactive_opacity = 0.9\n"
                                  "    blur {\n"
                                  "        enabled = true\n"
                                  "        size = 3\n"
                                  "    }\n"
                                  "}\n"
                                  "decoration:blur:passes = 2\n"
                                  "plugin {\n"
                                  "    hyprbars {\n"
                                  "        bar_height = 20\n"
                                  "        hyprbars-button = rgb(ff4040), 10, x, hyprctl dispatch killactive\n"
                                  "    }\n"
                                  "}\n"
                                  "xwayland { force_zero_scaling = true }\n"
                                  "cursor { no_hardware_cursors = true }\n"
                                  "gestures { workspace_swipe = false }\n"
                                  "ecosystem { no_update_news = true }\n"
                                  "debug { disable_logs = false }\n"
                                  "misc:force_default_wallpaper = -1\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
}

TEST_CASE ("cfg/syntax/unknown key is a warning, defaults kept")
{
    const auto c = Config::parse ("general:gaps_in = 3\n"
                                  "general:wobbly_windows = true\n"
                                  "frobnicate = 1\n");

    CHECK_EQ (countErrors (c), 0);
    CHECK_EQ (countWarnings (c), 2);
    CHECK (! c.hasErrors());
    CHECK (hasMessage (c, 2, false, "general:wobbly_windows"));
    CHECK (hasMessage (c, 3, false, "frobnicate"));
    CHECK_EQ (c.gapsIn, 3);
}

TEST_CASE ("cfg/syntax/malformed values are errors and keep defaults")
{
    const auto c = Config::parse ("general {\n"
                                  "    gaps_in = lots\n"
                                  "    gaps_out = 12\n"
                                  "    border_size = -3\n"
                                  "    layout = spiral\n"
                                  "    col.active_border = rgba(nothex)\n"
                                  "    resize_on_border = maybe\n"
                                  "}\n"
                                  "decoration:dim_strength = 1.5\n");

    CHECK (c.hasErrors());
    CHECK_EQ (countErrors (c), 6);
    CHECK (hasMessage (c, 2, true, "gaps_in"));
    CHECK (hasMessage (c, 4, true, "border_size"));
    CHECK (hasMessage (c, 5, true, "spiral"));
    CHECK (hasMessage (c, 6, true, "col.active_border"));
    CHECK (hasMessage (c, 7, true, "resize_on_border"));
    CHECK (hasMessage (c, 9, true, "dim_strength"));

    CHECK_EQ (c.gapsIn, 5);
    CHECK_EQ (c.gapsOut, 12);
    CHECK_EQ (c.borderSize, 2);
    CHECK_EQ (c.layout, juce::String ("dwindle"));
    CHECK (c.activeBorder == Config().activeBorder);
    CHECK (c.resizeOnBorder);
}

TEST_CASE ("cfg/syntax/variables")
{
    const auto c = Config::parse ("$gap = 9\n"
                                  "$a = 1\n"
                                  "$ab = 2\n"
                                  "$accent = rgba(33ccffee)\n"
                                  "$both = $accent rgba(00ff99ee) 90deg\n"
                                  "general:gaps_in = $gap\n"
                                  "general:gaps_out = $ab\n"
                                  "general:border_size = $a\n"
                                  "general:col.active_border = $both\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsIn, 9);
    CHECK_EQ (c.gapsOut, 2);   // longest name first: $ab, not $a + "b"
    CHECK_EQ (c.borderSize, 1);
    REQUIRE (c.activeBorder.colours.size() == 2);
    CHECK (c.activeBorder.colours[0] == juce::Colour (0xee33ccff));
    CHECK_NEAR (c.activeBorder.angleDegrees, 90.0, 1e-6);
    CHECK_EQ (c.variables.at ("$both"), juce::String ("rgba(33ccffee) rgba(00ff99ee) 90deg"));
}

TEST_CASE ("cfg/syntax/undefined variable is an error")
{
    const auto c = Config::parse ("general:gaps_in = 3\n"
                                  "general:gaps_in = $nope\n"
                                  "bind = $mainMod, Q, killactive\n");

    CHECK_EQ (countErrors (c), 2);
    CHECK (hasMessage (c, 2, true, "$nope"));
    CHECK (hasMessage (c, 3, true, "$mainMod"));
    CHECK_EQ (c.gapsIn, 3);
    CHECK (c.binds.empty());
}

TEST_CASE ("cfg/syntax/dollar that is not a variable stays literal")
{
    const auto c = Config::parse ("windowrule = float, title:^(Spire)$\n"
                                  "exec-once = notify costs 5 $ \n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.windowRules.size() == 1);
    CHECK_EQ (c.windowRules[0].titleRegex, juce::String ("^(Spire)$"));
    CHECK_EQ (c.execOnce[0], juce::String ("notify costs 5 $"));
}

TEST_CASE ("cfg/syntax/unbalanced braces")
{
    const auto extra = Config::parse ("general {\n"
                                      "    gaps_in = 1\n"
                                      "}\n"
                                      "}\n"
                                      "general:gaps_out = 2\n");

    CHECK_EQ (countErrors (extra), 1);
    CHECK (hasMessage (extra, 4, true, "}"));
    CHECK_EQ (extra.gapsIn, 1);
    CHECK_EQ (extra.gapsOut, 2);

    const auto unclosed = Config::parse ("general:gaps_in = 1\n"
                                         "decoration {\n"
                                         "    rounding = 3\n");

    CHECK_EQ (countErrors (unclosed), 1);
    CHECK (hasMessage (unclosed, 2, true, "decoration"));
    CHECK_NEAR (unclosed.rounding, 3.0, 1e-6);
}

TEST_CASE ("cfg/syntax/lines without '=' are errors")
{
    const auto c = Config::parse ("general:gaps_in = 4\n"
                                  "this is not a setting\n"
                                  "= 5\n");

    CHECK_EQ (countErrors (c), 2);
    CHECK (hasMessage (c, 2, true));
    CHECK (hasMessage (c, 3, true));
    CHECK_EQ (c.gapsIn, 4);
}

TEST_CASE ("cfg/syntax/whitespace, tabs and CRLF")
{
    const auto c = Config::parse ("\tgeneral{\r\n"
                                  "gaps_in=3\r\n"
                                  "  \t gaps_out   =    17   \r\n"
                                  "}\r\n"
                                  "bind=ALT,Q,killactive\r\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsIn, 3);
    CHECK_EQ (c.gapsOut, 17);
    REQUIRE (c.binds.size() == 1);
    CHECK_EQ (c.binds[0].dispatcher, juce::String ("killactive"));
    CHECK_EQ (c.binds[0].line, 5);
}

TEST_CASE ("cfg/syntax/errors carry line numbers in order")
{
    const auto c = Config::parse ("\n"
                                  "general:gaps_in = x\n"
                                  "\n"
                                  "# comment\n"
                                  "bind = ALT, NOPE, killactive\n"
                                  "general:unknown = 1\n"
                                  "animation = windows, 1, 3, nocurve\n");

    REQUIRE (c.messages.size() == 4);
    CHECK_EQ (c.messages[0].line, 2);
    CHECK_EQ (c.messages[1].line, 5);
    CHECK_EQ (c.messages[2].line, 6);
    CHECK (! c.messages[2].isError);
    CHECK_EQ (c.messages[3].line, 7);
    CHECK (c.messages[3].text.contains ("nocurve"));
}

TEST_CASE ("cfg/syntax/parseBool")
{
    for (auto* t : { "true", "TRUE", "yes", "on", "1", " On " })
        CHECK_MSG (parseBool (t) == std::optional<bool> (true), t);

    for (auto* f : { "false", "no", "off", "0", "False" })
        CHECK_MSG (parseBool (f) == std::optional<bool> (false), f);

    for (auto* bad : { "", "2", "yep", "truee", "-1" })
        CHECK_MSG (! parseBool (bad).has_value(), bad);
}
