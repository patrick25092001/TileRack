// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WiringCanvas.h"
#include "NativeWindowing.h"

#include <cmath>

namespace tr::ui::wiring
{

using namespace overlay;

namespace
{
    // Screen px, independent of the zoom
    constexpr float kPortHit = 11.0f;           // radius
    constexpr float kSnapDistance = 28.0f;
    constexpr float kWireHit = 8.0f;
    constexpr float kDragThreshold = 4.0f;
    constexpr float kFitPadding = 40.0f;
    constexpr float kLaneMargin = 14.0f;        // above the first and below the last lane
    constexpr float kReadableZoom = 0.62f;      // the "All tracks" view opens at least this large
    constexpr float kReadableZoomWhenSmall = 0.5f;
    constexpr size_t kMaxHistory = 100;
    constexpr juce::uint32 kSettleMs = 400;     // a rack's answer comes before the snapshot that shows the result

    const char* const kCollapsedKey = "wiring.collapsed";

    juce::String arrow()                    { return utf8 (" \xe2\x86\x92 "); }
    juce::String dot()                      { return utf8 ("  \xc2\xb7  "); }

    juce::String restoreCommand (Routing routing, const std::optional<Wiring>& custom)
    {
        RackInfo r;
        r.routing = routing;
        r.custom = custom;
        return r.getRestoreCommand();
    }

