// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// The wiring editor, built off-screen with a RackSession and fake plugins and driven with synthetic mouse and key events.
// The picture tests write PNGs to the output folder (nothing is shown on screen).

#include "unit/session/SessionTestUtils.h"
#include "PluginEditor.h"
#include "ui/Overlays.h"
#include "ui/WiringPanel.h"

using namespace tr::test;
using namespace tr::ui::wiring;
using tr::engine::Routing;

namespace
{
    using sessiontest::Rig;
    using sessiontest::WindowId;
    using Point = tr::ui::wiring::Point;
    using Mods = juce::ModifierKeys;

    std::vector<sessiontest::Spec> panelSpecs()
    {
        return {
            { .name = "EQ", .manufacturer = "FabFilter", .latency = 64, .acceptsMidi = false },
            { .name = "Drive", .manufacturer = "Kilohearts", .acceptsMidi = false },
            { .name = "Room", .manufacturer = "Valhalla DSP", .latency = 256, .acceptsMidi = false },
            { .name = "Ducker", .manufacturer = "FabFilter", .latency = 480, .sidechain = true, .acceptsMidi = false },
            { .name = "Synth", .manufacturer = "Xfer Records", .instrument = true },
            { .name = "Arp", .manufacturer = "Kilohearts", .midiOut = true },
            { .name = "A Plugin With A Really Long Name Deluxe Edition", .manufacturer = "The Longest Company Name In Audio" },
        };
    }

    juce::KeyPress key (int code, int mods = 0)     { return { code, Mods (mods), 0 }; }

    /** A session with a panel of its own. The panel has no window: focus and menus stay out of the tests. */
    struct PanelRig
    {
        explicit PanelRig (bool instrument = false, const juce::String& config = {})
            : rig ({ .specs = panelSpecs(), .configText = config, .instrument = instrument })
        {
            rig.session->prepare (sessiontest::kRate, sessiontest::kBlock, instrument ? 0 : 2, 0);
        }

        ~PanelRig()
        {
            panel.reset();
            rig.session->release();
        }

        void open (int w = 1400, int h = 780)
        {
            panel = tr::ui::createWiringPanel (*rig.session, tr::ui::Theme::fromConfig (rig.session->getConfig()));
            panel->requestClose = [this] { ++closes; };
            panel->dispatch = [this] (const juce::String& d, const juce::String& a)
            {
                dispatched.add ((d + " " + a).trim());
                rig.session->dispatch (d, a);
            };
            panel->setBounds (0, 0, w, h);
            probe = dynamic_cast<tr::ui::WiringPanelProbe*> (panel.get());
        }

        juce::Component& canvas()           { return probe->getCanvas(); }
        Wiring wiring()                     { return rig.session->getWiring(); }
        bool has (NodeRef a, NodeRef b, WireType t = WireType::audio)    { return wiring().contains (Wire { a, b, t }); }

        Point port (NodeRef n, Port p)      { return probe->getPortCentre ({ n, p }).value_or (Point (-999.0f, -999.0f)); }
        Point body (NodeRef n)              { return probe->getNodeBounds (n)->getCentre(); }
        Point middle (const Wire& w)        { return probe->getWireMidpoint (w).value_or (Point (-999.0f, -999.0f)); }

        /** A place without anything. */
        Point nowhere()                     { return { 12.0f, 12.0f }; }

        //== mouse ==============================================================================================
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

        void moveTo (Point p)
        {
            moved = true;
            canvas().mouseDrag (event (p));
        }

        void release (Point p)
        {
            canvas().mouseUp (event (p));
            mods = {};
        }

        void drag (Point from, Point to, int extraMods = 0)
        {
            press (from, extraMods);
            moveTo (from + (to - from) * 0.4f);
            moveTo (to);
            release (to);
        }

        void click (Point p)
        {
            press (p);
            release (p);
        }

