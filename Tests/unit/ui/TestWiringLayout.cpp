// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "ui/WiringLayout.h"

// Geometry of the wiring editor: ports, auto-layout, the course of the wires, the view.

using namespace tr::ui::wiring;
using tr::engine::Routing;

namespace
{
    // The namespace's names again: Windows headers may have others.
    using Point = tr::ui::wiring::Point;
    using Rect = tr::ui::wiring::Rect;

    NodeCaps capsOf (NodeRef ref)
    {
        switch (ref.kind)
        {
            case NodeKind::input:     return { .audioOut = true, .midiOut = true };
            case NodeKind::sidechain: return { .audioOut = true };
            case NodeKind::output:    return { .audioIn = true };
            case NodeKind::plugin:    break;
        }

        return { .audioIn = true, .audioOut = true, .sidechainIn = true, .midiIn = true, .midiOut = true };
    }

    std::vector<Box> makeBoxes (int numPlugins, bool sidechain = true)
    {
        std::vector<Box> boxes { { NodeRef::in(), capsOf (NodeRef::in()), {} } };

        if (sidechain)
            boxes.push_back ({ NodeRef::sidechain(), capsOf (NodeRef::sidechain()), {} });

        for (int i = 1; i <= numPlugins; ++i)
            boxes.push_back ({ NodeRef::plugin ((tr::wm::WindowId) i), capsOf (NodeRef::plugin (1)), {} });

        boxes.push_back ({ NodeRef::out(), capsOf (NodeRef::out()), {} });
        return boxes;
    }

    Wiring implied (Routing routing, int numPlugins, bool hostSidechain = false)
    {
        std::vector<Wiring::ChainItem> chain;

        for (int i = 1; i <= numPlugins; ++i)
            chain.push_back ({ (tr::wm::WindowId) i, 1 + (i - 1) / 2 });

        return Wiring::implied (routing, chain, capsOf, hostSidechain);
    }

    void arrange (std::vector<Box>& boxes, const Wiring& wiring, Point viewport = { 1400.0f, 650.0f })
    {
        const auto positions = autoLayout (boxes, wiring, viewport);

        for (auto& box : boxes)
            box.position = positions.at (box.ref);
    }

    int countOverlaps (const std::vector<Box>& boxes)
    {
        int n = 0;

        for (size_t i = 0; i < boxes.size(); ++i)
            for (size_t j = i + 1; j < boxes.size(); ++j)
                if (boxes[i].getBounds().expanded (8.0f).intersects (boxes[j].getBounds()))
                    ++n;

        return n;
    }

    /** Wires whose course touches a node they don't belong to. */
    int countHiddenWires (const std::vector<Box>& boxes, const std::vector<Route>& routes)
    {
        int n = 0;

        for (auto& route : routes)
            for (auto& box : boxes)
                if (box.ref != route.wire.from && box.ref != route.wire.to
                    && std::any_of (route.points.begin(), route.points.end(), [&] (Point p) { return box.getBounds().contains (p); }))
                    ++n;

        return n;
    }

    const Box& boxOf (const std::vector<Box>& boxes, NodeRef ref)     { return *findBox (boxes, ref); }
}

//==============================================================================
TEST_CASE ("ui/wiring/layout: ports go together or say why not")
{
    juce::String why;
    const auto a = NodeRef::plugin (1), b = NodeRef::plugin (2);

    CHECK (makeWire ({ a, Port::audioOut }, { b, Port::audioIn }, why) == (Wire { a, b, WireType::audio }));
    CHECK (makeWire ({ b, Port::audioIn }, { a, Port::audioOut }, why) == (Wire { a, b, WireType::audio }));
    CHECK (makeWire ({ a, Port::audioOut }, { b, Port::sidechainIn }, why) == (Wire { a, b, WireType::sidechain }));
    CHECK (makeWire ({ a, Port::midiIn }, { b, Port::midiOut }, why) == (Wire { b, a, WireType::midi }));
    CHECK (why.isEmpty());

    CHECK (! makeWire ({ a, Port::audioOut }, { b, Port::audioOut }, why));
    CHECK (why.isNotEmpty());
    CHECK (! makeWire ({ a, Port::audioIn }, { b, Port::midiIn }, why));
    CHECK (! makeWire ({ a, Port::midiOut }, { b, Port::audioIn }, why));
    CHECK (why.contains ("MIDI"));
}

