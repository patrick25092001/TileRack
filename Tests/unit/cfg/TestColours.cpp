// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "CfgTestUtils.h"

using namespace tr;
using namespace tr::cfg;

TEST_CASE ("cfg/colour/rgba and rgb hex")
{
    CHECK (parseColour ("rgba(33ccffee)") == std::optional<juce::Colour> (juce::Colour (0xee33ccff)));
    CHECK (parseColour ("RGBA(33CCFFEE)") == std::optional<juce::Colour> (juce::Colour (0xee33ccff)));
    CHECK (parseColour ("rgb(11111b)") == std::optional<juce::Colour> (juce::Colour (0xff11111b)));
    CHECK (parseColour ("  rgba( 595959aa )  ") == std::optional<juce::Colour> (juce::Colour (0xaa595959)));
    CHECK (parseColour ("rgba(00ff9900)") == std::optional<juce::Colour> (juce::Colour (0x0000ff99)));
}

TEST_CASE ("cfg/colour/0xAARRGGBB")
{
    CHECK (parseColour ("0xee33ccff") == std::optional<juce::Colour> (juce::Colour (0xee33ccff)));
    CHECK (parseColour ("0xFF000000") == std::optional<juce::Colour> (juce::Colour (0xff000000)));
    CHECK (parseColour ("0x00000000") == std::optional<juce::Colour> (juce::Colour (0x00000000)));
}

TEST_CASE ("cfg/colour/decimal rgba and rgb")
{
    const auto a = parseColour ("rgba(51, 204, 255, 0.5)");
    REQUIRE (a.has_value());
    CHECK_EQ ((int) a->getRed(), 51);
    CHECK_EQ ((int) a->getGreen(), 204);
    CHECK_EQ ((int) a->getBlue(), 255);
    CHECK_NEAR (a->getFloatAlpha(), 0.5, 0.01);

    const auto b = parseColour ("rgb(51,204,255)");
    REQUIRE (b.has_value());
    CHECK (*b == juce::Colour (0xff33ccff));

    CHECK (parseColour ("rgba(0, 0, 0, 1)") == std::optional<juce::Colour> (juce::Colour (0xff000000)));
    CHECK (parseColour ("rgba(255,255,255,0)")->getAlpha() == 0);
}

TEST_CASE ("cfg/colour/invalid colours")
{
    for (auto* bad : { "", "red", "#ff0000", "rgba(33ccff", "rgba(33ccffeeff)", "rgb(12345)", "0x123", "0xgg112233",
                       "rgba(256, 0, 0, 1)", "rgba(0, 0, 0, 1.5)", "rgb(1, 2)", "rgb(1, 2, 3, 4)", "rgba(a, b, c, d)",
                       "hsl(1, 2, 3)" })
        CHECK_MSG (! parseColour (bad).has_value(), bad);
}

TEST_CASE ("cfg/colour/gradients")
{
    const auto one = parseGradient ("rgba(595959aa)");
    REQUIRE (one.has_value());
    CHECK_EQ ((int) one->colours.size(), 1);
    CHECK_NEAR (one->angleDegrees, 0.0, 1e-6);

    const auto two = parseGradient ("rgba(33ccffee) rgba(00ff99ee) 45deg");
    REQUIRE (two.has_value());
    CHECK ((two->colours == std::vector<juce::Colour> { juce::Colour (0xee33ccff), juce::Colour (0xee00ff99) }));
    CHECK_NEAR (two->angleDegrees, 45.0, 1e-6);

    const auto spaced = parseGradient ("rgba(51, 204, 255, 1.0)   0xff00ff99  rgb(1, 2, 3) 270deg");
    REQUIRE (spaced.has_value());
    CHECK_EQ ((int) spaced->colours.size(), 3);
    CHECK (spaced->colours[1] == juce::Colour (0xff00ff99));
    CHECK_NEAR (spaced->angleDegrees, 270.0, 1e-6);

    juce::String ten, eleven;

    for (int i = 0; i < 10; ++i)
        ten << "rgb(112233) ";

    eleven = ten + "rgb(445566)";

    CHECK (parseGradient (ten + "10deg").has_value());
    CHECK (! parseGradient (eleven).has_value());
    CHECK (! parseGradient ("45deg").has_value());
    CHECK (! parseGradient ("rgb(112233) fastdeg").has_value());
    CHECK (! parseGradient ("rgb(112233) 45deg rgb(445566)").has_value());
    CHECK (! parseGradient ("").has_value());
    CHECK (! parseGradient ("rgb(112233) nope").has_value());
}

TEST_CASE ("cfg/colour/toColourGradient geometry")
{
    const juce::Rectangle<float> area (10.0f, 20.0f, 100.0f, 50.0f);

    Gradient g;
    g.colours = { juce::Colours::red, juce::Colours::green, juce::Colours::blue };
    g.angleDegrees = 0.0f;

    const auto horizontal = g.toColourGradient (area);
    CHECK_NEAR (horizontal.point1.x, 10.0, 1e-3);
    CHECK_NEAR (horizontal.point2.x, 110.0, 1e-3);
    CHECK_NEAR (horizontal.point1.y, 45.0, 1e-3);
    CHECK_NEAR (horizontal.point2.y, 45.0, 1e-3);
    REQUIRE (horizontal.getNumColours() == 3);
    CHECK (horizontal.getColour (0) == juce::Colours::red);
    CHECK (horizontal.getColour (2) == juce::Colours::blue);
    CHECK_NEAR (horizontal.getColourPosition (1), 0.5, 1e-6);

    const auto vertical = g.toColourGradient (area, 90.0f);   // extra rotation
    CHECK_NEAR (vertical.point1.y, 20.0, 1e-3);
    CHECK_NEAR (vertical.point2.y, 70.0, 1e-3);
    CHECK_NEAR (vertical.point1.x, 60.0, 1e-3);

    g.angleDegrees = 45.0f;
    const auto diagonal = g.toColourGradient (area);
    CHECK (diagonal.point1.x < diagonal.point2.x);
    CHECK (diagonal.point1.y < diagonal.point2.y);

    Gradient single;
    single.colours = { juce::Colours::orange };
    const auto s = single.toColourGradient (area);
    CHECK (s.getColourAtPosition (0.0) == juce::Colours::orange);
    CHECK (s.getColourAtPosition (1.0) == juce::Colours::orange);
}
