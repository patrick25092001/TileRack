// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Internal: the canvas of the wiring editor (WiringPanel.cpp). It shows the Scene (this rack alone, or all racks of the
// project as lanes), does everything the mouse does and edits the racks: this one directly, the others with
// RackSession::dispatchTo. What was sent to another rack is shown at once and taken back if that rack refuses.

#include "OverlayCommon.h"
#include "WiringScene.h"

#include <variant>

namespace tr::ui::wiring
{

using engine::Routing;

const char* nameOf (Routing);
/** "no latency", "1.3 ms" or, if the rate isn't known, "64 smp". */
juce::String formatLatency (int samples, double sampleRate);

/** The thing under the mouse. */
struct Hit
{
    enum class Kind { nothing, port, bypass, node, wire,
                      outgoing,                                         // the mark for wires into racks that aren't shown
                      laneTitle, laneToggle, laneAdd, laneMenu };       // in the track headers

    Kind kind = Kind::nothing;
    Spot spot;                              // for lane...: only the rack
    Port port = Port::audioIn;
    RackWire wire;

    bool isInHeader() const noexcept        { return kind >= Kind::laneTitle; }
    bool operator== (const Hit&) const = default;
};

struct MenuEntry
{
    juce::String text;                      // empty = a separator
    std::function<void()> action;
    bool enabled = true, ticked = false;
    std::vector<MenuEntry> children;
};

struct Status
{
    enum class Tone { hint, normal, good, warning, error };

    juce::String text;
    Tone tone = Tone::hint;
};

//==============================================================================
class WiringCanvas final : public juce::Component
{
public:
    WiringCanvas (RackSession&, const Theme&, bool allTracks);
    ~WiringCanvas() override;

    std::function<void()> onStatusChanged;          // status line, header or history
    std::function<void()> onViewChosen;             // this rack or all tracks
    std::function<void (const juce::String& dispatcher, const juce::String& args)> run, runAndClose;

    void setTheme (const Theme&);

    //== model ==================================================================================================
    /** Reads the racks again; cheap if nothing changed. */
    void refresh();
    /** Every rack as a lane, or this one alone. */
    void setAllTracks (bool);
    bool showsAllTracks() const noexcept                { return scene.showsAllTracks(); }
    const Scene& getScene() const noexcept              { return scene; }

    /** A plugin was added to a rack or closed: older snapshots of it don't fit any more. */
    void forgetHistory (RackKey);
    /** The plugin of this rack is about to go: let go of it. */
    void nodeClosing (NodeRef);

    int getNumPlugins() const noexcept                  { return scene.getNumPlugins(); }
    int getNumWires() const noexcept;
    Routing getRouting() const noexcept;                // of this rack
    int getTotalLatency() const noexcept;               // of this rack
    float getZoom() const noexcept                      { return view.zoom; }
    std::optional<Spot> getSelectedNode() const         { return selectedNode; }
    std::optional<RackWire> getSelectedWire() const     { return selectedWire; }

    std::optional<Point> getPortCentre (SpotPort) const;
    std::optional<Rect> getNodeBounds (Spot) const;
    std::optional<Point> getWireMidpoint (const RackWire&) const;
    /** On screen; the title is the lane's part of the header column. */
    std::optional<Rect> getLaneBounds (RackKey) const;
    std::optional<Rect> getLaneTitle (RackKey) const;
    std::optional<Rect> getLaneButton (RackKey, Hit::Kind) const;

    //== actions ================================================================================================
    void undo();
    void redo();

    void setRouting (RackKey, Routing);
    void resetWiring (RackKey);
    /** One lane, or all that are shown. */
    void arrange (std::optional<RackKey> = std::nullopt);
    void fitView();

    /** Delete / Backspace: the selected wire, or every wire of the selected node. */
    void removeSelected();
    void bypassSelected();
    void showSelected();
    void selectNext (int delta);

    void setCollapsed (RackKey, bool);
    void setAllCollapsed (bool);
    bool areAllCollapsed() const;
    void moveLane (RackKey, int newIndex);
    void addPlugin (RackKey);

    void beginRename (RackKey);
    void endRename (bool accept);
    juce::TextEditor* getRenameEditor() const noexcept  { return renameEditor.get(); }

    //== gestures ===============================================================================================
    /** A press that became a drag of a wire, a node or a lane. */
    bool isDragging() const;
    bool isMenuOpen() const noexcept                    { return menuOpen; }
    /** Puts everything back as it was before the press. Returns false if no drag was going on. */
    bool cancelGesture();

    //== status line ============================================================================================
    Status getStatus() const;
    /** A message that stays for a few seconds, or until the next press. */
    void flash (const juce::String& text, Status::Tone);
    void expireFlash();

    std::vector<MenuEntry> getMenuEntries (Point screenPoint);