TEST_CASE ("ui/wiring/layout: ports of a node are far enough apart to hit")
{
    for (auto& box : makeBoxes (1))
    {
        const auto ports = box.getPorts();

        for (size_t i = 0; i < ports.size(); ++i)
        {
            const auto p = box.getPortPosition (ports[i]);
            CHECK (box.getBounds().expanded (0.5f).contains (p));
            CHECK_NEAR (p.x, isOutput (ports[i]) ? box.getBounds().getRight() : box.getBounds().getX(), 0.01);

            for (size_t j = i + 1; j < ports.size(); ++j)
                CHECK_GE (p.getDistanceFrom (box.getPortPosition (ports[j])), 22.0f);
        }
    }
}

TEST_CASE ("ui/wiring/layout: a chain is one straight line from left to right")
{
    auto boxes = makeBoxes (3);
    const auto wiring = implied (Routing::serial, 3);
    arrange (boxes, wiring);

    CHECK_EQ (countOverlaps (boxes), 0);
    auto x = boxOf (boxes, NodeRef::in()).position.x;
    const auto y = boxOf (boxes, NodeRef::in()).getPortPosition (Port::audioOut).y;

    for (auto ref : { NodeRef::plugin (1), NodeRef::plugin (2), NodeRef::plugin (3), NodeRef::out() })
    {
        const auto& box = boxOf (boxes, ref);
        CHECK_GT (box.position.x, x);
        CHECK_NEAR (box.getPortPosition (Port::audioIn).y, y, 1.0);
        x = box.position.x;
    }

    CHECK_GT (boxOf (boxes, NodeRef::sidechain()).position.y, boxOf (boxes, NodeRef::in()).position.y);
}

TEST_CASE ("ui/wiring/layout: parallel branches are stacked around the ends")
{
    auto boxes = makeBoxes (4, false);
    arrange (boxes, implied (Routing::parallel, 4));
    CHECK_EQ (countOverlaps (boxes), 0);

    const auto x = boxOf (boxes, NodeRef::plugin (1)).position.x;
    auto sum = 0.0f;

    for (tr::wm::WindowId id = 1; id <= 4; ++id)
    {
        const auto& box = boxOf (boxes, NodeRef::plugin (id));
        CHECK_NEAR (box.position.x, x, 0.5);
        sum += box.position.y;

        if (id > 1)
            CHECK_GT (box.position.y, boxOf (boxes, NodeRef::plugin (id - 1)).position.y);
    }

    CHECK_NEAR (boxOf (boxes, NodeRef::in()).position.y, sum / 4.0f, 2.0);
    CHECK_NEAR (boxOf (boxes, NodeRef::out()).position.y, sum / 4.0f, 2.0);
}

TEST_CASE ("ui/wiring/layout: a long chain is folded to stay readable")
{
    auto boxes = makeBoxes (12, false);
    const auto wiring = implied (Routing::serial, 12);
    arrange (boxes, wiring);
    const auto routes = routeWires (boxes, wiring.getWires());

    CHECK_EQ (countOverlaps (boxes), 0);
    CHECK_EQ (countHiddenWires (boxes, routes), 0);
    CHECK_GE (View::fit (getContentBounds (boxes, routes), { 0.0f, 0.0f, 1400.0f, 650.0f }, 40.0f).zoom, 0.6f);

    // In a wide enough view it isn't.
    arrange (boxes, wiring, { 6000.0f, 650.0f });
    CHECK_NEAR (boxOf (boxes, NodeRef::plugin (1)).position.y, boxOf (boxes, NodeRef::plugin (12)).position.y, 1.0);
}

