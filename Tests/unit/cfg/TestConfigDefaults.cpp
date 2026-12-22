// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"
#include "cfg/KeyNames.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;

namespace
{
    const Bind* findBind (const Config& c, int mods, int keyCode, const juce::String& type = "bind")
    {
        for (auto& b : c.binds)
            if (b.mods == mods && b.keyCode == keyCode && b.type == type)
                return &b;

        return nullptr;
    }

    bool hasBind (const Config& c, int mods, const juce::String& key, const juce::String& dispatcher,
                  const juce::String& args = {}, const juce::String& type = "bind")
    {
        const auto* b = findBind (c, mods, parseKeyName (key), type);
        return b != nullptr && b->dispatcher == dispatcher && b->args == args;
    }
}

TEST_CASE ("cfg/defaults/parse with zero errors and zero warnings")
{
    const auto c = Config::defaults();
    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK (! c.hasErrors());
}

TEST_CASE ("cfg/defaults/look and feel values")
{
    const auto c = Config::defaults();

    CHECK_EQ (c.gapsIn, 5);
    CHECK_EQ (c.gapsOut, 20);
    CHECK_EQ (c.borderSize, 2);
    REQUIRE (c.activeBorder.colours.size() == 2);
    CHECK (c.activeBorder.colours[0] == juce::Colour (0xee33ccff));
    CHECK (c.activeBorder.colours[1] == juce::Colour (0xee00ff99));
    CHECK_NEAR (c.activeBorder.angleDegrees, 45.0, 1e-6);
    CHECK (c.inactiveBorder.colours.size() == 1 && c.inactiveBorder.first() == juce::Colour (0xaa595959));
    CHECK_EQ (c.layout, juce::String ("dwindle"));
    CHECK (c.resizeOnBorder);
    CHECK_NEAR (c.rounding, 10.0, 1e-6);
    CHECK (c.shadowEnabled);
    CHECK (c.pseudotile);
    CHECK (c.preserveSplit);
    CHECK_EQ (c.newStatus, juce::String ("master"));
    CHECK_EQ (c.followMouse, 1);
    CHECK (! c.mouseBindsOverPlugins);
    CHECK_EQ (c.scrollEventDelayMs, 300);
    CHECK_EQ (c.workspaces, 9);
    CHECK_EQ (c.routing, juce::String ("serial"));
    CHECK (c.insertAfterFocused);
    CHECK (c.autoWire);
    CHECK (c.linkEnabled);
    CHECK_EQ (c.linkLatency, 0);
    CHECK (c.barEnabled);
    CHECK_EQ (c.modulesCenter.joinIntoString (","), juce::String ("chain"));
    CHECK_EQ (c.variables.at ("$mainMod"), juce::String ("ALT"));
    CHECK (c.windowRules.empty());   // only commented examples
    CHECK (c.execOnce.isEmpty());
}

