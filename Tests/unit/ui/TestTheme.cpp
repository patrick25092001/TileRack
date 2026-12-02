// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "ui/Theme.h"

using namespace tr;
using namespace tr::ui;

namespace
{
    juce::Image blankImage (int w, int h)
    {
        juce::Image image (juce::Image::ARGB, w, h, true, juce::SoftwareImageType());
        return image;
    }

    int alphaAt (const juce::Image& image, int x, int y)
    {
        return (int) image.getPixelAt (x, y).getAlpha();
    }

    int countOpaquePixels (const juce::Image& image)
    {
        int n = 0;

        for (int y = 0; y < image.getHeight(); ++y)
            for (int x = 0; x < image.getWidth(); ++x)
                if (image.getPixelAt (x, y).getAlpha() > 0)
                    ++n;

        return n;
    }
}

//==============================================================================
TEST_CASE ("ui/theme/fromConfig uses the config's geometry and colours")
{
    const auto config = cfg::Config::parse (
        "general {\n"
        "    gaps_in = 8\n"
        "    gaps_out = 12\n"
        "    border_size = 3\n"
        "    col.active_border = rgba(ff0000ff) rgba(0000ff80) 90deg\n"
        "    col.inactive_border = rgba(404040ff)\n"
        "}\n"
        "decoration {\n"
        "    rounding = 6\n"
        "    dim_inactive = true\n"
        "    dim_strength = 0.3\n"
        "    shadow {\n"
        "        enabled = false\n"
        "        range = 9\n"
        "        render_power = 2\n"
        "        color = rgba(00000080)\n"
        "    }\n"
        "}\n"
        "misc:background_color = rgb(102030)\n"
        "group:groupbar:height = 18\n"
        "group:groupbar:enabled = false\n"
        "group:groupbar:col.active = rgba(11223344)\n"
        "rack {\n"
        "    titlebars = false\n"
        "    titlebar_height = 30\n"
        "    font = Consolas\n"
        "}\n"
        "bar {\n"
        "    position = bottom\n"
        "    height = 28\n"
        "    enabled = false\n"
        "}\n");

    for (auto& m : config.messages)
        TEST_INFO ("config message (line " + juce::String (m.line) + "): " + m.text);

    CHECK (! config.hasErrors());

    const auto t = Theme::fromConfig (config);

    CHECK_EQ (t.gapsIn, 8);
    CHECK_EQ (t.gapsOut, 12);
    CHECK_EQ (t.borderSize, 3);
    CHECK_NEAR (t.rounding, 6.0, 1e-6);

    // Accents = first two active-border colours, made opaque.
    CHECK (t.accent == juce::Colour (0xffff0000));
    CHECK (t.accent2 == juce::Colour (0xff0000ff));
    CHECK (t.activeBorder == config.activeBorder);
    CHECK (t.inactiveBorder == config.inactiveBorder);
    CHECK (t.groupActive == config.groupActive);
    CHECK (t.groupInactive == config.groupInactive);

    CHECK (t.background == juce::Colour (0xff102030));
    CHECK_EQ ((int) t.barBackground.getRed(), 0x10);
    CHECK_EQ ((int) t.barBackground.getBlue(), 0x30);
    CHECK (t.barBackground.getAlpha() < 255);

    CHECK (! t.titlebars);
    CHECK_EQ (t.titlebarHeight, 30);
    CHECK (! t.groupbar);
    CHECK_EQ (t.groupbarHeight, 18);
    CHECK (! t.barEnabled);
    CHECK (! t.barAtTop);
    CHECK_EQ (t.barHeight, 28);

    CHECK (! t.shadows);
    CHECK_EQ (t.shadowRange, 9);
    CHECK_EQ (t.shadowPower, 2);
    CHECK (t.shadowColour == juce::Colour (0x80000000));
    CHECK_NEAR (t.inactiveDim, 0.3, 1e-4);

    CHECK_EQ (t.fontName, juce::String ("Consolas"));
}

