// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Pure math behind the DesktopView (docs/SPEC.md 8.2): animation curves resolved from the config, rect/value
// animations, popin/slide/border helpers, clipping of sliding frames to the monitor, floating border-resize math and
// the splash hints. No components and no native windows, so everything here is unit-tested (Tests/unit/ui).

#include "../cfg/Bezier.h"
#include "../wm/WmTypes.h"

namespace tr::ui::anim
{

//==============================================================================
/** One resolved Hyprland animation ("windowsIn", "border", ...): enabled, duration, bezier and style. */
struct Curve
{
    bool enabled = false;
    double durationMs = 0.0;
    cfg::Bezier bezier;
    juce::String style;

    /** Config::getAnimation (name) + its bezier; animations:enabled = false or speed 0 gives an instant curve. */
    static Curve fromConfig (const cfg::Config&, const juce::String& name);

    bool isInstant() const noexcept                 { return ! enabled || durationMs <= 0.0; }
    /** Linear progress 0..1 after elapsedMs (1 for instant curves). */
    float progress (double elapsedMs) const noexcept;
    /** Eased progress (may overshoot 0..1 with overshooting beziers). */
    float ease (double elapsedMs) const noexcept;
};

/** "popin 87%" -> 0.87 for keyword "popin"; defaultFraction if the keyword is there without a percentage; nullopt if
    the style is a different one. Clamped to 0..1. */
std::optional<float> parseStyleFraction (const juce::String& style, const juce::String& keyword, float defaultFraction);

enum class Slide { none, horizontal, vertical };

/** workspaces style: "slide" / "slidefade" / empty (Hyprland's default) -> horizontal, "slidevert" / "slidefadevert"
    -> vertical, "fade" and unknown styles -> none (native windows can't fade). Transitions that show or hide the
    special workspace slide vertically for "slide" (Hyprland's scratchpad drops in from the top). */
Slide parseWorkspaceSlide (const juce::String& style, bool involvesSpecial);

/** +1 = the new workspace enters from the right/bottom (higher id), -1 = from the left/top. Showing the special
    workspace enters from the top (-1), hiding it from the bottom (+1). */
int slideDirection (wm::WorkspaceId from, wm::WorkspaceId to);

/** Offset at which the INCOMING workspace starts (it animates to 0); the outgoing one animates to -offset. */
juce::Point<int> slideOffset (Slide, int direction, juce::Rectangle<int> monitor);

//==============================================================================
juce::Rectangle<float> lerp (juce::Rectangle<float> a, juce::Rectangle<float> b, float t) noexcept;
float lerp (float a, float b, float t) noexcept;

/** r scaled about its centre (popin start rect / windowsOut ring). */
juce::Rectangle<float> scaledAboutCentre (juce::Rectangle<float> r, float factor) noexcept;

/** Colour of a gradient at position 0..1 (evenly spaced stops). */
juce::Colour sampleGradient (const cfg::Gradient&, float position);

/** Crossfade between two gradients (t = 0 -> a, 1 -> b): max(na, nb) evenly spaced stops, angle interpolated along
    the shorter way. */
cfg::Gradient blendGradients (const cfg::Gradient& a, const cfg::Gradient& b, float t);

/** Darkens every colour (inactive dim), amount 0..1. */
cfg::Gradient dimmed (const cfg::Gradient&, float amount);

/** borderangle "loop": continuous rotation, one turn per period. Returns 0..360. */
float loopAngle (double elapsedMs, double periodMs) noexcept;

//==============================================================================
/** A frame whose animated rect may leave the monitor: the native surface gets the visible part, the content the full
    rect relative to that surface (so it slides instead of squashing). */
struct Clip
{
    juce::Rectangle<int> surface;           // in monitor coordinates (empty = nothing visible)
    juce::Rectangle<int> virtualFrame;      // full frame relative to 'surface'
    bool visible = false;
};

Clip clipToMonitor (juce::Rectangle<int> frame, juce::Rectangle<int> monitor) noexcept;

/** Rounds an animated rect to pixels without letting the size jitter (position and size rounded separately). */
juce::Rectangle<int> toPixels (juce::Rectangle<float>) noexcept;

//==============================================================================
/** Animates a rectangle from its current value to a target with a Curve. Times are in ms (any monotonic clock). */
class RectAnimation
{
public:
    void jumpTo (juce::Rectangle<float>) noexcept;
    /** Starts from the current value at nowMs. Re-targeting to the same target keeps the running animation. */
    void animateTo (juce::Rectangle<float> target, double nowMs, const Curve&);
    void animate (juce::Rectangle<float> from, juce::Rectangle<float> to, double nowMs, const Curve&);

