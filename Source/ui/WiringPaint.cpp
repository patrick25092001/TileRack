// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// The painting half of the wiring editor's canvas.

#include "WiringCanvas.h"

#include <cmath>

namespace tr::ui::wiring
{

using namespace overlay;

namespace
{
    const char* const kPortTexts[] { "audio in", "sidechain", "MIDI in", "audio out", "MIDI out" };

    juce::PathStrokeType roundStroke (float width)
    {
        return { width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded };
    }

    /** Text in a small box, moved into 'limits'. */
    void drawLabel (juce::Graphics& g, const Theme& theme, const juce::Font& font, const juce::String& text, Rect r, Rect limits)
    {
        r = r.constrainedWithin (limits.reduced (2.0f));
        g.setColour (theme.surface.withAlpha (0.96f));
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (theme.surfaceHover.brighter (0.1f));
        g.drawRoundedRectangle (r.reduced (0.5f), 5.0f, 1.0f);
        g.setFont (font);
        g.setColour (theme.text);
        g.drawText (ellipsize (font, text, r.getWidth() - 12.0f), r, juce::Justification::centred, false);
    }
}

void WiringCanvas::paint (juce::Graphics& g)
{
    g.fillAll (theme.surfaceAlt.interpolatedWith (theme.background, 0.6f));

    const auto isVisible = [&] (const Lane& lane)
    {
        const auto r = getLaneBounds (lane.key);
        return ! r.has_value() || (r->getBottom() > -20.0f && r->getY() < (float) getHeight() + 20.0f
                                    && g.getClipBounds().toFloat().intersects (r->expanded (0.0f, 30.0f)));
    };

    if (showsAllTracks())
        for (auto& lane : scene.getLanes())
            if (isVisible (lane))
                paintLane (g, lane);

    paintGrid (g);

    const auto emphasised = getEmphasisedWires();
    const auto isEmphasised = [&] (const RackWire& w) { return std::find (emphasised.begin(), emphasised.end(), w) != emphasised.end(); };
    const auto* wireDrag = std::get_if<WireDrag> (&gesture);
    const auto dimOthers = ! emphasised.empty() || (wireDrag != nullptr && wireDrag->moved);
    const auto clip = g.getClipBounds().toFloat();

    {
        const juce::Graphics::ScopedSaveState saved (g);
        g.reduceClipRegion (getViewArea().toNearestInt());

        for (const auto front : { false, true })
        {
            const auto alpha = front ? 1.0f : (dimOthers ? (showsAllTracks() ? 0.42f : 0.3f) : 0.85f);

            for (auto& lane : scene.getLanes())
                if (! lane.collapsed && isVisible (lane))
                    for (auto& route : lane.routes)
                        if (const RackWire w { lane.key, route.wire }; isEmphasised (w) == front && ! isPickedUp (w))
                            paintWire (g, lane, route, alpha, front);

            for (auto& c : scene.getCrossWires())
                if (isEmphasised (c.wire) == front && ! isPickedUp (c.wire)
                     && view.toScreen (c.route.getBounds()).expanded (12.0f).intersects (clip))
                    paintCrossWire (g, c, alpha, front);
        }

        for (auto& lane : scene.getLanes())
            if (isVisible (lane))
                for (auto& spot : drawOrder (lane))
                    if (const auto box = scene.getBox (spot))
                        if (const auto* info = scene.findInfo (spot))
                            paintNode (g, lane, *box, *info);

        // The state of the wires between the tracks, on top of whatever they pass.
        std::vector<Rect> badges;

        for (auto& c : scene.getCrossWires())
            if (! isPickedUp (c.wire))
                paintStateBadge (g, c, badges);

        if (wireDrag != nullptr && wireDrag->moved)
            paintLooseWire (g, *wireDrag);

        paintPortLabels (g);
    }

    if (showsAllTracks())
    {
        g.setColour (theme.surfaceAlt);
        g.fillRect (getLocalBounds().toFloat().withWidth (getHeaderWidth()));

        for (auto& lane : scene.getLanes())
            if (isVisible (lane))
                paintLaneHeader (g, lane);

        g.setColour (theme.surfaceHover);
        g.fillRect (Rect (getHeaderWidth() - 1.0f, 0.0f, 1.0f, (float) getHeight()));

        if (auto* lane = std::get_if<LaneDrag> (&gesture); lane != nullptr && lane->moved)
            paintLaneDrag (g, *lane);

        if (scene.getRacks().size() <= 1)
            paintAloneHint (g);
    }

    if (showsEmptyHint())
        paintEmptyHint (g);

    paintTooltip (g);
    paintZoom (g);
}

void WiringCanvas::paintGrid (juce::Graphics& g) const
{
    auto step = 24.0f * view.zoom;

    while (step < 16.0f)
        step *= 2.0f;

    juce::RectangleList<float> dots;
    const auto start = [step] (float offset) { return std::fmod (offset, step) - step; };

    for (auto y = start (view.offset.y); y < (float) getHeight() + step; y += step)
        for (auto x = start (view.offset.x); x < (float) getWidth() + step; x += step)
            dots.addWithoutMerging ({ x - 0.7f, y - 0.7f, 1.4f, 1.4f });

    g.setColour (theme.surfaceHover.withAlpha (0.55f));
    g.fillRectList (dots);
}

//== lanes ======================================================================================================
void WiringCanvas::paintLane (juce::Graphics& g, const Lane& lane) const
{
    const auto r = getLaneBounds (lane.key)->withLeft (getHeaderWidth());
    g.setColour (theme.surface.interpolatedWith (lane.colour, 0.065f));
    g.fillRect (r);
    g.setColour (lane.colour.withAlpha (0.22f));
    g.fillRect (r.withHeight (1.0f));
    g.fillRect (r.withTop (r.getBottom() - 1.0f));

    if (lane.info.getNumPlugins() > 0)
        return;

    // To the right of OUT
    const auto* boxes = lane.collapsed ? &lane.pills : &lane.boxes;

    if (const auto* out = findBox (*boxes, NodeRef::out()))
    {
        const auto box = view.toScreen (out->getBounds() + lane.origin);
        const auto font = theme.font (12.0f);
        const auto area = r.withLeft (juce::jmax (r.getX(), box.getRight()) + 34.0f).withTrimmedRight (12.0f);
        g.setFont (font);
        g.setColour (theme.textFaint);
        g.drawText (ellipsize (font, "No plugins yet: the + on the left adds one", area.getWidth()), area, juce::Justification::centredLeft, false);
    }
}

void WiringCanvas::paintLaneHeader (juce::Graphics& g, const Lane& lane) const
{
    const auto r = *getLaneTitle (lane.key);
    const auto isOver = hover.isInHeader() && hover.spot.rack == lane.key;
    const auto isSelf = lane.key == kThisRack;

    g.setColour (theme.surface.interpolatedWith (lane.colour, isOver ? 0.21f : 0.14f));
    g.fillRect (r);
    g.setColour (lane.colour);
    g.fillRect (r.withWidth (5.0f));

    // chevron, buttons
    const auto button = [&] (Hit::Kind kind, auto&& drawSymbol)
    {
        const auto b = *getLaneButton (lane.key, kind);
        const auto over = hover.kind == kind && hover.spot.rack == lane.key;

        if (over)
        {
            g.setColour (theme.text.withAlpha (0.14f));
            g.fillRoundedRectangle (b, 6.0f);
        }

        drawSymbol (b, over ? theme.text : theme.textDim);
    };

    button (Hit::Kind::laneToggle, [&] (Rect b, juce::Colour ink)
            { drawIcon (g, lane.collapsed ? Icon::chevronRight : Icon::chevronDown, Rect (13.0f, 13.0f).withCentre (b.getCentre()), ink, 1.8f); });
    button (Hit::Kind::laneAdd, [&] (Rect b, juce::Colour ink)
            { drawIcon (g, Icon::plus, Rect (14.0f, 14.0f).withCentre (b.getCentre()), ink, 1.8f); });
    button (Hit::Kind::laneMenu, [&] (Rect b, juce::Colour ink)
            {
                g.setColour (ink);

                for (const auto dx : { -5.0f, 0.0f, 5.0f })
                    g.fillEllipse (Rect (3.0f, 3.0f).withCentre (b.getCentre().translated (dx, 0.0f)));
            });

    const auto centreY = getLaneButton (lane.key, Hit::Kind::laneToggle)->getCentreY();
    const auto nameArea = Rect (34.0f, centreY - 10.0f, getLaneButton (lane.key, Hit::Kind::laneAdd)->getX() - 38.0f, 20.0f);
    const auto nameFont = theme.font (13.5f, true);

    if (renameEditor == nullptr || renaming != lane.key)
    {
        g.setFont (nameFont);
        g.setColour (theme.text);
        g.drawText (ellipsize (nameFont, lane.info.name, nameArea.getWidth()), nameArea, juce::Justification::centredLeft, false);
    }

    // below the name, as far as there is room
    const auto font = theme.font (11.0f);
    auto y = centreY + 13.0f;

    const auto nextRow = [&] (float height) -> std::optional<Rect>
    {
        if (y + height > r.getBottom() - 3.0f)
            return std::nullopt;

        const auto row = Rect (34.0f, y, r.getWidth() - 42.0f, height);
        y += height + 3.0f;
        return row;
    };

    const auto plugins = lane.info.getNumPlugins();
    const auto count = juce::String (plugins) + (plugins == 1 ? " plugin" : " plugins");

    if (isSelf)
    {
        if (auto row = nextRow (16.0f))
        {
            const auto badgeFont = theme.font (10.0f, true);
            const auto badge = row->withWidth (textWidth (badgeFont, "THIS RACK") + 14.0f);
            fillPill (g, badge, theme.accent.withAlpha (0.2f));
            g.setColour (theme.accent);
            g.setFont (badgeFont);
            g.drawText ("THIS RACK", badge, juce::Justification::centred, false);
        }
    }

    g.setFont (font);

    if (const auto row = nextRow (15.0f))
    {
        g.setColour (theme.textDim);
        g.drawText (ellipsize (font, count + utf8 (" \xc2\xb7 ") + juce::String (nameOf (lane.info.routing)).toLowerCase(), row->getWidth()),
                    *row, juce::Justification::centredLeft, false);
    }

    if (const auto row = nextRow (15.0f))
    {
        g.setColour (theme.textFaint.interpolatedWith (theme.textDim, 0.5f));
        g.drawText (ellipsize (font, formatLatency (lane.info.totalLatency, lane.info.sampleRate), row->getWidth()), *row, juce::Justification::centredLeft, false);
    }
}

void WiringCanvas::paintLaneDrag (juce::Graphics& g, const LaneDrag& drag) const
{
    const auto* lane = scene.findLane (drag.rack);

    if (lane == nullptr)
        return;

    // where it goes
    std::vector<const Lane*> others;

    for (auto& l : scene.getLanes())
        if (l.key != drag.rack)
            others.push_back (&l);

    if (! others.empty() && drag.index != scene.indexOf (drag.rack))
    {
        const auto index = (size_t) juce::jlimit (0, (int) others.size(), drag.index);
        const auto y = index < others.size() ? getLaneBounds (others[index]->key)->getY() - 7.0f : getLaneBounds (others.back()->key)->getBottom() + 7.0f;
        g.setColour (theme.accent);
        g.fillRoundedRectangle ({ 4.0f, y - 1.5f, (float) getWidth() - 8.0f, 3.0f }, 1.5f);
    }

    // the title follows the mouse
    const auto r = Rect (getHeaderWidth() - 12.0f, 36.0f).withPosition (6.0f, drag.mouse.y - 18.0f);
    drawSoftShadow (g, r, 8.0f, 12, 2, juce::Colours::black.withAlpha (0.55f));
    g.setColour (theme.surface.interpolatedWith (lane->colour, 0.35f));
    g.fillRoundedRectangle (r, 8.0f);
    g.setColour (lane->colour);
    g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.4f);
    const auto font = theme.font (13.5f, true);
    drawIcon (g, Icon::grip, { r.getX() + 9.0f, r.getCentreY() - 7.0f, 14.0f, 14.0f }, theme.textDim, 1.5f);
    g.setFont (font);
    g.setColour (theme.text);
    g.drawText (ellipsize (font, lane->info.name, r.getWidth() - 40.0f), r.withTrimmedLeft (30.0f), juce::Justification::centredLeft, false);
}

