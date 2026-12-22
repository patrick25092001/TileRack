// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WiringScene.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace tr::ui::wiring
{

namespace
{
    constexpr float kChipWidth = 172.0f, kChipHeight = 34.0f, kTallChipHeight = 48.0f;
    constexpr float kPillGap = 26.0f;
    constexpr float kSmallEndHeight = 34.0f;

    juce::String nodeName (const RackNode& n)
    {
        switch (n.ref.kind)
        {
            case NodeKind::input:       return "IN";
            case NodeKind::sidechain:   return "SIDECHAIN";
            case NodeKind::output:      return "OUT";
            case NodeKind::plugin:      break;
        }

        return n.name.isNotEmpty() ? n.name : "Window " + juce::String ((juce::int64) n.ref.id);
    }

    std::vector<Box> withoutChips (const std::vector<Box>& boxes)
    {
        auto own = boxes;
        std::erase_if (own, [] (const Box& b) { return b.ref.isRemote(); });
        return own;
    }

    std::vector<std::pair<NodeRef, juce::Point<float>>> savedPlaces (const RackInfo& info)
    {
        std::vector<std::pair<NodeRef, juce::Point<float>>> places;

        for (auto& n : info.nodes)
            if (n.position.has_value())
                places.emplace_back (n.ref, *n.position);

        return places;
    }
}

bool Lane::hasSavedPositions() const
{
    return std::any_of (info.nodes.begin(), info.nodes.end(), [] (const RackNode& n) { return n.position.has_value(); });
}

//== contents ===================================================================================================
void Scene::setAllTracks (bool shouldShowAll)
{
    allTracks = shouldShowAll;
}

void Scene::setViewport (Point size)        { viewport = size; }
void Scene::setAccent (juce::Colour c)
{
    accent = c;

    for (auto& lane : lanes)
        lane.colour = colourFor (lane.info);

    updateLanes();
}

void Scene::overrideOrder (std::map<RackKey, int> wanted)
{
    wantedOrder = std::move (wanted);
}

void Scene::setCollapsed (RackKey key, bool shouldBeCollapsed)
{
    if (shouldBeCollapsed)
        collapsedRacks.insert (key);
    else
        collapsedRacks.erase (key);

    if (auto* lane = findLane (key))
    {
        lane->collapsed = shouldBeCollapsed;
        updateLanes();
    }
}

juce::Colour Scene::colourFor (const RackInfo& info) const
{
    if (! info.colour.isTransparent())
    {
        // Black and very dark tracks would vanish on the dark canvas.
        const auto c = info.colour.withAlpha (1.0f);
        return c.withBrightness (juce::jmax (0.7f, c.getBrightness())).withSaturation (juce::jmin (0.75f, c.getSaturation()));
    }

    return accent.withRotatedHue ((float) ((info.number - 1) % 12) * 0.19f).withSaturation (0.5f).withBrightness (0.88f);
}

std::vector<NodeRef> Scene::chipsOf (const RackInfo& info) const
{
    std::vector<NodeRef> chips;

    for (auto& w : info.wiring.getWires())
    {
        if (! w.from.isRemote() || std::find (chips.begin(), chips.end(), w.from) != chips.end())
            continue;

        const auto* source = allTracks ? findRack (w.from.instance) : nullptr;

        // (A rack that listens to itself can only come from a damaged project: a chip, too.)
        if (source == nullptr || source->id == info.id || ! source->hasNode (w.from.withoutInstance()))
            chips.push_back (w.from);
    }

    return chips;
}

Lane Scene::makeLane (const RackInfo& info, wm::WindowId focused) const
{
    Lane lane;
    lane.key = info.isSelf ? kThisRack : info.id;
    lane.info = info;
    lane.colour = colourFor (info);
    lane.collapsed = allTracks && collapsedRacks.count (lane.key) > 0;

    for (auto& n : info.nodes)
    {
        if (n.ref.kind == NodeKind::sidechain && ! n.caps.audioOut)
            continue;

        auto caps = n.caps;

        // What a rack sends to its track can only be used by other racks.
        if (n.ref.kind == NodeKind::output)
            caps.audioOut = allTracks && racks.size() > 1;

        // Hardly ever used, but every lane has one: it takes less room there.
        const auto size = allTracks && n.ref.kind == NodeKind::sidechain ? Point (kEndWidth, kSmallEndHeight) : Point();
        lane.boxes.push_back ({ n.ref, caps, {}, size });
        lane.nodes.push_back ({ .ref = n.ref, .name = nodeName (n), .maker = n.manufacturer,
                                .focused = info.isSelf && n.ref.isPlugin() && n.ref.id == focused,
                                .bypassed = n.bypassed, .crashed = n.crashed, .missing = n.missing, .latency = n.latency, .arrival = n.arrival });
    }

    for (auto& ref : chipsOf (info))
    {
        NodeCaps caps;

        for (auto& w : info.wiring.getWires())
            if (w.from == ref)
                (w.type == WireType::midi ? caps.midiOut : caps.audioOut) = true;

        const auto* rack = findRack (ref.instance);
        const auto* node = rack != nullptr ? rack->findNode (ref.withoutInstance()) : nullptr;
        NodeInfo chip { .ref = ref, .missing = node == nullptr };
        chip.name = rack == nullptr ? juce::String ("Missing track")
                                    : rack->name + juce::String::fromUTF8 (" \xc2\xb7 ")
                                          + (node != nullptr ? nodeName (*node) : juce::String ("closed plugin"));

        if (node != nullptr)
        {
            chip.bypassed = node->bypassed;
            chip.crashed = node->crashed;
        }

        lane.boxes.push_back ({ ref, caps, {}, { kChipWidth, caps.audioOut && caps.midiOut ? kTallChipHeight : kChipHeight } });
        lane.nodes.push_back (std::move (chip));
    }

    return lane;
}

bool Scene::setRacks (std::vector<RackInfo> next, wm::WindowId focused, bool keepPlaces, std::set<RackKey>& replaced)
{
    if (! wantedOrder.empty())
        std::stable_sort (next.begin(), next.end(), [this] (const RackInfo& a, const RackInfo& b)
        {
            const auto lane = [this] (const RackInfo& r)
            {
                const auto it = wantedOrder.find (r.isSelf ? kThisRack : r.id);
                return it != wantedOrder.end() ? it->second : std::numeric_limits<int>::max();
            };

            return lane (a) < lane (b);
        });

    const auto otherNumber = next.size() != racks.size();
    racks = std::move (next);

    auto old = std::move (lanes);
    lanes.clear();
    std::vector<RackKey> toPlace, toRoute;
    auto different = otherNumber;

    for (auto& info : racks)
    {
        if (! allTracks && ! info.isSelf)
            continue;

        auto lane = makeLane (info, focused);
        const auto it = std::find_if (old.begin(), old.end(), [&lane] (const Lane& l) { return l.key == lane.key; });

        if (it == old.end())
        {
            different = true;
            toPlace.push_back (lane.key);
            lanes.push_back (std::move (lane));
            continue;
        }

        const auto sameNodes = std::equal (it->nodes.begin(), it->nodes.end(), lane.nodes.begin(), lane.nodes.end(),
                                           [] (const NodeInfo& a, const NodeInfo& b) { return a.ref == b.ref; });
        const auto samePlugins = [&]
        {
            const auto plugins = [] (const Lane& l)
            {
                std::set<wm::WindowId> ids;

                for (auto& n : l.nodes)
                    if (n.ref.isPlugin())
                        ids.insert (n.ref.id);

                return ids;
            };

            return sameNodes || plugins (*it) == plugins (lane);
        }();
        const auto sameCaps = std::equal (it->boxes.begin(), it->boxes.end(), lane.boxes.begin(), lane.boxes.end(),
                                          [] (const Box& a, const Box& b) { return a.caps == b.caps; });
        const auto sameWiring = it->info.wiring == info.wiring;
        const auto samePlaces = savedPlaces (it->info) == savedPlaces (info);

        lane.positions = std::move (it->positions);
        lane.arrangedByHand = it->arrangedByHand;
        lane.pills = std::move (it->pills);
        lane.top = it->top;
        lane.height = it->height;
        lane.origin = it->origin;

        if (! samePlugins)
            replaced.insert (lane.key);

        if (! samePlugins || (! keepPlaces && (! sameNodes || ! sameWiring || ! samePlaces)))
        {
            toPlace.push_back (lane.key);
        }
        else if (! sameNodes || ! sameCaps || ! sameWiring || ! samePlaces)
        {
            toRoute.push_back (lane.key);
        }
        else
        {
            for (size_t i = 0; i < lane.boxes.size(); ++i)
                lane.boxes[i].position = it->boxes[i].position;

            lane.routes = std::move (it->routes);
        }

        different = different || ! toPlace.empty() || ! toRoute.empty() || it->nodes != lane.nodes || it->colour != lane.colour
                     || it - old.begin() != (std::ptrdiff_t) lanes.size() || it->info.name != info.name || it->info.ownName != info.ownName
                     || it->info.routing != info.routing || it->info.totalLatency != info.totalLatency
                     || it->info.sampleRate != info.sampleRate
                     || ! std::equal (it->info.incoming.begin(), it->info.incoming.end(), info.incoming.begin(), info.incoming.end(),
                                      [] (const CrossWire& a, const CrossWire& b)
                                      { return a.wire == b.wire && a.state == b.state && a.latency == b.latency; });

        lanes.push_back (std::move (lane));
    }

    for (auto& l : old)
    {
        if (findLane (l.key) == nullptr)
        {
            different = true;

            if (findRack (l.key) == nullptr)
                replaced.insert (l.key);
        }
    }

    for (auto& lane : lanes)
    {
        if (std::find (toPlace.begin(), toPlace.end(), lane.key) != toPlace.end())
            place (lane);
        else if (std::find (toRoute.begin(), toRoute.end(), lane.key) != toRoute.end())
            applyPositions (lane);
    }

    // Wires that leave for racks that aren't shown are only marks at the ports, but they may have changed.
    if (different || ! allTracks)
        updateLanes();

    return different;
}

//== places =====================================================================================================
void Scene::applyPositions (Lane& lane)
{
    for (auto& box : lane.boxes)
        if (const auto it = lane.positions.find (box.ref); it != lane.positions.end())
            box.position = it->second;

    placeChips (lane);
    lane.routes = routeWires (lane.boxes, lane.info.wiring.getWires());
}

void Scene::place (Lane& lane)
{
    if (viewport.x <= 0.0f || viewport.y <= 0.0f)
        return;

    if (! lane.hasSavedPositions())
    {
        // Lanes are read from left to right: they are folded only if they get much too long.
        lane.positions = autoLayout (withoutChips (lane.boxes), lane.info.wiring,
                                     allTracks ? Point (juce::jmax (700.0f, viewport.x) / 0.65f, 1.0e6f) : viewport);
        lane.arrangedByHand = false;

        if (const auto in = lane.positions.find (NodeRef::in()), side = lane.positions.find (NodeRef::sidechain());
            allTracks && in != lane.positions.end() && side != lane.positions.end() && ! lane.info.wiring.contains (NodeRef::sidechain()))
            side->second = in->second.translated (0.0f, findBox (lane.boxes, NodeRef::in())->getBounds().getHeight() + 12.0f);

        applyPositions (lane);
        return;
    }

    Positions next;
    std::vector<Box> placed;
    std::vector<Box*> homeless;

    for (auto& box : lane.boxes)
    {
        if (box.ref.isRemote())
            continue;

        const auto* node = lane.info.findNode (box.ref);
        auto position = node != nullptr ? node->position : std::nullopt;

        if (! position.has_value())
            if (const auto it = lane.positions.find (box.ref); it != lane.positions.end())
                position = it->second;

        if (position.has_value())
        {
            box.position = *position;
            next[box.ref] = *position;
            placed.push_back (box);
        }
        else
        {
            homeless.push_back (&box);
        }
    }

    // New ones: next to what feeds them, in the nearest gap.
    for (auto* box : homeless)
    {
        Point ideal (kEndWidth + kColumnGap, 0.0f);

        for (auto& wire : lane.info.wiring.getWires())
        {
            if (wire.to == box->ref)
                if (const auto* source = findBox (placed, wire.from))
                {
                    ideal = { source->getBounds().getRight() + kColumnGap, source->position.y };
                    break;
                }
        }

        box->position = findFreeSpot (placed, box->getBounds().getBottomRight() - box->position, ideal);
        next[box->ref] = box->position;
        placed.push_back (*box);
    }

    lane.positions = std::move (next);
    applyPositions (lane);
}

/** Chips stand in the column of the input, level with what they feed if there is room. */
void Scene::placeChips (Lane& lane) const
{
    auto taken = withoutChips (lane.boxes);

    if (taken.size() == lane.boxes.size())
        return;

    // Left of everything they feed.
    auto right = std::numeric_limits<float>::max();

    for (auto& box : taken)
        if (box.ref.kind == NodeKind::plugin || box.ref.kind == NodeKind::output)
            right = juce::jmin (right, box.position.x - kColumnGap);

    for (auto& box : lane.boxes)
    {
        if (! box.ref.isRemote())
            continue;

        auto y = 0.0f;

        for (auto& w : lane.info.wiring.getWires())
        {
            if (w.from == box.ref)
                if (const auto* to = findBox (taken, w.to))
                {
                    y = to->getPortPosition (destinationPort (w.type)).y - box.size.y * 0.5f;
                    break;
                }
        }

        const auto isFree = [&] (float candidate)
        {
            const Rect r (right - box.size.x - 14.0f, candidate - 14.0f, box.size.x + 28.0f, box.size.y + 28.0f);
            return std::none_of (taken.begin(), taken.end(), [&] (const Box& b) { return b.getBounds().intersects (r); });
        };

        // Below rather than above: the first row is where the rack's own signal starts.
        auto best = y;

        for (int i = 0; i < 400; ++i)
        {
            if (const auto offset = (float) i * 6.0f; isFree (y + offset) || (i < 12 && isFree (y - offset)))
            {
                best = isFree (y + offset) ? y + offset : y - offset;
                break;
            }
        }

        box.position = { right - box.size.x, best };
        taken.push_back (box);
    }
}

void Scene::placePills (Lane& lane) const
{
    lane.pills.clear();
    auto x = 0.0f;

    for (size_t i = 0; i < lane.boxes.size(); ++i)
    {
        const auto& box = lane.boxes[i];

        if (box.ref.isRemote())
            continue;

        const auto width = box.ref.isPlugin() ? juce::jlimit (60.0f, 170.0f, 28.0f + 7.6f * (float) lane.nodes[i].name.length())
                                              : (box.ref.kind == NodeKind::sidechain ? 44.0f : 52.0f);
        lane.pills.push_back ({ box.ref, box.caps, { x, (kCollapsedLaneHeight - kPillHeight) * 0.5f }, { width, kPillHeight } });
        x += width + kPillGap;
    }
}

void Scene::updateLane (Lane& lane, std::optional<NodeRef> floating)
{
    placeChips (lane);
    lane.routes = routeWires (lane.boxes, lane.info.wiring.getWires(), floating);
    updateLanes();
}

void Scene::updateLanes()
{
    crossWires.clear();

    if (! allTracks)
    {
        for (auto& lane : lanes)
        {
            lane.origin = {};
            lane.top = 0.0f;
        }

        return;
    }

    // The wires between the lanes decide how far apart these are.
    std::vector<CrossSpec> specs;
    std::map<std::pair<NodeRef, Port>, int> sources;

    for (auto& lane : lanes)
    {
        for (auto& wire : lane.info.wiring.getWires())
        {
            const RackWire rackWire { lane.key, wire };
            const auto from = getSource (rackWire);

            if (from.rack == lane.key)
                continue;

            CrossSpec spec;
            spec.from.lane = indexOf (from.rack);
            spec.to.lane = indexOf (lane.key);
            spec.source = sources.try_emplace ({ wire.from, sourcePort (wire.type) }, (int) sources.size()).first->second;
            specs.push_back (spec);
            crossWires.push_back ({ rackWire, {}, lanes[(size_t) spec.from.lane].colour });
        }
    }

    const auto gaps = getLaneGaps ((int) lanes.size(), specs);
    std::vector<juce::Range<float>> extents;
    std::vector<std::vector<Rect>> nodes;
    auto y = 0.0f;

    for (size_t i = 0; i < lanes.size(); ++i)
    {
        auto& lane = lanes[i];
        y += i > 0 ? gaps[i] : 0.0f;
        lane.top = y;

        if (lane.collapsed)
        {
            placePills (lane);
            lane.height = kCollapsedLaneHeight;
            lane.origin = { 0.0f, y };
        }
        else
        {
            const auto content = wiring::getContentBounds (lane.boxes, lane.routes);
            lane.height = juce::jmax (kLaneHeight, content.getHeight() + 2.0f * kLanePadding);
            lane.origin = { -content.getX(), y + (lane.height - content.getHeight()) * 0.5f - content.getY() };
        }

        y += lane.height;
        extents.push_back ({ lane.top, y });
        nodes.emplace_back();

        for (auto& box : lane.collapsed ? lane.pills : lane.boxes)
            nodes.back().push_back (box.getBounds() + lane.origin);
    }

    for (size_t i = 0; i < crossWires.size(); ++i)
    {
        const auto& wire = crossWires[i].wire;
        const auto down = specs[i].from.lane < specs[i].to.lane;

        const auto end = [&] (CrossSpec::End& e, Spot spot, Port port, bool atBottom)
        {
            const auto box = getBox (spot);

            if (! box.has_value())
                return;

            const auto r = box->getBounds();
            e.vertical = lanes[(size_t) e.lane].collapsed;
            e.port = e.vertical ? Point (r.getCentreX(), atBottom ? r.getBottom() : r.getY()) : box->getPortPosition (port);
        };

        end (specs[i].from, getSource (wire), sourcePort (wire.wire.type), down);
        end (specs[i].to, getDestination (wire), destinationPort (wire.wire.type), ! down);
    }

    auto routes = lanes.empty() ? std::vector<CrossRoute>() : routeBetweenLanes (extents, nodes, specs);

    for (size_t i = 0; i < routes.size(); ++i)
        crossWires[i].route = std::move (routes[i]);
}

//== lookup =====================================================================================================
const Lane* Scene::findLane (RackKey key) const noexcept
{
    const auto it = std::find_if (lanes.begin(), lanes.end(), [key] (const Lane& l) { return l.key == key; });
    return it != lanes.end() ? &*it : nullptr;
}

Lane* Scene::findLane (RackKey key) noexcept
{
    return const_cast<Lane*> (std::as_const (*this).findLane (key));
}

int Scene::indexOf (RackKey key) const noexcept
{
    const auto* lane = findLane (key);
    return lane != nullptr ? (int) (lane - lanes.data()) : -1;
}

const RackInfo* Scene::findRack (link::InstanceId id) const noexcept
{
    const auto it = std::find_if (racks.begin(), racks.end(), [id] (const RackInfo& r)
                                  { return id == kThisRack ? r.isSelf : r.id == id; });
    return it != racks.end() ? &*it : nullptr;
}

link::InstanceId Scene::idOf (RackKey key) const noexcept
{
    const auto* self = key == kThisRack ? findRack (kThisRack) : nullptr;
    return self != nullptr ? self->id : key;
}

RackKey Scene::keyOf (link::InstanceId id) const noexcept
{
    return id == idOf (kThisRack) ? kThisRack : id;
}

std::optional<Box> Scene::getBox (Spot spot) const
{
    const auto* lane = findLane (spot.rack);

    if (lane == nullptr)
        return std::nullopt;

    const auto* found = findBox (lane->collapsed ? lane->pills : lane->boxes, spot.node);

    if (found == nullptr)
        return std::nullopt;

    auto box = *found;
    box.position += lane->origin;
    return box;
}

const NodeInfo* Scene::findInfo (Spot spot) const
{
    if (const auto* lane = findLane (spot.rack))
        for (auto& info : lane->nodes)
            if (info.ref == spot.node)
                return &info;

    return nullptr;
}

Spot Scene::toSpot (NodeRef canonical) const
{
    if (! canonical.isRemote())
        return { kThisRack, canonical };

    const Spot inLane { keyOf (canonical.instance), canonical.withoutInstance() };

    if (findInfo (inLane) != nullptr)
        return inLane;

    for (auto& lane : lanes)
        if (findInfo ({ lane.key, canonical }) != nullptr)
            return { lane.key, canonical };

    return inLane;
}

NodeRef Scene::toCanonical (Spot spot) const
{
    return spot.rack == kThisRack || spot.node.isRemote() ? spot.node : NodeRef::remote (spot.rack, spot.node);
}

RackWire Scene::toRackWire (const Wire& w) const
{
    if (w.to.isRemote())
    {
        const auto rack = w.to.instance;
        const auto from = ! w.from.isRemote() ? NodeRef::remote (idOf (kThisRack), w.from)
                        : w.from.instance == rack ? w.from.withoutInstance() : w.from;
        return { rack, { from, w.to.withoutInstance(), w.type } };
    }

    return { kThisRack, w };
}

Wire Scene::toCanonical (const RackWire& w) const
{
    auto from = w.wire.from.isRemote() ? w.wire.from : toCanonical (Spot { w.rack, w.wire.from });

    if (from.isRemote() && from.instance == idOf (kThisRack))
        from = from.withoutInstance();

    return { from, toCanonical (getDestination (w)), w.wire.type };
}

Spot Scene::getSource (const RackWire& w) const
{
    if (w.wire.from.isRemote())
        if (const Spot s { keyOf (w.wire.from.instance), w.wire.from.withoutInstance() }; s.rack != w.rack && findInfo (s) != nullptr)
            return s;

    return { w.rack, w.wire.from };
}

bool Scene::contains (const RackWire& w) const
{
    const auto* lane = findLane (w.rack);
    return lane != nullptr && lane->info.wiring.contains (w.wire);
}

std::optional<CrossWire> Scene::getCrossState (const RackWire& w) const
{
    if (const auto* lane = findLane (w.rack))
        for (auto& c : lane->info.incoming)
            if (c.wire == w.wire)
                return c;

    return std::nullopt;
}

std::vector<RackWire> Scene::wiresAt (Spot spot) const
{
    std::vector<RackWire> result;

    if (const auto* lane = findLane (spot.rack))
        for (auto& w : lane->info.wiring.getWires())
            if (w.from == spot.node || w.to == spot.node)
                result.push_back ({ lane->key, w });

    for (auto& c : crossWires)
        if (c.wire.rack != spot.rack && getSource (c.wire) == spot)
            result.push_back (c.wire);

    return result;
}

std::vector<RackWire> Scene::wiresAt (SpotPort p) const
{
    auto result = wiresAt (p.spot);

    std::erase_if (result, [&] (const RackWire& w)
    {
        return isOutput (p.port) ? ! (getSource (w) == p.spot && sourcePort (w.wire.type) == p.port)
                                 : ! (getDestination (w) == p.spot && destinationPort (w.wire.type) == p.port);
    });

    return result;
}

std::vector<RackWire> Scene::hiddenWiresFrom (Spot spot) const
{
    std::vector<RackWire> result;

    if (spot.isChip())
        return result;

    const auto id = idOf (spot.rack);

    for (auto& r : racks)
        if (const auto key = keyOf (r.id); key != spot.rack && findLane (key) == nullptr)
            for (auto& w : r.wiring.getWires())
                if (w.from.isRemote() && w.from.instance == id && w.from.withoutInstance() == spot.node)
                    result.push_back ({ key, w });

    return result;
}

std::optional<RackWire> Scene::connectPorts (SpotPort a, SpotPort b, juce::String& whyNot) const
{
    const auto wire = makeWire ({ a.spot.node, a.port }, { b.spot.node, b.port }, whyNot);

    if (! wire.has_value())
        return std::nullopt;

    const auto& from = isOutput (a.port) ? a.spot : b.spot;
    const auto& to = isOutput (a.port) ? b.spot : a.spot;
    auto source = from.node;

    if (from.rack != to.rack && ! from.isChip())
        source = NodeRef::remote (idOf (from.rack), from.node);
    else if (from.isChip() && keyOf (from.node.instance) == to.rack)
        source = from.node.withoutInstance();

    return RackWire { to.rack, { source, to.node, wire->type } };
}

Rect Scene::getContentBounds() const
{
    if (! allTracks)
        return lanes.empty() ? Rect() : wiring::getContentBounds (lanes.front().boxes, lanes.front().routes);

    Rect all;

    for (auto& lane : lanes)
    {
        const auto content = lane.collapsed ? wiring::getContentBounds (lane.pills, {})
                                            : wiring::getContentBounds (lane.boxes, lane.routes);
        const Rect r (lane.origin.x + content.getX(), lane.top, juce::jmax (1.0f, content.getWidth()), lane.height);
        all = all.isEmpty() ? r : all.getUnion (r);
    }

    for (auto& c : crossWires)
        all = all.getUnion (c.route.getBounds());

    return all;
}

int Scene::getNumPlugins() const noexcept
{
    auto n = 0;

    for (auto& lane : lanes)
        n += lane.info.getNumPlugins();

    return n;
}

} // namespace tr::ui::wiring