    juce::Rectangle<float> valueAt (double nowMs) const noexcept;
    juce::Rectangle<float> getTarget() const noexcept       { return to; }
    bool isRunning (double nowMs) const noexcept;
    bool hasValue() const noexcept                          { return initialised; }

private:
    juce::Rectangle<float> from, to;
    double startMs = 0.0;
    Curve curve;
    bool running = false, initialised = false;
};

/** Same for one float (border colour crossfade, alphas). */
class ValueAnimation
{
public:
    explicit ValueAnimation (float initial = 0.0f) noexcept : from (initial), to (initial) {}

    void jumpTo (float) noexcept;
    void animateTo (float target, double nowMs, const Curve&);
    float valueAt (double nowMs) const noexcept;
    float getTarget() const noexcept                        { return to; }
    bool isRunning (double nowMs) const noexcept;

private:
    float from, to;
    double startMs = 0.0;
    Curve curve;
    bool running = false;
};

/** At most one run per interval (fitEditor during live split drags). */
class Throttle
{
public:
    explicit Throttle (double intervalMs) noexcept : interval (intervalMs) {}
    /** True (and remembers nowMs) if the last accepted run is at least one interval ago. */
    bool tryRun (double nowMs) noexcept;
    void reset() noexcept                                   { last = -1.0e12; }

private:
    double interval;
    double last = -1.0e12;
};

/** Mouse-wheel binds (workspace e+1 on ALT + wheel): wheel deltas add up per direction until a full notch
    (WHEEL_DELTA = 120), so touchpads and smooth wheels that send many small steps act like one notch, and at most one
    bind fires per binds:scroll_event_delay (Hyprland's guard against one swipe skipping several workspaces). */
class WheelGate
{
public:
    /** Feeds one wheel message (raw delta, sign = direction); true if the bind should fire for it. */
    bool feed (int delta, double nowMs, double delayMs) noexcept;

    static constexpr int kNotch = 120;
    static constexpr double kGestureGapMs = 500.0;     // a pause this long ends a gesture: partial steps are dropped

private:
    int direction = 0, accumulated = 0;
    double lastEvent = -1.0e12, lastFire = -1.0e12;
};

//==============================================================================
/** Edge mask for border resizing. */
enum Edge : int
{
    edgeNone = 0,
    edgeLeft = 1,
    edgeRight = 2,
    edgeTop = 4,
    edgeBottom = 8
};

/** resize_on_border: edges of 'frame' that p grabs when it lies outside the frame but within 'grab' px of it (the
    border ring + extend_border_grab_area). Corners give two edges. 0 if inside the frame or too far away. */
int borderEdgesAt (juce::Rectangle<int> frame, juce::Point<int> p, int grab) noexcept;

/** resizewindow on a floating window: the two edges of the corner nearest to p. */
int nearestCornerEdges (juce::Rectangle<int> frame, juce::Point<int> p) noexcept;

/** Moves the given edges of 'start' by delta, keeping the opposite edges fixed and the size >= minSize. */
juce::Rectangle<int> resizeFromEdges (juce::Rectangle<int> start, int edges, juce::Point<int> delta,
                                      juce::Point<int> minSize) noexcept;

//==============================================================================
struct SplashHint
{
    juce::String combo;     // "ALT + RETURN"
    juce::String text;      // "open the launcher"
};

/** Two hint lines from the actual binds: the first bind of "exec launcher" and of "exec help" (falls back to other
    useful binds, or to the bar buttons when nothing is bound). */
std::vector<SplashHint> splashHints (const std::vector<cfg::Bind>&);

/** "ALT + RETURN" for a bind (modifiers + key display name). */
juce::String comboText (const cfg::Bind&);

} // namespace tr::ui::anim