        void doubleClick (Point p)
        {
            click (p);
            press (p);
            canvas().mouseUp (event (p, 2));
            canvas().mouseDoubleClick (event (p, 2));
            mods = {};
        }

        void hover (Point p)
        {
            mods = {};
            canvas().mouseMove (event (p));
        }

        void wheel (Point p, float dy, int withMods = 0)
        {
            mods = Mods (withMods);
            canvas().mouseWheelMove (event (p), { 0.0f, dy, false, false, false });
            mods = {};
        }

        bool press (const juce::KeyPress& k)    { return panel->keyPressed (k); }
        juce::String status()                   { return probe->getStatusText(); }

        /** Renders the panel; returns the file. */
        juce::File picture (const juce::String& name, float scale = 1.0f)
        {
            const auto image = panel->createComponentSnapshot (panel->getLocalBounds(), true, scale);
            const auto file = outputDirectory().getChildFile ("wiring-" + name + ".png");
            file.deleteFile();
            juce::FileOutputStream stream (file);
            juce::PNGImageFormat png;
            CHECK (stream.openedOk() && png.writeImageToStream (image, stream));
            return file;
        }

        Rig rig;
        std::unique_ptr<tr::ui::OverlayPanel> panel;
        tr::ui::WiringPanelProbe* probe = nullptr;
        juce::StringArray dispatched;
        int closes = 0;

        Mods mods;
        Point downAt;
        bool moved = false;
    };

    const auto rackIn = NodeRef::in(), out = NodeRef::out(), sc = NodeRef::sidechain();
    const juce::KeyPress undoKey = key ('Z', Mods::ctrlModifier), redoKey = key ('Z', Mods::ctrlModifier | Mods::shiftModifier);
}

//==============================================================================
TEST_CASE ("ui/wiring/panel: dragging from port to port connects and makes the wiring the user's own")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive"));
    r.open();
    REQUIRE (r.probe != nullptr);
    CHECK (r.rig.engine().getRouting() == Routing::serial);
    CHECK (r.has (rackIn, a) && r.has (a, b) && r.has (b, out));

    const auto before = r.probe->getNodeBounds (b);
    r.press (r.port (a, Port::audioOut));
    r.moveTo (r.port (a, Port::audioOut) + Point (40.0f, 60.0f));
    CHECK (r.probe->isDragging());
    r.moveTo (r.port (out, Port::audioIn) + Point (-15.0f, 9.0f));      // snaps
    CHECK (r.status().startsWith ("Release to connect"));
    CHECK (! r.has (a, out));
    r.release (r.port (out, Port::audioIn) + Point (-15.0f, 9.0f));

    CHECK (r.has (rackIn, a) && r.has (a, b) && r.has (b, out) && r.has (a, out));
    CHECK (r.rig.engine().getRouting() == Routing::wired);
    CHECK (r.status().contains ("your own"));
    CHECK (r.probe->getSelectedWire() == (Wire { a, out, WireType::audio }));
    CHECK (r.probe->getNodeBounds (b) == before);       // nothing jumps

    // From the input's side.
    r.drag (r.port (out, Port::audioIn), r.port (rackIn, Port::audioOut));
    CHECK (r.has (rackIn, out));
}

TEST_CASE ("ui/wiring/panel: dropping on a plugin takes its main input, on its sidechain port the sidechain")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), d = NodeRef::plugin (r.rig.load ("Ducker"));
    r.open();

    r.drag (r.port (a, Port::audioOut), r.port (d, Port::sidechainIn));
    CHECK (r.has (a, d, WireType::sidechain));
    CHECK (r.has (a, d));

    r.drag (r.port (rackIn, Port::audioOut), r.body (d) + Point (20.0f, 0.0f));
    CHECK (r.has (rackIn, d));
}