TEST_CASE ("ui/theme/fromConfig defaults and single-colour borders")
{
    const auto defaults = Theme::fromConfig (cfg::Config {});
    CHECK (defaults.accent == juce::Colour (0xff33ccff));
    CHECK (defaults.accent2 == juce::Colour (0xff00ff99));
    CHECK (defaults.barAtTop);
    CHECK (defaults.titlebars);
    CHECK_EQ (defaults.fontName, juce::String ("Cascadia Mono"));

    cfg::Config single;
    single.activeBorder.colours = { juce::Colour (0x8012ab34) };
    single.uiFont = "  ";
    const auto t = Theme::fromConfig (single);
    CHECK (t.accent == juce::Colour (0xff12ab34));
    CHECK (t.accent2 == t.accent);
    CHECK_EQ (t.fontName, juce::String ("Cascadia Mono"));

    cfg::Config none;
    none.activeBorder.colours.clear();
    const auto n = Theme::fromConfig (none);
    CHECK (n.accent == Theme().accent);
}

TEST_CASE ("ui/theme/the default config text produces a sane theme")
{
    const auto t = Theme::fromConfig (cfg::Config::defaults());
    CHECK_EQ (t.gapsIn, 5);
    CHECK_EQ (t.gapsOut, 20);
    CHECK_EQ (t.borderSize, 2);
    CHECK_NEAR (t.rounding, 10.0, 1e-6);
    CHECK (t.accent.getAlpha() == 255);
    CHECK (t.titlebarHeight > 0);
}

TEST_CASE ("ui/theme/fonts fall back when the typeface is missing")
{
    Theme t;
    t.fontName = "NoSuchTypeface TileRack 12345";
    const auto f = t.font (13.0f, true);
    CHECK (f.getTypefaceName() != t.fontName);
    CHECK (f.getTypefaceName().isNotEmpty());
    CHECK (f.isBold());
    CHECK_NEAR (f.getHeight(), 13.0, 0.01);

    if (juce::Font::findAllTypefaceNames().contains ("Consolas"))
        CHECK_EQ (f.getTypefaceName(), juce::String ("Consolas"));

    const auto proportional = t.textFont (12.0f);
    CHECK (proportional.getTypefaceName().isNotEmpty());
    CHECK (! proportional.isBold());
}

//==============================================================================
TEST_CASE ("ui/icons/every icon has geometry inside the unit box")
{
    for (int i = 0; i < kNumIcons; ++i)
    {
        const auto shape = getIconShape ((Icon) i);
        const auto hasGeometry = ! shape.stroke.isEmpty() || ! shape.fill.isEmpty();
        CHECK_MSG (hasGeometry, "icon " + juce::String (i) + " is empty");

        juce::Rectangle<float> all;

        for (auto* p : { &shape.stroke, &shape.fill })
        {
            if (p->isEmpty())
                continue;

            const auto b = p->getBounds();
            all = all.isEmpty() ? b : all.getUnion (b);
            CHECK_MSG (b.getX() >= -0.001f && b.getY() >= -0.001f && b.getRight() <= 1.001f && b.getBottom() <= 1.001f,
                       "icon " + juce::String (i) + " bounds " + b.toString());
        }

        // Icons use most of their box (24-unit grid with ~2 units of padding).
        CHECK_MSG (all.getWidth() > 0.4f || all.getHeight() > 0.4f, "icon " + juce::String (i) + " is tiny");
    }

    // Out-of-range values are harmless.
    const auto bogus = getIconShape ((Icon) 1000);
    CHECK (bogus.stroke.isEmpty() && bogus.fill.isEmpty());
}

TEST_CASE ("ui/icons/icons are distinct")
{
    for (int a = 0; a < kNumIcons; ++a)
    {
        for (int b = a + 1; b < kNumIcons; ++b)
        {
            const auto sa = getIconShape ((Icon) a);
            const auto sb = getIconShape ((Icon) b);
            const auto same = sa.stroke.toString() == sb.stroke.toString() && sa.fill.toString() == sb.fill.toString();
            CHECK_MSG (! same, "icons " + juce::String (a) + " and " + juce::String (b) + " are identical");
        }
    }
}