//== wires ======================================================================================================
void WiringCanvas::paintWire (juce::Graphics& g, const Lane& lane, const Route& route, float alpha, bool front) const
{
    auto path = route.path;
    path.applyTransform (juce::AffineTransform::translation (lane.origin).followedBy (view.getTransform()));

    const RackWire wire { lane.key, route.wire };
    const auto* drag = std::get_if<NodeDrag> (&gesture);
    const auto isSplice = drag != nullptr && drag->spot.rack == lane.key && drag->splice == route.wire;
    const auto isHot = isSplice || selectedWire == wire || (hover.kind == Hit::Kind::wire && hover.wire == wire);

    // From a chip: like the wires between the tracks.
    std::optional<juce::Colour> cross;

    if (route.wire.from.isRemote())
    {
        const auto state = scene.getCrossState (wire);
        const auto* rack = scene.findRack (route.wire.from.instance);
        cross = rack != nullptr ? scene.colourFor (*rack) : theme.error;

        if (state.has_value() && state->state != CrossWireState::active)
            cross = stateColour (state->state);
    }

    paintCurve (g, path, route.wire.type, view.toScreen (route.points.front() + lane.origin), view.toScreen (route.points.back() + lane.origin),
                alpha, front, isHot, cross);
}

juce::Colour WiringCanvas::stateColour (CrossWireState state) const
{
    switch (state)
    {
        case CrossWireState::late:      return theme.warning;
        case CrossWireState::missing:
        case CrossWireState::loop:      return theme.error;
        case CrossWireState::waiting:
        case CrossWireState::off:       return theme.textDim;
        case CrossWireState::active:    break;
    }

    return theme.accent;
}