    /** Title and hint of the empty rack; the panel puts its launcher button below. */
    Rect getEmptyHintArea() const;
    bool showsEmptyHint() const                         { return ! showsAllTracks() && getNumPlugins() == 0; }

    //== juce::Component ========================================================================================
    void resized() override;
    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify (const juce::MouseEvent&, float scale) override;

private:
    //== history ================================================================================================
    /** What an undo step brings back in one rack. */
    struct RackState
    {
        RackKey rack = kThisRack;
        Routing routing = Routing::serial;
        std::optional<Wiring> custom;
        Wiring heard;
        Positions positions;
        bool saved = false;                 // the positions are the user's, saved by the rack

        bool hasSameWiringAs (const RackState& o) const     { return routing == o.routing && custom == o.custom; }
        bool hasSamePlacesAs (const RackState& o) const     { return saved == o.saved && (! saved || positions == o.positions); }
    };

    struct Step
    {
        int id = 0;
        std::vector<RackState> racks;
    };

    RackState capture (RackKey) const;
    Step capture (const std::vector<RackKey>&) const;
    void remember (Step before);
    void travel (std::vector<Step>& from, std::vector<Step>& to, const char* done, const char* nothing);
    void forgetStep (int id);

    //== other racks ============================================================================================
    /** What this editor has asked another rack for and shows already. */
    struct Pending
    {
        std::optional<Wiring> heard;
        std::optional<Routing> routing;
        std::optional<std::optional<Wiring>> custom;
        std::optional<Positions> places;    // empty: arranged automatically
        int unanswered = 0;
        juce::uint32 dropAt = 0;            // once everything is answered: the rack's snapshot has to be here by then

        bool matches (const RackInfo&) const;
        void applyTo (RackInfo&) const;
    };

    struct Follower                         // a command that only makes sense if the one before it went well
    {
        RackKey rack = kThisRack;
        juce::String line;
    };

    void send (RackKey, const juce::String& line, int step, std::optional<Follower> then = std::nullopt);
    void answered (RackKey, int step, const juce::Result&);
    void expect (RackKey, const RackState&);
    juce::String getPlaceCommand (const Positions&) const;

    //== editing ================================================================================================
    struct Change
    {
        RackKey rack = kThisRack;
        std::function<bool (Wiring&, juce::String& whyNot)> edit;
    };

    /** One undo step. The second change is only made if the first one was accepted (inSequence). */
    bool edit (const std::vector<Change>&, const juce::String& message, std::optional<Step> before = std::nullopt, bool inSequence = false);
    void connect (const RackWire&, std::optional<RackWire> instead = std::nullopt);
    void disconnect (const std::vector<RackWire>&, const juce::String& message = {});
    void disconnectNode (Spot);
    void toggleBypass (Spot);
    void closePlugin (Spot);
    void showPlugin (Spot);
    void savePositions (Lane&, int step);
    Wiring::CapsOf capsOf (RackKey) const;

    void refresh (bool keepPlaces);
    void dropStaleReferences();
    bool gestureTouches (Spot) const;

    //== selection and hover ====================================================================================
    void select (Spot);
    void select (const RackWire&);
    void selectHit (const Hit&);
    void setHover (const Hit&);
    Hit hitTest (Point) const;
    std::optional<SpotPort> portAt (Point, float radius, const std::function<bool (const SpotPort&)>& accept) const;
    std::optional<Spot> nodeAt (Point) const;
    std::vector<Spot> drawOrder (const Lane&) const;
    std::vector<RackWire> getEmphasisedWires() const;
    bool showsBypassButton() const noexcept             { return view.zoom >= 0.75f; }
    Point bypassCentre (const Box&) const;
    Point outgoingMark (const Box&) const;
    bool isMarkShown (Spot) const;

    //== gestures ===============================================================================================
    struct Pan
    {
        Point startOffset;
    };

    struct WireDrag
    {
        SpotPort anchor;                    // the end that stays
        std::optional<RackWire> picked;     // re-plugging this one
        SpotPort pressedPort;
        bool moved = false;
        Point mouse;
        std::shared_ptr<const LinkGraph> graph;     // without the picked wire
        std::vector<SpotPort> legal;
        bool onlyLoops = false;             // nothing is legal, and that is why
        std::optional<SpotPort> target;
        std::optional<RackWire> wire;       // what releasing the button here would connect
        juce::String reason;                // why it wouldn't
    };

    struct NodeDrag
    {
        Spot spot;
        Point grab;                         // from the node's corner, canvas units
        Point laneOrigin;                   // as it was at the start: the lane grows while the node is moved
        Rect others;                        // the rest of the lane then
        Step before;
        bool moved = false;
        bool overOtherLane = false;
        std::optional<Wire> splice;
    };

