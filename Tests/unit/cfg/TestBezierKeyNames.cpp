// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"
#include "cfg/Bezier.h"
#include "cfg/KeyNames.h"

using namespace tr;
using namespace tr::cfg;

//======================================================================================================================
TEST_CASE ("cfg/bezier/endpoints are exact")
{
    const Bezier curves[] =
    {
        Bezier(), Bezier (0.0f, 0.75f, 0.15f, 1.0f), Bezier (0.23f, 1.0f, 0.32f, 1.0f),
        Bezier (0.68f, -0.55f, 0.265f, 1.55f), Bezier (0.5f, 0.5f, 0.75f, 1.0f), Bezier (1.0f, 0.0f, 0.0f, 1.0f)
    };

    for (auto& b : curves)
    {
        CHECK_EQ (b.evaluate (0.0f), 0.0f);
        CHECK_EQ (b.evaluate (1.0f), 1.0f);
        CHECK_EQ (b.evaluate (-3.0f), 0.0f);   // clamped
        CHECK_EQ (b.evaluate (7.0f), 1.0f);
    }
}

TEST_CASE ("cfg/bezier/linear is the identity")
{
    const Bezier linear;
    const Bezier diagonal (0.3f, 0.3f, 0.7f, 0.7f);

    for (int i = 0; i <= 20; ++i)
    {
        const auto t = (float) i / 20.0f;
        CHECK_NEAR (linear.evaluate (t), t, 1e-6);
        CHECK_NEAR (diagonal.evaluate (t), t, 1e-6);
    }

    CHECK_NEAR (Bezier (BezierDef {}).evaluate (0.25f), 0.25, 1e-6);
}

TEST_CASE ("cfg/bezier/default and easeOutQuint are monotonic ease-outs")
{
    const Bezier curves[] = { Bezier (0.0f, 0.75f, 0.15f, 1.0f), Bezier (0.23f, 1.0f, 0.32f, 1.0f) };

    for (auto& b : curves)
    {
        float previous = 0.0f;

        for (int i = 1; i <= 200; ++i)
        {
            const auto t = (float) i / 200.0f;
            const auto y = b.evaluate (t);
            CHECK (y >= previous - 1e-6f);
            CHECK (y <= 1.0f + 1e-6f);
            previous = y;
        }

        CHECK (b.evaluate (0.3f) > 0.5f);   // eases out: well ahead of linear early on
    }

    // a known value: CSS ease-out-quint at t = 0.5 is about 0.95
    CHECK_NEAR (Bezier (0.23f, 1.0f, 0.32f, 1.0f).evaluate (0.5f), 0.95, 0.03);
}

TEST_CASE ("cfg/bezier/overshoot curves exceed 1 and dip below 0")
{
    const Bezier back (0.68f, -0.55f, 0.265f, 1.55f);   // easeInOutBack
    float maxY = 0.0f, minY = 0.0f;

    for (int i = 0; i <= 400; ++i)
    {
        const auto y = back.evaluate ((float) i / 400.0f);
        maxY = juce::jmax (maxY, y);
        minY = juce::jmin (minY, y);
    }

    CHECK (maxY > 1.05f);
    CHECK (minY < -0.05f);

    // x is solved accurately: evaluating the curve's own x(s) round-trips through the solver
    const Bezier steep (0.9f, 0.1f, 0.1f, 0.9f);
    CHECK_NEAR (steep.evaluate (0.5f), 0.5, 1e-3);   // symmetric curve
}

//======================================================================================================================
TEST_CASE ("cfg/keynames/display names")
{
    CHECK_EQ (keyCodeToDisplayName ('Q'), juce::String ("Q"));
    CHECK_EQ (keyCodeToDisplayName ('7'), juce::String ("7"));
    CHECK_EQ (keyCodeToDisplayName (0x70), juce::String ("F1"));
    CHECK_EQ (keyCodeToDisplayName (parseKeyName ("RETURN")), juce::String ("Enter"));
    CHECK_EQ (keyCodeToDisplayName (parseKeyName ("left")), juce::String ("Left"));
    CHECK_EQ (keyCodeToDisplayName (kKeyMouseLeft), juce::String ("LMB"));
    CHECK_EQ (keyCodeToDisplayName (kKeyMouseRight), juce::String ("RMB"));
    CHECK_EQ (keyCodeToDisplayName (kKeyWheelUp), juce::String ("Wheel up"));
    CHECK_EQ (keyCodeToDisplayName (kKeyWheelDown), juce::String ("Wheel down"));
    CHECK_EQ (keyCodeToDisplayName (parseKeyName ("comma")), juce::String (","));
    CHECK_EQ (keyCodeToDisplayName (parseKeyName ("KP_3")), juce::String ("Num 3"));
    CHECK_EQ (keyCodeToDisplayName (0), juce::String());
}