void WiringCanvas::paintCrossWire (juce::Graphics& g, const CrossWireView& c, float alpha, bool front) const
{
    auto path = c.route.path;
    path.applyTransform (view.getTransform());

    const auto state = scene.getCrossState (c.wire);
    const auto isOk = ! state.has_value() || state->state == CrossWireState::active;
    const auto colour = isOk ? c.colour : c.colour.interpolatedWith (stateColour (state->state), 0.75f);
    const auto isHot = selectedWire == c.wire || (hover.kind == Hit::Kind::wire && hover.wire == c.wire);

    paintCurve (g, path, c.wire.wire.type, view.toScreen (c.route.points.front()), view.toScreen (c.route.points.back()), alpha, front, isHot, colour);

    if (! isOk)
        return;

    // Which way it goes: an arrow where it has room.
    const auto& points = c.route.points;
    auto nearest = std::numeric_limits<float>::max();
    Point direction (1.0f, 0.0f);

    for (size_t i = 1; i < points.size(); ++i)
    {
        const auto middle = (points[i] + points[i - 1]) * 0.5f;
        const auto length = points[i].getDistanceFrom (points[i - 1]);

        if (const auto d = middle.getDistanceFrom (c.route.middle) - length * 0.5f; length > 1.0f && d < nearest)
        {
            nearest = d;
            direction = (points[i] - points[i - 1]) / length;
        }
    }

    const auto size = juce::jlimit (4.5f, 7.5f, 6.5f * view.zoom);
    const auto tip = view.toScreen (c.route.middle) + direction * size;
    const Point side (-direction.y, direction.x);
    juce::Path arrow;
    arrow.addTriangle (tip, tip - direction * size * 2.0f + side * size, tip - direction * size * 2.0f - side * size);
    g.setColour (theme.background.withMultipliedAlpha (alpha));
    g.strokePath (arrow, roundStroke (3.0f));
    g.setColour (colour.withMultipliedAlpha (alpha));
    g.fillPath (arrow);
}

