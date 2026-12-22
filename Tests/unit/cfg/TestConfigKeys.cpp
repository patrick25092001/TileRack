// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;
using tr::test::hasMessage;
using tr::test::countErrors;
using tr::test::countWarnings;

TEST_CASE ("cfg/keys/general")
{
    const auto c = Config::parse ("general {\n"
                                  "    gaps_in = 8\n"
                                  "    gaps_out = 5 10 5 10\n"
                                  "    border_size = 3\n"
                                  "    col.active_border = rgb(ff0000) rgb(00ff00) rgb(0000ff) 120deg\n"
                                  "    col.inactive_border = 0xff333333\n"
                                  "    layout = master\n"
                                  "    resize_on_border = false\n"
                                  "    extend_border_grab_area = 30\n"
                                  "    no_gaps_when_only = 1\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.gapsIn, 8);
    CHECK_EQ (c.gapsOut, 5);   // CSS-style list: first value
    CHECK_EQ (c.borderSize, 3);
    REQUIRE (c.activeBorder.colours.size() == 3);
    CHECK (c.activeBorder.colours[2] == juce::Colour (0xff0000ff));
    CHECK_NEAR (c.activeBorder.angleDegrees, 120.0, 1e-6);
    CHECK (c.inactiveBorder.first() == juce::Colour (0xff333333));
    CHECK_EQ (c.layout, juce::String ("master"));
    CHECK (! c.resizeOnBorder);
    CHECK_EQ (c.extendBorderGrabArea, 30);
    CHECK (c.noGapsWhenOnly);
}

TEST_CASE ("cfg/keys/no_gaps_when_only is accepted in general, dwindle and master")
{
    CHECK (Config::parse ("general:no_gaps_when_only = true").noGapsWhenOnly);
    CHECK (Config::parse ("dwindle:no_gaps_when_only = yes").noGapsWhenOnly);
    CHECK (Config::parse ("master:no_gaps_when_only = 2").noGapsWhenOnly);
    CHECK (! Config::parse ("dwindle:no_gaps_when_only = 0").noGapsWhenOnly);

    const auto bad = Config::parse ("master:no_gaps_when_only = sometimes");
    CHECK (bad.hasErrors());
    CHECK (! bad.noGapsWhenOnly);
}

TEST_CASE ("cfg/keys/decoration and dim")
{
    const auto c = Config::parse ("decoration {\n"
                                  "    rounding = 0\n"
                                  "    dim_inactive = true\n"
                                  "    dim_strength = 0.2\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_NEAR (c.rounding, 0.0, 1e-6);
    CHECK_NEAR (c.inactiveDim, 0.2, 1e-6);

    // order doesn't matter, and strength alone does nothing
    CHECK_NEAR (Config::parse ("decoration:dim_strength = 0.3\ndecoration:dim_inactive = on").inactiveDim, 0.3, 1e-6);
    CHECK_NEAR (Config::parse ("decoration:dim_strength = 0.3").inactiveDim, 0.0, 1e-6);
    CHECK (Config::parse ("decoration:shadow:render_power = 5").hasErrors());
}

TEST_CASE ("cfg/keys/dwindle")
{
    const auto c = Config::parse ("dwindle {\n"
                                  "    pseudotile = false\n"
                                  "    preserve_split = true\n"
                                  "    force_split = 2\n"
                                  "    default_split_ratio = 1.3\n"
                                  "    split_width_multiplier = 1.5\n"
                                  "    smart_split = true\n"
                                  "    smart_resizing = true\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.pseudotile);
    CHECK (c.preserveSplit);
    CHECK_EQ (c.forceSplit, 2);
    CHECK_NEAR (c.defaultSplitRatio, 1.3, 1e-6);
    CHECK_NEAR (c.splitWidthMultiplier, 1.5, 1e-6);
    CHECK (c.smartSplit);

    CHECK (Config::parse ("dwindle:force_split = 3").hasErrors());
    CHECK (Config::parse ("dwindle:default_split_ratio = 2.5").hasErrors());
}

TEST_CASE ("cfg/keys/master")
{
    const auto c = Config::parse ("master {\n"
                                  "    mfact = 0.6\n"
                                  "    new_status = inherit\n"
                                  "    new_on_top = true\n"
                                  "    orientation = center\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_NEAR (c.mfact, 0.6, 1e-6);
    CHECK_EQ (c.newStatus, juce::String ("inherit"));
    CHECK (c.newOnTop);
    CHECK_EQ (c.orientation, juce::String ("center"));

    CHECK_EQ (Config::parse ("master:new_is_master = true").newStatus, juce::String ("master"));
    CHECK_EQ (Config::parse ("master:new_is_master = false").newStatus, juce::String ("slave"));
    CHECK_EQ (Config::parse ("master:orientation = Right").orientation, juce::String ("right"));

    const auto bad = Config::parse ("master:orientation = diagonal\nmaster:new_status = boss");
    CHECK_EQ (countErrors (bad), 2);
    CHECK_EQ (bad.orientation, juce::String ("left"));
    CHECK_EQ (bad.newStatus, juce::String ("slave"));
}

TEST_CASE ("cfg/keys/input follow_mouse")
{
    CHECK_EQ (Config::parse ("input:follow_mouse = 0").followMouse, 0);
    CHECK_EQ (Config::parse ("input:follow_mouse = 1").followMouse, 1);
    CHECK_EQ (Config::parse ("input:follow_mouse = 2").followMouse, 1);
    CHECK_EQ (Config::parse ("input { follow_mouse = 3 }").followMouse, 1);

    const auto bad = Config::parse ("input:follow_mouse = 0\ninput:follow_mouse = 5");
    CHECK (hasMessage (bad, 2, true, "follow_mouse"));
    CHECK_EQ (bad.followMouse, 0);
}

TEST_CASE ("cfg/keys/misc")
{
    const auto c = Config::parse ("misc {\n"
                                  "    background_color = rgb(102030)\n"
                                  "    wallpaper = ~/Pictures/wall.png\n"
                                  "    disable_hyprland_logo = true\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (c.backgroundColour == juce::Colour (0xff102030));
    CHECK (c.wallpaper.startsWith (juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName()));
    CHECK (c.wallpaper.endsWith ("wall.png"));
    CHECK (! c.showSplash);

    CHECK (! Config::parse ("misc:disable_splash_rendering = yes").showSplash);
    CHECK (Config::parse ("misc:disable_splash_rendering = no").showSplash);
    CHECK (Config::parse ("misc:wallpaper = \"C:\\walls\\a b.jpg\"").wallpaper == "C:\\walls\\a b.jpg");
}

TEST_CASE ("cfg/keys/group")
{
    const auto c = Config::parse ("group {\n"
                                  "    groupbar {\n"
                                  "        enabled = false\n"
                                  "        height = 18\n"
                                  "        col.active = rgba(ff8800ff) rgba(ffcc00ff) 90deg\n"
                                  "        col.inactive = rgb(222222)\n"
                                  "        font_size = 10\n"
                                  "    }\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.groupbarEnabled);
    CHECK_EQ (c.groupbarHeight, 18);
    CHECK_EQ ((int) c.groupActive.colours.size(), 2);
    CHECK (c.groupActive.first() == juce::Colour (0xffff8800));
    CHECK (c.groupInactive.first() == juce::Colour (0xff222222));
}

TEST_CASE ("cfg/keys/rack")
{
    const auto c = Config::parse ("rack {\n"
                                  "    routing = workspaces\n"
                                  "    titlebars = no\n"
                                  "    titlebar_height = 30\n"
                                  "    fit = scale\n"
                                  "    auto_pseudo = false\n"
                                  "    insert_after_focused = false\n"
                                  "    auto_wire = false\n"
                                  "    link = false\n"
                                  "    link_latency = 2048\n"
                                  "    scan_paths = D:\\VST3; E:\\More Plugins , ~/vst\n"
                                  "    scan_timeout = 120\n"
                                  "    crash_guard = off\n"
                                  "    workspaces = 10\n"
                                  "    font = JetBrains Mono\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ (c.routing, juce::String ("workspaces"));
    CHECK (! c.titlebars);
    CHECK_EQ (c.titlebarHeight, 30);
    CHECK_EQ (c.fit, juce::String ("scale"));
    CHECK (! c.autoPseudo);
    CHECK (! c.insertAfterFocused);
    CHECK (! c.autoWire);
    CHECK (! c.linkEnabled);
    CHECK_EQ (c.linkLatency, 2048);
    REQUIRE (c.scanPaths.size() == 3);
    CHECK_EQ (c.scanPaths[0], juce::String ("D:\\VST3"));
    CHECK_EQ (c.scanPaths[1], juce::String ("E:\\More Plugins"));
    CHECK (c.scanPaths[2].endsWith ("vst") && ! c.scanPaths[2].startsWith ("~"));
    CHECK_EQ (c.scanTimeoutSeconds, 120);
    CHECK (! c.crashGuard);
    CHECK_EQ (c.workspaces, 10);
    CHECK_EQ (c.uiFont, juce::String ("JetBrains Mono"));

    const auto bad = Config::parse ("rack:workspaces = 11\nrack:routing = diagonal\nrack:fit = stretch");
    CHECK_EQ (countErrors (bad), 3);
    CHECK_EQ (bad.workspaces, 9);
    CHECK_EQ (bad.routing, juce::String ("serial"));
    CHECK_EQ (bad.fit, juce::String ("auto"));

    CHECK (Config::parse ("rack:scan_paths =").scanPaths.isEmpty());

    const auto wired = Config::parse ("rack:routing = wired\nrack:auto_wire = maybe");
    CHECK_EQ (wired.routing, juce::String ("wired"));
    CHECK_EQ (countErrors (wired), 1);
    CHECK (wired.autoWire);

    const auto link = Config::parse ("rack:link = perhaps\nrack:link_latency = 70000");
    CHECK_EQ (countErrors (link), 2);
    CHECK (link.linkEnabled);
    CHECK_EQ (link.linkLatency, 0);
}

TEST_CASE ("cfg/keys/bar")
{
    const auto c = Config::parse ("bar {\n"
                                  "    enabled = false\n"
                                  "    position = bottom\n"
                                  "    height = 40\n"
                                  "    modules_left = workspaces\n"
                                  "    modules_center = window, chain\n"
                                  "    modules_right = cpu,latency , scan\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.barEnabled);
    CHECK_EQ (c.barPosition, juce::String ("bottom"));
    CHECK_EQ (c.barHeight, 40);
    CHECK_EQ (c.modulesLeft.joinIntoString ("|"), juce::String ("workspaces"));
    CHECK_EQ (c.modulesCenter.joinIntoString ("|"), juce::String ("window|chain"));
    CHECK_EQ (c.modulesRight.joinIntoString ("|"), juce::String ("cpu|latency|scan"));

    const auto unknown = Config::parse ("bar:modules_right = cpu, clock, tempo");
    CHECK_EQ (countErrors (unknown), 0);
    CHECK_EQ (countWarnings (unknown), 1);
    CHECK_EQ (unknown.modulesRight.joinIntoString ("|"), juce::String ("cpu|tempo"));

    CHECK (Config::parse ("bar:modules_center =").modulesCenter.isEmpty());
    CHECK (Config::parse ("bar:position = left").hasErrors());
}

TEST_CASE ("cfg/keys/animations enabled")
{
    const auto c = Config::parse ("animations {\n    enabled = no\n}\n");
    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.animationsEnabled);
    CHECK (! c.getAnimation ("windowsIn").enabled);
    CHECK (! c.getAnimation ("global").enabled);
}