TEST_CASE ("ui/wiring/layout: random graphs never overlap and never hide a wire behind a node")
{
    juce::Random random (4711);
    int hidden = 0, wires = 0;

    for (int round = 0; round < 60; ++round)
    {
        const auto numPlugins = 1 + random.nextInt (16);
        auto boxes = makeBoxes (numPlugins);
        Wiring wiring;

        for (int i = 0; i < numPlugins * 3; ++i)
        {
            const auto pick = [&] { return boxes[(size_t) random.nextInt ((int) boxes.size())].ref; };
            wiring.connect ({ pick(), pick(), (WireType) random.nextInt (3) }, capsOf);
        }

        arrange (boxes, wiring, { 400.0f + (float) random.nextInt (1600), 200.0f + (float) random.nextInt (900) });
        const auto routes = routeWires (boxes, wiring.getWires());
        CHECK_EQ (countOverlaps (boxes), 0);
        CHECK_EQ (routes.size(), wiring.getWires().size());
        hidden += countHiddenWires (boxes, routes);
        wires += (int) routes.size();

        for (auto& route : routes)
        {
            CHECK_NEAR (route.points.front().getDistanceFrom (boxOf (boxes, route.wire.from).getPortPosition (sourcePort (route.wire.type))), 0.0, 0.01);
            CHECK_NEAR (route.points.back().getDistanceFrom (boxOf (boxes, route.wire.to).getPortPosition (destinationPort (route.wire.type))), 0.0, 0.01);
            CHECK_NEAR (route.distanceTo (route.getMidpoint()), 0.0, 0.01);
        }
    }

    TEST_INFO (juce::String (hidden) + " of " + juce::String (wires) + " wires touch a foreign node");
    CHECK_LE (hidden, wires / 20);      // only vertical legs in crowded columns
}

TEST_CASE ("ui/wiring/layout: unwired plugins and an empty wiring have their places")
{
    auto boxes = makeBoxes (4);
    Wiring wiring;
    arrange (boxes, wiring);        // cleared: a row between the ends
    CHECK_EQ (countOverlaps (boxes), 0);
    CHECK_LT (boxOf (boxes, NodeRef::in()).position.x, boxOf (boxes, NodeRef::plugin (1)).position.x);
    CHECK_LT (boxOf (boxes, NodeRef::plugin (4)).position.x, boxOf (boxes, NodeRef::out()).position.x);

    wiring.connect ({ NodeRef::in(), NodeRef::plugin (1), WireType::audio }, capsOf);
    wiring.connect ({ NodeRef::plugin (1), NodeRef::out(), WireType::audio }, capsOf);
    arrange (boxes, wiring);        // the others wait below
    CHECK_EQ (countOverlaps (boxes), 0);
    CHECK_GT (boxOf (boxes, NodeRef::plugin (2)).position.y, boxOf (boxes, NodeRef::plugin (1)).getBounds().getBottom());
}

TEST_CASE ("ui/wiring/layout: a free spot is near and free")
{
    auto boxes = makeBoxes (6);
    arrange (boxes, implied (Routing::serial, 6));
    const auto ideal = boxOf (boxes, NodeRef::plugin (3)).position;
    const auto spot = findFreeSpot (boxes, { kNodeWidth, kNodeHeight }, ideal);

    CHECK_LT (spot.getDistanceFrom (ideal), 300.0f);
    boxes.push_back ({ NodeRef::plugin (99), capsOf (NodeRef::plugin (99)), spot });
    CHECK_EQ (countOverlaps (boxes), 0);
}