    /** The shortest dispatcher line that turns one wiring into the other. */
    juce::String changeCommand (const Wiring& before, const Wiring& after)
    {
        std::vector<Wire> added, removed;

        for (auto& w : after.getWires())
            if (! before.contains (w))
                added.push_back (w);

        for (auto& w : before.getWires())
            if (! after.contains (w))
                removed.push_back (w);

        if (added.size() + removed.size() == 1)
        {
            const auto& w = added.empty() ? removed.front() : added.front();
            return juce::String (added.empty() ? "unwire " : "wire ") + engine::toString (w.from) + " " + engine::toString (w.to)
                     + " " + engine::toString (w.type);
        }

        return "wiring set " + wiringToText (after);
    }
}

const char* nameOf (Routing r)
{
    switch (r)
    {
        case Routing::serial:     return "Serial";
        case Routing::parallel:   return "Parallel";
        case Routing::workspaces: return "Workspaces";
        case Routing::wired:      return "Wired";
    }

    return "";
}

juce::String formatLatency (int samples, double sampleRate)
{
    if (samples <= 0)
        return "no latency";

    if (sampleRate <= 0.0)
        return juce::String (samples) + " smp";

    const auto ms = (double) samples * 1000.0 / sampleRate;
    return (ms < 99.95 ? juce::String (ms, 1) : juce::String (juce::roundToInt (ms))) + " ms";
}

//==============================================================================
WiringCanvas::WiringCanvas (RackSession& s, const Theme& t, bool allTracks)
    : session (s), theme (t)
{
    setOpaque (true);
    setWantsKeyboardFocus (false);      // a click on the canvas focuses the panel
    scene.setAccent (theme.accent);
    scene.setAllTracks (allTracks);

    for (auto& id : juce::StringArray::fromTokens (session.getUiMemory()[kCollapsedKey].toString(), " ", {}))
        scene.setCollapsed (link::parseInstanceId (id).value_or (kThisRack), true);
}

WiringCanvas::~WiringCanvas() = default;

void WiringCanvas::setTheme (const Theme& t)
{
    theme = t;
    scene.setAccent (theme.accent);
    repaint();
}

//== model ======================================================================================================
void WiringCanvas::refresh()        { refresh (editing); }

void WiringCanvas::refresh (bool keepPlaces)
{
    auto racks = session.getLinkedRacks();
    const auto now = juce::Time::getMillisecondCounter();

    for (auto it = pending.begin(); it != pending.end();)
    {
        const auto rack = std::find_if (racks.begin(), racks.end(), [&] (const RackInfo& r) { return ! r.isSelf && r.id == it->first; });

        if (rack == racks.end() || (it->second.unanswered <= 0 && (now >= it->second.dropAt || it->second.matches (*rack))))
        {
            it = pending.erase (it);
            continue;
        }

        it->second.applyTo (*rack);
        ++it;
    }

    if (const auto& wanted = scene.getOrderOverride(); ! wanted.empty())
        if (now >= orderDeadline || std::all_of (racks.begin(), racks.end(), [&] (const RackInfo& r)
                                                 {
                                                     const auto it = wanted.find (r.isSelf ? kThisRack : r.id);
                                                     return it == wanted.end() || it->second == r.lane;
                                                 }))
            scene.overrideOrder ({});

    // What the user is looking at stays where it is while lanes come, go and grow above it.
    std::optional<std::pair<RackKey, float>> anchor;

    if (auto* wire = std::get_if<WireDrag> (&gesture))
        anchor = { wire->anchor.spot.rack, 0.0f };
    else if (viewMoved && showsAllTracks())
        for (auto& lane : scene.getLanes())
            if (! anchor.has_value() && view.toScreen (Point (0.0f, lane.top + lane.height)).y > getViewArea().getY())
                anchor = { lane.key, 0.0f };

    if (anchor.has_value())
    {
        if (const auto* lane = scene.findLane (anchor->first))
            anchor->second = view.toScreen (Point (0.0f, lane->top)).y;
        else
            anchor.reset();
    }

    const auto oldContent = scene.getContentBounds();
    std::set<RackKey> replaced;
    const auto different = scene.setRacks (std::move (racks), session.getWindowManager().getFocusedWindow(), keepPlaces, replaced);

    for (auto rack : replaced)
        forgetHistory (rack);

    if (! different)
        return;

    if (! viewMoved && laidOut && ! isDragging() && ! keepPlaces && scene.getContentBounds() != oldContent)
        fitView (true);
    else if (anchor.has_value())
        if (const auto* lane = scene.findLane (anchor->first))
            view.offset.y += anchor->second - view.toScreen (Point (0.0f, lane->top)).y;

    dropStaleReferences();
    changed();
}

void WiringCanvas::setAllTracks (bool all)
{
    if (all == showsAllTracks())
        return;

    cancelGesture();
    endRename (false);
    scene.setAllTracks (all);
    viewMoved = false;
    flashed = {};
    refresh (false);

    for (auto& lane : scene.getLanes())
        scene.place (lane);

    scene.updateLanes();
    dropStaleReferences();
    fitView (true);

    if (onViewChosen)
        onViewChosen();
}

void WiringCanvas::forgetHistory (RackKey rack)
{
    for (auto* stack : { &undoStack, &redoStack })
        std::erase_if (*stack, [rack] (const Step& s)
        {
            return std::any_of (s.racks.begin(), s.racks.end(), [rack] (const RackState& r) { return r.rack == rack; });
        });
}

void WiringCanvas::nodeClosing (NodeRef ref)
{
    forgetHistory (kThisRack);

    if (gestureTouches ({ kThisRack, ref }))
        cancelGesture();
}

int WiringCanvas::getNumWires() const noexcept
{
    auto n = 0;

    for (auto& lane : scene.getLanes())
        n += (int) lane.info.wiring.getWires().size();

    return n;
}

Routing WiringCanvas::getRouting() const noexcept
{
    const auto* rack = scene.findRack (kThisRack);
    return rack != nullptr ? rack->routing : Routing::serial;
}

int WiringCanvas::getTotalLatency() const noexcept
{
    const auto* rack = scene.findRack (kThisRack);
    return rack != nullptr ? rack->totalLatency : 0;
}

std::optional<Point> WiringCanvas::getPortCentre (SpotPort port) const
{
    const auto box = scene.getBox (port.spot);
    return box.has_value() && box->has (port.port) ? std::optional (view.toScreen (box->getPortPosition (port.port))) : std::nullopt;
}

std::optional<Rect> WiringCanvas::getNodeBounds (Spot spot) const
{
    const auto box = scene.getBox (spot);
    return box.has_value() ? std::optional (view.toScreen (box->getBounds())) : std::nullopt;
}

std::optional<Point> WiringCanvas::getWireMidpoint (const RackWire& wire) const
{
    for (auto& c : scene.getCrossWires())
        if (c.wire == wire)
            return view.toScreen (c.route.middle);

    if (const auto* lane = scene.findLane (wire.rack); lane != nullptr && ! lane->collapsed)
        for (auto& route : lane->routes)
            if (route.wire == wire.wire)
                return view.toScreen (route.getMidpoint() + lane->origin);

    return std::nullopt;
}

std::optional<Rect> WiringCanvas::getLaneBounds (RackKey rack) const
{
    const auto* lane = showsAllTracks() ? scene.findLane (rack) : nullptr;

    if (lane == nullptr)
        return std::nullopt;

    return Rect (0.0f, view.toScreen (Point (0.0f, lane->top)).y, (float) getWidth(), lane->height * view.zoom);
}

std::optional<Rect> WiringCanvas::getLaneTitle (RackKey rack) const
{
    const auto bounds = getLaneBounds (rack);
    return bounds.has_value() ? std::optional (bounds->withWidth (getHeaderWidth())) : std::nullopt;
}

std::optional<Rect> WiringCanvas::getLaneButton (RackKey rack, Hit::Kind button) const
{
    const auto title = getLaneTitle (rack);

    if (! title.has_value())
        return std::nullopt;

    // The name stays in sight as long as something of the lane does.
    const auto inset = juce::jmin (title->getHeight() * 0.5f, 21.0f);
    const auto y = juce::jlimit (title->getY() + inset, title->getBottom() - inset, inset);
    const auto size = juce::jmin (24.0f, title->getHeight());
    const auto x = button == Hit::Kind::laneToggle ? 19.0f
                 : button == Hit::Kind::laneAdd    ? title->getRight() - 42.0f
                                                   : title->getRight() - 17.0f;
    return Rect (size, size).withCentre ({ x, y });
}

//== history ====================================================================================================
WiringCanvas::RackState WiringCanvas::capture (RackKey key) const
{
    RackState state;
    state.rack = key;

    if (const auto* rack = scene.findRack (key))
    {
        state.routing = rack->routing;
        state.custom = rack->custom;
        state.heard = rack->wiring;

        for (auto& n : rack->nodes)
            if (n.position.has_value())
            {
                state.positions[n.ref] = *n.position;
                state.saved = true;
            }
    }

    // The own rack is asked itself: this may be in the middle of an edit.
    if (key == kThisRack)
    {
        const auto now = session.getWiringSnapshot();
        state.routing = now.routing;
        state.custom = now.custom;
        state.heard = session.getWiring();
    }

    if (const auto* lane = scene.findLane (key))
    {
        state.positions = lane->positions;

        if (key == kThisRack)
            state.saved = std::any_of (lane->boxes.begin(), lane->boxes.end(), [this] (const Box& b)
                                       { return ! b.ref.isRemote() && session.getNodePosition (b.ref).has_value(); });
    }

    return state;
}

WiringCanvas::Step WiringCanvas::capture (const std::vector<RackKey>& racks) const
{
    Step step;

    for (auto rack : racks)
        if (std::none_of (step.racks.begin(), step.racks.end(), [rack] (const RackState& r) { return r.rack == rack; }))
            step.racks.push_back (capture (rack));

    return step;
}

void WiringCanvas::remember (Step before)
{
    if (std::all_of (before.racks.begin(), before.racks.end(), [this] (const RackState& r)
                     {
                         const auto now = capture (r.rack);
                         return now.hasSameWiringAs (r) && now.hasSamePlacesAs (r);
                     }))
        return;

    if (before.id == 0)
        before.id = ++lastStep;

    undoStack.push_back (std::move (before));
    redoStack.clear();

    if (undoStack.size() > kMaxHistory)
        undoStack.erase (undoStack.begin());

    changed();
}

void WiringCanvas::forgetStep (int id)
{
    for (auto* stack : { &undoStack, &redoStack })
        std::erase_if (*stack, [id] (const Step& s) { return s.id == id; });
}

void WiringCanvas::undo()   { travel (undoStack, redoStack, "Undone", "Nothing to undo"); }
void WiringCanvas::redo()   { travel (redoStack, undoStack, "Redone", "Nothing to redo"); }

void WiringCanvas::travel (std::vector<Step>& from, std::vector<Step>& to, const char* done, const char* nothing)
{
    cancelGesture();

    if (from.empty())
    {
        flash (nothing, Status::Tone::hint);
        return;
    }

    flashed = {};
    const auto step = std::move (from.back());
    from.pop_back();

    std::vector<RackKey> racks;

    for (auto& r : step.racks)
        racks.push_back (r.rack);

    auto now = capture (racks);
    now.id = ++lastStep;
    to.push_back (now);

    {
        const juce::ScopedValueSetter<bool> svs (editing, true);

        for (auto& state : step.racks)
        {
            const auto current = std::find_if (now.racks.begin(), now.racks.end(), [&] (const RackState& r) { return r.rack == state.rack; });
            auto* lane = scene.findLane (state.rack);

            if (lane != nullptr)
                lane->positions = state.positions;

            if (state.rack == kThisRack)
            {
                session.clearNodePositions();

                if (state.saved)
                    for (auto& [ref, position] : state.positions)
                        session.setNodePosition (ref, position);

                if (! state.hasSameWiringAs (*current))
                    session.restoreWiringSnapshot ({ state.routing, state.custom });
            }
            else
            {
                expect (state.rack, state);

                if (! state.hasSamePlacesAs (*current))
                    send (state.rack, state.saved ? getPlaceCommand (state.positions) : juce::String ("wiring arrange"), now.id);

                if (! state.hasSameWiringAs (*current))
                    send (state.rack, restoreCommand (state.routing, state.custom), now.id);
            }

            if (lane = scene.findLane (state.rack); lane != nullptr)
                scene.applyPositions (*lane);
        }

        scene.updateLanes();
        refresh();
    }

    dropStaleReferences();
    changed();

    // (An answer that came at once may have said something else already.)
    if (flashed.tone != Status::Tone::error || flashed.text.isEmpty())
    {
        const auto elsewhere = racks.size() == 1 && racks.front() != kThisRack ? " in " + nameOfRack (racks.front()) : juce::String();
        flash (done + elsewhere, Status::Tone::normal);
    }
}

//== other racks ================================================================================================
bool WiringCanvas::Pending::matches (const RackInfo& r) const
{
    if ((heard.has_value() && ! (*heard == r.wiring)) || (routing.has_value() && *routing != r.routing)
         || (custom.has_value() && ! (*custom == r.custom)))
        return false;

    if (places.has_value())
        for (auto& n : r.nodes)
        {
            const auto it = places->find (n.ref);

            if (n.position.has_value() != (it != places->end())
                 || (n.position.has_value() && n.position->getDistanceFrom (it->second) > 0.6f))
                return false;
        }

    return true;
}

void WiringCanvas::Pending::applyTo (RackInfo& r) const
{
    if (heard.has_value())      r.wiring = *heard;
    if (routing.has_value())    r.routing = *routing;
    if (custom.has_value())     r.custom = *custom;

    if (places.has_value())
        for (auto& n : r.nodes)
        {
            const auto it = places->find (n.ref);
            n.position = it != places->end() ? std::optional (it->second) : std::nullopt;
        }
}

void WiringCanvas::expect (RackKey rack, const RackState& state)
{
    auto& p = pending[rack];
    p.heard = state.heard;
    p.routing = state.routing;
    p.custom = state.custom;
    p.places = state.saved ? state.positions : Positions();
    p.dropAt = juce::Time::getMillisecondCounter() + kSettleMs;
}

void WiringCanvas::send (RackKey rack, const juce::String& line, int step, std::optional<Follower> then)
{
    const auto safe = juce::Component::SafePointer<WiringCanvas> (this);
    const auto thenId = then.has_value() ? scene.idOf (then->rack) : link::kNoInstance;

    if (const auto it = pending.find (rack); it != pending.end())
        ++it->second.unanswered;

    // (The session outlives the answers; the editor may be closed by then.)
    session.dispatchTo (scene.idOf (rack), line, [safe, &owner = session, rack, step, then, thenId] (juce::Result result)
    {
        if (then.has_value() && result.wasOk())
            owner.dispatchTo (thenId, then->line, [safe, key = then->rack, step] (juce::Result r)
            {
                if (safe != nullptr)
                    safe->answered (key, step, r);
            });

        if (safe != nullptr)
        {
            if (then.has_value() && result.failed())
                safe->pending.erase (then->rack);

            safe->answered (rack, step, result);
        }
    });
}

void WiringCanvas::answered (RackKey rack, int step, const juce::Result& result)
{
    const auto it = pending.find (rack);

    if (result.failed())
    {
        // Back to what the rack reports.
        if (it != pending.end())
            pending.erase (it);

        forgetStep (step);
        refresh (false);
        flash (nameOfRack (rack) + ": " + result.getErrorMessage(), Status::Tone::error);
        return;
    }

    if (it != pending.end())
    {
        it->second.unanswered = juce::jmax (0, it->second.unanswered - 1);
        it->second.dropAt = juce::Time::getMillisecondCounter() + kSettleMs;
    }

    refresh (true);
}

juce::String WiringCanvas::getPlaceCommand (const Positions& positions) const
{
    juce::String line = "wiring place";

    for (auto& [ref, p] : positions)
        line << " " << engine::toString (ref) << " " << juce::String (p.x, 1) << " " << juce::String (p.y, 1);

    return line;
}

//== editing ====================================================================================================
Wiring::CapsOf WiringCanvas::capsOf (RackKey key) const
{
    // Whether a node of another rack has the port was checked with the graph of all racks.
    if (key == kThisRack)
        return [this] (NodeRef n) { return session.getEngine().getNodeCaps (n); };

    return [this, key] (NodeRef n)
    {
        if (n.isRemote())
            return NodeCaps { false, true, false, false, true };

        const auto* rack = scene.findRack (key);
        const auto* node = rack != nullptr ? rack->findNode (n) : nullptr;
        return node != nullptr ? node->caps : NodeCaps {};
    };
}

bool WiringCanvas::edit (const std::vector<Change>& changes, const juce::String& message, std::optional<Step> before, bool inSequence)
{
    std::vector<RackKey> racks;

    for (auto& c : changes)
        racks.push_back (c.rack);

    auto start = before.has_value() ? *before : capture (racks);
    start.id = ++lastStep;

    const auto owner = racks.front();
    const auto* ownerInfo = scene.findRack (owner);
    const auto oldRouting = ownerInfo != nullptr ? ownerInfo->routing : Routing::wired;
    flashed = {};
    juce::String whyNot;
    auto ok = false;

    {
        // The nodes stay where they are: only changes from elsewhere arrange them anew.
        const juce::ScopedValueSetter<bool> svs (editing, true);

        for (size_t i = 0; i < changes.size(); ++i)
        {
            const auto& change = changes[i];

            if (auto* lane = scene.findLane (change.rack))
                lane->arrangedByHand = true;

            if (change.rack == kThisRack)
            {
                auto accepted = false;
                const auto done = session.editWiring ([&] (Wiring& w) { return accepted = change.edit (w, whyNot); });
                ok = ok || done;

                if (accepted && ! done && whyNot.isEmpty())
                    whyNot = "That would create a feedback loop through another rack";

                if (inSequence && ! done)
                    break;

                continue;
            }

            /** Shows the change and returns the command for it; empty if it can't be made. */
            const auto prepare = [this] (const Change& c, juce::String& reason)
            {
                const auto* rack = scene.findRack (c.rack);
                auto wiring = rack != nullptr ? rack->wiring : Wiring();

                if (rack == nullptr || ! c.edit (wiring, reason))
                    return juce::String();

                const auto line = changeCommand (rack->wiring, wiring);

                if (c.rack != kThisRack)
                {
                    auto state = capture (c.rack);
                    state.routing = Routing::wired;
                    state.heard = wiring;
                    state.custom = wiring;
                    expect (c.rack, state);
                }

                return line;
            };

            const auto line = prepare (change, whyNot);

            if (line.isEmpty())
            {
                if (inSequence)
                    break;

                continue;
            }

            ok = true;
            std::optional<Follower> then;

            if (inSequence && i + 1 < changes.size())
            {
                juce::String ignored;

                if (const auto next = prepare (changes[i + 1], ignored); next.isNotEmpty())
                {
                    then = Follower { changes[i + 1].rack, next };

                    if (const auto it = pending.find (then->rack); it != pending.end())
                        ++it->second.unanswered;
                }
            }

            send (change.rack, line, start.id, then);

            if (then.has_value())
                break;
        }

        refresh();
    }

    if (flashed.tone == Status::Tone::error && flashed.text.isNotEmpty())
        return false;       // refused at once

    remember (start);

    if (! ok)
        flash (whyNot.isNotEmpty() ? whyNot : juce::String ("That didn't change anything"), Status::Tone::error);
    else if (oldRouting != Routing::wired)
        flash (message + (owner == kThisRack ? juce::String (". This is your own wiring now, ") : ". " + nameOfRack (owner) + " has its own wiring now, ")
                 + engine::toString (oldRouting) + " routing is one click away", Status::Tone::good);
    else
        flash (message, Status::Tone::good);

    return ok;
}

void WiringCanvas::connect (const RackWire& wire, std::optional<RackWire> instead)
{
    const auto add = [this, wire] (Wiring& w, juce::String& whyNot) { return w.connect (wire.wire, capsOf (wire.rack), &whyNot); };
    const auto text = "Connected " + describeWire (wire);
    auto done = false;

    if (instead.has_value() && instead->rack != wire.rack)
    {
        // The new one first: if that rack refuses it, the old one stays.
        done = edit ({ { wire.rack, add },
                       { instead->rack, [old = instead->wire] (Wiring& w, juce::String&) { return w.disconnect (old); } } },
                     text, std::nullopt, true);
    }
    else
    {
        done = edit ({ { wire.rack, [&] (Wiring& w, juce::String& whyNot)
                         {
                             if (instead.has_value())
                                 w.disconnect (instead->wire);

                             return add (w, whyNot);
                         } } }, text);
    }

    if (done && scene.contains (wire))
        select (wire);
}

void WiringCanvas::disconnect (const std::vector<RackWire>& wires, const juce::String& message)
{
    if (wires.empty())
        return;

    std::map<RackKey, std::vector<Wire>> byRack;

    for (auto& w : wires)
        byRack[w.rack].push_back (w.wire);

    std::vector<Change> changes;

    for (auto& [rack, list] : byRack)
        changes.push_back ({ rack, [toRemove = list] (Wiring& w, juce::String&)
                             {
                                 auto any = false;

                                 for (auto& wire : toRemove)
                                     any = w.disconnect (wire) || any;

                                 return any;
                             } });

    edit (changes, message.isNotEmpty() ? message
                 : wires.size() == 1    ? "Removed " + describeWire (wires.front())
                                        : "Removed " + juce::String (wires.size()) + " wires");
}

void WiringCanvas::disconnectNode (Spot spot)
{
    if (const auto wires = scene.wiresAt (spot); ! wires.empty())
        disconnect (wires, "Disconnected " + nameOfNode (spot));
    else
        flash (nameOfNode (spot) + " has no wires", Status::Tone::hint);
}

void WiringCanvas::toggleBypass (Spot spot)
{
    const auto* info = scene.findInfo (spot);

    if (info == nullptr || ! spot.isPlugin())
        return;

    if (info->missing)
    {
        flash (nameOfNode (spot) + " isn't installed", Status::Tone::error);
        return;
    }

    if (spot.rack == kThisRack)
        run ("bypass", engine::toString (spot.node));
    else
        send (spot.rack, "bypass " + engine::toString (spot.node), 0);

    refresh();
}

void WiringCanvas::closePlugin (Spot spot)
{
    if (spot.rack == kThisRack)
        run ("closewindow", engine::toString (spot.node));
    else
        send (spot.rack, "closewindow " + engine::toString (spot.node), 0);
}

void WiringCanvas::showPlugin (Spot spot)
{
    const auto name = nameOfNode (spot);

    if (spot.isChip())      // the plugin the chip stands for
        spot = { scene.keyOf (spot.node.instance), spot.node.withoutInstance() };

    if (! spot.isPlugin())
        return;

    if (spot.rack == kThisRack)
    {
        runAndClose ("focuswindow", engine::toString (spot.node));
        return;
    }

    // The window stays above ours.
    auto* peer = getPeer();
    auto* owner = peer != nullptr ? native::topLevelWindowOf (peer->getNativeHandle()) : nullptr;
    flash ("Opening " + name, Status::Tone::normal);
    send (spot.rack, "showplugin " + engine::toString (spot.node)
                       + (owner != nullptr ? " " + juce::String ((juce::int64) (juce::pointer_sized_int) owner) : juce::String()), 0);
}

void WiringCanvas::addPlugin (RackKey rack)
{
    runAndClose ("exec", rack == kThisRack ? juce::String ("launcher") : "launcher @" + link::toString (scene.idOf (rack)));
}

void WiringCanvas::savePositions (Lane& lane, int step)
{
    if (lane.key == kThisRack)
    {
        for (auto& [ref, position] : lane.positions)
            if (findBox (lane.boxes, ref) != nullptr)
                session.setNodePosition (ref, position);

        return;
    }

    auto state = capture (lane.key);
    state.saved = true;
    std::erase_if (state.positions, [&lane] (const auto& p) { return findBox (lane.boxes, p.first) == nullptr; });
    expect (lane.key, state);
    send (lane.key, getPlaceCommand (state.positions), step);
}

void WiringCanvas::setRouting (RackKey rack, Routing r)
{
    const auto before = capture (rack);

    if (before.routing == r)
        return;

    auto step = capture (std::vector<RackKey> { rack });

    if (rack == kThisRack)
    {
        run ("routing", engine::toString (r));
        refresh();
        remember (step);
        return;
    }

    step.id = ++lastStep;
    undoStack.push_back (step);     // (the rack still says what it was)
    redoStack.clear();
    flash (nameOfRack (rack) + ": " + juce::String (nameOf (r)).toLowerCase() + " routing", Status::Tone::normal);
    send (rack, juce::String ("routing ") + engine::toString (r), step.id);
}

void WiringCanvas::resetWiring (RackKey rack)
{
    auto step = capture (std::vector<RackKey> { rack });

    if (rack == kThisRack)
    {
        run ("wiring", "reset");
        refresh();
        remember (step);
        flash ("Reset to one chain in rack order. Ctrl+Z brings your wires back", Status::Tone::normal);
        return;
    }

    step.id = ++lastStep;
    undoStack.push_back (step);
    redoStack.clear();
    flash (nameOfRack (rack) + ": one chain in rack order. Ctrl+Z brings the wires back", Status::Tone::normal);
    send (rack, "wiring reset", step.id);
}

void WiringCanvas::arrange (std::optional<RackKey> only)
{
    cancelGesture();
    std::vector<RackKey> racks;

    for (auto& lane : scene.getLanes())
        if (! only.has_value() || lane.key == *only)
            racks.push_back (lane.key);

    auto before = capture (racks);
    before.id = ++lastStep;

    for (auto& state : before.racks)
    {
        if (state.rack == kThisRack)
        {
            session.clearNodePositions();
        }
        else if (state.saved)
        {
            auto next = state;
            next.saved = false;
            expect (state.rack, next);
            send (state.rack, "wiring arrange", before.id);
        }
    }

    refresh (false);

    for (auto rack : racks)
        if (auto* lane = scene.findLane (rack))
            scene.place (*lane);

    scene.updateLanes();
    remember (before);

    if (! only.has_value())
        fitView (true);

    changed();
}

void WiringCanvas::removeSelected()
{
    if (selectedWire.has_value())
        disconnect ({ *selectedWire });
    else if (selectedNode.has_value())
        disconnectNode (*selectedNode);
    else
        flash ("Select a wire or a plugin first", Status::Tone::hint);
}

void WiringCanvas::bypassSelected()
{
    if (selectedNode.has_value() && selectedNode->isPlugin())
        toggleBypass (*selectedNode);
    else
        flash ("Select a plugin first", Status::Tone::hint);
}

void WiringCanvas::showSelected()
{
    if (selectedNode.has_value())
        showPlugin (*selectedNode);
}

void WiringCanvas::selectNext (int delta)
{
    // By place on the canvas, as one reads: rows from the top, each from the left.
    std::vector<std::pair<Spot, Rect>> order;

    for (auto& lane : scene.getLanes())
    {
        const auto first = order.size();

        for (auto& box : lane.collapsed ? lane.pills : lane.boxes)
            order.push_back ({ { lane.key, box.ref }, box.getBounds() + lane.origin });

        std::stable_sort (order.begin() + (std::ptrdiff_t) first, order.end(), [&lane] (const auto& a, const auto& b)
        {
            const auto ra = std::floor ((a.second.getY() - lane.origin.y) / kNodeHeight), rb = std::floor ((b.second.getY() - lane.origin.y) / kNodeHeight);
            return ra != rb ? ra < rb : a.second.getX() < b.second.getX();
        });
    }

    if (order.empty())
        return;

    const auto count = (int) order.size();
    const auto it = std::find_if (order.begin(), order.end(), [this] (const auto& o) { return selectedNode == o.first; });
    const auto next = it == order.end() ? (delta > 0 ? 0 : count - 1) : ((int) (it - order.begin()) + delta + count) % count;
    select (order[(size_t) next].first);

    const auto r = view.toScreen (order[(size_t) next].second).expanded (16.0f);
    const auto moved = r.constrainedWithin (getViewArea()).getPosition() - r.getPosition();

    if (moved != Point())
    {
        view.offset += moved;
        viewMoved = true;
        keepVisible();
    }

    changed();
}

//== lanes ======================================================================================================
void WiringCanvas::setCollapsed (RackKey rack, bool shouldBeCollapsed)
{
    const auto before = getLaneTitle (rack);
    scene.setCollapsed (rack, shouldBeCollapsed);

    juce::StringArray ids;

    for (auto& lane : scene.getLanes())
        if (lane.collapsed)
            ids.add (lane.key == kThisRack ? juce::String ("this") : link::toString (lane.key));

    session.getUiMemory().set (kCollapsedKey, ids.joinIntoString (" "));

    // The chevron stays under the mouse.
    if (const auto after = getLaneTitle (rack); before.has_value() && after.has_value())
        view.offset.y += before->getY() - after->getY();

    keepVisible();
    dropStaleReferences();
    changed();
}

void WiringCanvas::setAllCollapsed (bool shouldBeCollapsed)
{
    std::vector<RackKey> racks;

    for (auto& lane : scene.getLanes())
        racks.push_back (lane.key);

    for (auto rack : racks)
        setCollapsed (rack, shouldBeCollapsed);

    fitView (true);
}

bool WiringCanvas::areAllCollapsed() const
{
    const auto& lanes = scene.getLanes();
    return ! lanes.empty() && std::all_of (lanes.begin(), lanes.end(), [] (const Lane& l) { return l.collapsed; });
}

void WiringCanvas::moveLane (RackKey rack, int newIndex)
{
    std::vector<RackKey> order;

    for (auto& lane : scene.getLanes())
        order.push_back (lane.key);

    const auto old = scene.indexOf (rack);
    newIndex = juce::jlimit (0, juce::jmax (0, (int) order.size() - 1), newIndex);

    if (old < 0 || old == newIndex)
        return;

    order.erase (order.begin() + old);
    order.insert (order.begin() + newIndex, rack);

    std::map<RackKey, int> wanted;

    for (size_t i = 0; i < order.size(); ++i)
        wanted[order[i]] = (int) i;

    scene.overrideOrder (wanted);
    orderDeadline = juce::Time::getMillisecondCounter() + 3000;
    flash (nameOfRack (rack) + " moved", Status::Tone::normal);

    for (auto& [key, index] : wanted)
        if (const auto* info = scene.findRack (key); info != nullptr && info->lane != index)
            send (key, "wiring lane " + juce::String (index), 0);

    refresh (true);
}

void WiringCanvas::beginRename (RackKey rack)
{
    const auto title = getLaneTitle (rack);
    const auto* info = scene.findRack (rack);

    if (! title.has_value() || info == nullptr)
        return;

    endRename (false);
    cancelGesture();
    renaming = rack;
    renameEditor = std::make_unique<SearchField> (theme, 13.5f, "Track name");
    renameEditor->setText (info->name, false);
    renameEditor->setIndents (6, 0);
    renameEditor->setColour (juce::TextEditor::backgroundColourId, theme.background);
    renameEditor->setBounds (title->withTrimmedLeft (32.0f).withTrimmedRight (6.0f).withHeight (24.0f)
                                   .withY (getLaneButton (rack, Hit::Kind::laneToggle)->getCentreY() - 12.0f).toNearestInt());

    // Whatever ends it happens after the editor's own handler.
    const auto later = [this] (bool accept)
    {
        juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<WiringCanvas> (this), editor = renameEditor.get(), accept]
        {
            if (safe != nullptr && safe->renameEditor.get() == editor)
                safe->endRename (accept);
        });
    };

    renameEditor->onKey = [later] (const juce::KeyPress& key)
    {
        if (key == juce::KeyPress::returnKey || key == juce::KeyPress::escapeKey)
        {
            later (key == juce::KeyPress::returnKey);
            return true;
        }

        return false;
    };

    renameEditor->onFocusLost = [later] { later (true); };
    addAndMakeVisible (*renameEditor);
    renameEditor->selectAll();

    if (isShowing())
        renameEditor->grabKeyboardFocus();

    flash ("Enter keeps the name, Esc the old one. Empty: the name of the track in your DAW", Status::Tone::normal);
}

