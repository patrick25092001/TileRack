// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Theme.h"

#include <cmath>
#include <mutex>

namespace tr::ui
{

//==============================================================================
namespace
{
    /** Typeface availability, checked once per name (enumerating the system fonts is slow). */
    bool isTypefaceInstalled (const juce::String& name)
    {
        static std::mutex lock;
        static std::optional<juce::StringArray> installed;
        static std::map<juce::String, bool> cache;

        const std::lock_guard<std::mutex> guard (lock);

        if (auto it = cache.find (name); it != cache.end())
            return it->second;

        if (! installed.has_value())
            installed = juce::Font::findAllTypefaceNames();

        const auto found = installed->contains (name, true);
        cache[name] = found;
        return found;
    }

    juce::String resolveMonospace (const juce::String& wanted)
    {
        if (wanted.isNotEmpty() && isTypefaceInstalled (wanted))
            return wanted;

        if (isTypefaceInstalled ("Consolas"))
            return "Consolas";

        return juce::Font::getDefaultMonospacedFontName();
    }

    juce::String resolveProportional()
    {
        if (isTypefaceInstalled ("Segoe UI"))
            return "Segoe UI";

        return juce::Font::getDefaultSansSerifFontName();
    }
}

juce::Font Theme::font (float height, bool bold) const
{
    return juce::Font (juce::FontOptions (resolveMonospace (fontName), height,
                                          bold ? juce::Font::bold : juce::Font::plain));
}

juce::Font Theme::textFont (float height, bool bold) const
{
    return juce::Font (juce::FontOptions (resolveProportional(), height,
                                          bold ? juce::Font::bold : juce::Font::plain));
}

Theme Theme::fromConfig (const cfg::Config& c)
{
    Theme t;

    t.activeBorder = c.activeBorder;
    t.inactiveBorder = c.inactiveBorder;
    t.groupActive = c.groupActive;
    t.groupInactive = c.groupInactive;

    // Accents are used for text, dots and fills, so they are made opaque (border colours usually carry alpha).
    if (! c.activeBorder.colours.empty())
    {
        t.accent = c.activeBorder.colours[0].withAlpha (1.0f);
        t.accent2 = c.activeBorder.colours.size() > 1 ? c.activeBorder.colours[1].withAlpha (1.0f) : t.accent;
    }

    t.background = c.backgroundColour;
    t.barBackground = c.backgroundColour.withAlpha ((juce::uint8) 0xcc);

    t.rounding = juce::jmax (0.0f, c.rounding);
    t.borderSize = juce::jmax (0, c.borderSize);
    t.gapsIn = juce::jmax (0, c.gapsIn);
    t.gapsOut = juce::jmax (0, c.gapsOut);

    t.titlebars = c.titlebars;
    t.titlebarHeight = juce::jmax (0, c.titlebarHeight);
    t.groupbar = c.groupbarEnabled;
    t.groupbarHeight = juce::jmax (0, c.groupbarHeight);

    t.barEnabled = c.barEnabled;
    t.barHeight = juce::jmax (0, c.barHeight);
    t.barAtTop = ! c.barPosition.trim().equalsIgnoreCase ("bottom");

    t.shadows = c.shadowEnabled;
    t.shadowRange = juce::jmax (0, c.shadowRange);
    t.shadowPower = juce::jlimit (1, 4, c.shadowRenderPower);
    t.shadowColour = c.shadowColour;
    t.inactiveDim = juce::jlimit (0.0f, 1.0f, c.inactiveDim);

    t.fontName = c.uiFont.trim().unquoted().trim();

    if (t.fontName.isEmpty())
        t.fontName = "Cascadia Mono";

    return t;
}

//==============================================================================
// Icons are designed on a 24 x 24 grid (2 units of padding, like common line-icon sets) and normalised to 0..1.
namespace
{
    struct IconBuilder
    {
        IconShape shape;

        juce::Path& s() { return shape.stroke; }

        void line (float x0, float y0, float x1, float y1)
        {
            shape.stroke.startNewSubPath (x0, y0);
            shape.stroke.lineTo (x1, y1);
        }

