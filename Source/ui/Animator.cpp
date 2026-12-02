// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Animator.h"
#include "../cfg/KeyNames.h"

#include <cmath>

namespace tr::ui::anim
{

//==============================================================================
Curve Curve::fromConfig (const cfg::Config& config, const juce::String& name)
{
    const auto def = config.getAnimation (name);

    Curve c;
    c.enabled = config.animationsEnabled && def.enabled && def.speed > 0.0f;
    c.durationMs = c.enabled ? def.durationMs() : 0.0;
    c.bezier = cfg::Bezier (config.getBezier (def.bezier));
    c.style = def.style.trim();
    return c;
}

float Curve::progress (double elapsedMs) const noexcept
{
    if (isInstant())
        return 1.0f;

    return (float) juce::jlimit (0.0, 1.0, elapsedMs / durationMs);
}

float Curve::ease (double elapsedMs) const noexcept
{
    const auto p = progress (elapsedMs);

    if (p >= 1.0f)
        return 1.0f;

    return bezier.evaluate (p);
}

//==============================================================================
std::optional<float> parseStyleFraction (const juce::String& style, const juce::String& keyword, float defaultFraction)
{
    auto tokens = juce::StringArray::fromTokens (style.trim().toLowerCase(), " \t", {});
    tokens.removeEmptyStrings();

    if (tokens.isEmpty() || tokens[0] != keyword.toLowerCase())
        return std::nullopt;

    auto fraction = defaultFraction;

    if (tokens.size() > 1)
    {
        const auto number = tokens[1].trimCharactersAtEnd ("%");

        if (number.containsOnly ("0123456789.") && number.isNotEmpty())
            fraction = number.getFloatValue() / 100.0f;
    }

    return juce::jlimit (0.0f, 1.0f, fraction);
}

Slide parseWorkspaceSlide (const juce::String& style, bool involvesSpecial)
{
    const auto kind = style.trim().toLowerCase().upToFirstOccurrenceOf (" ", false, false);

    if (kind == "fade")
        return Slide::none;

    if (kind == "slidevert" || kind == "slidefadevert")
        return Slide::vertical;

    if (kind.isEmpty() || kind == "slide" || kind == "slidefade")
        return involvesSpecial ? Slide::vertical : Slide::horizontal;

    return Slide::none;
}

int slideDirection (wm::WorkspaceId from, wm::WorkspaceId to)
{
    if (to == wm::kSpecialWorkspace)
        return -1;

    if (from == wm::kSpecialWorkspace)
        return 1;

    return to >= from ? 1 : -1;
}

juce::Point<int> slideOffset (Slide slide, int direction, juce::Rectangle<int> monitor)
{
    const auto sign = direction < 0 ? -1 : 1;

    switch (slide)
    {
        case Slide::horizontal: return { sign * monitor.getWidth(), 0 };
        case Slide::vertical:   return { 0, sign * monitor.getHeight() };
        case Slide::none:       break;
    }

    return {};
}

//==============================================================================
float lerp (float a, float b, float t) noexcept
{
    return a + (b - a) * t;
}

juce::Rectangle<float> lerp (juce::Rectangle<float> a, juce::Rectangle<float> b, float t) noexcept
{
    return { lerp (a.getX(), b.getX(), t), lerp (a.getY(), b.getY(), t),
             juce::jmax (0.0f, lerp (a.getWidth(), b.getWidth(), t)),
             juce::jmax (0.0f, lerp (a.getHeight(), b.getHeight(), t)) };
}

juce::Rectangle<float> scaledAboutCentre (juce::Rectangle<float> r, float factor) noexcept
{
    factor = juce::jmax (0.0f, factor);
    return r.withSizeKeepingCentre (r.getWidth() * factor, r.getHeight() * factor);
}

juce::Colour sampleGradient (const cfg::Gradient& g, float position)
{
    const auto n = (int) g.colours.size();

    if (n == 0)
        return juce::Colours::grey;

    if (n == 1)
        return g.colours.front();

    const auto x = juce::jlimit (0.0f, 1.0f, position) * (float) (n - 1);
    const auto i = juce::jlimit (0, n - 2, (int) std::floor (x));
    return g.colours[(size_t) i].interpolatedWith (g.colours[(size_t) i + 1], x - (float) i);
}

cfg::Gradient blendGradients (const cfg::Gradient& a, const cfg::Gradient& b, float t)
{
    t = juce::jlimit (0.0f, 1.0f, t);

    if (t <= 0.0f)
        return a;

    if (t >= 1.0f)
        return b;

    const auto n = juce::jmax ((int) a.colours.size(), (int) b.colours.size(), 1);

    cfg::Gradient result;
    result.colours.clear();

    for (int i = 0; i < n; ++i)
    {
        const auto pos = n > 1 ? (float) i / (float) (n - 1) : 0.0f;
        result.colours.push_back (sampleGradient (a, pos).interpolatedWith (sampleGradient (b, pos), t));
    }

    const auto delta = std::fmod (b.angleDegrees - a.angleDegrees + 540.0f, 360.0f) - 180.0f;
    result.angleDegrees = a.angleDegrees + delta * t;
    return result;
}

cfg::Gradient dimmed (const cfg::Gradient& g, float amount)
{
    amount = juce::jlimit (0.0f, 1.0f, amount);

    if (amount <= 0.0f)
        return g;

    auto result = g;

    for (auto& c : result.colours)
        c = c.withMultipliedBrightness (1.0f - 0.7f * amount);

    return result;
}

float loopAngle (double elapsedMs, double periodMs) noexcept
{
    if (periodMs <= 0.0)
        return 0.0f;

    auto phase = std::fmod (elapsedMs, periodMs) / periodMs;

    if (phase < 0.0)
        phase += 1.0;

    return (float) (phase * 360.0);
}

//==============================================================================
Clip clipToMonitor (juce::Rectangle<int> frame, juce::Rectangle<int> monitor) noexcept
{
    Clip c;
    const auto visible = frame.getIntersection (monitor);

    if (visible.isEmpty())
        return c;

    c.visible = true;
    c.surface = visible;
    c.virtualFrame = frame.translated (-visible.getX(), -visible.getY());
    return c;
}

juce::Rectangle<int> toPixels (juce::Rectangle<float> r) noexcept
{
    return { juce::roundToInt (r.getX()), juce::roundToInt (r.getY()),
             juce::jmax (0, juce::roundToInt (r.getWidth())), juce::jmax (0, juce::roundToInt (r.getHeight())) };
}

//==============================================================================
void RectAnimation::jumpTo (juce::Rectangle<float> r) noexcept
{
    from = to = r;
    running = false;
    initialised = true;
}

void RectAnimation::animate (juce::Rectangle<float> start, juce::Rectangle<float> target, double nowMs,
                             const Curve& c)
{
    if (c.isInstant() || start == target)
    {
        jumpTo (target);
        return;
    }

    from = start;
    to = target;
    startMs = nowMs;
    curve = c;
    running = true;
    initialised = true;
}

void RectAnimation::animateTo (juce::Rectangle<float> target, double nowMs, const Curve& c)
{
    if (! initialised)
    {
        jumpTo (target);
        return;
    }

    if (target == to && isRunning (nowMs))
        return;

    animate (valueAt (nowMs), target, nowMs, c);
}

juce::Rectangle<float> RectAnimation::valueAt (double nowMs) const noexcept
{
    if (! running)
        return to;

    const auto elapsed = nowMs - startMs;

    if (curve.progress (elapsed) >= 1.0f)
        return to;

    return lerp (from, to, curve.ease (elapsed));
}

bool RectAnimation::isRunning (double nowMs) const noexcept
{
    return running && curve.progress (nowMs - startMs) < 1.0f;
}

//==============================================================================
void ValueAnimation::jumpTo (float v) noexcept
{
    from = to = v;
    running = false;
}

void ValueAnimation::animateTo (float target, double nowMs, const Curve& c)
{
    if (target == to && isRunning (nowMs))
        return;

    const auto current = valueAt (nowMs);

    if (c.isInstant() || juce::approximatelyEqual (current, target))
    {
        jumpTo (target);
        return;
    }

    from = current;
    to = target;
    startMs = nowMs;
    curve = c;
    running = true;
}

float ValueAnimation::valueAt (double nowMs) const noexcept
{
    if (! running)
        return to;

    const auto elapsed = nowMs - startMs;

    if (curve.progress (elapsed) >= 1.0f)
        return to;

    return lerp (from, to, curve.ease (elapsed));
}

bool ValueAnimation::isRunning (double nowMs) const noexcept
{
    return running && curve.progress (nowMs - startMs) < 1.0f;
}

//==============================================================================
bool Throttle::tryRun (double nowMs) noexcept
{
    if (nowMs - last < interval)
        return false;

    last = nowMs;
    return true;
}

bool WheelGate::feed (int delta, double nowMs, double delayMs) noexcept
{
    if (delta == 0)
        return false;

    const auto sign = delta > 0 ? 1 : -1;

    if (sign != direction || nowMs - lastEvent >= kGestureGapMs)
    {
        direction = sign;
        accumulated = 0;
    }

    lastEvent = nowMs;
    accumulated += std::abs (delta);

    if (accumulated < kNotch)
        return false;

    // A notch is used up whether it fires or falls into the delay, so a long swipe fires again only after the
    // delay plus another full notch.
    accumulated = 0;

    if (nowMs - lastFire < delayMs)
        return false;

    lastFire = nowMs;
    return true;
}

//==============================================================================
int borderEdgesAt (juce::Rectangle<int> frame, juce::Point<int> p, int grab) noexcept
{
    grab = juce::jmax (1, grab);

    if (frame.isEmpty() || frame.contains (p) || ! frame.expanded (grab).contains (p))
        return edgeNone;

    int edges = edgeNone;

    if (p.x < frame.getX())             edges |= edgeLeft;
    else if (p.x >= frame.getRight())   edges |= edgeRight;

    if (p.y < frame.getY())             edges |= edgeTop;
    else if (p.y >= frame.getBottom())  edges |= edgeBottom;

    // Outside one side only: near the ends of that side counts as the corner (easier to grab).
    if (edges == edgeLeft || edges == edgeRight)
    {
        if (p.y < frame.getY() + grab)              edges |= edgeTop;
        else if (p.y >= frame.getBottom() - grab)   edges |= edgeBottom;
    }
    else if (edges == edgeTop || edges == edgeBottom)
    {
        if (p.x < frame.getX() + grab)              edges |= edgeLeft;
        else if (p.x >= frame.getRight() - grab)    edges |= edgeRight;
    }

    return edges;
}

int nearestCornerEdges (juce::Rectangle<int> frame, juce::Point<int> p) noexcept
{
    const auto centre = frame.getCentre();
    return (p.x < centre.x ? edgeLeft : edgeRight) | (p.y < centre.y ? edgeTop : edgeBottom);
}

juce::Rectangle<int> resizeFromEdges (juce::Rectangle<int> start, int edges, juce::Point<int> delta,
                                      juce::Point<int> minSize) noexcept
{
    auto l = start.getX(), r = start.getRight(), t = start.getY(), b = start.getBottom();
    const auto minW = juce::jmax (0, minSize.x), minH = juce::jmax (0, minSize.y);

    if ((edges & edgeLeft) != 0)        l = juce::jmin (l + delta.x, r - minW);
    else if ((edges & edgeRight) != 0)  r = juce::jmax (r + delta.x, l + minW);

    if ((edges & edgeTop) != 0)         t = juce::jmin (t + delta.y, b - minH);
    else if ((edges & edgeBottom) != 0) b = juce::jmax (b + delta.y, t + minH);

    return juce::Rectangle<int>::leftTopRightBottom (l, t, r, b);
}

//==============================================================================
juce::String comboText (const cfg::Bind& bind)
{
    juce::String key;

    if (bind.keyCode >= 0x10000 || bind.keyName.isEmpty() || bind.keyName.startsWithIgnoreCase ("code:"))
        key = cfg::keyCodeToDisplayName (bind.keyCode);
    else
        key = bind.keyName.toUpperCase();

    const auto mods = cfg::modifiersToDisplayString (bind.mods);
    return mods.isEmpty() ? key : mods + " + " + key;
}

std::vector<SplashHint> splashHints (const std::vector<cfg::Bind>& binds)
{
    auto find = [&binds] (const juce::String& dispatcher, const juce::String& firstArg) -> const cfg::Bind*
    {
        for (const auto& b : binds)
        {
            if (b.type == "bindm" || b.dispatcher != dispatcher)
                continue;

            const auto arg = b.args.trim().upToFirstOccurrenceOf (" ", false, false).toLowerCase();

            if (arg == firstArg)
                return &b;
        }

        return nullptr;
    };

    std::vector<SplashHint> hints;

    if (const auto* b = find ("exec", "launcher"))
        hints.push_back ({ comboText (*b), "open the launcher" });
    else
        hints.push_back ({ "+", "in the bar opens the launcher" });

    if (const auto* b = find ("exec", "help"))
        hints.push_back ({ comboText (*b), "keybinds" });
    else if (const auto* c = find ("exec", "config"))
        hints.push_back ({ comboText (*c), "edit the config" });
    else
        hints.push_back ({ "?", "in the bar shows the keybinds" });

    return hints;
}

} // namespace tr::ui::anim