void WiringCanvas::endRename (bool accept)
{
    if (renameEditor == nullptr)
        return;

    auto editor = std::move (renameEditor);     // (removing it takes its focus, which would end up here again)
    editor->onFocusLost = nullptr;
    const auto text = editor->getText().trim();
    const auto hadFocus = editor->hasKeyboardFocus (true);
    editor.reset();
    flashed = {};

    const auto* info = scene.findRack (renaming);

    if (accept && info != nullptr && text != info->name)
        send (renaming, "rackname " + text, 0);

    if (auto* panel = getParentComponent(); hadFocus && panel != nullptr && panel->isShowing())
        panel->grabKeyboardFocus();

    changed();
}

//== gestures ===================================================================================================
bool WiringCanvas::isDragging() const
{
    if (auto* w = std::get_if<WireDrag> (&gesture))  return w->moved;
    if (auto* n = std::get_if<NodeDrag> (&gesture))  return n->moved;
    if (auto* l = std::get_if<LaneDrag> (&gesture))  return l->moved;
    return false;
}

bool WiringCanvas::cancelGesture()
{
    const auto wasDragging = isDragging();
    auto cancelled = std::exchange (gesture, std::monostate());

    if (auto* n = std::get_if<NodeDrag> (&cancelled); n != nullptr && n->moved)
    {
        if (auto* lane = scene.findLane (n->spot.rack))
        {
            lane->positions = n->before.racks.front().positions;
            scene.applyPositions (*lane);
            scene.updateLane (*lane);
        }
    }

    changed();
    return wasDragging;
}