        void polyline (std::initializer_list<juce::Point<float>> points, bool closed = false)
        {
            auto first = true;

            for (auto p : points)
            {
                if (first)
                    shape.stroke.startNewSubPath (p);
                else
                    shape.stroke.lineTo (p);

                first = false;
            }

            if (closed)
                shape.stroke.closeSubPath();
        }

        void roundedRect (float x, float y, float w, float h, float r)
        {
            shape.stroke.addRoundedRectangle (x, y, w, h, r);
        }

        void circle (float cx, float cy, float r)
        {
            shape.stroke.addEllipse (cx - r, cy - r, r * 2.0f, r * 2.0f);
        }

        void dot (float cx, float cy, float r)
        {
            shape.fill.addEllipse (cx - r, cy - r, r * 2.0f, r * 2.0f);
        }

        /** Arc around (cx, cy); angles in radians, 0 = 12 o'clock, clockwise (JUCE convention). */
        void arc (float cx, float cy, float r, float from, float to)
        {
            shape.stroke.addCentredArc (cx, cy, r, r, 0.0f, from, to, true);
        }

        IconShape finish()
        {
            const auto t = juce::AffineTransform::scale (1.0f / 24.0f);
            shape.stroke.applyTransform (t);
            shape.fill.applyTransform (t);
            return std::move (shape);
        }
    };

    using P = juce::Point<float>;
    constexpr float pi = juce::MathConstants<float>::pi;

    void plug (IconBuilder& b)
    {
        b.line (9.5f, 3.0f, 9.5f, 8.0f);
        b.line (14.5f, 3.0f, 14.5f, 8.0f);
        b.s().startNewSubPath (6.0f, 8.0f);
        b.s().lineTo (18.0f, 8.0f);
        b.s().lineTo (18.0f, 11.0f);
        b.s().quadraticTo (18.0f, 16.5f, 12.0f, 16.5f);
        b.s().quadraticTo (6.0f, 16.5f, 6.0f, 11.0f);
        b.s().closeSubPath();
        b.line (12.0f, 16.5f, 12.0f, 21.0f);
    }

    juce::Path starPath()
    {
        juce::Path p;
        p.addStar ({ 12.0f, 12.6f }, 5, 4.3f, 9.6f, 0.0f);
        return p.createPathWithRoundedCorners (1.2f);
    }