    struct LaneDrag
    {
        RackKey rack = kThisRack;
        Point grab, mouse;
        bool moved = false;
        int index = 0;                      // where it would go
    };

    void beginWireDrag (SpotPort, bool alwaysNew);
    void updateLegalTargets (WireDrag&) const;
    void updateWireDrag (WireDrag&);
    void finishWireDrag (const WireDrag&, bool insideCanvas);
    bool isPickedUp (const RackWire&) const;

    void beginNodeDrag (Spot, Point mouse);
    void updateNodeDrag (NodeDrag&, Point mouse);
    void finishNodeDrag (const NodeDrag&);
    std::optional<Wire> findSplice (const Lane&, NodeRef) const;
    bool splice (const Lane&, Wiring&, NodeRef, const Wire&, juce::String& whyNot) const;
    void makeRoom (Lane&, NodeRef, const Wire&);

    void updateLaneDrag (LaneDrag&, Point mouse);

    //== view ===================================================================================================
    float getHeaderWidth() const;
    Rect getViewArea() const;               // the canvas without the track headers
    void fitView (bool readable);
    void keepVisible();
    void zoomTo (Point around, float zoom);
    void updateAfterScroll (Point mouse);
    void startAutoScroll (bool alreadyMoving);
    void autoScroll (Point mouse);
    void changed();

    //== words ==================================================================================================
    juce::String nameOfRack (RackKey) const;
    juce::String nameOfNode (Spot) const;                   // with the track's name if that isn't obvious
    juce::String describeWire (const RackWire&) const;
    juce::String describeState (const RackWire&) const;     // empty: all is well
    juce::String describePort (const SpotPort&) const;
    juce::String describeNode (Spot) const;
    juce::String describeOutgoing (Spot) const;
    juce::String describeLane (RackKey) const;

    //== menu ===================================================================================================
    std::vector<MenuEntry> getLaneMenu (RackKey);
    void showMenu (const std::vector<MenuEntry>&);

    //== painting (WiringPaint.cpp) =============================================================================
    void paintGrid (juce::Graphics&) const;
    void paintLane (juce::Graphics&, const Lane&) const;
    void paintLaneHeader (juce::Graphics&, const Lane&) const;
    void paintLaneDrag (juce::Graphics&, const LaneDrag&) const;
    void paintWire (juce::Graphics&, const Lane&, const Route&, float alpha, bool front) const;
    void paintCrossWire (juce::Graphics&, const CrossWireView&, float alpha, bool front) const;
    /** taken: where the badges are, so that those of a bundle of wires stand side by side. */
    void paintStateBadge (juce::Graphics&, const CrossWireView&, std::vector<Rect>& taken) const;
    void paintCurve (juce::Graphics&, const juce::Path&, WireType, Point from, Point to, float alpha, bool front, bool isHot,
                     std::optional<juce::Colour> cross = std::nullopt) const;
    void paintLooseWire (juce::Graphics&, const WireDrag&) const;
    void paintNode (juce::Graphics&, const Lane&, const Box&, const NodeInfo&) const;
    void paintChip (juce::Graphics&, const Lane&, const Box&, const NodeInfo&, Rect) const;
    void paintPill (juce::Graphics&, const Lane&, const Box&, const NodeInfo&, Rect) const;
    void paintEndText (juce::Graphics&, const NodeInfo&, Rect) const;
    void paintPluginText (juce::Graphics&, const Lane&, const Box&, const NodeInfo&, Rect) const;
    void paintPort (juce::Graphics&, const SpotPort&, const Box&) const;
    void paintOutgoingMark (juce::Graphics&, Spot, const Box&) const;
    void paintPortLabels (juce::Graphics&) const;
    void paintTooltip (juce::Graphics&) const;
    void paintEmptyHint (juce::Graphics&) const;
    void paintAloneHint (juce::Graphics&) const;
    void paintZoom (juce::Graphics&) const;
    juce::Colour stateColour (CrossWireState) const;

    RackSession& session;
    Theme theme;
    Scene scene;

    View view;
    bool laidOut = false;
    bool viewMoved = false;                 // by the user: don't fit it again
    bool editing = false;

    std::variant<std::monostate, Pan, WireDrag, NodeDrag, LaneDrag> gesture;
    Hit hover, pressed;
    Point mousePosition;
    std::optional<Spot> selectedNode;
    std::optional<RackWire> selectedWire;
    bool menuOpen = false;

    std::vector<Step> undoStack, redoStack;
    int lastStep = 0;
    std::map<RackKey, Pending> pending;
    juce::uint32 orderDeadline = 0;

    std::unique_ptr<overlay::SearchField> renameEditor;
    RackKey renaming = kThisRack;

    Status flashed;
    juce::uint32 flashEnd = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WiringCanvas)
};

} // namespace tr::ui::wiring