void WiringCanvas::dropStaleReferences()
{
    const auto exists = [this] (const Spot& s) { return scene.findInfo (s) != nullptr; };

    if (selectedNode.has_value() && ! exists (*selectedNode))           selectedNode.reset();
    if (selectedWire.has_value() && ! scene.contains (*selectedWire))   selectedWire.reset();

    if (hover.isInHeader() ? scene.findLane (hover.spot.rack) == nullptr
                           : (hover.kind == Hit::Kind::wire ? ! scene.contains (hover.wire)
                                                            : hover.kind != Hit::Kind::nothing && ! exists (hover.spot)))
        hover = {};

    if (renameEditor != nullptr && scene.findLane (renaming) == nullptr)
        endRename (false);

    if (auto* wire = std::get_if<WireDrag> (&gesture))
    {
        if (! exists (wire->anchor.spot) || (wire->picked.has_value() && ! scene.contains (*wire->picked)))
        {
            const auto gone = wire->moved && scene.findLane (wire->anchor.spot.rack) == nullptr;
            cancelGesture();

            if (gone)
                flash ("That track is gone", Status::Tone::warning);
        }
        else
        {
            updateLegalTargets (*wire);

            if (wire->moved)
                updateWireDrag (*wire);
        }
    }
    else if (auto* node = std::get_if<NodeDrag> (&gesture); node != nullptr && ! exists (node->spot))
    {
        gesture = std::monostate();
    }
    else if (auto* lane = std::get_if<LaneDrag> (&gesture); lane != nullptr && scene.findLane (lane->rack) == nullptr)
    {
        gesture = std::monostate();
    }
}

bool WiringCanvas::gestureTouches (Spot spot) const
{
    if (auto* wire = std::get_if<WireDrag> (&gesture))
        return wire->anchor.spot == spot
                || (wire->picked.has_value() && (scene.getSource (*wire->picked) == spot || scene.getDestination (*wire->picked) == spot));

    if (auto* node = std::get_if<NodeDrag> (&gesture))
        return node->spot == spot;

    return false;
}

//== selection and hover ========================================================================================
void WiringCanvas::select (Spot spot)               { selectedNode = spot; selectedWire.reset(); changed(); }
void WiringCanvas::select (const RackWire& wire)    { selectedWire = wire; selectedNode.reset(); changed(); }

void WiringCanvas::selectHit (const Hit& hit)
{
    if (hit.kind == Hit::Kind::wire)
    {
        select (hit.wire);
    }
    else if (hit.kind != Hit::Kind::nothing && ! hit.isInHeader())
    {
        select (hit.spot);
    }
    else
    {
        selectedNode.reset();
        selectedWire.reset();
        changed();
    }
}

void WiringCanvas::setHover (const Hit& hit)
{
    switch (hit.kind)
    {
        case Hit::Kind::port:
        case Hit::Kind::bypass:
        case Hit::Kind::wire:
        case Hit::Kind::outgoing:
        case Hit::Kind::laneToggle:
        case Hit::Kind::laneAdd:
        case Hit::Kind::laneMenu:   setMouseCursor (juce::MouseCursor::PointingHandCursor); break;
        case Hit::Kind::laneTitle:
        case Hit::Kind::node:       setMouseCursor (juce::MouseCursor::DraggingHandCursor); break;
        case Hit::Kind::nothing:    setMouseCursor (juce::MouseCursor::NormalCursor); break;
    }

    if (! (hit == hover))
    {
        hover = hit;
        changed();
    }
}

std::vector<Spot> WiringCanvas::drawOrder (const Lane& lane) const
{
    std::vector<Spot> order;

    for (auto& box : lane.collapsed ? lane.pills : lane.boxes)
        order.push_back ({ lane.key, box.ref });

    const auto* drag = std::get_if<NodeDrag> (&gesture);
    const auto top = drag != nullptr ? std::optional (drag->spot) : selectedNode;
    std::stable_partition (order.begin(), order.end(), [top] (const Spot& s) { return top != s; });
    return order;
}

Point WiringCanvas::bypassCentre (const Box& box) const     { return view.toScreen (box.position + Point (26.0f, 28.0f)); }

Point WiringCanvas::outgoingMark (const Box& box) const
{
    const auto r = view.toScreen (box.getBounds());
    const auto y = box.has (Port::audioOut) ? view.toScreen (box.getPortPosition (Port::audioOut)).y - 19.0f : r.getY() - 2.0f;
    return { r.getRight() + 4.0f, juce::jmax (r.getY() - 6.0f, y) };
}

bool WiringCanvas::isMarkShown (Spot spot) const        { return ! showsAllTracks() && ! scene.hiddenWiresFrom (spot).empty(); }

std::optional<SpotPort> WiringCanvas::portAt (Point p, float radius, const std::function<bool (const SpotPort&)>& accept) const
{
    std::optional<SpotPort> best;

    for (auto& lane : scene.getLanes())
    {
        // The pills of a collapsed lane take wires as a whole.
        if (lane.collapsed)
            continue;

        if (showsAllTracks())
        {
            const auto bounds = *getLaneBounds (lane.key);

            if (p.y < bounds.getY() - radius || p.y > bounds.getBottom() + radius)
                continue;
        }

        for (auto& box : lane.boxes)
        {
            for (auto port : box.getPorts())
            {
                const auto distance = view.toScreen (box.getPortPosition (port) + lane.origin).getDistanceFrom (p);

                if (distance <= radius && accept ({ { lane.key, box.ref }, port }))
                {
                    radius = distance;
                    best = { { lane.key, box.ref }, port };
                }
            }
        }
    }

    return best;
}

std::optional<Spot> WiringCanvas::nodeAt (Point p) const
{
    for (auto& lane : scene.getLanes())
    {
        const auto order = drawOrder (lane);

        for (auto it = order.rbegin(); it != order.rend(); ++it)
            if (const auto r = getNodeBounds (*it); r.has_value() && r->contains (p))
                return *it;
    }

    return std::nullopt;
}

Hit WiringCanvas::hitTest (Point p) const
{
    if (showsAllTracks() && p.x < getHeaderWidth())
    {
        for (auto& lane : scene.getLanes())
        {
            if (! getLaneTitle (lane.key)->contains (p))
                continue;

            for (auto button : { Hit::Kind::laneToggle, Hit::Kind::laneAdd, Hit::Kind::laneMenu })
                if (getLaneButton (lane.key, button)->contains (p))
                    return { .kind = button, .spot = { lane.key, {} } };

            return { .kind = Hit::Kind::laneTitle, .spot = { lane.key, {} } };
        }

        return {};
    }

    if (const auto port = portAt (p, kPortHit, [] (const SpotPort&) { return true; }))
        return { .kind = Hit::Kind::port, .spot = port->spot, .port = port->port };

    if (! showsAllTracks())
        for (auto& lane : scene.getLanes())
            for (auto& box : lane.boxes)
                if (outgoingMark (box).getDistanceFrom (p) <= 11.0f && isMarkShown ({ lane.key, box.ref }))
                    return { .kind = Hit::Kind::outgoing, .spot = { lane.key, box.ref } };

    if (const auto spot = nodeAt (p))
    {
        const auto* lane = scene.findLane (spot->rack);
        const auto* info = scene.findInfo (*spot);

        if (spot->isPlugin() && ! lane->collapsed && showsBypassButton() && ! info->missing
             && bypassCentre (*scene.getBox (*spot)).getDistanceFrom (p) <= 11.0f)
            return { .kind = Hit::Kind::bypass, .spot = *spot };

        return { .kind = Hit::Kind::node, .spot = *spot };
    }

    Hit nearest;
    auto best = kWireHit;

    const auto consider = [&] (float distance, const RackWire& wire)
    {
        if (distance * view.zoom <= best)
        {
            best = distance * view.zoom;
            nearest = { .kind = Hit::Kind::wire, .spot = {}, .wire = wire };
        }
    };

    const auto onCanvas = view.toCanvas (p);

    for (auto& lane : scene.getLanes())
        if (! lane.collapsed)
            for (auto& route : lane.routes)
                consider (route.distanceTo (onCanvas - lane.origin), { lane.key, route.wire });

    for (auto& c : scene.getCrossWires())
        consider (c.route.distanceTo (onCanvas), c.wire);

    return nearest;
}

std::vector<RackWire> WiringCanvas::getEmphasisedWires() const
{
    if (auto* drag = std::get_if<NodeDrag> (&gesture); drag != nullptr && drag->splice.has_value())
        return { { drag->spot.rack, *drag->splice } };

    if (isDragging() && ! std::holds_alternative<NodeDrag> (gesture))
        return {};

    if (hover.kind == Hit::Kind::wire)                                          return { hover.wire };
    if (hover.kind == Hit::Kind::port)                                          return scene.wiresAt (SpotPort { hover.spot, hover.port });
    if (hover.kind == Hit::Kind::node || hover.kind == Hit::Kind::bypass)       return scene.wiresAt (hover.spot);
    if (selectedWire.has_value())                                               return { *selectedWire };
    if (selectedNode.has_value())                                               return scene.wiresAt (*selectedNode);
    return {};
}