void WiringCanvas::paintStateBadge (juce::Graphics& g, const CrossWireView& c, std::vector<Rect>& taken) const
{
    const auto state = scene.getCrossState (c.wire);

    if (! state.has_value() || state->state == CrossWireState::active)
        return;

    static const auto textOf = [] (CrossWireState s) -> juce::String
    {
        switch (s)
        {
            case CrossWireState::waiting:   return "no signal";
            case CrossWireState::late:      return "too late";
            case CrossWireState::missing:   return "source gone";
            case CrossWireState::loop:      return "feedback loop";
            case CrossWireState::off:       return "link is off";
            case CrossWireState::active:    break;
        }

        return {};
    };

    const auto font = theme.font (10.5f, true);
    const auto text = textOf (state->state);
    const auto ink = stateColour (state->state);
    auto r = Rect (textWidth (font, text) + 30.0f, 18.0f).withCentre (view.toScreen (c.route.middle));

    // Not on top of the badge of a wire next to it: move along this one.
    const auto isFree = [&] (Rect candidate)
    {
        return std::none_of (taken.begin(), taken.end(), [&] (const Rect& t) { return t.intersects (candidate); });
    };

    for (size_t i = 1; i < c.route.points.size() && ! isFree (r); ++i)
    {
        const auto a = view.toScreen (c.route.points[i - 1]), b = view.toScreen (c.route.points[i]);
        const auto middle = r.getCentre();

        if (std::abs (a.y - b.y) > 0.5f || std::abs (a.y - middle.y) > 0.5f || (middle.x - a.x) * (middle.x - b.x) > 0.0f)
            continue;

        const auto step = r.getWidth() + 5.0f;
        const auto range = juce::Range<float>::between (a.x, b.x).expanded (-r.getWidth() * 0.5f - 8.0f);

        for (int k = 1; k < 24 && ! isFree (r); ++k)
        {
            const auto x = middle.x + step * (float) (k % 2 == 1 ? (k + 1) / 2 : -k / 2);

            if (range.contains (x) && isFree (r.withCentre ({ x, middle.y })))
                r.setCentre ({ x, middle.y });
        }
    }

    taken.push_back (r);
    fillPill (g, r, theme.background);
    g.setColour (ink.withAlpha (0.8f));
    g.drawRoundedRectangle (r.reduced (0.5f), 9.0f, 1.0f);
    drawIcon (g, state->state == CrossWireState::waiting || state->state == CrossWireState::late ? Icon::latency : Icon::warning,
              Rect (10.0f, 10.0f).withCentre ({ r.getX() + 12.0f, r.getCentreY() }), ink, 1.3f);
    g.setFont (font);
    g.drawText (text, r.withTrimmedLeft (21.0f), juce::Justification::centredLeft, false);
}

void WiringCanvas::paintCurve (juce::Graphics& g, const juce::Path& path, WireType type, Point from, Point to, float alpha,
                               bool front, bool isHot, std::optional<juce::Colour> cross) const
{
    const auto scale = juce::jlimit (0.75f, 1.3f, view.zoom);
    const auto width = ((type == WireType::audio ? 2.6f : (type == WireType::sidechain ? 2.0f : 1.4f)) + (cross.has_value() ? 0.8f : 0.0f)) * scale
                         + (front ? 0.5f : 0.0f);

    const auto halo = cross.has_value() ? *cross
                    : type == WireType::midi ? theme.text : (type == WireType::sidechain ? theme.accent2 : theme.accent);

    if (isHot)
    {
        g.setColour (halo.withAlpha (0.22f));
        g.strokePath (path, roundStroke (width + 8.0f * scale));
    }

    if (cross.has_value())
    {
        // A dark edge keeps it apart from what it crosses.
        g.setColour (theme.background.withAlpha (0.85f * alpha));
        g.strokePath (path, roundStroke (width + 3.0f));
        g.setColour (cross->withMultipliedAlpha (alpha));
    }
    else if (type == WireType::audio)
    {
        g.setGradientFill (juce::ColourGradient (theme.accent.withMultipliedAlpha (alpha), from,
                                                 theme.accent2.withMultipliedAlpha (alpha), to, false));
    }
    else
    {
        g.setColour ((type == WireType::sidechain ? theme.accent2 : (front ? theme.text : theme.textDim)).withMultipliedAlpha (alpha));
    }

    if (type == WireType::sidechain)
    {
        const float dashes[] { 7.0f * scale, 5.5f * scale };
        juce::Path dashed;
        roundStroke (width).createDashedStroke (dashed, path, dashes, 2);
        g.fillPath (dashed);
    }
    else
    {
        g.strokePath (path, roundStroke (width));
    }
}

void WiringCanvas::paintLooseWire (juce::Graphics& g, const WireDrag& drag) const
{
    const auto box = scene.getBox (drag.anchor.spot);

    if (! box.has_value())
        return;

    auto end = view.toCanvas (drag.mouse);

    if (drag.wire.has_value() && drag.target.has_value())
        if (const auto target = scene.getBox (drag.target->spot))
            end = target->getPortPosition (drag.target->port);

    const auto start = box->getPortPosition (drag.anchor.port);
    const auto fromOutput = isOutput (drag.anchor.port);
    auto path = fromOutput ? looseWire (start, end) : looseWire (end, start);
    std::optional<juce::Colour> cross;

    if (drag.wire.has_value())
    {
        const auto source = scene.getSource (*drag.wire);
        const auto* lane = scene.findLane (drag.wire->rack);

        if (source.rack != drag.wire->rack)
        {
            cross = scene.findLane (source.rack)->colour;
        }
        else if (lane != nullptr && ! lane->collapsed)
        {
            // Where it will run once it is connected.
            if (const auto preview = routeWires (lane->boxes, { drag.wire->wire }); ! preview.empty())
            {
                path = preview.front().path;
                path.applyTransform (juce::AffineTransform::translation (lane->origin));
            }
        }
    }
    else if (showsAllTracks())
    {
        // Over another track it already looks like a wire between tracks.
        const auto y = view.toCanvas (drag.mouse).y;

        for (auto& lane : scene.getLanes())
            if (lane.key != drag.anchor.spot.rack && y > lane.top && y < lane.top + lane.height)
                cross = scene.findLane (fromOutput ? drag.anchor.spot.rack : lane.key)->colour;
    }

    path.applyTransform (view.getTransform());

    const auto type = drag.wire.has_value() ? drag.wire->wire.type
                    : drag.anchor.port == Port::midiIn || drag.anchor.port == Port::midiOut ? WireType::midi
                    : drag.anchor.port == Port::sidechainIn ? WireType::sidechain : WireType::audio;
    const auto a = view.toScreen (start), b = view.toScreen (end);

    if (drag.reason.isNotEmpty())
    {
        g.setColour (theme.error.withAlpha (0.8f));
        g.strokePath (path, roundStroke (2.0f));
        g.fillEllipse (Rect (9.0f, 9.0f).withCentre (b));
        return;
    }

    paintCurve (g, path, type, fromOutput ? a : b, fromOutput ? b : a, drag.wire.has_value() ? 1.0f : 0.75f, true,
                drag.wire.has_value(), cross);

    g.setColour (drag.wire.has_value() ? theme.accent2 : theme.text);
    g.fillEllipse (Rect (8.0f, 8.0f).withCentre (b));
}