TEST_CASE ("ui/icons/drawIcon paints inside its (square, centred) box only")
{
    for (int i = 0; i < kNumIcons; ++i)
    {
        auto image = blankImage (64, 32);

        {
            juce::Graphics g (image);
            drawIcon (g, (Icon) i, { 0.0f, 0.0f, 64.0f, 32.0f }, juce::Colours::white, 1.6f);
        }

        CHECK_MSG (countOpaquePixels (image) > 10, "icon " + juce::String (i) + " painted nothing");

        // The icon is a 32x32 square centred in the 64x32 area: columns 0..14 and 49..63 stay empty
        // (allowing ~1 px of stroke overhang at the box edge).
        int outside = 0;

        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x)
                if ((x < 15 || x > 48) && image.getPixelAt (x, y).getAlpha() > 0)
                    ++outside;

        CHECK_MSG (outside == 0, "icon " + juce::String (i) + " paints outside its box");
    }

    // Empty areas draw nothing (and don't crash).
    auto image = blankImage (8, 8);
    {
        juce::Graphics g (image);
        drawIcon (g, Icon::gear, {}, juce::Colours::white);
    }
    CHECK_EQ (countOpaquePixels (image), 0);
}

//==============================================================================
TEST_CASE ("ui/theme/drawGradientBorder fills the ring outside the frame only")
{
    auto image = blankImage (100, 100);
    cfg::Gradient gradient { { juce::Colour (0xffff0000), juce::Colour (0xff0000ff) }, 0.0f };

    {
        juce::Graphics g (image);
        drawGradientBorder (g, { 20.0f, 20.0f, 60.0f, 60.0f }, 0.0f, 4.0f, gradient);
    }

    CHECK_EQ (alphaAt (image, 50, 50), 0);      // inside the frame
    CHECK_EQ (alphaAt (image, 21, 50), 0);      // just inside the frame edge
    CHECK_EQ (alphaAt (image, 18, 50), 255);    // in the ring (left)
    CHECK_EQ (alphaAt (image, 81, 50), 255);    // in the ring (right)
    CHECK_EQ (alphaAt (image, 50, 17), 255);    // in the ring (top)
    CHECK_EQ (alphaAt (image, 10, 50), 0);      // outside the ring

    // Left side is red-ish, right side blue-ish (0 deg = left -> right).
    CHECK (image.getPixelAt (18, 50).getRed() > image.getPixelAt (18, 50).getBlue());
    CHECK (image.getPixelAt (81, 50).getBlue() > image.getPixelAt (81, 50).getRed());

    // alpha and degenerate input.
    auto faded = blankImage (100, 100);
    {
        juce::Graphics g (faded);
        drawGradientBorder (g, { 20.0f, 20.0f, 60.0f, 60.0f }, 8.0f, 2.0f, cfg::Gradient {}, 0.0f, 0.5f);
        drawGradientBorder (g, {}, 8.0f, 2.0f, gradient);
        drawGradientBorder (g, { 20.0f, 20.0f, 60.0f, 60.0f }, 8.0f, 0.0f, gradient);
    }
    CHECK_EQ (alphaAt (faded, 50, 50), 0);
    CHECK (alphaAt (faded, 19, 50) > 0);
    CHECK (alphaAt (faded, 19, 50) < 255);
    CHECK_EQ (alphaAt (faded, 19, 19), 0);      // rounded corner stays clear
}

TEST_CASE ("ui/theme/drawSoftShadow falls off outside the rect and leaves the rect clear")
{
    auto image = blankImage (120, 120);

    {
        juce::Graphics g (image);
        drawSoftShadow (g, { 30.0f, 30.0f, 60.0f, 60.0f }, 6.0f, 20, 3, juce::Colours::black);
    }

    CHECK_EQ (alphaAt (image, 60, 60), 0);
    const auto near = alphaAt (image, 28, 60);
    const auto mid = alphaAt (image, 20, 60);
    const auto far = alphaAt (image, 12, 60);
    CHECK_GT (near, mid);
    CHECK_GT (mid, far);
    CHECK_EQ (alphaAt (image, 5, 60), 0);       // beyond the range
    CHECK_LE (near, 255);

    auto none = blankImage (40, 40);
    {
        juce::Graphics g (none);
        drawSoftShadow (g, { 10.0f, 10.0f, 20.0f, 20.0f }, 4.0f, 0, 3, juce::Colours::black);
        drawSoftShadow (g, { 10.0f, 10.0f, 20.0f, 20.0f }, 4.0f, 10, 3, juce::Colours::transparentBlack);
    }
    CHECK_EQ (countOpaquePixels (none), 0);
}