//== dragging a wire ============================================================================================
bool WiringCanvas::isPickedUp (const RackWire& wire) const
{
    const auto* drag = std::get_if<WireDrag> (&gesture);
    return drag != nullptr && drag->moved && drag->picked == wire;
}

void WiringCanvas::beginWireDrag (SpotPort port, bool alwaysNew)
{
    WireDrag drag;
    drag.anchor = drag.pressedPort = port;

    // An input with one wire: pull that wire out. (Ctrl: a second one.)
    if (const auto attached = scene.wiresAt (port); ! isOutput (port.port) && attached.size() == 1 && ! alwaysNew)
    {
        drag.picked = attached.front();
        drag.anchor = { scene.getSource (attached.front()), sourcePort (attached.front().wire.type) };
    }

    updateLegalTargets (drag);
    gesture = std::move (drag);
}

void WiringCanvas::updateLegalTargets (WireDrag& drag) const
{
    auto racks = scene.getRacks();

    if (drag.picked.has_value())
        for (auto& r : racks)
            if (r.id == scene.idOf (drag.picked->rack))
                r.wiring.disconnect (drag.picked->wire);

    drag.graph = std::make_shared<const LinkGraph> (racks);
    drag.legal.clear();
    drag.onlyLoops = false;
    juce::String whyNot;

    for (auto& lane : scene.getLanes())
        for (auto& box : lane.boxes)
            for (auto port : box.getPorts())
                if (isOutput (port) != isOutput (drag.anchor.port))
                    if (const auto wire = scene.connectPorts (drag.anchor, { { lane.key, box.ref }, port }, whyNot))
                    {
                        if (drag.graph->canConnect (scene.idOf (wire->rack), wire->wire, whyNot))
                            drag.legal.push_back ({ { lane.key, box.ref }, port });
                        else if (whyNot.contains ("loop"))
                            drag.onlyLoops = true;
                    }

    drag.onlyLoops = drag.onlyLoops && drag.legal.empty();
}

namespace
{
    Port matchingPort (Port anchor, const Box& box)
    {
        switch (anchor)
        {
            case Port::midiOut:     return Port::midiIn;
            case Port::midiIn:      return Port::midiOut;
            case Port::audioIn:
            case Port::sidechainIn: return Port::audioOut;
            case Port::audioOut:    break;
        }

        return ! box.has (Port::audioIn) && box.has (Port::sidechainIn) ? Port::sidechainIn : Port::audioIn;
    }
}

void WiringCanvas::updateWireDrag (WireDrag& drag)
{
    const auto isLegal = [&] (const SpotPort& p) { return std::find (drag.legal.begin(), drag.legal.end(), p) != drag.legal.end(); };
    const auto notAnchor = [&] (const SpotPort& p) { return ! (p == drag.anchor); };

    // The port right under the mouse, else the nearest one that is possible, else the plugin's obvious one.
    std::optional<SpotPort> target;

    if (getViewArea().contains (drag.mouse))
    {
        target = portAt (drag.mouse, kPortHit, notAnchor);

        if (! target.has_value())
            target = portAt (drag.mouse, kSnapDistance, isLegal);

        if (! target.has_value())
            if (const auto spot = nodeAt (drag.mouse); spot.has_value() && *spot != drag.anchor.spot)
                target = SpotPort { *spot, matchingPort (drag.anchor.port, *scene.getBox (*spot)) };
    }

    drag.target = target;
    drag.wire.reset();
    drag.reason = {};

    if (target.has_value())
    {
        if (const auto wire = scene.connectPorts (drag.anchor, *target, drag.reason))
        {
            if (drag.graph->canConnect (scene.idOf (wire->rack), wire->wire, drag.reason))
                drag.wire = wire;
            else if (wire->wire.from == NodeRef::out())
                drag.reason = "This output of OUT is for other tracks";
        }
    }

    changed();
}

void WiringCanvas::finishWireDrag (const WireDrag& drag, bool insideCanvas)
{
    if (! drag.moved)
    {
        if (const auto attached = scene.wiresAt (drag.pressedPort); attached.size() == 1)
            select (attached.front());
        else
            select (drag.pressedPort.spot);

        return;
    }

    if (drag.wire.has_value())
    {
        if (drag.wire != drag.picked)
            connect (*drag.wire, drag.picked);
    }
    else if (drag.reason.isNotEmpty())
    {
        flash (drag.reason, Status::Tone::error);
    }
    else if (drag.picked.has_value() && insideCanvas)
    {
        disconnect ({ *drag.picked });
    }
}

//== dragging a node ============================================================================================
void WiringCanvas::beginNodeDrag (Spot spot, Point mouse)
{
    select (spot);
    const auto* lane = scene.findLane (spot.rack);
    const auto box = scene.getBox (spot);

    // Chips and pills have no place of their own.
    if (lane == nullptr || lane->collapsed || spot.isChip() || ! box.has_value())
    {
        gesture = Pan { view.offset };
        return;
    }

    NodeDrag drag;
    drag.spot = spot;
    drag.grab = view.toCanvas (mouse) - box->position;
    drag.laneOrigin = lane->origin;
    drag.before = capture (std::vector<RackKey> { spot.rack });

    auto others = lane->boxes;
    std::erase_if (others, [&] (const Box& b) { return b.ref == spot.node; });
    drag.others = getContentBounds (others, {});
    gesture = std::move (drag);
}

void WiringCanvas::updateNodeDrag (NodeDrag& drag, Point mouse)
{
    auto* lane = scene.findLane (drag.spot.rack);

    if (lane == nullptr)
        return;

    auto position = view.toCanvas (mouse) - drag.grab - drag.laneOrigin;

    if (showsAllTracks())
    {
        // Plugins stay in their lane, which makes room for one more row or column at every edge.
        const auto reach = drag.others.expanded (kNodeWidth + kColumnGap, kNodeHeight + kRowGap);
        const auto wanted = position;
        position = { juce::jlimit (reach.getX(), reach.getRight() - kNodeWidth, position.x),
                     juce::jlimit (reach.getY(), reach.getBottom() - kNodeHeight, position.y) };
        const auto y = view.toCanvas (mouse).y;
        drag.overOtherLane = std::abs (wanted.y - position.y) > 1.0f
                              && std::any_of (scene.getLanes().begin(), scene.getLanes().end(), [&] (const Lane& l)
                                              { return l.key != lane->key && y > l.top && y < l.top + l.height; });
    }

    // Level with a neighbour: straight wires.
    for (auto& box : lane->boxes)
    {
        if (box.ref != drag.spot.node && ! box.ref.isRemote() && std::abs (box.position.y - position.y) < 7.0f)
        {
            position.y = box.position.y;
            break;
        }
    }

    lane->positions[drag.spot.node] = position;

    for (auto& box : lane->boxes)
        if (box.ref == drag.spot.node)
            box.position = position;

    drag.splice = findSplice (*lane, drag.spot.node);
    scene.updateLane (*lane, drag.spot.node);
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    changed();
}

/** The audio wire an unwired plugin would be inserted into if it was dropped where it is. */
std::optional<Wire> WiringCanvas::findSplice (const Lane& lane, NodeRef ref) const
{
    const auto* box = findBox (lane.boxes, ref);

    if (box == nullptr || ! ref.isPlugin() || ! box->caps.audioIn || ! box->caps.audioOut)
        return std::nullopt;

    for (auto& w : scene.wiresAt (Spot { lane.key, ref }))
        if (w.wire.type != WireType::midi && ! (scene.getDestination (w) == Spot { lane.key, ref } && w.wire.type == WireType::sidechain))
            return std::nullopt;

    std::optional<Wire> best;
    auto distance = kNodeHeight * 0.5f;

    for (auto& route : lane.routes)
    {
        if (route.wire.type != WireType::audio)
            continue;

        if (const auto d = route.distanceTo (box->getBounds().getCentre()); d < distance)
        {
            auto test = lane.info.wiring;
            juce::String ignored;

            if (splice (lane, test, ref, route.wire, ignored))
            {
                distance = d;
                best = route.wire;
            }
        }
    }

    return best;
}

bool WiringCanvas::splice (const Lane& lane, Wiring& w, NodeRef ref, const Wire& wire, juce::String& whyNot) const
{
    const auto caps = capsOf (lane.key);
    return w.disconnect (wire) && w.connect ({ wire.from, ref, WireType::audio }, caps, &whyNot)
            && w.connect ({ ref, wire.to, WireType::audio }, caps, &whyNot);
}

/** Puts a node that is inserted into a wire between the wire's ends; what is on the right moves over if necessary. */
void WiringCanvas::makeRoom (Lane& lane, NodeRef ref, const Wire& wire)
{
    const auto* source = findBox (lane.boxes, wire.from);
    const auto* destination = findBox (lane.boxes, wire.to);

    if (source == nullptr || destination == nullptr)
        return;

    auto ideal = lane.positions[ref];

    if (const auto right = destination->position.x; right > source->position.x)
    {
        ideal = { source->getBounds().getRight() + kColumnGap, (source->position.y + destination->position.y) * 0.5f };
        const auto missing = ideal.x + kNodeWidth + kColumnGap - right;

        if (missing > 0.0f)
            for (auto& [other, position] : lane.positions)
                if (other != ref && position.x > right - 1.0f)
                    position.x += missing;
    }

    scene.applyPositions (lane);
    auto others = lane.boxes;
    std::erase_if (others, [ref] (const Box& b) { return b.ref == ref; });
    lane.positions[ref] = findFreeSpot (others, { kNodeWidth, kNodeHeight }, ideal);
    scene.applyPositions (lane);
}

void WiringCanvas::finishNodeDrag (const NodeDrag& drag)
{
    auto* lane = scene.findLane (drag.spot.rack);

    if (! drag.moved || lane == nullptr)
        return;

    if (drag.splice.has_value())
        makeRoom (*lane, drag.spot.node, *drag.splice);

    // From now on the whole arrangement is the user's.
    lane->arrangedByHand = true;
    auto before = drag.before;
    before.id = ++lastStep;
    savePositions (*lane, before.id);
    refresh (true);

    if (drag.splice.has_value())
    {
        const auto spot = drag.spot;
        edit ({ { spot.rack, [this, spot, wire = *drag.splice] (Wiring& w, juce::String& whyNot)
                  {
                      const auto* l = scene.findLane (spot.rack);
                      return l != nullptr && splice (*l, w, spot.node, wire, whyNot);
                  } } },
              "Put " + nameOfNode (spot) + " between " + nameOfNode ({ spot.rack, drag.splice->from }) + " and "
                  + nameOfNode ({ spot.rack, drag.splice->to }), before);
    }
    else
    {
        remember (before);
    }

    // (The edit may have rebuilt the lanes.)
    if (lane = scene.findLane (drag.spot.rack); lane != nullptr)
        scene.updateLane (*lane);

    if (drag.splice.has_value() && ! viewMoved)
        fitView (true);
}