//== nodes ======================================================================================================
void WiringCanvas::paintNode (juce::Graphics& g, const Lane& lane, const Box& box, const NodeInfo& info) const
{
    const auto z = view.zoom;
    const auto r = view.toScreen (box.getBounds());

    if (! r.expanded (24.0f).intersects (g.getClipBounds().toFloat()))
        return;

    const Spot spot { lane.key, box.ref };
    const auto isPlugin = box.ref.isPlugin();
    const auto isSmall = lane.collapsed || spot.isChip();
    const auto radius = isSmall ? juce::jmin (9.0f, r.getHeight() * 0.35f)
                                : juce::jmin (juce::jmax (4.0f, theme.rounding), 12.0f) * juce::jmax (0.6f, z);
    const auto isSelected = selectedNode == spot;
    const auto isOver = (hover.kind == Hit::Kind::node || hover.kind == Hit::Kind::bypass) && hover.spot == spot;
    const auto* nodeDrag = std::get_if<NodeDrag> (&gesture);
    const auto* wireDrag = std::get_if<WireDrag> (&gesture);
    const auto isLifted = nodeDrag != nullptr && nodeDrag->moved && nodeDrag->spot == spot;
    const auto isTarget = wireDrag != nullptr && wireDrag->moved && wireDrag->target.has_value() && wireDrag->target->spot == spot;

    if (isLifted)
        drawSoftShadow (g, r, radius, 12, 2, juce::Colours::black.withAlpha (0.55f));

    // body
    const auto body = spot.isChip() ? theme.surface.interpolatedWith (theme.background, 0.35f)
                    : isPlugin      ? theme.surface : theme.surfaceHover.interpolatedWith (theme.accent, 0.10f);
    g.setColour (isOver || isSelected || isLifted ? body.brighter (0.06f) : body);
    g.fillRoundedRectangle (r, radius);

    // border, in the style of the window frames
    if (isLifted && nodeDrag->splice.has_value())
    {
        g.setColour (theme.accent2);
        g.drawRoundedRectangle (r.expanded (1.0f), radius + 1.0f, 2.5f);
    }
    else if (isTarget)
    {
        g.setColour (wireDrag->wire.has_value() ? theme.accent2 : theme.error);
        g.drawRoundedRectangle (r.expanded (1.0f), radius + 1.0f, 2.0f);
    }
    else if (info.crashed || info.missing)
    {
        g.setColour (theme.error.withAlpha (0.75f));
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.2f);
    }
    else if (lane.collapsed && wireDrag != nullptr && wireDrag->moved
              && std::any_of (wireDrag->legal.begin(), wireDrag->legal.end(), [&] (const SpotPort& p) { return p.spot == spot; }))
    {
        g.setColour (theme.accent2.withAlpha (0.6f));
        g.drawRoundedRectangle (r, radius, 1.6f);
    }
    else if (info.focused)
    {
        drawGradientBorder (g, r, radius, 2.0f, theme.activeBorder);
    }
    else
    {
        g.setColour (isPlugin ? theme.surfaceHover.brighter (isOver ? 0.4f : 0.1f) : theme.accent.withAlpha (isOver ? 0.6f : 0.35f));
        g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);
    }

    if (isSelected && ! isTarget && ! isLifted)
    {
        const auto gap = isSmall ? 3.0f : 4.5f;
        g.setColour (theme.text.withAlpha (0.75f));
        g.drawRoundedRectangle (r.expanded (gap), radius + gap, 1.5f);
    }

    if (lane.collapsed)
        paintPill (g, lane, box, info, r);
    else if (spot.isChip())
        paintChip (g, lane, box, info, r);
    else if (isPlugin)
        paintPluginText (g, lane, box, info, r);
    else
        paintEndText (g, info, r);

    if (lane.collapsed)
        return;

    for (auto port : box.getPorts())
        paintPort (g, { spot, port }, box);

    if (isMarkShown (spot))
        paintOutgoingMark (g, spot, box);
}

void WiringCanvas::paintPill (juce::Graphics& g, const Lane&, const Box& box, const NodeInfo& info, Rect r) const
{
    const auto isPlugin = box.ref.isPlugin();
    const auto font = theme.font (juce::jlimit (9.5f, 12.0f, 12.0f * view.zoom), ! isPlugin);
    g.setFont (font);
    g.setColour (info.missing || info.crashed ? theme.error
                 : info.bypassed              ? theme.bypassed.withAlpha (0.8f)
                                              : theme.text.withAlpha (isPlugin ? 1.0f : 0.85f));
    g.drawText (ellipsize (font, info.ref == NodeRef::sidechain() ? juce::String ("SC") : info.name, r.getWidth() - 8.0f), r,
                juce::Justification::centred, false);
}

