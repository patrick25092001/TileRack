// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Internal: what the unit tests and the demo script need to aim (synthetic or real) mouse input at the wiring editor.

#include "WiringLayout.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace tr::ui
{

/** The panel made by createWiringPanel implements this (dynamic_cast). Points are in the canvas' coordinates. Nodes and
    wires of other racks are written with the rack (NodeRef::remote), those of this rack without. */
class WiringPanelProbe
{
public:
    virtual ~WiringPanelProbe() = default;

    virtual juce::Component& getCanvas() = 0;
    virtual std::optional<wiring::Point> getPortCentre (wiring::PortRef) const = 0;
    virtual std::optional<wiring::Rect> getNodeBounds (wiring::NodeRef) const = 0;
    virtual std::optional<wiring::Point> getWireMidpoint (const wiring::Wire&) const = 0;
    virtual float getZoom() const = 0;

    virtual juce::String getStatusText() const = 0;
    virtual std::optional<wiring::NodeRef> getSelectedNode() const = 0;
    virtual std::optional<wiring::Wire> getSelectedWire() const = 0;
    /** A press that became a drag (not the panning of the view) is going on. */
    virtual bool isDragging() const = 0;

    //== the "All tracks" view
    virtual bool showsAllTracks() const = 0;
    virtual void setAllTracks (bool) = 0;
    /** The racks from top to bottom. */
    virtual std::vector<link::InstanceId> getLaneOrder() const = 0;
    /** The lane's part of the column with the track names; nullopt if the rack isn't shown. */
    virtual std::optional<wiring::Rect> getLaneTitle (link::InstanceId) const = 0;
    enum class LaneButton { toggle, add, menu };
    virtual std::optional<wiring::Rect> getLaneButton (link::InstanceId, LaneButton) const = 0;
    /** While a track is being renamed. */
    virtual juce::TextEditor* getRenameEditor() const = 0;

    /** The entries of the context menu at that point (without separators, those of submenus as "Menu > Entry"). */
    virtual juce::StringArray getMenuAt (wiring::Point) = 0;
    /** Runs an enabled entry as if it had been chosen. */
    virtual bool chooseFromMenuAt (wiring::Point, const juce::String& entry) = 0;
};

} // namespace tr::ui