//== dragging a lane ============================================================================================
void WiringCanvas::updateLaneDrag (LaneDrag& drag, Point mouse)
{
    drag.mouse = mouse;
    const auto y = view.toCanvas (mouse).y;
    drag.index = 0;

    for (auto& lane : scene.getLanes())
        if (lane.key != drag.rack && lane.top + lane.height * 0.5f < y)
            ++drag.index;

    changed();
}

//== view =======================================================================================================
float WiringCanvas::getHeaderWidth() const
{
    return showsAllTracks() ? (getWidth() < 760 ? 176.0f : 232.0f) : 0.0f;
}

Rect WiringCanvas::getViewArea() const      { return getLocalBounds().toFloat().withTrimmedLeft (getHeaderWidth()); }

void WiringCanvas::fitView()                { fitView (false); }

void WiringCanvas::fitView (bool readable)
{
    const auto area = getViewArea();
    const auto content = scene.getContentBounds();

    if (! showsAllTracks())
    {
        // The empty rack has a hint below its two nodes.
        view = View::fit (content, getNumPlugins() == 0 ? area.withTrimmedBottom (area.getHeight() * 0.5f) : area,
                          juce::jmin (kFitPadding, area.getHeight() * 0.08f));
    }
    else if (! content.isEmpty() && ! area.isEmpty())
    {
        // From the top left, like the tracks of a DAW.
        view.zoom = juce::jlimit (kMinZoom, 1.0f, juce::jmin ((area.getWidth() - 2.0f * kFitPadding) / content.getWidth(),
                                                              (area.getHeight() - 2.0f * kLaneMargin) / content.getHeight()));

        if (readable)
            view.zoom = juce::jmax (view.zoom, area.getWidth() < 600.0f ? kReadableZoomWhenSmall : kReadableZoom);

        view.offset = { area.getX() + juce::jmin (kFitPadding, area.getWidth() * 0.05f) - content.getX() * view.zoom,
                        area.getY() + kLaneMargin - content.getY() * view.zoom };

        if (const auto own = getLaneBounds (kThisRack); own.has_value() && own->getBottom() > area.getBottom())
            view.offset.y += area.getBottom() - kLaneMargin - own->getBottom();
    }

    viewMoved = false;
    changed();
}

void WiringCanvas::keepVisible()
{
    const auto area = getViewArea();
    const auto content = scene.getContentBounds();

    if (! showsAllTracks())
    {
        view.keepVisible (content, area, 70.0f);
        return;
    }

    const auto y = view.offset.y;
    view.keepVisible (content, area, 70.0f);
    const auto highest = area.getY() + kLaneMargin - content.getY() * view.zoom;
    const auto lowest = juce::jmin (highest, area.getBottom() - kLaneMargin - content.getBottom() * view.zoom);
    view.offset.y = juce::jlimit (lowest, highest, y);
}

void WiringCanvas::zoomTo (Point around, float zoom)
{
    view.zoomAround (around, zoom);
    viewMoved = true;
    keepVisible();
    updateAfterScroll (around);
}

void WiringCanvas::updateAfterScroll (Point mouse)
{
    endRename (true);

    if (auto* wire = std::get_if<WireDrag> (&gesture); wire != nullptr && wire->moved)
        updateWireDrag (*wire);
    else if (auto* node = std::get_if<NodeDrag> (&gesture); node != nullptr && node->moved)
        updateNodeDrag (*node, mouse);
    else if (auto* lane = std::get_if<LaneDrag> (&gesture); lane != nullptr && lane->moved)
        updateLaneDrag (*lane, mouse);
    else if (std::holds_alternative<std::monostate> (gesture))
        setHover (hitTest (mouse));

    repaint();
}

void WiringCanvas::startAutoScroll (bool alreadyMoving)
{
    if (! alreadyMoving)
        beginDragAutoRepeat (30);       // mouseDrag keeps coming while the mouse rests at the edge
}

/** Dragging something to the edge moves the view. */
void WiringCanvas::autoScroll (Point mouse)
{
    const auto isLane = std::holds_alternative<LaneDrag> (gesture);
    const auto inner = (isLane ? getLocalBounds().toFloat() : getViewArea()).reduced (18.0f);

    if (inner.isEmpty() || inner.contains (mouse))
        return;

    const auto pull = inner.getConstrainedPoint (mouse) - mouse;
    view.offset += Point (isLane ? 0.0f : juce::jlimit (-12.0f, 12.0f, pull.x * 0.5f), juce::jlimit (-12.0f, 12.0f, pull.y * 0.5f));
    viewMoved = true;
    keepVisible();
}

void WiringCanvas::changed()
{
    repaint();

    if (onStatusChanged)
        onStatusChanged();
}

//== status line ================================================================================================
Status WiringCanvas::getStatus() const
{
    using Tone = Status::Tone;

    if (auto* drag = std::get_if<WireDrag> (&gesture); drag != nullptr && drag->moved)
    {
        if (drag->wire.has_value())
            return { "Release to connect " + describeWire (*drag->wire), Tone::good };

        if (drag->reason.isNotEmpty())
            return { drag->reason, Tone::error };

        if (drag->picked.has_value())
            return { "Drop it on another port, or on empty canvas to remove " + describeWire (*drag->picked), Tone::normal };

        return { drag->onlyLoops ? "Whatever this could reach is already on its way here: it would create a feedback loop"
                 : drag->legal.empty() ? "There is nothing to connect this to"
                                     : showsAllTracks() ? "Drop it on a highlighted port or a plugin of any track. Esc cancels"
                                                        : "Drop it on a highlighted port or a plugin. Esc cancels", Tone::normal };
    }

    if (auto* drag = std::get_if<NodeDrag> (&gesture); drag != nullptr && drag->moved)
    {
        if (drag->splice.has_value())
            return { "Release to put " + nameOfNode (drag->spot) + " between " + nameOfNode ({ drag->spot.rack, drag->splice->from }) + " and "
                         + nameOfNode ({ drag->spot.rack, drag->splice->to }), Tone::good };

        if (drag->overOtherLane)
            return { "Plugins stay on their track. To use its sound on another one, pull a wire there", Tone::warning };
    }

    if (auto* drag = std::get_if<LaneDrag> (&gesture); drag != nullptr && drag->moved)
        return { "Release to move " + nameOfRack (drag->rack) + ". Esc cancels", Tone::normal };

    if (flashed.text.isNotEmpty())
        return flashed;

    switch (hover.kind)
    {
        case Hit::Kind::port:       return { describePort ({ hover.spot, hover.port }), Tone::normal };
        case Hit::Kind::bypass:
        {
            const auto* info = scene.findInfo (hover.spot);
            return { (info != nullptr && info->bypassed ? "Turn on " : "Bypass ") + nameOfNode (hover.spot), Tone::normal };
        }
        case Hit::Kind::node:       return { describeNode (hover.spot), Tone::normal };
        case Hit::Kind::outgoing:   return { describeOutgoing (hover.spot) + dot() + "T shows all tracks", Tone::normal };
        case Hit::Kind::laneTitle:  return { describeLane (hover.spot.rack), Tone::normal };
        case Hit::Kind::laneToggle: return { "Show " + nameOfRack (hover.spot.rack) + (scene.findLane (hover.spot.rack)->collapsed ? " in full" : " as a slim bar"), Tone::normal };
        case Hit::Kind::laneAdd:    return { "Add a plugin to " + nameOfRack (hover.spot.rack), Tone::normal };
        case Hit::Kind::laneMenu:   return { "Routing, name, arrangement of " + nameOfRack (hover.spot.rack), Tone::normal };
        case Hit::Kind::wire:
        {
            const auto state = describeState (hover.wire);
            return { describeWire (hover.wire) + dot() + (state.isNotEmpty() ? state : juce::String ("double-click or Del removes it")),
                     state.isNotEmpty() ? Tone::warning : Tone::normal };
        }
        case Hit::Kind::nothing:    break;
    }

    if (selectedWire.has_value())
    {
        const auto state = describeState (*selectedWire);
        return { describeWire (*selectedWire) + dot() + (state.isNotEmpty() ? state : juce::String ("Del removes it")),
                 state.isNotEmpty() ? Tone::warning : Tone::normal };
    }

    if (selectedNode.has_value())
        return { describeNode (*selectedNode), Tone::normal };

    // Something between the tracks that needs attention
    for (auto& lane : scene.getLanes())
        for (auto& c : lane.info.incoming)
            if (c.state == CrossWireState::late || c.state == CrossWireState::loop || c.state == CrossWireState::missing)
                return { describeWire ({ lane.key, c.wire }) + dot() + describeState ({ lane.key, c.wire }), Tone::warning };

    for (auto& lane : scene.getLanes())
    {
        const auto& wires = lane.info.wiring.getWires();

        if (std::none_of (wires.begin(), wires.end(), [] (const Wire& w) { return w.to == NodeRef::out(); }))
            return { showsAllTracks() ? nameOfRack (lane.key) + ": nothing is wired to OUT, the track is silent"
                                      : juce::String ("Nothing is wired to OUT: the rack is silent"), Tone::warning };
    }

    if (showsAllTracks())
        return { scene.getLanes().size() > 1 ? "Drag from port to port, also from track to track. Right-click for more"
                                             : "Drag from port to port to connect. Right-click for more", Tone::hint };

    const auto& lanes = scene.getLanes();
    const auto unwired = lanes.empty() ? 0 : (int) std::count_if (lanes.front().nodes.begin(), lanes.front().nodes.end(), [this] (const NodeInfo& i)
                                           { return i.ref.isPlugin() && scene.wiresAt (Spot { kThisRack, i.ref }).empty() && scene.hiddenWiresFrom ({ kThisRack, i.ref }).empty(); });

    if (unwired > 0)
        return { juce::String (unwired) + (unwired == 1 ? " plugin isn't" : " plugins aren't")
                     + " wired: pull a wire to it, or drop it on a wire", Tone::warning };

    return { getNumPlugins() == 0 ? "" : "Drag from port to port to connect. Right-click for more", Tone::hint };
}

void WiringCanvas::flash (const juce::String& text, Status::Tone tone)
{
    flashed = { text, tone };
    flashEnd = juce::Time::getMillisecondCounter() + 5000;
    changed();
}

void WiringCanvas::expireFlash()
{
    if (flashed.text.isNotEmpty() && juce::Time::getMillisecondCounter() > flashEnd)
    {
        flashed = {};
        changed();
    }
}

//== words ======================================================================================================
juce::String WiringCanvas::nameOfRack (RackKey rack) const
{
    const auto* info = scene.findRack (rack);
    return info != nullptr ? info->name : juce::String ("That track");
}

juce::String WiringCanvas::nameOfNode (Spot spot) const
{
    const auto* info = scene.findInfo (spot);

    if (info == nullptr)
        return engine::toString (spot.node);

    return spot.rack == kThisRack || spot.isChip() ? info->name : nameOfRack (spot.rack) + utf8 (" \xc2\xb7 ") + info->name;
}