void WiringCanvas::paintChip (juce::Graphics& g, const Lane& lane, const Box& box, const NodeInfo& info, Rect r) const
{
    // The bar has the colour of the track it comes from.
    auto colour = theme.error;
    auto state = CrossWireState::active;

    for (auto& c : lane.info.incoming)
        if (c.wire.from == box.ref)
            state = c.state;

    if (const auto* rack = scene.findRack (box.ref.instance); rack != nullptr && ! info.missing)
        colour = scene.colourFor (*rack);

    const auto z = juce::jmax (0.6f, view.zoom);
    g.setColour (colour);
    g.fillRoundedRectangle (r.reduced (4.0f * z).withWidth (3.5f * z), 1.7f * z);

    const auto font = theme.font (juce::jlimit (9.5f, 12.5f, 11.5f * view.zoom));
    auto text = r.withTrimmedLeft (13.0f * z).withTrimmedRight (11.0f * z);

    if (state != CrossWireState::active)
    {
        drawIcon (g, state == CrossWireState::waiting || state == CrossWireState::late ? Icon::latency : Icon::warning,
                  text.removeFromRight (12.0f).withSizeKeepingCentre (11.0f, 11.0f), stateColour (state), 1.3f);
        text.removeFromRight (4.0f);
    }

    g.setFont (font);
    g.setColour (info.missing ? theme.error : theme.text.withAlpha (state == CrossWireState::active ? 1.0f : 0.65f));
    g.drawText (ellipsize (font, info.name, text.getWidth()), text, juce::Justification::centredLeft, false);
}

void WiringCanvas::paintEndText (juce::Graphics& g, const NodeInfo& info, Rect r) const
{
    const auto font = theme.font (juce::jmax (10.5f, 12.5f * view.zoom), true);
    const auto text = r.reduced (4.0f, 0.0f);
    const auto fits = textWidth (font, info.name) <= text.getWidth() - 12.0f * view.zoom;

    g.setFont (font);
    g.setColour (theme.text);
    g.drawText (fits || info.ref != NodeRef::sidechain() ? info.name : juce::String ("SC"), text,
                juce::Justification::centred, false);
}

void WiringCanvas::paintPluginText (juce::Graphics& g, const Lane& lane, const Box& box, const NodeInfo& info, Rect r) const
{
    const Spot spot { lane.key, box.ref };
    const auto z = view.zoom;
    const auto faded = info.bypassed || info.missing ? 0.55f : 1.0f;
    const auto stateColourOfDot = info.missing || info.crashed ? theme.error
                                : info.bypassed               ? theme.bypassed
                                : info.focused                ? theme.accent
                                                              : theme.textFaint;

    const auto isUnwired = scene.wiresAt (spot).empty() && scene.hiddenWiresFrom (spot).empty();
    const juce::String state = info.missing ? "not installed" : info.crashed ? "crashed" : info.bypassed ? "bypassed"
                             : isUnwired ? "not wired" : "";
    const auto stateInk = info.missing || info.crashed ? theme.error
                        : info.bypassed ? theme.bypassed : (isUnwired ? theme.warning : theme.textFaint);

    // Small: only the name, as large as it gets, and the state as a coloured dot.
    if (z < 0.6f)
    {
        const auto font = theme.font (juce::jmax (10.0f, 17.0f * z), true);
        auto text = r.reduced (9.0f, 2.0f);

        if (state.isNotEmpty())
        {
            g.setColour (stateInk);
            g.fillEllipse (Rect (5.0f, 5.0f).withCentre ({ r.getRight() - 9.0f, r.getY() + 7.0f }));
        }

        g.setFont (font);
        g.setColour (theme.text.withMultipliedAlpha (faded));
        g.drawFittedText (info.name, text.toNearestInt(), juce::Justification::centred, 2, 1.0f);
        return;
    }

    const auto line = [&] (float centreY, float height)
    {
        return Rect (r.getX() + 14.0f * z, r.getY() + centreY * z - height * 0.5f, r.getWidth() - 28.0f * z, height);
    };

    // name row
    auto nameRow = line (28.0f, 20.0f);

    if (showsBypassButton())
    {
        const auto centre = bypassCentre (box);
        const auto overButton = hover.kind == Hit::Kind::bypass && hover.spot == spot;
        const auto overNode = overButton || (hover.kind == Hit::Kind::node && hover.spot == spot);

        if ((overNode || info.bypassed) && ! info.missing)
        {
            if (overButton)
            {
                g.setColour (theme.surfaceHover);
                g.fillEllipse (Rect (22.0f, 22.0f).withCentre (centre));
            }

            drawIcon (g, Icon::power, Rect (13.0f, 13.0f).withCentre (centre),
                      info.bypassed ? theme.bypassed : (overButton ? theme.text : theme.textDim), 1.6f);
        }
        else
        {
            g.setColour (stateColourOfDot);
            g.fillEllipse (Rect (7.0f, 7.0f).withCentre (centre));
        }

        nameRow.setLeft (centre.x + 15.0f);
    }

    const auto nameFont = theme.font (juce::jmax (11.0f, 13.5f * z), info.focused);
    g.setFont (nameFont);
    g.setColour (theme.text.withMultipliedAlpha (faded));
    g.drawText (ellipsize (nameFont, info.name, nameRow.getWidth()), nameRow, juce::Justification::centredLeft, false);

    // maker or state, latency
    const auto smallFont = theme.font (juce::jmax (10.0f, 11.0f * z));
    g.setFont (smallFont);
    const auto secondRow = line (50.0f, 16.0f);
    const auto second = state.isNotEmpty() ? state : info.maker;
    g.setColour (state.isNotEmpty() ? stateInk : theme.textDim);
    g.drawText (ellipsize (smallFont, second, secondRow.getWidth()), secondRow, juce::Justification::centredLeft, false);

    const auto thirdRow = line (69.0f, 16.0f);
    g.setColour (info.latency > 0 ? theme.textDim : theme.textFaint.withMultipliedAlpha (0.8f));
    g.drawText (formatLatency (info.latency, lane.info.sampleRate), thirdRow, juce::Justification::centredLeft, false);
}