TEST_CASE ("ui/wiring/panel: an impossible connection says why and changes nothing")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive"));
    r.open();
    const auto before = r.wiring();

    r.press (r.port (b, Port::audioOut));
    r.moveTo (r.body (a));
    CHECK_EQ (r.status(), juce::String ("That would create a feedback loop"));
    r.release (r.body (a));
    CHECK_EQ (r.status(), juce::String ("That would create a feedback loop"));      // stays to be read

    r.drag (r.port (a, Port::audioOut), r.port (b, Port::audioOut));
    CHECK (r.status().contains ("to an input"));
    r.drag (r.port (a, Port::audioOut), r.port (a, Port::audioIn));
    CHECK (r.status().contains ("itself"));
    r.drag (r.port (rackIn, Port::midiOut), r.body (b));
    CHECK (r.status().contains ("MIDI"));

    CHECK (r.wiring() == before);
    CHECK (r.rig.engine().getRouting() == Routing::serial);
}

TEST_CASE ("ui/wiring/panel: pulling a wire out of an input re-plugs or removes it")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive")),
               c = NodeRef::plugin (r.rig.load ("Room"));
    r.open();

    // A click alone selects the wire.
    r.click (r.port (b, Port::audioIn));
    CHECK (r.probe->getSelectedWire() == (Wire { a, b, WireType::audio }));
    CHECK (r.rig.engine().getRouting() == Routing::serial);

    // Dropped back where it was: nothing.
    r.press (r.port (b, Port::audioIn));
    r.moveTo (r.nowhere());
    r.moveTo (r.port (b, Port::audioIn));
    r.release (r.port (b, Port::audioIn));
    CHECK (r.rig.engine().getRouting() == Routing::serial);

    r.drag (r.port (b, Port::audioIn), r.port (out, Port::audioIn));
    CHECK (! r.has (a, b));
    CHECK (r.has (a, out) && r.has (b, c) && r.has (c, out));

    r.drag (r.port (c, Port::audioIn), r.nowhere());
    CHECK (! r.has (b, c));

    // Ctrl adds a wire instead.
    r.drag (r.port (a, Port::audioIn), r.port (b, Port::audioOut), Mods::ctrlModifier);
    CHECK (r.has (rackIn, a) && r.has (b, a));

    // Released outside of the canvas: cancelled, not removed.
    r.drag (r.port (a, Port::audioOut), { -50.0f, 40.0f });
    CHECK (r.has (rackIn, a) && r.has (b, a));
}

TEST_CASE ("ui/wiring/panel: wires are removed by key, double-click and menu")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive"));
    r.open();

    r.click (r.middle ({ a, b, WireType::audio }));
    REQUIRE (r.probe->getSelectedWire() == (Wire { a, b, WireType::audio }));
    CHECK (r.press (key (juce::KeyPress::deleteKey)));
    CHECK (! r.has (a, b));

    r.doubleClick (r.middle ({ b, out, WireType::audio }));
    CHECK (! r.has (b, out));
    CHECK (r.status().isNotEmpty());

    CHECK (r.probe->chooseFromMenuAt (r.middle ({ rackIn, a, WireType::audio }), "Disconnect"));
    CHECK (! r.has (rackIn, a));

    // Nothing reaches the output: said when nothing else is.
    r.press (r.nowhere());
    r.release (r.nowhere());
    CHECK (r.status().contains ("silent"));

    // Backspace on a node takes its wires, never the plugin.
    r.press (undoKey);
    r.click (r.body (a) + Point (30.0f, 0.0f));
    REQUIRE (r.probe->getSelectedNode() == a);
    CHECK (r.press (key (juce::KeyPress::backspaceKey)));
    CHECK (! r.wiring().contains (a));
    CHECK (r.rig.session->getPlugin (a.id) != nullptr);
}