juce::String WiringCanvas::describeWire (const RackWire& w) const
{
    const auto type = juce::String (w.wire.type == WireType::audio ? "" : (w.wire.type == WireType::midi ? " (MIDI)" : " (sidechain)"));
    const auto from = scene.getSource (w), to = scene.getDestination (w);

    if (! scene.isCross (w))
    {
        const auto* a = scene.findInfo (from);
        const auto* b = scene.findInfo (to);
        return (a != nullptr ? nameOfNode (from) : engine::toString (w.wire.from)) + arrow() + (b != nullptr ? b->name : engine::toString (w.wire.to)) + type;
    }

    // Both ends with their track. The source is known by the racks, whatever is shown.
    const auto end = [this] (RackKey rack, NodeRef node, Spot spot)
    {
        if (const auto* info = scene.findInfo (spot))
            return spot.isChip() ? info->name : nameOfRack (rack) + utf8 (" \xc2\xb7 ") + info->name;

        const auto* r = scene.findRack (rack);
        const auto* n = r != nullptr ? r->findNode (node) : nullptr;
        return nameOfRack (rack) + utf8 (" \xc2\xb7 ") + (n != nullptr && n->name.isNotEmpty() ? n->name : engine::toString (node).toUpperCase());
    };

    auto text = end (scene.keyOf (w.wire.from.instance), w.wire.from.withoutInstance(), from) + arrow() + end (w.rack, w.wire.to, to) + type;
    const auto* receiver = scene.findRack (w.rack);

    if (receiver != nullptr)
        for (auto& c : receiver->incoming)
            if (c.wire == w.wire && c.latency > 0)
                text << ", +" << formatLatency (c.latency, receiver->sampleRate);

    return text;
}

juce::String WiringCanvas::describeState (const RackWire& w) const
{
    const auto cross = scene.isCross (w) ? scene.getCrossState (w) : std::nullopt;

    if (! cross.has_value())
        return {};

    switch (cross->state)
    {
        case CrossWireState::active:    return {};
        case CrossWireState::waiting:   return "no signal: the other track is stopped, frozen or still loading";
        case CrossWireState::late:      return "arrives too late: raise rack:link_latency in the config";
        case CrossWireState::missing:   return "its source is gone. Del removes the wire";
        case CrossWireState::loop:      return "silenced, it would close a feedback loop between the tracks";
        case CrossWireState::off:       return "silent: rack:link is switched off in the config";
    }

    return {};
}

juce::String WiringCanvas::describePort (const SpotPort& port) const
{
    const auto count = (int) scene.wiresAt (port).size();

    if (showsAllTracks() && port.spot.node == NodeRef::out() && isOutput (port.port))
        return nameOfNode (port.spot) + ", to other tracks" + dot()
                 + (count == 0 ? juce::String ("drag it to a plugin of another track") : juce::String (count) + (count == 1 ? " wire" : " wires"));

    auto text = nameOfNode (port.spot) + ", " + describe (port.port) + dot();

    if (count == 1 && ! isOutput (port.port))
        return text + "drag to re-plug its wire, Ctrl+drag adds another";

    return text + (count == 0 ? "drag to connect" : juce::String (count) + (count == 1 ? " wire" : " wires") + ", drag to add one");
}

juce::String WiringCanvas::describeOutgoing (Spot spot) const
{
    juce::StringArray targets;

    for (auto& w : scene.hiddenWiresFrom (spot))
    {
        const auto* rack = scene.findRack (w.rack);
        const auto* node = rack != nullptr ? rack->findNode (w.wire.to) : nullptr;

        if (rack != nullptr)
            targets.addIfNotAlreadyThere (rack->name + utf8 (" \xc2\xb7 ")
                                            + (node != nullptr && node->name.isNotEmpty() ? node->name : engine::toString (w.wire.to).toUpperCase())
                                            + (w.wire.type == WireType::sidechain ? " (sidechain)" : (w.wire.type == WireType::midi ? " (MIDI)" : "")));
    }

    return "Also feeds " + targets.joinIntoString (", ");
}

juce::String WiringCanvas::describeLane (RackKey rack) const
{
    const auto* info = scene.findRack (rack);

    if (info == nullptr)
        return {};

    const auto plugins = info->getNumPlugins();
    auto text = info->name + dot() + (info->isSelf ? "the rack this window belongs to" + dot() : juce::String())
                  + juce::String (nameOf (info->routing)).toLowerCase() + " routing" + dot()
                  + juce::String (plugins) + (plugins == 1 ? " plugin" : " plugins") + dot() + formatLatency (info->totalLatency, info->sampleRate);

    return text + dot() + "drag to reorder, double-click to rename";
}

juce::String WiringCanvas::describeNode (Spot spot) const
{
    const auto* info = scene.findInfo (spot);
    const auto* rack = scene.findRack (spot.rack);
    const auto box = scene.getBox (spot);

    if (info == nullptr || rack == nullptr || ! box.has_value())
        return {};

    if (spot.isChip())
    {
        auto text = info->name + dot() + "a wire from another track";

        for (auto& w : scene.wiresAt (spot))
        {
            if (const auto state = describeState (w); state.isNotEmpty())
                return info->name + dot() + state;

            for (auto& c : rack->incoming)
                if (c.wire == w.wire && c.latency > 0)
                {
                    text << ", +" << formatLatency (c.latency, rack->sampleRate);
                    return text;
                }
        }

        return text;
    }

    const auto name = nameOfNode (spot);

    if (spot.node == NodeRef::in())
        return name + dot() + (box->caps.audioOut ? "what your DAW sends into the rack, and its MIDI" : "the MIDI your DAW sends to the rack");

    if (spot.node == NodeRef::sidechain())
        return name + dot() + (spot.rack != kThisRack || session.getEngine().hasHostSidechain() ? "the signal your DAW sends to TileRack's sidechain"
                                                                                               : "your DAW isn't sending a sidechain signal");

    if (spot.node == NodeRef::out())
        return name + dot() + "everything wired here is heard" + dot() + formatLatency (rack->totalLatency, rack->sampleRate);

    auto text = name;

    if (info->maker.isNotEmpty())   text << dot() << info->maker;
    if (info->missing)              text << dot() << "not installed, passes the signal through";
    if (info->crashed)              text << dot() << "crashed";
    if (info->bypassed)             text << dot() << "bypassed";

    text << dot() << formatLatency (info->latency, rack->sampleRate);

    if (info->arrival > 0)
        text << dot() << "input delayed by " << formatLatency (info->arrival, rack->sampleRate);

    return text;
}

//== menu =======================================================================================================
std::vector<MenuEntry> WiringCanvas::getLaneMenu (RackKey rack)
{
    const auto* lane = scene.findLane (rack);

    if (lane == nullptr)
        return {};

    MenuEntry routing { .text = "Routing" };

    for (auto r : { Routing::serial, Routing::parallel, Routing::workspaces, Routing::wired })
        routing.children.push_back ({ .text = nameOf (r), .action = [this, rack, r] { setRouting (rack, r); }, .ticked = lane->info.routing == r });

    const auto index = scene.indexOf (rack);

    return { { .text = "Add plugin", .action = [this, rack] { addPlugin (rack); } },
             {},
             std::move (routing),
             { .text = "Arrange", .action = [this, rack] { arrange (rack); } },
             { .text = "Reset wires", .action = [this, rack] { resetWiring (rack); }, .enabled = lane->info.routing == Routing::wired },
             {},
             { .text = "Rename", .action = [this, rack] { beginRename (rack); } },
             { .text = lane->collapsed ? "Expand" : "Collapse", .action = [this, rack, c = lane->collapsed] { setCollapsed (rack, ! c); } },
             { .text = "Move up", .action = [this, rack, index] { moveLane (rack, index - 1); }, .enabled = index > 0 },
             { .text = "Move down", .action = [this, rack, index] { moveLane (rack, index + 1); }, .enabled = index + 1 < (int) scene.getLanes().size() } };
}

std::vector<MenuEntry> WiringCanvas::getMenuEntries (Point screenPoint)
{
    const auto hit = hitTest (screenPoint);
    std::vector<MenuEntry> entries;

    const auto withTrack = [this] (Spot spot, RackKey seenFrom)
    {
        const auto* info = scene.findInfo (spot);
        const auto name = info != nullptr ? info->name : engine::toString (spot.node);
        return spot.rack == seenFrom || spot.isChip() ? name : nameOfRack (spot.rack) + utf8 (" \xc2\xb7 ") + name;
    };

    if (hit.isInHeader())
        return getLaneMenu (hit.spot.rack);

    if (hit.kind == Hit::Kind::wire)
    {
        entries.push_back ({ .text = "Disconnect", .action = [this, hit] { disconnect ({ hit.wire }); } });
        return entries;
    }

    if (hit.kind == Hit::Kind::outgoing)
    {
        MenuEntry each { .text = "Disconnect from" };

        for (auto& w : scene.hiddenWiresFrom (hit.spot))
        {
            const auto* rack = scene.findRack (w.rack);
            const auto* node = rack != nullptr ? rack->findNode (w.wire.to) : nullptr;
            each.children.push_back ({ .text = nameOfRack (w.rack) + utf8 (" \xc2\xb7 ")
                                                 + (node != nullptr && node->name.isNotEmpty() ? node->name : engine::toString (w.wire.to).toUpperCase())
                                                 + (w.wire.type == WireType::sidechain ? " (sidechain)" : ""),
                                       .action = [this, w] { disconnect ({ w }); } });
        }

        return { { .text = "Show all tracks", .action = [this] { setAllTracks (true); } }, {}, std::move (each) };
    }

    if (hit.kind == Hit::Kind::port)
    {
        const SpotPort port { hit.spot, hit.port };
        const auto attached = scene.wiresAt (port);
        MenuEntry targets { .text = "Connect to" };
        std::map<int, MenuEntry> otherTracks;

        WireDrag probe;
        probe.anchor = port;
        updateLegalTargets (probe);

        for (auto& target : probe.legal)
        {
            juce::String ignored;
            const auto wire = scene.connectPorts (port, target, ignored);

            if (! wire.has_value())
                continue;

            const auto* info = scene.findInfo (target.spot);
            MenuEntry entry { .text = (info != nullptr ? info->name : juce::String()) + (target.port == Port::sidechainIn ? " (sidechain)" : ""),
                              .action = [this, w = *wire] { connect (w); } };

            if (target.spot.rack == port.spot.rack)
                targets.children.push_back (std::move (entry));
            else
                otherTracks[scene.indexOf (target.spot.rack)].children.push_back (std::move (entry));
        }

        // The other tracks one by one, so that the menu stays short.
        for (auto& [index, track] : otherTracks)
        {
            track.text = scene.getLanes()[(size_t) index].info.name;
            targets.children.push_back (std::move (track));
        }

        targets.enabled = ! targets.children.empty();
        entries.push_back (std::move (targets));
        entries.push_back ({});

        if (attached.size() > 1)
        {
            MenuEntry each { .text = "Disconnect from" };

            for (auto& wire : attached)
                each.children.push_back ({ .text = withTrack (isOutput (port.port) ? scene.getDestination (wire) : scene.getSource (wire), port.spot.rack)
                                                     + (isOutput (port.port) && wire.wire.type == WireType::sidechain ? " (sidechain)" : ""),
                                           .action = [this, wire] { disconnect ({ wire }); } });

            entries.push_back (std::move (each));
        }

        entries.push_back ({ .text = "Disconnect all", .action = [this, attached] { disconnect (attached); },
                             .enabled = ! attached.empty() });
        return entries;
    }

    if (hit.kind == Hit::Kind::node || hit.kind == Hit::Kind::bypass)
    {
        const auto spot = hit.spot;
        const auto* info = scene.findInfo (spot);
        const MenuEntry disconnectEntry { .text = "Disconnect", .action = [this, spot] { disconnectNode (spot); },
                                          .enabled = ! scene.wiresAt (spot).empty() };

        if (spot.isChip())
        {
            entries.push_back ({ .text = "Show plugin", .action = [this, spot] { showPlugin (spot); },
                                 .enabled = spot.node.kind == NodeKind::plugin && info != nullptr && ! info->missing });

            if (! showsAllTracks())
                entries.push_back ({ .text = "Show all tracks", .action = [this] { setAllTracks (true); } });

            entries.push_back ({});
            entries.push_back (disconnectEntry);
            return entries;
        }

        if (! spot.isPlugin())
            return { disconnectEntry };

        entries.push_back ({ .text = "Bypass", .action = [this, spot] { toggleBypass (spot); },
                             .enabled = info != nullptr && ! info->missing, .ticked = info != nullptr && info->bypassed });
        entries.push_back ({ .text = "Show plugin", .action = [this, spot] { showPlugin (spot); } });
        entries.push_back ({});
        entries.push_back (disconnectEntry);
        entries.push_back ({});
        entries.push_back ({ .text = "Close plugin", .action = [this, spot] { closePlugin (spot); } });
        return entries;
    }

    if (showsAllTracks())
    {
        const auto y = view.toCanvas (screenPoint).y;

        for (auto& lane : scene.getLanes())
            if (y >= lane.top && y <= lane.top + lane.height)
                entries.push_back ({ .text = "Add plugin to " + lane.info.name, .action = [this, key = lane.key] { addPlugin (key); } });
    }
    else
    {
        entries.push_back ({ .text = "Add plugin", .action = [this] { addPlugin (kThisRack); } });
    }

    if (! entries.empty())
        entries.push_back ({});

    entries.push_back ({ .text = "Undo", .action = [this] { undo(); }, .enabled = ! undoStack.empty() });
    entries.push_back ({ .text = "Redo", .action = [this] { redo(); }, .enabled = ! redoStack.empty() });
    entries.push_back ({});
    entries.push_back ({ .text = "Arrange", .action = [this] { arrange(); } });
    entries.push_back ({ .text = "Fit", .action = [this] { fitView(); } });
    entries.push_back ({ .text = showsAllTracks() ? "Show this rack only" : "Show all tracks",
                         .action = [this] { setAllTracks (! showsAllTracks()); } });
    return entries;
}