void WiringCanvas::paintPort (juce::Graphics& g, const SpotPort& ref, const Box& box) const
{
    const auto port = ref.port;
    const auto centre = view.toScreen (box.getPortPosition (port));
    const auto isConnected = ! scene.wiresAt (ref).empty();
    const auto isOver = hover.kind == Hit::Kind::port && hover.spot == ref.spot && hover.port == port;
    const auto* drag = std::get_if<WireDrag> (&gesture);
    const auto connecting = drag != nullptr && drag->moved;

    auto size = juce::jlimit (4.5f, 7.5f, 6.0f * view.zoom);     // radius
    auto alpha = isConnected ? 1.0f : 0.7f;
    auto glow = 0.0f;

    if (connecting)
    {
        const auto isAnchor = ref == drag->anchor;
        const auto isLegal = std::find (drag->legal.begin(), drag->legal.end(), ref) != drag->legal.end();
        const auto isTarget = drag->target == ref && drag->wire.has_value();
        alpha = isAnchor || isLegal ? 1.0f : 0.22f;
        glow = isTarget ? 0.5f : (isLegal ? 0.28f : 0.0f);
        size += isTarget ? 2.5f : (isLegal ? 1.0f : 0.0f);
    }
    else if (isOver)
    {
        size += 2.0f;
        glow = 0.3f;
    }

    const auto isAudio = port == Port::audioIn || port == Port::audioOut;
    const auto isMidi = port == Port::midiIn || port == Port::midiOut;

    // The way out to the other tracks has the colour its wires will have.
    const auto isTrackOutput = ref.spot.node == NodeRef::out() && isOutput (port);
    const auto* lane = isTrackOutput ? scene.findLane (ref.spot.rack) : nullptr;
    const auto ink = lane != nullptr ? lane->colour
                   : isAudio ? (isOutput (port) ? theme.accent : theme.accent2)
                             : (isMidi ? theme.textDim.interpolatedWith (theme.text, 0.4f) : theme.accent2);
    const auto shape = Rect (size * 2.0f, size * 2.0f).withCentre (centre);

    if (glow > 0.0f)
    {
        g.setColour ((isMidi ? theme.text : ink).withAlpha (glow));
        g.fillEllipse (shape.expanded (5.0f));
    }

    // a dark rim lifts the port off the border and the wires
    g.setColour (theme.background);

    if (isMidi)
        g.fillRoundedRectangle (shape.reduced (size * 0.2f).expanded (2.0f), 2.5f);
    else
        g.fillEllipse (shape.expanded (2.0f));

    g.setColour (ink.withMultipliedAlpha (alpha));

    if (isMidi)
        g.fillRoundedRectangle (shape.reduced (size * 0.2f), 1.5f);
    else if (isAudio)
        g.fillEllipse (shape);
    else
        g.drawEllipse (shape.reduced (1.2f), 2.2f);
}

void WiringCanvas::paintOutgoingMark (juce::Graphics& g, Spot spot, const Box& box) const
{
    const auto centre = outgoingMark (box);
    const auto isOver = hover.kind == Hit::Kind::outgoing && hover.spot == spot;
    const auto r = Rect (18.0f, 18.0f).withCentre (centre);

    g.setColour (theme.background);
    g.fillRoundedRectangle (r.expanded (1.5f), 6.0f);
    g.setColour (theme.accent.withAlpha (isOver ? 0.45f : 0.22f));
    g.fillRoundedRectangle (r, 5.0f);

    juce::Path arrow;
    const auto a = centre.translated (-3.5f, 3.5f), b = centre.translated (3.5f, -3.5f);
    arrow.startNewSubPath (a);
    arrow.lineTo (b);
    arrow.startNewSubPath (b.translated (-5.0f, 0.0f));
    arrow.lineTo (b);
    arrow.lineTo (b.translated (0.0f, 5.0f));
    g.setColour (isOver ? theme.text : theme.accent);
    g.strokePath (arrow, roundStroke (1.6f));
}

//== labels =====================================================================================================
void WiringCanvas::paintPortLabels (juce::Graphics& g) const
{
    const auto* drag = std::get_if<WireDrag> (&gesture);
    const auto labelFont = theme.font (11.0f);

    const auto draw = [&] (const SpotPort& p)
    {
        const auto box = scene.getBox (p.spot);

        if (! box.has_value() || ! box->has (p.port))
            return;

        const auto* lane = scene.findLane (p.spot.rack);
        const auto text = lane->collapsed ? nameOfNode (p.spot)
                        : p.spot.node == NodeRef::out() && isOutput (p.port) ? juce::String ("to other tracks")
                                                                            : juce::String (kPortTexts[(int) p.port]);
        const auto centre = view.toScreen (box->getPortPosition (p.port));
        const auto w = textWidth (labelFont, text) + 14.0f;
        const auto x = isOutput (p.port) ? centre.x + 14.0f : centre.x - 14.0f - w;
        drawLabel (g, theme, labelFont, text, { x, centre.y - 9.0f, w, 18.0f }, getViewArea());
    };

    if (drag != nullptr && drag->moved)
    {
        if (drag->target.has_value() && drag->wire.has_value())
            draw (*drag->target);

        return;
    }

    if (! std::holds_alternative<std::monostate> (gesture))
        return;

    // Zoomed in, all of them: outputs above their wire and inputs below it, so that neighbours don't collide.
    if (view.zoom >= 1.25f)
    {
        const auto font = theme.font (10.5f);
        g.setFont (font);
        g.setColour (theme.textFaint);

        for (auto& lane : scene.getLanes())
        {
            if (lane.collapsed)
                continue;

            for (auto& box : lane.boxes)
            {
                if (box.ref.isRemote())
                    continue;

                for (auto port : box.getPorts())
                {
                    if (hover.kind == Hit::Kind::port && hover.spot == Spot { lane.key, box.ref } && hover.port == port)
                        continue;

                    const auto centre = view.toScreen (box.getPortPosition (port) + lane.origin);

                    if (! getViewArea().expanded (60.0f).contains (centre))
                        continue;

                    const auto w = textWidth (font, kPortTexts[(int) port]) + 2.0f;
                    g.drawText (kPortTexts[(int) port], isOutput (port) ? Rect (centre.x + 13.0f, centre.y - 19.0f, w, 14.0f)
                                                                        : Rect (centre.x - 13.0f - w, centre.y + 5.0f, w, 14.0f),
                                juce::Justification::centredLeft, false);
                }
            }
        }
    }

    if (hover.kind == Hit::Kind::port)
        draw ({ hover.spot, hover.port });
}

