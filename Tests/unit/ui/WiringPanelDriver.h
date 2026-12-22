// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// A song with several linked racks (simulated instances in a group of their own) and the wiring editor of one of them,
// built off-screen and driven with synthetic mouse and key events. The panel has no window: focus and menus stay out.

#include "unit/session/SessionLinkUtils.h"
#include "ui/Overlays.h"
#include "ui/WiringPanel.h"

namespace tr::test::wiringtest
{

using namespace tr::ui::wiring;
using sessiontest::Project;
using sessiontest::Rack;
using sessiontest::waitUntil;
using sessiontest::WindowId;
using link::InstanceId;
using engine::Routing;
using Point = tr::ui::wiring::Point;
using Rect = tr::ui::wiring::Rect;
using Mods = juce::ModifierKeys;
using LaneButton = tr::ui::WiringPanelProbe::LaneButton;

inline std::vector<sessiontest::Spec> songSpecs()
{
    return {
        { .name = "Pro-Q 4", .manufacturer = "FabFilter", .latency = 64, .acceptsMidi = false },
        { .name = "Saturn 2", .manufacturer = "FabFilter", .acceptsMidi = false },
        { .name = "Pro-C 3", .manufacturer = "FabFilter", .latency = 128, .sidechain = true, .acceptsMidi = false },
        { .name = "Pro-L 2", .manufacturer = "FabFilter", .latency = 480, .acceptsMidi = false },
        { .name = "ValhallaRoom", .manufacturer = "Valhalla DSP", .acceptsMidi = false },
        { .name = "Trackspacer", .manufacturer = "Wavesfactory", .sidechain = true, .acceptsMidi = false },
        { .name = "Serum 2", .manufacturer = "Xfer Records", .instrument = true },
        { .name = "Phrase Plant", .manufacturer = "Kilohearts", .instrument = true },
        { .name = "Arpeggiator", .manufacturer = "Kilohearts", .midiOut = true },
        { .name = "Vocoder", .manufacturer = "Kilohearts", .sidechain = true },
    };
}

inline juce::KeyPress key (int code, int mods = 0)      { return { code, Mods (mods), 0 }; }

const auto rackIn = NodeRef::in(), out = NodeRef::out(), sc = NodeRef::sidechain();
const juce::KeyPress undoKey = key ('Z', Mods::ctrlModifier), redoKey = key ('Z', Mods::ctrlModifier | Mods::shiftModifier);

struct Song
{
    explicit Song (const juce::String& configText = {}) : project (songSpecs(), configText) {}

    ~Song()
    {
        panel.reset();

        for (auto& r : project.racks)
            r.session->release();
    }

    Rack& add (const juce::String& name, juce::Colour colour, std::initializer_list<const char*> plugins, bool instrument = false)
    {
        auto& rack = project.add (true, instrument);
        rack.session->prepare (sessiontest::kRate, 512, instrument ? 0 : 2, 0);
        rack.session->setTrackProperties (name.isNotEmpty() ? std::optional (name) : std::nullopt,
                                          colour.isTransparent() ? std::nullopt : std::optional (colour));

        for (auto* p : plugins)
            project.load (rack, p);

        return rack;
    }

    /** Opens the wiring editor of that rack. */
    void open (Rack& rack, int w = 1500, int h = 860, const juce::String& view = "project")
    {
        project.settle();
        self = &rack;
        auto& s = *rack.session;
        panel = tr::ui::createWiringPanel (s, tr::ui::Theme::fromConfig (s.getConfig()), view);
        panel->requestClose = [this] { ++closes; };
        panel->dispatch = [this, &s] (const juce::String& d, const juce::String& a)
        {
            dispatched.add ((d + " " + a).trim());
            s.dispatch (d, a);
        };
        panel->setBounds (0, 0, w, h);
        probe = dynamic_cast<tr::ui::WiringPanelProbe*> (panel.get());
    }

    //== nodes ==================================================================================================
    /** The way the editor names a node of that rack. */
    NodeRef at (const Rack& rack, NodeRef n) const          { return &rack == self ? n : NodeRef::remote (rack.id(), n); }
    NodeRef at (const Rack& rack, WindowId id) const        { return at (rack, NodeRef::plugin (id)); }