TEST_CASE ("ui/wiring/panel: menus of ports, nodes and the canvas")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), d = NodeRef::plugin (r.rig.load ("Ducker"));
    r.open();

    // Everything a drag can do is in the port's menu, too.
    const auto menu = r.probe->getMenuAt (r.port (a, Port::audioOut));
    CHECK (menu.contains ("Connect to > OUT"));
    CHECK (menu.contains ("Connect to > Ducker (sidechain)"));
    CHECK (! menu.contains ("Connect to > Ducker"));                    // connected already
    CHECK (r.probe->chooseFromMenuAt (r.port (a, Port::audioOut), "Connect to > OUT"));
    CHECK (r.has (a, out));
    CHECK (r.probe->chooseFromMenuAt (r.port (a, Port::audioOut), "Disconnect from > Ducker"));
    CHECK (! r.has (a, d) && r.has (a, out));
    CHECK (r.probe->chooseFromMenuAt (r.port (out, Port::audioIn), "Disconnect all"));
    CHECK (r.wiring().wiresInto (out).empty());

    CHECK (r.probe->chooseFromMenuAt (r.body (d), "Bypass"));
    CHECK (r.rig.session->getPlugin (d.id)->isBypassed());
    CHECK (r.probe->chooseFromMenuAt (r.nowhere(), "Undo"));
    CHECK (r.has (a, out));
    CHECK (r.probe->chooseFromMenuAt (r.body (d), "Show plugin"));
    CHECK_EQ (r.closes, 1);
    CHECK_EQ (r.dispatched[r.dispatched.size() - 1], "focuswindow id:" + juce::String ((int) d.id));

    CHECK (r.probe->chooseFromMenuAt (r.body (d), "Close plugin"));
    CHECK (r.rig.session->getPlugin (d.id) == nullptr);
    CHECK (! r.probe->getNodeBounds (d).has_value());
}

TEST_CASE ("ui/wiring/panel: an unwired plugin dropped on a wire is spliced in")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive")),
               c = NodeRef::plugin (r.rig.load ("Room"));
    r.open();
    r.rig.session->editWiring ([&] (Wiring& w) { w.removeNodeHealing (c.id); return true; });
    REQUIRE (r.has (b, out) && ! r.wiring().contains (c));

    const auto target = r.middle ({ a, b, WireType::audio });
    const auto grab = Point (30.0f, 10.0f) * r.probe->getZoom();
    r.press (r.body (c) + grab);
    r.moveTo (target + Point (0.0f, 80.0f));
    r.moveTo (target + grab);
    CHECK (r.status().contains ("between EQ and Drive"));
    r.release (target + grab);
    CHECK (r.has (a, c) && r.has (c, b) && ! r.has (a, b));

    // The nodes behind it moved over: nothing overlaps, and it is level with its neighbours.
    for (auto x : { rackIn, a, b, out })
        CHECK (! r.probe->getNodeBounds (c)->intersects (*r.probe->getNodeBounds (x)));

    CHECK_NEAR (r.body (c).y, r.body (a).y, 1.0);

    // One step back undoes the wires and the move.
    CHECK (r.press (undoKey));
    CHECK (r.has (a, b) && ! r.wiring().contains (c));
    CHECK (! r.rig.session->getNodePosition (c).has_value());

    // A wired one isn't.
    r.press (r.body (a) + grab);
    r.moveTo (r.middle ({ b, out, WireType::audio }) + grab);
    CHECK (! r.status().contains ("between"));
    r.release (r.middle ({ b, out, WireType::audio }) + grab);
    CHECK (r.has (b, out));
}

