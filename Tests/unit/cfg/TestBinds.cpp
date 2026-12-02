// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"
#include "cfg/KeyNames.h"

using namespace tr;
using namespace tr::cfg;
using tr::test::describeMessages;
using tr::test::hasMessage;
using tr::test::countErrors;

TEST_CASE ("cfg/binds/basic fields")
{
    const auto c = Config::parse ("$mainMod = ALT\n"
                                  "\n"
                                  "bind = $mainMod SHIFT, Q,  KillActive  \n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.binds.size() == 1);

    const auto& b = c.binds[0];
    CHECK_EQ (b.type, juce::String ("bind"));
    CHECK_EQ (b.mods, modAlt | modShift);
    CHECK_EQ (b.keyName, juce::String ("Q"));
    CHECK_EQ (b.keyCode, (int) 'Q');
    CHECK_EQ (b.dispatcher, juce::String ("killactive"));
    CHECK (b.args.isEmpty());
    CHECK_EQ (b.line, 3);
}

TEST_CASE ("cfg/binds/modifier combinations")
{
    struct Case { const char* mods; int expected; };
    const Case cases[] =
    {
        { "SUPER SHIFT", modSuper | modShift },
        { "ALT_CTRL", modAlt | modCtrl },
        { "CTRL+ALT", modCtrl | modAlt },
        { "CONTROL", modCtrl },
        { "MOD1", modAlt },
        { "MOD4", modSuper },
        { "WIN", modSuper },
        { "LOGO", modSuper },
        { "alt shift", modAlt | modShift },
        { "SHIFT  +  CTRL _ ALT SUPER", modAlt | modCtrl | modShift | modSuper },
        { "", 0 },
    };

    for (auto& tc : cases)
    {
        const auto c = Config::parse (juce::String ("bind = ") + tc.mods + ", X, killactive");
        CHECK_MSG (c.messages.empty(), juce::String (tc.mods) + ": " + describeMessages (c));
        REQUIRE (c.binds.size() == 1);
        CHECK_MSG (c.binds[0].mods == tc.expected, tc.mods);
    }
}

TEST_CASE ("cfg/binds/key name families")
{
    struct Case { const char* key; int code; };
    const Case cases[] =
    {
        { "a", 'A' }, { "Z", 'Z' }, { "0", '0' }, { "9", '9' },
        { "F1", 0x70 }, { "f12", 0x7B }, { "F24", 0x87 },
        { "RETURN", 0x0D }, { "Enter", 0x0D }, { "SPACE", 0x20 }, { "TAB", 0x09 }, { "ESCAPE", 0x1B }, { "esc", 0x1B },
        { "BACKSPACE", 0x08 }, { "DELETE", 0x2E }, { "INSERT", 0x2D }, { "HOME", 0x24 }, { "END", 0x23 },
        { "PRIOR", 0x21 }, { "Page_Up", 0x21 }, { "NEXT", 0x22 }, { "PAGE_DOWN", 0x22 },
        { "left", 0x25 }, { "RIGHT", 0x27 }, { "up", 0x26 }, { "down", 0x28 },
        { "comma", 0xBC }, { "period", 0xBE }, { "minus", 0xBD }, { "equal", 0xBB }, { "plus", 0xBB },
        { "slash", 0xBF }, { "backslash", 0xDC }, { "semicolon", 0xBA }, { "apostrophe", 0xDE }, { "grave", 0xC0 },
        { "bracketleft", 0xDB }, { "bracketright", 0xDD },
        { "KP_0", 0x60 }, { "KP_9", 0x69 }, { "KP_Add", 0x6B }, { "KP_Subtract", 0x6D }, { "KP_Multiply", 0x6A },
        { "KP_Divide", 0x6F }, { "KP_Enter", 0x0D },
        { "code:65", 65 }, { "code:186", 186 },
        { "mouse:272", kKeyMouseLeft }, { "mouse:273", kKeyMouseRight }, { "mouse:274", kKeyMouseMiddle },
        { "mouse_down", kKeyWheelDown }, { "mouse_up", kKeyWheelUp },
    };

    for (auto& tc : cases)
    {
        CHECK_MSG (parseKeyName (tc.key) == tc.code, tc.key);

        const auto c = Config::parse (juce::String ("bind = ALT, ") + tc.key + ", killactive");
        CHECK_MSG (c.messages.empty(), juce::String (tc.key) + ": " + describeMessages (c));
        REQUIRE (c.binds.size() == 1);
        CHECK_EQ (c.binds[0].keyCode, tc.code);
        CHECK_EQ (c.binds[0].keyName, juce::String (tc.key));
    }
}

TEST_CASE ("cfg/binds/unknown keys and modifiers are errors")
{
    const auto c = Config::parse ("bind = ALT, F25, killactive\n"
                                  "bind = HYPER, Q, killactive\n"
                                  "bind = ALT, , killactive\n"
                                  "bind = ALT, code:abc, killactive\n"
                                  "bind = ALT, Q\n"
                                  "bind = ALT, Q,   \n"
                                  "bind = ALT, Q, killactive\n");

    CHECK_EQ (countErrors (c), 6);

    for (int line = 1; line <= 6; ++line)
        CHECK_MSG (hasMessage (c, line, true), "line " + juce::String (line));

    REQUIRE (c.binds.size() == 1);
    CHECK_EQ (c.binds[0].line, 7);
}

TEST_CASE ("cfg/binds/args may contain commas and spaces")
{
    const auto c = Config::parse ("bind = ALT, N, notify, Hello, world,  again  \n"
                                  "bind = ALT, L, exec-once, load FabFilter Pro-Q 4\n"
                                  "bind = ALT, R, resizeactive, -40 0\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.binds.size() == 3);
    CHECK_EQ (c.binds[0].args, juce::String ("Hello, world,  again"));
    CHECK_EQ (c.binds[1].dispatcher, juce::String ("exec-once"));
    CHECK_EQ (c.binds[1].args, juce::String ("load FabFilter Pro-Q 4"));
    CHECK_EQ (c.binds[2].args, juce::String ("-40 0"));
}

TEST_CASE ("cfg/binds/flags: binde bindm bindl bindr bindel bindd")
{
    const auto c = Config::parse ("binde = ALT CTRL, left, resizeactive, -40 0\n"
                                  "bindm = ALT, mouse:272, movewindow\n"
                                  "bindl = , F9, bypass\n"
                                  "bindr = ALT, F10, bypass\n"
                                  "bindel = ALT, F11, gain, +1\n"
                                  "bindd = ALT, H, Show the help, exec, help\n"
                                  "bindm = ALT, mouse:273, resizewindow\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.binds.size() == 7);
    CHECK_EQ (c.binds[0].type, juce::String ("binde"));
    CHECK_EQ (c.binds[1].type, juce::String ("bindm"));
    CHECK_EQ (c.binds[1].keyCode, kKeyMouseLeft);
    CHECK_EQ (c.binds[2].type, juce::String ("bind"));
    CHECK_EQ (c.binds[2].mods, 0);
    CHECK_EQ (c.binds[3].type, juce::String ("bind"));
    CHECK_EQ (c.binds[4].type, juce::String ("binde"));
    CHECK_EQ (c.binds[5].type, juce::String ("bind"));
    CHECK_EQ (c.binds[5].dispatcher, juce::String ("exec"));
    CHECK_EQ (c.binds[5].args, juce::String ("help"));
    CHECK_EQ (c.binds[6].keyCode, kKeyMouseRight);

    // not bind keywords
    const auto w = Config::parse ("bindx = ALT, Q, killactive\nbindwhat = ALT, Q, killactive");
    CHECK (w.binds.empty());
    CHECK_EQ (countErrors (w), 0);
    CHECK_EQ ((int) w.messages.size(), 2);
}

TEST_CASE ("cfg/binds/bindm needs a mouse button")
{
    const auto c = Config::parse ("bindm = ALT, Q, movewindow\nbindm = ALT, mouse_down, movewindow");
    CHECK_EQ (countErrors (c), 2);
    CHECK (c.binds.empty());
}

TEST_CASE ("cfg/binds/mouse wheel binds")
{
    const auto c = Config::parse ("$mainMod = ALT\n"
                                  "bind = $mainMod, mouse_down, workspace, e+1\n"
                                  "bind = $mainMod, mouse_up, workspace, e-1\n"
                                  "bind = , mouse:274, togglefloating\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.binds.size() == 3);
    CHECK_EQ (c.binds[0].keyCode, kKeyWheelDown);
    CHECK_EQ (c.binds[0].args, juce::String ("e+1"));
    CHECK_EQ (c.binds[1].keyCode, kKeyWheelUp);
    CHECK_EQ (c.binds[2].keyCode, kKeyMouseMiddle);
    CHECK_EQ (c.binds[2].type, juce::String ("bind"));
    CHECK_EQ (c.binds[2].mods, 0);
}

TEST_CASE ("cfg/binds/duplicates are kept in file order")
{
    const auto c = Config::parse ("bind = ALT, B, bypass\n"
                                  "bind = ALT, B, notify, bypassed\n"
                                  "bind = ALT, B, bypass\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.binds.size() == 3);
    CHECK_EQ (c.binds[0].line, 1);
    CHECK_EQ (c.binds[1].dispatcher, juce::String ("notify"));
    CHECK_EQ (c.binds[2].line, 3);
}

TEST_CASE ("cfg/binds/unbind removes earlier binds only")
{
    const auto c = Config::parse ("bind = ALT, Q, killactive\n"
                                  "bind = ALT, Q, notify, bye\n"
                                  "bind = ALT SHIFT, Q, killactive\n"
                                  "unbind = MOD1, q\n"
                                  "bind = ALT, Q, togglefloating\n"
                                  "unbind = CTRL, Z\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    REQUIRE (c.binds.size() == 2);
    CHECK_EQ (c.binds[0].mods, modAlt | modShift);
    CHECK_EQ (c.binds[1].dispatcher, juce::String ("togglefloating"));

    const auto bad = Config::parse ("unbind = ALT\nunbind = ALT, NOPE\nunbind = WHAT, Q");
    CHECK_EQ (countErrors (bad), 3);
}

TEST_CASE ("cfg/binds/keywords work inside sections")
{
    const auto c = Config::parse ("general {\n"
                                  "    gaps_in = 2\n"
                                  "    bind = ALT, Q, killactive\n"
                                  "    animations {\n"
                                  "        bezier = snappy, 0.2, 1, 0.3, 1\n"
                                  "        animation = windows, 1, 2, snappy\n"
                                  "    }\n"
                                  "}\n");

    CHECK_MSG (c.messages.empty(), describeMessages (c));
    CHECK_EQ ((int) c.binds.size(), 1);
    CHECK_EQ (c.beziers.count ("snappy"), (size_t) 1);
    CHECK_EQ (c.getAnimation ("windows").bezier, juce::String ("snappy"));
}