    /** The n-th plugin of a rack in chain order. */
    NodeRef plugin (const Rack& rack, int index) const
    {
        const auto info = rack.self();

        for (auto& n : info.nodes)
            if (n.ref.isPlugin() && index-- == 0)
                return at (rack, n.ref);

        return at (rack, NodeRef::plugin (999));
    }

    juce::Component& canvas()           { return probe->getCanvas(); }
    Point port (NodeRef n, Port p)      { return probe->getPortCentre ({ n, p }).value_or (Point (-999.0f, -999.0f)); }
    Point body (NodeRef n)              { return probe->getNodeBounds (n).value_or (Rect()).getCentre(); }
    Point middle (const Wire& w)        { return probe->getWireMidpoint (w).value_or (Point (-999.0f, -999.0f)); }
    Rect title (const Rack& r)          { return probe->getLaneTitle (r.id()).value_or (Rect()); }
    Point button (const Rack& r, LaneButton b)      { return probe->getLaneButton (r.id(), b)->getCentre(); }

    /** The wire is part of what that rack plays (from, to as the editor names them). */
    static bool plays (const Rack& rack, NodeRef from, NodeRef to, WireType type = WireType::audio)
    {
        const auto w = rack.session->getWiring();
        const auto source = from.instance == rack.id() ? from.withoutInstance() : from;
        return w.contains (Wire { source, to.withoutInstance(), type });
    }

    /** Lets the racks do what they were asked, and the panel see it. */
    bool settle()
    {
        const auto ok = project.settle();
        sessiontest::pumpMessages (300);
        return ok;
    }

    //== mouse ==================================================================================================
    juce::MouseEvent event (Point p, int clicks = 1)
    {
        const auto now = juce::Time::getCurrentTime();
        return { juce::Desktop::getInstance().getMainMouseSource(), p, mods, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                 &canvas(), &canvas(), now, downAt, now, clicks, moved };
    }

    void press (Point p, int extraMods = 0)
    {
        mods = Mods (Mods::leftButtonModifier | extraMods);
        downAt = p;
        moved = false;
        canvas().mouseDown (event (p));
    }

    void moveTo (Point p)       { moved = true; canvas().mouseDrag (event (p)); }
    void release (Point p)      { canvas().mouseUp (event (p)); mods = {}; }

    void drag (Point from, Point to, int extraMods = 0)
    {
        press (from, extraMods);
        moveTo (from + (to - from) * 0.4f);
        moveTo (to);
        release (to);
    }

    void click (Point p)        { press (p); release (p); }

    void doubleClick (Point p)
    {
        click (p);
        press (p);
        canvas().mouseUp (event (p, 2));
        canvas().mouseDoubleClick (event (p, 2));
        mods = {};
    }

    void hover (Point p)        { mods = {}; canvas().mouseMove (event (p)); }

    void wheel (Point p, float dy, int withMods = 0)
    {
        mods = Mods (withMods);
        canvas().mouseWheelMove (event (p), { 0.0f, dy, false, false, false });
        mods = {};
    }

    bool press (const juce::KeyPress& k)    { return panel->keyPressed (k); }
    juce::String status()                   { return probe->getStatusText(); }

    void picture (const juce::String& name, float scale = 1.0f)
    {
        const auto image = panel->createComponentSnapshot (panel->getLocalBounds(), true, scale);
        const auto file = outputDirectory().getChildFile ("wiring-project-" + name + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        juce::PNGImageFormat png;
        CHECK (stream.openedOk() && png.writeImageToStream (image, stream));
    }

    Project project;
    Rack* self = nullptr;
    std::unique_ptr<tr::ui::OverlayPanel> panel;
    tr::ui::WiringPanelProbe* probe = nullptr;
    juce::StringArray dispatched;
    int closes = 0;

    Mods mods;
    Point downAt;
    bool moved = false;
};

const juce::Colour kOrange { 0xffff8a3d }, kBlue { 0xff4f8dff }, kPink { 0xffe667c5 }, kGreen { 0xff5fcf6a }, kYellow { 0xffe8d14a };

} // namespace tr::test::wiringtest