TEST_CASE ("ui/wiring/panel: undo and redo go through edits, modes and arrangements")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive"));
    r.open();
    const auto serial = r.wiring();

    r.drag (r.port (a, Port::audioOut), r.port (out, Port::audioIn));
    const auto first = r.wiring();
    r.drag (r.port (rackIn, Port::audioOut), r.port (b, Port::audioIn));
    const auto second = r.wiring();
    CHECK (! (first == second));

    CHECK (r.press (undoKey));
    CHECK (r.wiring() == first);
    CHECK (r.press (undoKey));
    CHECK (r.wiring() == serial);
    CHECK (r.rig.engine().getRouting() == Routing::serial);
    CHECK (! r.rig.engine().getCustomWiring().has_value());
    CHECK (r.press (undoKey));      // nothing left
    CHECK (r.status().contains ("Nothing"));

    CHECK (r.press (redoKey));
    CHECK (r.press (key ('Y', Mods::ctrlModifier)));
    CHECK (r.wiring() == second);
    CHECK (r.rig.engine().getRouting() == Routing::wired);

    // A new edit ends the redo line; a closed plugin the history.
    r.press (undoKey);
    r.drag (r.port (rackIn, Port::audioOut), r.port (out, Port::audioIn));
    const auto third = r.wiring();
    r.press (redoKey);
    CHECK (r.wiring() == third);

    r.rig.session->closeWindow (b.id);
    const auto healed = r.wiring();
    r.press (undoKey);
    CHECK (r.wiring() == healed);
}

TEST_CASE ("ui/wiring/panel: a moved node stays where it was put")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive"));
    r.open();
    const auto grab = Point (30.0f, 12.0f);
    const auto start = r.body (a);

    r.drag (start + grab, start + grab + Point (0.0f, 170.0f));
    CHECK_NEAR (r.body (a).getDistanceFrom (start + Point (0.0f, 170.0f)), 0.0, 2.0);
    CHECK (r.rig.engine().getRouting() == Routing::serial);         // moving isn't wiring
    const auto saved = r.rig.session->getNodePosition (a);
    REQUIRE (saved.has_value());
    CHECK (r.rig.session->getNodePosition (b).has_value());         // the whole arrangement is kept

    // A new panel shows it there; so does a restored project.
    r.panel.reset();
    r.open (1100, 700);
    CHECK_GT (r.body (a).y, r.body (b).y + 100.0f * r.probe->getZoom());
    r.panel.reset();
    r.rig.setState (r.rig.state());
    CHECK (r.rig.session->getNodePosition (a) == saved);

    // Arrange tidies up, undo brings the user's places back.
    r.open();
    CHECK (r.press (key ('A')));
    CHECK (! r.rig.session->getNodePosition (a).has_value());
    CHECK_NEAR (r.body (a).y, r.body (b).y, 1.0);
    CHECK (r.press (undoKey));
    CHECK (r.rig.session->getNodePosition (a) == saved);
}

TEST_CASE ("ui/wiring/panel: escape cancels a drag first, then closes the panel")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive"));
    r.open();
    const auto before = r.wiring();
    CHECK (! r.panel->wantsEscapeKey());

    r.press (r.port (b, Port::audioIn));
    r.moveTo (r.nowhere());
    CHECK (r.panel->wantsEscapeKey());
    CHECK (r.press (key (juce::KeyPress::escapeKey)));
    CHECK_EQ (r.closes, 0);
    CHECK (! r.probe->isDragging());
    r.moveTo (r.nowhere() + Point (5.0f, 5.0f));        // the button is still down
    r.release (r.nowhere());
    CHECK (r.wiring() == before);

    const auto place = r.body (a);
    r.press (place + Point (20.0f, 10.0f));
    r.moveTo (place + Point (90.0f, 200.0f));
    CHECK (r.press (key (juce::KeyPress::escapeKey)));
    r.release (place + Point (90.0f, 200.0f));
    CHECK_NEAR (r.body (a).getDistanceFrom (place), 0.0, 0.5);
    CHECK (! r.rig.session->getNodePosition (a).has_value());
    CHECK_EQ (r.closes, 0);

    CHECK (r.press (key (juce::KeyPress::escapeKey)));
    CHECK_EQ (r.closes, 1);
}