TEST_CASE ("cfg/keynames/parse -> display -> parse round trips")
{
    juce::StringArray names { "A", "M", "Z", "0", "5", "9", "RETURN", "SPACE", "TAB", "ESCAPE", "BACKSPACE", "DELETE",
                              "INSERT", "HOME", "END", "PRIOR", "NEXT", "left", "right", "up", "down", "comma",
                              "period", "minus", "equal", "slash", "backslash", "semicolon", "apostrophe", "grave",
                              "bracketleft", "bracketright", "KP_Add", "KP_Subtract", "KP_Multiply", "KP_Divide",
                              "KP_Decimal", "mouse:272", "mouse:273", "mouse:274", "mouse_up", "mouse_down",
                              "code:16", "PAUSE", "PRINT" };

    for (int i = 0; i <= 9; ++i)
        names.add ("KP_" + juce::String (i));

    for (int i = 1; i <= 24; ++i)
        names.add ("F" + juce::String (i));

    for (auto& name : names)
    {
        const auto code = parseKeyName (name);
        CHECK_MSG (code != 0, name);

        const auto display = keyCodeToDisplayName (code);
        CHECK_MSG (display.isNotEmpty(), name);
        CHECK_MSG (parseKeyName (display) == code, name + " -> " + display);
    }
}

TEST_CASE ("cfg/keynames/case insensitivity and unknown names")
{
    CHECK_EQ (parseKeyName ("return"), parseKeyName ("RETURN"));
    CHECK_EQ (parseKeyName ("Bracketleft"), parseKeyName ("bracketleft"));
    CHECK_EQ (parseKeyName ("kp_enter"), 0x0D);
    CHECK_EQ (parseKeyName ("MOUSE:272"), kKeyMouseLeft);
    CHECK_EQ (parseKeyName ("  q  "), (int) 'Q');

    for (auto* bad : { "", "F0", "F25", "KP_10", "code:", "code:0", "code:999", "code:x1", "mouse:275", "hyper",
                       "XF86AudioPlay", "AB" })
        CHECK_MSG (parseKeyName (bad) == 0, bad);
}

TEST_CASE ("cfg/keynames/modifiers parse and display")
{
    bool ok = false;

    CHECK_EQ (parseModifiers ("SUPER SHIFT", ok), modSuper | modShift);
    CHECK (ok);
    CHECK_EQ (parseModifiers ("ALT_CTRL", ok), modAlt | modCtrl);
    CHECK (ok);
    CHECK_EQ (parseModifiers ("CTRL+ALT", ok), modAlt | modCtrl);
    CHECK (ok);
    CHECK_EQ (parseModifiers ("", ok), 0);
    CHECK (ok);
    CHECK_EQ (parseModifiers ("   ", ok), 0);
    CHECK (ok);

    parseModifiers ("ALT HYPER", ok);
    CHECK (! ok);
    parseModifiers ("ALTSHIFT", ok);
    CHECK (! ok);

    CHECK_EQ (modifiersToDisplayString (0), juce::String());
    CHECK_EQ (modifiersToDisplayString (modAlt | modShift), juce::String ("ALT + SHIFT"));
    CHECK_EQ (modifiersToDisplayString (modSuper | modCtrl | modAlt | modShift), juce::String ("SUPER + CTRL + ALT + SHIFT"));

    for (int mods = 0; mods < 16; ++mods)
    {
        const auto text = modifiersToDisplayString (mods);
        CHECK_EQ (parseModifiers (text, ok), mods);
        CHECK (ok);
    }
}