TEST_CASE ("cfg/defaults/binds from the spec")
{
    const auto c = Config::defaults();
    const int alt = modAlt, altShift = modAlt | modShift, altCtrl = modAlt | modCtrl;

    CHECK (hasBind (c, alt, "RETURN", "exec", "launcher"));
    CHECK (hasBind (c, alt, "D", "exec", "launcher"));
    CHECK (hasBind (c, alt, "Q", "killactive"));
    CHECK (hasBind (c, alt, "V", "togglefloating"));
    CHECK (hasBind (c, alt, "F", "fullscreen", "0"));
    CHECK (hasBind (c, alt, "M", "fullscreen", "1"));
    CHECK (hasBind (c, alt, "P", "pseudo"));
    CHECK (hasBind (c, alt, "J", "togglesplit"));
    CHECK (hasBind (c, alt, "B", "bypass"));
    CHECK (hasBind (c, alt, "R", "exec", "rack"));
    CHECK (hasBind (c, alt, "N", "exec", "wiring"));
    CHECK (hasBind (c, altShift, "N", "exec", "wiring project"));
    CHECK (hasBind (c, alt, "F1", "exec", "help"));
    CHECK (hasBind (c, alt, "C", "exec", "config"));
    CHECK (hasBind (c, alt, "G", "togglegroup"));
    CHECK (hasBind (c, alt, "W", "changegroupactive", "f"));
    CHECK (hasBind (c, altShift, "W", "changegroupactive", "b"));
    CHECK (hasBind (c, alt, "S", "togglespecialworkspace"));
    CHECK (hasBind (c, altShift, "S", "movetoworkspace", "special"));
    CHECK (hasBind (c, alt, "U", "focuscurrentorlast"));

    // ALT+SPACE / ALT+F1 are global hotkeys of PowerToys Run, Copilot, NVIDIA App ...: setlayout moved to ALT+T,
    // ALT+H is a second help bind (review finding hyprland-7).
    CHECK (hasBind (c, alt, "T", "setlayout", "toggle"));
    CHECK (findBind (c, alt, parseKeyName ("SPACE")) == nullptr);
    CHECK (hasBind (c, alt, "H", "exec", "help"));

    // closed plugins can be reopened (hyprland-3), groups can be filled with the defaults (hyprland-4)
    CHECK (hasBind (c, altShift, "T", "reopenclosed"));
    CHECK (hasBind (c, altShift, "G", "moveoutofgroup"));
    CHECK (c.autoGroup);
    CHECK (hasBind (c, alt, "comma", "chainmove", "-1"));
    CHECK (hasBind (c, alt, "period", "chainmove", "+1"));
    CHECK (hasBind (c, alt, "bracketleft", "chainfocus", "-1"));
    CHECK (hasBind (c, alt, "bracketright", "chainfocus", "+1"));
    CHECK (hasBind (c, alt, "mouse_down", "workspace", "e+1"));
    CHECK (hasBind (c, alt, "mouse_up", "workspace", "e-1"));
    CHECK (hasBind (c, altShift, "R", "reload"));

    const char* dirs[] = { "l", "r", "u", "d" };
    const char* keys[] = { "left", "right", "up", "down" };
    const char* resize[] = { "-40 0", "40 0", "0 -40", "0 40" };

    for (int i = 0; i < 4; ++i)
    {
        CHECK (hasBind (c, alt, keys[i], "movefocus", dirs[i]));
        CHECK (hasBind (c, altShift, keys[i], "movewindow", dirs[i]));
        CHECK (hasBind (c, altCtrl, keys[i], "resizeactive", resize[i], "binde"));
        CHECK (hasBind (c, altCtrl | modShift, keys[i], "moveintogroup", dirs[i]));
    }

    for (int n = 1; n <= 9; ++n)
    {
        CHECK (hasBind (c, alt, juce::String (n), "workspace", juce::String (n)));
        CHECK (hasBind (c, altShift, juce::String (n), "movetoworkspace", juce::String (n)));
    }

    CHECK (hasBind (c, alt, "mouse:272", "movewindow", {}, "bindm"));
    CHECK (hasBind (c, alt, "mouse:273", "resizewindow", {}, "bindm"));

    // Windows owns these.
    CHECK (findBind (c, alt, parseKeyName ("TAB")) == nullptr);
    CHECK (findBind (c, alt, parseKeyName ("F4")) == nullptr);

    // every bind carries its line and a lower-case dispatcher
    for (auto& b : c.binds)
    {
        CHECK (b.line > 0);
        CHECK_EQ (b.dispatcher, b.dispatcher.toLowerCase());
    }
}