TEST_CASE ("ui/wiring/panel: plugins coming and going during a drag")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ")), b = NodeRef::plugin (r.rig.load ("Drive")),
               c = NodeRef::plugin (r.rig.load ("Room"));
    r.open();

    // The plugin the wire comes from is closed.
    const auto away = r.nowhere();
    r.press (r.port (b, Port::audioOut));
    r.moveTo (away);
    r.rig.session->closeWindow (b.id);
    CHECK (! r.probe->isDragging());
    CHECK (! r.probe->getNodeBounds (b).has_value());
    const auto healed = r.wiring();
    CHECK (r.has (a, c));
    r.moveTo (r.port (out, Port::audioIn));
    r.release (r.port (out, Port::audioIn));
    CHECK (r.wiring() == healed);

    // The one being moved is closed.
    r.press (r.body (c) + Point (20.0f, 5.0f));
    r.moveTo (away);
    r.rig.session->closeWindow (c.id);
    r.moveTo (away + Point (3.0f, 3.0f));
    r.release (away);
    CHECK (! r.probe->getNodeBounds (c).has_value());

    // Another one is loaded while a wire is pulled: the drag goes on, and the new node is a target.
    r.press (r.port (a, Port::audioOut));
    r.moveTo (away);
    const auto d = NodeRef::plugin (r.rig.load ("Drive"));
    CHECK (r.probe->isDragging());
    REQUIRE (r.probe->getNodeBounds (d).has_value());
    r.moveTo (r.port (out, Port::audioIn));
    r.release (r.port (out, Port::audioIn));
    CHECK (r.has (a, out));
}

TEST_CASE ("ui/wiring/panel: keyboard")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ"));
    r.rig.load ("Drive");
    r.open();

    CHECK (r.press (key (juce::KeyPress::tabKey)));
    CHECK (r.probe->getSelectedNode() == rackIn);
    CHECK (r.press (key (juce::KeyPress::tabKey)));
    CHECK (r.probe->getSelectedNode() == a);
    CHECK (r.press (key ('B')));
    CHECK (r.rig.session->getPlugin (a.id)->isBypassed());
    CHECK (r.press (key (juce::KeyPress::tabKey, Mods::shiftModifier)));
    CHECK (r.probe->getSelectedNode() == rackIn);

    const auto fitted = r.probe->getZoom();
    r.wheel (r.body (a), 0.3f, Mods::ctrlModifier);
    CHECK_GT (r.probe->getZoom(), fitted);
    CHECK (r.press (key ('F')));
    CHECK_NEAR (r.probe->getZoom(), fitted, 1.0e-4);

    const auto place = r.body (a);
    r.wheel (r.nowhere(), -0.2f);
    CHECK_LT (r.body (a).y, place.y);
    r.wheel (r.nowhere(), -0.2f, Mods::shiftModifier);
    CHECK_LT (r.body (a).x, place.x);

    CHECK (! r.press (key ('X')));
    r.press (key (juce::KeyPress::tabKey));
    CHECK (r.press (key (juce::KeyPress::returnKey)));
    CHECK_EQ (r.closes, 1);
}

TEST_CASE ("ui/wiring/panel: double-click shows the plugin, the dot bypasses it")
{
    PanelRig r;
    const auto a = NodeRef::plugin (r.rig.load ("EQ"));
    r.open();
    CHECK_NEAR (r.probe->getZoom(), 1.0, 1.0e-4);

    const auto button = r.probe->getNodeBounds (a)->getPosition() + Point (26.0f, 28.0f);
    r.click (button);
    CHECK (r.rig.session->getPlugin (a.id)->isBypassed());
    r.click (button);
    CHECK (! r.rig.session->getPlugin (a.id)->isBypassed());
    CHECK_EQ (r.closes, 0);

    r.doubleClick (r.body (a) + Point (20.0f, 10.0f));
    CHECK_EQ (r.closes, 1);
    CHECK (r.dispatched.contains ("focuswindow id:" + juce::String ((int) a.id)));
}