    IconShape makeIcon (Icon icon)
    {
        IconBuilder b;

        switch (icon)
        {
            case Icon::power:
                b.arc (12.0f, 13.0f, 8.0f, 0.75f, 2.0f * pi - 0.75f);
                b.line (12.0f, 3.0f, 12.0f, 11.5f);
                break;

            case Icon::close:
                b.line (6.0f, 6.0f, 18.0f, 18.0f);
                b.line (18.0f, 6.0f, 6.0f, 18.0f);
                break;

            case Icon::floating:
                b.roundedRect (8.0f, 9.0f, 13.0f, 11.0f, 2.0f);
                b.s().startNewSubPath (8.0f, 15.0f);
                b.s().lineTo (5.0f, 15.0f);
                b.s().quadraticTo (3.0f, 15.0f, 3.0f, 13.0f);
                b.s().lineTo (3.0f, 6.0f);
                b.s().quadraticTo (3.0f, 4.0f, 5.0f, 4.0f);
                b.s().lineTo (14.0f, 4.0f);
                b.s().quadraticTo (16.0f, 4.0f, 16.0f, 6.0f);
                b.s().lineTo (16.0f, 9.0f);
                break;

            case Icon::fullscreen:
                b.s().startNewSubPath (3.0f, 8.0f);  b.s().lineTo (3.0f, 5.0f);   b.s().quadraticTo (3.0f, 3.0f, 5.0f, 3.0f);    b.s().lineTo (8.0f, 3.0f);
                b.s().startNewSubPath (16.0f, 3.0f); b.s().lineTo (19.0f, 3.0f);  b.s().quadraticTo (21.0f, 3.0f, 21.0f, 5.0f);  b.s().lineTo (21.0f, 8.0f);
                b.s().startNewSubPath (21.0f, 16.0f); b.s().lineTo (21.0f, 19.0f); b.s().quadraticTo (21.0f, 21.0f, 19.0f, 21.0f); b.s().lineTo (16.0f, 21.0f);
                b.s().startNewSubPath (8.0f, 21.0f); b.s().lineTo (5.0f, 21.0f);  b.s().quadraticTo (3.0f, 21.0f, 3.0f, 19.0f);  b.s().lineTo (3.0f, 16.0f);
                break;

            case Icon::maximize:
                b.roundedRect (4.0f, 4.0f, 16.0f, 16.0f, 2.5f);
                b.line (4.0f, 9.0f, 20.0f, 9.0f);
                break;

            case Icon::plus:
                b.line (12.0f, 5.0f, 12.0f, 19.0f);
                b.line (5.0f, 12.0f, 19.0f, 12.0f);
                break;

            case Icon::gear:
            {
                constexpr int teeth = 8;
                constexpr float rOut = 9.5f, rIn = 7.0f;
                const auto step = 2.0f * pi / (float) teeth;
                juce::Path cog;

                for (int k = 0; k < teeth; ++k)
                {
                    const auto c = (float) k * step;
                    const P pts[] = { P (12.0f, 12.0f).getPointOnCircumference (rIn,  c - 0.30f),
                                      P (12.0f, 12.0f).getPointOnCircumference (rOut, c - 0.16f),
                                      P (12.0f, 12.0f).getPointOnCircumference (rOut, c + 0.16f),
                                      P (12.0f, 12.0f).getPointOnCircumference (rIn,  c + 0.30f) };

                    for (int i = 0; i < 4; ++i)
                    {
                        if (k == 0 && i == 0)
                            cog.startNewSubPath (pts[i]);
                        else
                            cog.lineTo (pts[i]);
                    }
                }

                cog.closeSubPath();
                b.s().addPath (cog.createPathWithRoundedCorners (0.8f));
                b.circle (12.0f, 12.0f, 3.0f);
                break;
            }

            case Icon::help:
                b.circle (12.0f, 12.0f, 9.5f);
                b.s().startNewSubPath (9.3f, 9.4f);
                b.s().quadraticTo (9.6f, 6.8f, 12.1f, 6.8f);
                b.s().quadraticTo (14.8f, 6.8f, 14.8f, 9.3f);
                b.s().quadraticTo (14.8f, 11.1f, 12.0f, 12.2f);
                b.s().lineTo (12.0f, 13.6f);
                b.dot (12.0f, 17.0f, 1.15f);
                break;

            case Icon::rack:
                b.roundedRect (3.0f, 3.0f, 18.0f, 5.0f, 1.5f);
                b.roundedRect (3.0f, 9.5f, 18.0f, 5.0f, 1.5f);
                b.roundedRect (3.0f, 16.0f, 18.0f, 5.0f, 1.5f);
                b.dot (6.5f, 5.5f, 0.95f);
                b.dot (6.5f, 12.0f, 0.95f);
                b.dot (6.5f, 18.5f, 0.95f);
                b.line (14.0f, 5.5f, 17.5f, 5.5f);
                b.line (14.0f, 12.0f, 17.5f, 12.0f);
                b.line (14.0f, 18.5f, 17.5f, 18.5f);
                break;

            case Icon::search:
                b.circle (10.5f, 10.5f, 6.5f);
                b.line (15.5f, 15.5f, 20.5f, 20.5f);
                break;

            case Icon::warning:
            {
                juce::Path tri;
                tri.addTriangle (12.0f, 3.0f, 22.0f, 20.5f, 2.0f, 20.5f);
                b.s().addPath (tri.createPathWithRoundedCorners (2.0f));
                b.line (12.0f, 9.0f, 12.0f, 13.5f);
                b.dot (12.0f, 16.9f, 1.1f);
                break;
            }

            case Icon::group:
                b.roundedRect (3.0f, 8.0f, 18.0f, 12.5f, 2.0f);
                b.s().startNewSubPath (3.5f, 8.0f);
                b.s().lineTo (3.5f, 5.5f);
                b.s().quadraticTo (3.5f, 4.0f, 5.0f, 4.0f);
                b.s().lineTo (9.5f, 4.0f);
                b.s().quadraticTo (11.0f, 4.0f, 11.0f, 5.5f);
                b.s().lineTo (11.0f, 8.0f);
                b.s().startNewSubPath (13.0f, 8.0f);
                b.s().lineTo (13.0f, 6.0f);
                b.s().quadraticTo (13.0f, 5.0f, 14.0f, 5.0f);
                b.s().lineTo (19.0f, 5.0f);
                b.s().quadraticTo (20.0f, 5.0f, 20.0f, 6.0f);
                b.s().lineTo (20.0f, 8.0f);
                break;

            case Icon::learn:
                b.circle (11.0f, 13.0f, 7.0f);
                b.line (11.0f, 13.0f, 7.4f, 9.4f);
                b.arc (11.0f, 13.0f, 10.0f, 0.35f, 1.15f);
                b.arc (11.0f, 13.0f, 12.0f, 0.45f, 1.05f);
                break;

            case Icon::chevronLeft:   b.polyline ({ P (15.0f, 6.0f), P (9.0f, 12.0f), P (15.0f, 18.0f) }); break;
            case Icon::chevronRight:  b.polyline ({ P (9.0f, 6.0f), P (15.0f, 12.0f), P (9.0f, 18.0f) }); break;
            case Icon::chevronUp:     b.polyline ({ P (6.0f, 15.0f), P (12.0f, 9.0f), P (18.0f, 15.0f) }); break;
            case Icon::chevronDown:   b.polyline ({ P (6.0f, 9.0f), P (12.0f, 15.0f), P (18.0f, 9.0f) }); break;

            case Icon::grip:
                for (auto x : { 9.0f, 15.0f })
                    for (auto y : { 6.0f, 12.0f, 18.0f })
                        b.dot (x, y, 1.5f);
                break;

            case Icon::serial:
                b.roundedRect (2.0f, 9.5f, 5.0f, 5.0f, 1.2f);
                b.roundedRect (9.5f, 9.5f, 5.0f, 5.0f, 1.2f);
                b.roundedRect (17.0f, 9.5f, 5.0f, 5.0f, 1.2f);
                b.line (7.0f, 12.0f, 9.5f, 12.0f);
                b.line (14.5f, 12.0f, 17.0f, 12.0f);
                break;

            case Icon::parallel:
                b.line (2.5f, 12.0f, 21.5f, 12.0f);
                b.s().startNewSubPath (6.0f, 12.0f);
                b.s().quadraticTo (8.0f, 5.5f, 11.0f, 5.5f);
                b.s().lineTo (13.0f, 5.5f);
                b.s().quadraticTo (16.0f, 5.5f, 18.0f, 12.0f);
                b.s().startNewSubPath (6.0f, 12.0f);
                b.s().quadraticTo (8.0f, 18.5f, 11.0f, 18.5f);
                b.s().lineTo (13.0f, 18.5f);
                b.s().quadraticTo (16.0f, 18.5f, 18.0f, 12.0f);
                break;

            case Icon::workspaces:
                b.roundedRect (3.0f, 3.0f, 8.0f, 8.0f, 1.8f);
                b.roundedRect (13.0f, 3.0f, 8.0f, 8.0f, 1.8f);
                b.roundedRect (3.0f, 13.0f, 8.0f, 8.0f, 1.8f);
                b.roundedRect (13.0f, 13.0f, 8.0f, 8.0f, 1.8f);
                break;

            case Icon::wired:   // two sources patched into one node
                b.circle (5.0f, 6.0f, 2.6f);
                b.circle (5.0f, 18.0f, 2.6f);
                b.circle (19.0f, 12.0f, 2.6f);
                b.s().startNewSubPath (7.6f, 6.0f);
                b.s().cubicTo (12.5f, 6.0f, 11.5f, 12.0f, 16.4f, 12.0f);
                b.s().startNewSubPath (7.6f, 18.0f);
                b.s().cubicTo (12.5f, 18.0f, 11.5f, 12.0f, 16.4f, 12.0f);
                break;

            case Icon::plugin:
                plug (b);
                break;

            case Icon::instrument:
                b.roundedRect (3.0f, 5.0f, 18.0f, 14.0f, 2.0f);
                b.shape.fill.addRoundedRectangle (7.7f, 5.0f, 2.6f, 7.5f, 0.6f);
                b.shape.fill.addRoundedRectangle (13.7f, 5.0f, 2.6f, 7.5f, 0.6f);
                b.line (9.0f, 12.5f, 9.0f, 19.0f);
                b.line (15.0f, 12.5f, 15.0f, 19.0f);
                break;

            case Icon::star:
                b.s().addPath (starPath());
                break;

            case Icon::starFilled:
                b.s().addPath (starPath());
                b.shape.fill.addPath (starPath());
                break;

            case Icon::tempo:
            {
                juce::Path body;
                body.startNewSubPath (9.5f, 3.0f);
                body.lineTo (14.5f, 3.0f);
                body.lineTo (19.0f, 21.0f);
                body.lineTo (5.0f, 21.0f);
                body.closeSubPath();
                b.s().addPath (body.createPathWithRoundedCorners (1.5f));
                b.line (6.5f, 16.0f, 17.5f, 16.0f);
                b.line (12.0f, 16.0f, 17.0f, 6.5f);
                break;
            }

            case Icon::cpu:
                b.roundedRect (6.0f, 6.0f, 12.0f, 12.0f, 2.0f);
                b.roundedRect (9.5f, 9.5f, 5.0f, 5.0f, 0.8f);
                for (auto v : { 9.5f, 14.5f })
                {
                    b.line (v, 2.5f, v, 6.0f);
                    b.line (v, 18.0f, v, 21.5f);
                    b.line (2.5f, v, 6.0f, v);
                    b.line (18.0f, v, 21.5f, v);
                }
                break;

            case Icon::latency:
                b.circle (12.0f, 13.5f, 7.5f);
                b.line (12.0f, 13.5f, 12.0f, 9.5f);
                b.line (12.0f, 13.5f, 14.5f, 15.0f);
                b.line (10.0f, 2.5f, 14.0f, 2.5f);
                b.line (12.0f, 2.5f, 12.0f, 6.0f);
                break;

            case Icon::layoutDwindle:
                b.roundedRect (3.0f, 4.0f, 18.0f, 16.0f, 2.0f);
                b.line (12.0f, 4.0f, 12.0f, 20.0f);
                b.line (12.0f, 12.0f, 21.0f, 12.0f);
                b.line (16.5f, 12.0f, 16.5f, 20.0f);
                break;

            case Icon::layoutMaster:
                b.roundedRect (3.0f, 4.0f, 18.0f, 16.0f, 2.0f);
                b.line (13.0f, 4.0f, 13.0f, 20.0f);
                b.line (13.0f, 9.33f, 21.0f, 9.33f);
                b.line (13.0f, 14.67f, 21.0f, 14.67f);
                break;

            case Icon::sidechain:
                b.line (3.0f, 8.0f, 21.0f, 8.0f);
                b.polyline ({ P (17.5f, 4.5f), P (21.0f, 8.0f), P (17.5f, 11.5f) });
                b.s().startNewSubPath (3.0f, 18.0f);
                b.s().lineTo (9.0f, 18.0f);
                b.s().quadraticTo (13.0f, 18.0f, 13.0f, 14.0f);
                b.s().lineTo (13.0f, 8.0f);
                break;

            case Icon::missing:
                plug (b);
                b.line (3.5f, 3.5f, 20.5f, 20.5f);
                break;
        }

        return b.finish();
    }
}

IconShape getIconShape (Icon icon)
{
    static const auto cache = []
    {
        std::vector<IconShape> shapes;
        shapes.reserve ((size_t) kNumIcons);

        for (int i = 0; i < kNumIcons; ++i)
            shapes.push_back (makeIcon ((Icon) i));

        return shapes;
    }();

    const auto index = (int) icon;
    return juce::isPositiveAndBelow (index, kNumIcons) ? cache[(size_t) index] : IconShape {};
}

void drawIcon (juce::Graphics& g, Icon icon, juce::Rectangle<float> area, juce::Colour colour, float strokeWidth)
{
    if (area.isEmpty())
        return;

    const auto shape = getIconShape (icon);
    const auto size = juce::jmin (area.getWidth(), area.getHeight());
    const auto box = juce::Rectangle<float> (size, size).withCentre (area.getCentre());
    const auto transform = juce::AffineTransform::scale (size).translated (box.getX(), box.getY());

    g.setColour (colour);

    if (! shape.fill.isEmpty())
        g.fillPath (shape.fill, transform);

    if (! shape.stroke.isEmpty())
        g.strokePath (shape.stroke,
                      juce::PathStrokeType (juce::jmax (0.5f, strokeWidth), juce::PathStrokeType::curved,
                                            juce::PathStrokeType::rounded),
                      transform);
}

//==============================================================================
void drawGradientBorder (juce::Graphics& g, juce::Rectangle<float> frame, float radius, float thickness,
                         const cfg::Gradient& gradient, float extraAngleDegrees, float alpha)
{
    if (thickness <= 0.0f || alpha <= 0.0f || frame.isEmpty())
        return;

    radius = juce::jlimit (0.0f, juce::jmin (frame.getWidth(), frame.getHeight()) * 0.5f, radius);
    const auto outer = frame.expanded (thickness);

    juce::Path ring;
    ring.addRoundedRectangle (outer, radius > 0.0f ? radius + thickness : 0.0f);
    ring.addRoundedRectangle (frame, radius);
    ring.setUsingNonZeroWinding (false);

    if (gradient.colours.size() > 1)
    {
        g.setGradientFill (gradient.toColourGradient (outer, extraAngleDegrees));
        g.setOpacity (juce::jlimit (0.0f, 1.0f, alpha));
    }
    else
    {
        g.setColour (gradient.first().withMultipliedAlpha (juce::jlimit (0.0f, 1.0f, alpha)));
    }

    g.fillPath (ring);
}

void drawSoftShadow (juce::Graphics& g, juce::Rectangle<float> rect, float radius, int range, int power,
                     juce::Colour colour)
{
    if (range <= 0 || rect.isEmpty() || colour.getAlpha() == 0)
        return;

    power = juce::jlimit (1, 4, power);
    radius = juce::jlimit (0.0f, juce::jmin (rect.getWidth(), rect.getHeight()) * 0.5f, radius);

    const auto maxAlpha = colour.getFloatAlpha();
    const auto steps = juce::jlimit (1, 24, range);

    // Target opacity of band k (distance (k-1..k) * range/steps from the edge): maxAlpha * (1 - t)^power. Every
    // layer covers the rect grown by its distance, so a point at band k is covered by layers k..steps; choose each
    // layer's alpha so the composited result matches the target: (1 - a_k) = (1 - T_k) / (1 - T_k+1).
    std::vector<float> target ((size_t) steps + 2, 0.0f);

    for (int k = 1; k <= steps; ++k)
    {
        const auto t = ((float) k - 0.5f) / (float) steps;
        target[(size_t) k] = maxAlpha * std::pow (1.0f - t, (float) power);
    }

    juce::Path outside;
    outside.addRectangle (rect.expanded ((float) range + 1.0f));
    outside.addRoundedRectangle (rect, radius);
    outside.setUsingNonZeroWinding (false);

    juce::Graphics::ScopedSaveState state (g);
    g.reduceClipRegion (outside);

    for (int k = steps; k >= 1; --k)
    {
        const auto tk = juce::jmin (0.999f, target[(size_t) k]);
        const auto tNext = juce::jmin (0.999f, target[(size_t) k + 1]);
        const auto a = 1.0f - (1.0f - tk) / (1.0f - tNext);

        if (a <= 0.001f)
            continue;

        const auto grow = (float) range * (float) k / (float) steps;
        g.setColour (colour.withAlpha (juce::jlimit (0.0f, 1.0f, a)));
        g.fillRoundedRectangle (rect.expanded (grow), radius + grow);
    }
}

void fillPill (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour colour)
{
    if (r.isEmpty())
        return;

    g.setColour (colour);
    g.fillRoundedRectangle (r, juce::jmin (r.getWidth(), r.getHeight()) * 0.5f);
}

} // namespace tr::ui