//==============================================================================
// Visual check without the plugin: renders every icon (at 16, 22 and 48 px) plus a framed card with shadow and
// gradient border into a PNG.
TEST_COMMAND ("--icons", "<file.png>  render the icon sheet + border/shadow sample")
{
    const auto file = args.isEmpty() ? juce::File::getCurrentWorkingDirectory().getChildFile ("icons.png")
                                     : juce::File::getCurrentWorkingDirectory().getChildFile (args[0]);
    const Theme theme;
    const int cell = 64, cols = 8;
    const int rows = (kNumIcons + cols - 1) / cols;
    juce::Image image (juce::Image::ARGB, cols * cell * 2, rows * cell + 260, true, juce::SoftwareImageType());

    {
        juce::Graphics g (image);
        g.fillAll (theme.background);

        for (int i = 0; i < kNumIcons; ++i)
        {
            const auto x = (float) ((i % cols) * cell * 2);
            const auto y = (float) ((i / cols) * cell);
            drawIcon (g, (Icon) i, { x + 6.0f, y + 24.0f, 16.0f, 16.0f }, theme.text);
            drawIcon (g, (Icon) i, { x + 28.0f, y + 21.0f, 22.0f, 22.0f }, theme.accent);
            drawIcon (g, (Icon) i, { x + 56.0f, y + 8.0f, 48.0f, 48.0f }, theme.textDim, 2.4f);
            g.setColour (theme.textFaint);
            g.setFont (theme.font (10.0f));
            g.drawText (juce::String (i), juce::Rectangle<float> (x + 4.0f, y + 4.0f, 20.0f, 12.0f),
                        juce::Justification::topLeft);
        }

        const auto frame = juce::Rectangle<float> (60.0f, (float) (rows * cell) + 60.0f, 400.0f, 150.0f);
        drawSoftShadow (g, frame.expanded (2.0f), theme.rounding + 2.0f, theme.shadowRange, theme.shadowPower,
                        theme.shadowColour);
        g.setColour (theme.surface);
        g.fillRoundedRectangle (frame, theme.rounding);
        drawGradientBorder (g, frame, theme.rounding, 2.0f,
                            cfg::Gradient { { juce::Colour (0xee33ccff), juce::Colour (0xee00ff99) }, 45.0f });

        fillPill (g, { 520.0f, (float) (rows * cell) + 60.0f, 120.0f, 26.0f }, theme.moduleBackground);
        g.setColour (theme.text);
        g.setFont (theme.font (13.0f, true));
        g.drawText ("Pro-Q 4", juce::Rectangle<float> (520.0f, (float) (rows * cell) + 60.0f, 120.0f, 26.0f),
                    juce::Justification::centred);
    }

    file.deleteFile();
    juce::FileOutputStream out (file);
    juce::PNGImageFormat png;

    if (! out.openedOk() || ! png.writeImageToStream (image, out))
        return 1;

    std::printf ("wrote %s\n", file.getFullPathName().toRawUTF8());
    return 0;
}

TEST_CASE ("ui/theme/fillPill is fully rounded")
{
    auto image = blankImage (60, 20);

    {
        juce::Graphics g (image);
        fillPill (g, { 0.0f, 0.0f, 60.0f, 20.0f }, juce::Colours::white);
    }

    CHECK_EQ (alphaAt (image, 30, 10), 255);
    CHECK_EQ (alphaAt (image, 0, 0), 0);
    CHECK_EQ (alphaAt (image, 59, 19), 0);
    CHECK (alphaAt (image, 1, 10) > 0);
}