TEST_CASE ("ui/wiring/panel: the instrument rack has no sidechain and no audio input")
{
    PanelRig r (true);
    const auto s = NodeRef::plugin (r.rig.load ("Synth"));
    r.open();
    CHECK (! r.probe->getNodeBounds (sc).has_value());
    CHECK (! r.probe->getPortCentre ({ rackIn, Port::audioOut }).has_value());
    CHECK (r.has (rackIn, s, WireType::midi));
    CHECK (r.has (s, out));
}

TEST_CASE ("ui/wiring/panel: exec wiring opens it in the editor, escape reaches a drag")
{
    sessiontest::TempDataDir dir;
    juce::SharedResourcePointer<tr::cfg::ConfigManager> config;
    sessiontest::writeCatalogCache (dir.dir.getChildFile ("plugins.xml"), {});
    config->setTextForTesting (tr::cfg::Config::defaultConfigText());

    TileRackProcessor processor;
    TileRackEditor editor (processor);
    editor.addToDesktop (0);            // hidden
    editor.setSize (800, 500);
    auto& overlay = editor.getOverlayHost();

    CHECK (processor.getSession().dispatch ("exec", "wiring"));
    CHECK_EQ (overlay.getOpenName(), juce::String ("wiring"));
    auto* probe = dynamic_cast<tr::ui::WiringPanelProbe*> (overlay.getPanel());
    REQUIRE (probe != nullptr);
    CHECK (editor.getLocalBounds().contains (overlay.getBounds()));

    // IN -> OUT: pull the wire, press Escape twice.
    auto& canvas = probe->getCanvas();
    const auto from = probe->getPortCentre ({ out, Port::audioIn });
    REQUIRE (from.has_value());
    const auto now = juce::Time::getCurrentTime();
    const auto event = [&] (Point p, bool moved)
    {
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), p, Mods (Mods::leftButtonModifier), 0.0f, 0.0f,
                                 0.0f, 0.0f, 0.0f, &canvas, &canvas, now, *from, now, 1, moved);
    };

    canvas.mouseDown (event (*from, false));
    canvas.mouseDrag (event (*from + Point (0.0f, 50.0f), true));
    CHECK (probe->isDragging());
    CHECK (! editor.getInputHandler().hookKeyDown (0x1B, 0, false));    // left to the panel
    CHECK (overlay.isOpen());
    CHECK (editor.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK (! probe->isDragging());
    CHECK (overlay.isOpen());
    CHECK (editor.getInputHandler().hookKeyDown (0x1B, 0, false));
    CHECK (! overlay.isOpen());

    // The same command closes it again.
    CHECK (editor.runDispatcher ("exec", "wiring"));
    CHECK (overlay.isOpen());
    CHECK (editor.runDispatcher ("exec", "wiring"));
    CHECK (! overlay.isOpen());
}