namespace
{
    void fillMenu (juce::PopupMenu& menu, const std::vector<MenuEntry>& entries, std::vector<std::function<void()>>& actions)
    {
        for (auto& entry : entries)
        {
            if (entry.text.isEmpty())
            {
                menu.addSeparator();
            }
            else if (! entry.children.empty() || entry.action == nullptr)
            {
                juce::PopupMenu sub;
                fillMenu (sub, entry.children, actions);
                menu.addSubMenu (entry.text, sub, entry.enabled);
            }
            else
            {
                actions.push_back (entry.action);
                menu.addItem ((int) actions.size(), entry.text, entry.enabled, entry.ticked);
            }
        }
    }
}

void WiringCanvas::showMenu (const std::vector<MenuEntry>& entries)
{
    juce::PopupMenu menu;
    std::vector<std::function<void()>> actions;
    fillMenu (menu, entries, actions);
    menu.setLookAndFeel (&getLookAndFeel());
    menuOpen = true;

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this).withMousePosition().withDeletionCheck (*this),
                        [safe = juce::Component::SafePointer<WiringCanvas> (this), actions] (int result)
                        {
                            if (safe == nullptr)
                                return;

                            safe->menuOpen = false;

                            // The menu had the keyboard.
                            if (auto* panel = safe->getParentComponent(); panel != nullptr && panel->isShowing())
                                panel->grabKeyboardFocus();

                            if (result > 0 && result <= (int) actions.size())
                                actions[(size_t) result - 1]();
                        });
}

Rect WiringCanvas::getEmptyHintArea() const
{
    const auto area = getLocalBounds().toFloat();
    return area.withTrimmedTop (area.getHeight() * 0.5f).withHeight (46.0f);
}

//== juce::Component ============================================================================================
void WiringCanvas::resized()
{
    if (getLocalBounds().isEmpty())
        return;

    scene.setViewport ({ getViewArea().getWidth(), getViewArea().getHeight() });

    // The panel gets its real size only after it was opened: arrange for the size it is shown at, as long as the
    // user hasn't touched anything.
    for (auto& lane : scene.getLanes())
        if (! laidOut || (! viewMoved && ! lane.arrangedByHand && ! lane.hasSavedPositions()))
            scene.place (lane);

    laidOut = true;
    scene.updateLanes();
    endRename (false);

    if (! viewMoved)
        fitView (true);
    else
        keepVisible();
}

void WiringCanvas::mouseMove (const juce::MouseEvent& e)
{
    mousePosition = e.position;

    if (hover.kind == Hit::Kind::wire)
        repaint();                          // its label follows

    setHover (hitTest (e.position));
}

void WiringCanvas::mouseExit (const juce::MouseEvent&)
{
    if (std::holds_alternative<std::monostate> (gesture))
        setHover ({});
}

void WiringCanvas::mouseDown (const juce::MouseEvent& e)
{
    endRename (true);

    // A second button during a drag cancels it.
    if (! std::holds_alternative<std::monostate> (gesture))
    {
        cancelGesture();
        return;
    }

    flashed = {};
    const auto hit = hitTest (e.position);
    mousePosition = e.position;
    setHover (hit);
    pressed = hit;

    if (e.mods.isPopupMenu())
    {
        selectHit (hit);
        showMenu (getMenuEntries (e.position));
        return;
    }

    if (e.mods.isMiddleButtonDown())
    {
        gesture = Pan { view.offset };
        return;
    }

    switch (hit.kind)
    {
        case Hit::Kind::port:       beginWireDrag ({ hit.spot, hit.port }, e.mods.isCtrlDown()); break;
        case Hit::Kind::bypass:
        case Hit::Kind::outgoing:   select (hit.spot); break;
        case Hit::Kind::node:       beginNodeDrag (hit.spot, e.position); break;
        case Hit::Kind::laneTitle:  gesture = LaneDrag { .rack = hit.spot.rack, .grab = e.position - getLaneTitle (hit.spot.rack)->getPosition(),
                                                         .mouse = e.position, .index = scene.indexOf (hit.spot.rack) }; break;
        case Hit::Kind::laneToggle:
        case Hit::Kind::laneAdd:
        case Hit::Kind::laneMenu:   break;
        case Hit::Kind::wire:
        case Hit::Kind::nothing:    selectHit (hit); gesture = Pan { view.offset }; break;
    }

    changed();
}

void WiringCanvas::mouseDrag (const juce::MouseEvent& e)
{
    if (e.getOffsetFromDragStart().toFloat().getDistanceFromOrigin() < kDragThreshold && ! isDragging())
        return;

    mousePosition = e.position;

    if (auto* pan = std::get_if<Pan> (&gesture))
    {
        view.offset = pan->startOffset + e.getOffsetFromDragStart().toFloat();
        viewMoved = true;
        keepVisible();
        setMouseCursor (juce::MouseCursor::DraggingHandCursor);
        repaint();
    }
    else if (auto* wire = std::get_if<WireDrag> (&gesture))
    {
        startAutoScroll (std::exchange (wire->moved, true));
        autoScroll (e.position);
        wire->mouse = e.position;
        updateWireDrag (*wire);
    }
    else if (auto* node = std::get_if<NodeDrag> (&gesture))
    {
        startAutoScroll (std::exchange (node->moved, true));
        autoScroll (e.position);
        updateNodeDrag (*node, e.position);
    }
    else if (auto* lane = std::get_if<LaneDrag> (&gesture))
    {
        startAutoScroll (std::exchange (lane->moved, true));
        autoScroll (e.position);
        updateLaneDrag (*lane, e.position);
    }
}

void WiringCanvas::mouseUp (const juce::MouseEvent& e)
{
    const auto finished = std::exchange (gesture, std::monostate());
    const auto released = std::exchange (pressed, {});
    mousePosition = e.position;

    if (auto* wire = std::get_if<WireDrag> (&finished))
    {
        finishWireDrag (*wire, getViewArea().contains (e.position));
    }
    else if (auto* node = std::get_if<NodeDrag> (&finished))
    {
        finishNodeDrag (*node);
    }
    else if (auto* lane = std::get_if<LaneDrag> (&finished))
    {
        if (lane->moved)
            moveLane (lane->rack, lane->index);
    }
    else if (! e.mods.isPopupMenu() && hitTest (e.position) == released)
    {
        switch (released.kind)
        {
            case Hit::Kind::bypass:     toggleBypass (released.spot); break;
            case Hit::Kind::laneToggle: setCollapsed (released.spot.rack, ! scene.findLane (released.spot.rack)->collapsed); break;
            case Hit::Kind::laneMenu:   showMenu (getLaneMenu (released.spot.rack)); break;
            case Hit::Kind::laneAdd:    addPlugin (released.spot.rack); return;     // closes the panel
            case Hit::Kind::outgoing:   setAllTracks (true); break;
            case Hit::Kind::nothing:
            case Hit::Kind::port:
            case Hit::Kind::node:
            case Hit::Kind::wire:
            case Hit::Kind::laneTitle:  break;
        }
    }

    hover = {};
    setHover (hitTest (e.position));
    changed();
}

void WiringCanvas::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (! e.mods.isLeftButtonDown())
        return;

    const auto hit = hitTest (e.position);

    if (hit.kind == Hit::Kind::wire)
        disconnect ({ hit.wire });
    else if (hit.kind == Hit::Kind::laneTitle)
        beginRename (hit.spot.rack);
    else if (hit.kind == Hit::Kind::node)
        showPlugin (hit.spot);      // the own ones: closes the panel
}

void WiringCanvas::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (e.mods.isCtrlDown())
    {
        zoomTo (e.position, view.zoom * std::exp (w.deltaY * 0.6f));
        return;
    }

    auto delta = Point (w.deltaX, w.deltaY) * 280.0f;

    if (e.mods.isShiftDown() && w.deltaX == 0.0f)
        delta = { delta.y, 0.0f };

    view.offset += delta;
    viewMoved = true;
    keepVisible();
    updateAfterScroll (e.position);
}

void WiringCanvas::mouseMagnify (const juce::MouseEvent& e, float scale)    { zoomTo (e.position, view.zoom * scale); }

} // namespace tr::ui::wiring