TEST_CASE ("cfg/defaults/animations are Hyprland's defaults")
{
    const auto c = Config::defaults();

    for (auto* name : { "easeOutQuint", "easeInOutCubic", "linear", "almostLinear", "quick", "default" })
        CHECK_MSG (c.beziers.count (name) == 1, name);

    const auto q = c.getBezier ("easeOutQuint");
    CHECK_NEAR (q.x0, 0.23, 1e-6);
    CHECK_NEAR (q.y0, 1.0, 1e-6);
    CHECK_NEAR (q.x1, 0.32, 1e-6);
    CHECK_NEAR (q.y1, 1.0, 1e-6);

    CHECK_NEAR (c.getAnimation ("global").speed, 10.0, 1e-6);
    CHECK_EQ (c.getAnimation ("global").bezier, juce::String ("default"));
    CHECK_NEAR (c.getAnimation ("border").speed, 5.39, 1e-5);
    CHECK_NEAR (c.getAnimation ("windows").speed, 4.79, 1e-5);

    const auto in = c.getAnimation ("windowsIn");
    CHECK_NEAR (in.speed, 4.1, 1e-5);
    CHECK_EQ (in.bezier, juce::String ("easeOutQuint"));
    CHECK_EQ (in.style, juce::String ("popin 87%"));

    const auto out = c.getAnimation ("windowsOut");
    CHECK_NEAR (out.speed, 1.49, 1e-5);
    CHECK_EQ (out.bezier, juce::String ("linear"));

    CHECK_NEAR (c.getAnimation ("windowsMove").speed, 4.79, 1e-5);   // inherits windows
    CHECK_NEAR (c.getAnimation ("fade").speed, 3.03, 1e-5);
    CHECK_EQ (c.getAnimation ("fadeIn").bezier, juce::String ("quick"));

    const auto ws = c.getAnimation ("workspaces");
    CHECK_NEAR (ws.speed, 3.5, 1e-5);
    CHECK_EQ (ws.style, juce::String ("slide"));
    CHECK_NEAR (ws.durationMs(), 350.0, 1e-3);

    CHECK (c.getAnimation ("borderangle").enabled);
    CHECK_NEAR (c.getAnimation ("borderangle").speed, 10.0, 1e-6);   // global
}

TEST_CASE ("cfg/defaults/text has the documented examples")
{
    const auto text = Config::defaultConfigText();

    CHECK (text.contains ("$mainMod = ALT"));
    CHECK (text.contains ("    auto_wire = true"));
    CHECK (text.contains ("    link = true"));
    CHECK (text.contains ("    link_latency = 0"));
    CHECK (text.contains ("# windowrule = float, title:^(Spire)$"));
    CHECK (text.contains ("# windowrule = workspace 2 silent, class:^(iZotope)$"));
    CHECK (text.contains ("# exec-once = load FabFilter Pro-Q 4"));

    for (auto* section : { "general {", "decoration {", "shadow {", "animations {", "dwindle {", "master {", "input {",
                           "misc {", "group {", "rack {", "bar {" })
        CHECK_MSG (text.contains (section), section);

    // pure ASCII (written verbatim on first run)
    bool ascii = true;

    for (auto p = text.getCharPointer(); ! p.isEmpty(); ++p)
        ascii = ascii && *p < 128;

    CHECK (ascii);
}

TEST_CASE ("cfg/defaults/empty text keeps built-in defaults")
{
    const auto c = Config::parse ({});

    CHECK (c.messages.empty());
    CHECK (c.binds.empty());
    CHECK (c.windowRules.empty());
    CHECK_EQ (c.gapsIn, 5);
    CHECK (! c.preserveSplit);
    CHECK_EQ (c.newStatus, juce::String ("slave"));
    CHECK_EQ (c.beziers.count ("default"), (size_t) 1);
    CHECK_EQ (c.beziers.count ("linear"), (size_t) 1);
    CHECK (c.getAnimation ("global").enabled);
    CHECK_NEAR (c.getAnimation ("global").speed, 8.0, 1e-6);
    CHECK_EQ (c.getAnimation ("windowsIn").bezier, juce::String ("default"));

    const auto blank = Config::parse ("\n   \n\t\n# just a comment\n");
    CHECK (blank.messages.empty());
}