//==============================================================================
TEST_CASE ("ui/wiring/pictures")
{
    // serial, as it is when the editor is opened for the first time
    {
        PanelRig r;
        for (auto* name : { "EQ", "Drive", "Ducker", "Room" })
            r.rig.load (name);
        r.open();
        r.picture ("serial");
        r.picture ("serial-150", 1.5f);
        r.panel->setBounds (0, 0, 736, 430);        // an editor of 800 x 500
        r.picture ("small", 1.5f);
        r.panel->setBounds (0, 0, 662, 357);        // the smallest one
        r.picture ("smallest", 1.5f);
        r.rig.session->dispatch ("routing", "parallel");
        r.panel->setBounds (0, 0, 1100, 640);
        r.picture ("parallel");
    }

    // a diamond with a sidechain and MIDI wires, all kinds of nodes
    {
        PanelRig r;
        const auto eq = NodeRef::plugin (r.rig.load ("EQ")), drive = NodeRef::plugin (r.rig.load ("Drive")),
                   duck = NodeRef::plugin (r.rig.load ("Ducker")), room = NodeRef::plugin (r.rig.load ("Room")),
                   arp = NodeRef::plugin (r.rig.load ("Arp")), synth = NodeRef::plugin (r.rig.load ("Synth"));
        r.rig.load ("A Plugin With A Really Long Name Deluxe Edition");
        const auto lost = NodeRef::plugin (r.rig.load ("Drive"));
        r.rig.session->dispatch ("bypass", tr::engine::toString (room));

        r.rig.session->editWiring ([&] (Wiring& w)
        {
            w.clear();
            const auto caps = [&] (NodeRef n) { return r.rig.engine().getNodeCaps (n); };

            for (auto& wire : { Wire { rackIn, eq, WireType::audio }, { eq, drive, WireType::audio }, { eq, room, WireType::audio },
                                { drive, duck, WireType::audio }, { room, duck, WireType::audio }, { duck, out, WireType::audio },
                                { synth, duck, WireType::sidechain }, { synth, out, WireType::audio }, { rackIn, arp, WireType::midi },
                                { arp, synth, WireType::midi }, { rackIn, lost, WireType::audio }, { lost, out, WireType::audio } })
                CHECK (w.connect (wire, caps));

            return true;
        });

        r.open();
        r.rig.session->dispatch ("focuswindow", tr::engine::toString (eq));
        r.picture ("diamond");
        r.hover (r.body (duck));
        r.picture ("diamond-hover", 1.5f);

        // mid-drag: on its way, on a legal port, on an illegal one
        r.press (r.port (room, Port::audioOut));
        r.moveTo (r.port (room, Port::audioOut) + Point (70.0f, 60.0f));
        r.picture ("drag");
        r.moveTo (r.port (out, Port::audioIn) + Point (-12.0f, 8.0f));
        r.picture ("drag-legal", 1.5f);
        r.moveTo (r.port (eq, Port::audioIn));
        r.picture ("drag-illegal");
        r.press (key (juce::KeyPress::escapeKey));
        r.release (r.nowhere());

        for (int i = 0; i < 4; ++i)
            r.wheel (r.body (duck), 0.3f, Mods::ctrlModifier);
        r.picture ("zoomed-in");
    }

    // a plugin about to be spliced in, and one that isn't installed any more
    {
        PanelRig r;
        r.rig.load ("EQ");
        const auto drive = NodeRef::plugin (r.rig.load ("Drive"));
        const auto room = NodeRef::plugin (r.rig.load ("Room"));
        r.rig.session->editWiring ([&] (Wiring& w) { w.removeNodeHealing (room.id); return true; });
        const auto state = r.rig.state();
        r.rig.factory.remove ("EQ");
        r.rig.setState (state);
        r.open (1100, 640);
        const auto target = r.middle ({ drive, out, WireType::audio });
        r.press (r.body (room) + Point (20.0f, 10.0f));
        r.moveTo (target + Point (20.0f, 60.0f));
        r.moveTo (target + Point (20.0f, 22.0f));
        CHECK (r.status().contains ("between"));
        r.picture ("splice");
        r.release (target + Point (20.0f, 22.0f));
        CHECK (r.has (drive, room) && r.has (room, out));
        r.picture ("spliced");
    }

    {
        PanelRig r;
        r.open();
        r.picture ("empty");
        r.panel->setBounds (0, 0, 662, 357);
        r.picture ("empty-smallest", 1.5f);
    }

    // twelve plugins that all take MIDI
    {
        PanelRig r;
        for (int i = 0; i < 12; ++i)
            r.rig.load (i % 4 == 0 ? "A Plugin With A Really Long Name Deluxe Edition" : (i % 4 == 1 ? "Arp" : (i % 4 == 2 ? "Ducker" : "EQ")));
        r.open();
        r.picture ("twelve");
        r.rig.session->dispatch ("wire", "id:2 id:9 sidechain");
        r.rig.session->dispatch ("wire", "in id:7");
        r.panel->setBounds (0, 0, 736, 430);
        r.picture ("twelve-small", 1.5f);
    }
}