TEST_CASE ("ui/wiring/layout: the view zooms around the cursor, fits and keeps the content in sight")
{
    View view { 1.0f, { 30.0f, 40.0f } };
    const Point cursor (200.0f, 100.0f);
    const auto below = view.toCanvas (cursor);
    view.zoomAround (cursor, 1.4f);
    CHECK_NEAR (view.toScreen (below).getDistanceFrom (cursor), 0.0, 0.01);
    view.zoomAround (cursor, 100.0f);
    CHECK_NEAR (view.zoom, kMaxZoom, 1.0e-6);

    const Rect content (100.0f, 100.0f, 2000.0f, 500.0f), area (0.0f, 0.0f, 1000.0f, 600.0f);
    const auto fitted = View::fit (content, area, 40.0f);
    CHECK (area.reduced (39.0f).contains (fitted.toScreen (content)));
    CHECK_NEAR (View::fit ({ 0.0f, 0.0f, 100.0f, 50.0f }, area, 40.0f).zoom, 1.0, 1.0e-6);
    CHECK_NEAR (View::fit ({ 0.0f, 0.0f, 9000.0f, 50.0f }, area, 40.0f).zoom, kMinZoom, 1.0e-6);

    view.offset = { -100000.0f, 100000.0f };
    view.keepVisible (content, area, 70.0f);
    const auto visible = view.toScreen (content).getIntersection (area);
    CHECK_GE (visible.getWidth(), 69.0f);
    CHECK_GE (visible.getHeight(), 69.0f);
}

TEST_CASE ("ui/wiring/layout: wires between lanes run in the gaps and around the nodes")
{
    // Three lanes of five nodes each, and wires from everywhere to everywhere else.
    const auto portOf = [] (int lane, int node, bool output, float top)
    {
        juce::ignoreUnused (lane);
        return Point ((float) node * 240.0f + (output ? kNodeWidth : 0.0f), top + kLanePadding + 28.0f);
    };

    juce::Random random (5);

    for (int round = 0; round < 40; ++round)
    {
        const auto wires = 1 + random.nextInt (12);
        std::vector<CrossSpec> specs;
        std::vector<std::pair<int, int>> ends;

        for (int i = 0; i < wires; ++i)
        {
            const auto from = random.nextInt (3), to = (from + 1 + random.nextInt (2)) % 3;
            const auto a = random.nextInt (5), b = random.nextInt (5);
            specs.push_back ({ { from, {} }, { to, {} }, from * 5 + a });
            ends.push_back ({ a, b });
        }

        const auto gaps = getLaneGaps (3, specs);
        REQUIRE (gaps.size() == 4);
        std::vector<juce::Range<float>> lanes;
        std::vector<std::vector<Rect>> nodes (3);
        auto y = 0.0f;

        for (int lane = 0; lane < 3; ++lane)
        {
            y += gaps[(size_t) lane];
            lanes.push_back ({ y, y + kLaneHeight });

            for (int n = 0; n < 5; ++n)
                nodes[(size_t) lane].push_back ({ (float) n * 240.0f, y + kLanePadding, kNodeWidth, kNodeHeight });

            y += kLaneHeight;
        }

        for (size_t i = 0; i < specs.size(); ++i)
        {
            specs[i].from.port = portOf (specs[i].from.lane, ends[i].first, true, lanes[(size_t) specs[i].from.lane].getStart());
            specs[i].to.port = portOf (specs[i].to.lane, ends[i].second, false, lanes[(size_t) specs[i].to.lane].getStart());
        }

        const auto routes = routeBetweenLanes (lanes, nodes, specs);
        REQUIRE (routes.size() == specs.size());

        for (size_t i = 0; i < routes.size(); ++i)
        {
            auto& points = routes[i].points;
            CHECK (points.front().getDistanceFrom (specs[i].from.port) < 0.5f);
            CHECK (points.back().getDistanceFrom (specs[i].to.port) < 0.5f);
            CHECK (routes[i].distanceTo (routes[i].middle) < 2.0f);

            for (size_t k = 1; k < points.size(); ++k)
            {
                for (auto& lane : nodes)
                    for (auto& node : lane)
                        CHECK (! node.reduced (1.0f).intersects (juce::Line<float> (points[k - 1], points[k])));
            }
        }
    }
}