/** What crosses the tracks is explained right where it is, not only in the status line. */
void WiringCanvas::paintTooltip (juce::Graphics& g) const
{
    if (! std::holds_alternative<std::monostate> (gesture))
        return;

    juce::String text;

    if (hover.kind == Hit::Kind::wire && scene.isCross (hover.wire))
    {
        const auto state = describeState (hover.wire);
        text = describeWire (hover.wire) + (state.isNotEmpty() ? utf8 ("  \xc2\xb7  ") + state : juce::String());
    }
    else if (hover.kind == Hit::Kind::outgoing)
    {
        text = describeOutgoing (hover.spot);
    }

    if (text.isEmpty())
        return;

    const auto font = theme.font (11.5f);
    const auto area = getLocalBounds().toFloat();
    const auto w = juce::jmin (textWidth (font, text) + 18.0f, area.getWidth() - 16.0f);
    auto r = Rect (mousePosition.x + 12.0f, mousePosition.y + 18.0f, w, 24.0f);

    if (r.getBottom() > area.getBottom() - 4.0f)
        r.setY (mousePosition.y - 34.0f);

    drawLabel (g, theme, font, text, r, area);
}

void WiringCanvas::paintEmptyHint (juce::Graphics& g) const
{
    const auto area = getEmptyHintArea();
    juce::String hint = "They start as one chain; pull the wires where you want them";

    if (auto* b = findBind (session.getConfig(), "exec", "launcher"))
        hint = comboText (b->mods, b->keyCode) + "  opens the launcher";

    const auto titleFont = theme.font (15.0f, true);
    const auto subFont = theme.font (12.5f);
    g.setFont (titleFont);
    g.setColour (theme.textDim);
    g.drawText (ellipsize (titleFont, "Add plugins to wire them", area.getWidth() - 24.0f), area.withHeight (22.0f),
                juce::Justification::centred, false);
    g.setFont (subFont);
    g.setColour (theme.textFaint);
    g.drawText (ellipsize (subFont, hint, area.getWidth() - 24.0f), area.withTrimmedTop (24.0f).withHeight (18.0f),
                juce::Justification::centred, false);
}

/** Below the only lane: why there are no others. */
void WiringCanvas::paintAloneHint (juce::Graphics& g) const
{
    const auto isOff = ! session.getConfig().linkEnabled;
    auto top = 0.0f;

    for (auto& lane : scene.getLanes())
        top = juce::jmax (top, getLaneBounds (lane.key)->getBottom());

    const auto rest = getViewArea().withTop (top);

    if (rest.getHeight() < 60.0f)
        return;

    const auto area = rest.withSizeKeepingCentre (rest.getWidth() - 24.0f, 48.0f);
    const auto titleFont = theme.font (15.0f, true);
    const auto subFont = theme.font (12.5f);
    g.setFont (titleFont);
    g.setColour (theme.textDim);
    g.drawText (ellipsize (titleFont, isOff ? "The link between the tracks is switched off" : "Load TileRack on another track to see it here",
                           area.getWidth()), area.withHeight (22.0f), juce::Justification::centred, false);
    g.setFont (subFont);
    g.setColour (theme.textFaint);
    g.drawText (ellipsize (subFont, isOff ? "Set link = true in the rack section of the config to see and wire all tracks here"
                                          : "Then you can pull audio, sidechain and MIDI wires from track to track", area.getWidth()),
                area.withTrimmedTop (26.0f).withHeight (18.0f), juce::Justification::centred, false);
}

void WiringCanvas::paintZoom (juce::Graphics& g) const
{
    const auto r = getLocalBounds().toFloat().removeFromBottom (24.0f).removeFromRight (52.0f).translated (-6.0f, -4.0f);
    g.setColour (theme.surface.withAlpha (0.8f));
    g.fillRoundedRectangle (r, 6.0f);
    g.setFont (theme.font (11.0f));
    g.setColour (theme.textFaint);
    g.drawText (juce::String (juce::roundToInt (view.zoom * 100.0f)) + "%", r, juce::Justification::centred, false);

    // How much there is above and below
    if (! showsAllTracks())
        return;

    const auto content = view.toScreen (scene.getContentBounds());
    const auto height = (float) getHeight();

    if (content.getHeight() <= height)
        return;

    const auto size = juce::jmax (30.0f, height * height / content.getHeight());
    const auto position = juce::jlimit (0.0f, 1.0f, -content.getY() / (content.getHeight() - height));
    g.setColour (theme.textFaint.withAlpha (0.5f));
    g.fillRoundedRectangle ({ (float) getWidth() - 5.0f, 2.0f + (height - size - 4.0f) * position, 3.0f, size }, 1.5f);
}

} // namespace tr::ui::wiring
