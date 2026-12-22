// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// The "All tracks" view of the wiring editor: several linked racks, edited from the panel of one of them.

#include "WiringPanelDriver.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"

using namespace tr::test;
using namespace tr::test::wiringtest;

namespace
{
    /** Drums: EQ, saturation. Bass (its editor is open): EQ, compressor. Keys: ducker, reverb. */
    struct Three : Song
    {
        explicit Three (int w = 1500, int h = 860, const juce::String& view = "project")
            : drums (add ("Drums", kOrange, { "Pro-Q 4", "Saturn 2" })),
              bass (add ("Bass", kBlue, { "Pro-Q 4", "Pro-C 3" })),
              keys (add ("Keys", kPink, { "Trackspacer", "ValhallaRoom" }))
        {
            open (bass, w, h, view);
            drumEq = plugin (drums, 0);     saturn = plugin (drums, 1);
            bassEq = plugin (bass, 0);      comp = plugin (bass, 1);
            ducker = plugin (keys, 0);      room = plugin (keys, 1);
        }

        Rack &drums, &bass, &keys;
        NodeRef drumEq, saturn, bassEq, comp, ducker, room;
    };

    juce::String text (const Rack& r)      { return tr::wiringToText (r.session->getWiring()); }
}

TEST_CASE ("ui/wiring/project: every rack has a lane; T and the switch change the view")
{
    Three s;
    CHECK (s.probe->showsAllTracks());
    CHECK_EQ ((int) s.probe->getLaneOrder().size(), 3);

    // Titles from top to bottom, nothing overlaps, and every node is inside its lane.
    for (auto [a, b] : { std::pair (&s.drums, &s.bass), std::pair (&s.bass, &s.keys) })
        CHECK (s.title (*a).getBottom() < s.title (*b).getY());

    for (auto [rack, node] : { std::pair (&s.drums, s.drumEq), std::pair (&s.bass, s.comp), std::pair (&s.keys, s.room) })
    {
        const auto r = *s.probe->getNodeBounds (node);
        CHECK (r.getY() >= s.title (*rack).getY() && r.getBottom() <= s.title (*rack).getBottom());
        CHECK (r.getX() > s.title (*rack).getRight());
    }

    CHECK (s.press (key ('T')));
    CHECK (! s.probe->showsAllTracks());
    CHECK (! s.probe->getNodeBounds (s.drumEq).has_value());
    CHECK (s.probe->getNodeBounds (s.comp).has_value());

    // The choice is remembered as long as the instance lives.
    auto& session = *s.bass.session;
    const auto theme = tr::ui::Theme::fromConfig (session.getConfig());
    const auto showsAll = [&] (const juce::String& view)
    {
        auto p = tr::ui::createWiringPanel (session, theme, view);
        return dynamic_cast<tr::ui::WiringPanelProbe*> (p.get())->showsAllTracks();
    };

    CHECK (! showsAll ({}));
    CHECK (showsAll ("project"));
    CHECK (showsAll ({}));
    CHECK (! showsAll ("rack"));
    CHECK (! showsAll ({}));

    CHECK (tr::ui::showWiringView (*s.panel, "project"));
    CHECK (s.probe->showsAllTracks());
    CHECK (! tr::ui::showWiringView (*s.panel, "project"));
}

TEST_CASE ("ui/wiring/project: wires between tracks in both directions, with undo and redo")
{
    Three s;

    // from another track into this one
    s.drag (s.port (s.drumEq, Port::audioOut), s.port (s.comp, Port::sidechainIn));
    CHECK (s.plays (s.bass, s.drumEq, s.comp, WireType::sidechain));
    CHECK (s.settle());
    CHECK (s.probe->getWireMidpoint ({ s.drumEq, s.comp, WireType::sidechain }).has_value());
    s.hover (s.middle ({ s.drumEq, s.comp, WireType::sidechain }));
    CHECK_MSG (s.status().contains ("Drums") && s.status().contains ("Bass") && s.status().contains ("(sidechain)"), s.status().toRawUTF8());

    // from this one into another, pulled backwards from the input
    s.drag (s.port (s.ducker, Port::sidechainIn), s.port (s.bassEq, Port::audioOut));
    CHECK (s.probe->getWireMidpoint ({ s.bassEq, s.ducker, WireType::sidechain }).has_value());     // at once
    CHECK (s.settle());
    CHECK (s.plays (s.keys, NodeRef::remote (s.bass.id(), s.bassEq), s.ducker, WireType::sidechain));

    // between two others
    s.drag (s.port (s.at (s.drums, out), Port::audioOut), s.port (s.room, Port::audioIn));
    CHECK (s.settle());
    CHECK (s.plays (s.keys, NodeRef::remote (s.drums.id(), out), s.room));

    const auto bass = text (s.bass), keys = text (s.keys);

    for (int i = 0; i < 3; ++i)
    {
        CHECK (s.press (undoKey));
        CHECK (s.settle());
    }

    CHECK (s.bass.self().incoming.empty());
    CHECK (s.keys.self().incoming.empty());

    for (int i = 0; i < 3; ++i)
    {
        CHECK (s.press (redoKey));
        CHECK (s.settle());
    }

    CHECK_EQ (text (s.bass), bass);
    CHECK_EQ (text (s.keys), keys);

    // selected and deleted
    s.click (s.middle ({ s.drumEq, s.comp, WireType::sidechain }));
    CHECK ((s.probe->getSelectedWire() == Wire { s.drumEq, s.comp, WireType::sidechain }));
    CHECK (s.press (key (juce::KeyPress::deleteKey)));
    CHECK (s.settle());
    CHECK (s.bass.self().incoming.empty());
}

TEST_CASE ("ui/wiring/project: a loop through other tracks is refused and explained")
{
    Three s;
    s.drag (s.port (s.at (s.bass, out), Port::audioOut), s.port (s.room, Port::audioIn));
    CHECK (s.settle());
    const auto before = text (s.bass);

    s.press (s.port (s.room, Port::audioOut));
    s.moveTo (s.port (s.bassEq, Port::audioIn));
    CHECK_MSG (s.status().contains ("feedback loop"), s.status().toRawUTF8());
    s.release (s.port (s.bassEq, Port::audioIn));
    CHECK_MSG (s.status().contains ("feedback loop"), s.status().toRawUTF8());
    CHECK (s.settle());
    CHECK_EQ (text (s.bass), before);
}

TEST_CASE ("ui/wiring/project: another rack's lane can do what the own one can")
{
    Three s;

    // a wire within the lane, and pulled out again
    s.drag (s.port (s.at (s.drums, rackIn), Port::audioOut), s.port (s.at (s.drums, out), Port::audioIn));
    CHECK (s.settle());
    CHECK (s.plays (s.drums, rackIn, out));
    CHECK (s.drums.session->getEngine().getRouting() == Routing::wired);
    s.click (s.middle ({ s.at (s.drums, rackIn), s.at (s.drums, out), WireType::audio }));
    s.press (key (juce::KeyPress::deleteKey));
    CHECK (s.settle());
    CHECK (! s.plays (s.drums, rackIn, out));

    // bypass
    s.click (s.body (s.saturn));
    CHECK (s.probe->getSelectedNode() == s.saturn);
    s.press (key ('B'));
    CHECK (s.settle());
    CHECK (s.drums.self().findNode (s.saturn.withoutInstance())->bypassed);

    // moved, and still there afterwards
    const auto from = s.body (s.saturn);
    s.drag (from + Point (20.0f, 12.0f), from + Point (90.0f, 82.0f));
    CHECK (s.settle());
    CHECK (s.drums.self().findNode (s.saturn.withoutInstance())->position.has_value());
    CHECK (s.body (s.saturn).getDistanceFrom (from + Point (70.0f, 70.0f)) < 20.0f);

    // off its wires, and dropped on one of them again
    const Wire direct { s.drumEq, s.at (s.drums, out), WireType::audio };
    CHECK (s.drums.session->dispatchLine ("wiring set in>id:1 id:1>out"));
    CHECK (s.settle());
    REQUIRE (s.probe->getWireMidpoint (direct).has_value());
    s.drag (s.body (s.saturn), s.middle (direct));
    CHECK (s.settle());
    CHECK (s.plays (s.drums, s.drumEq, s.saturn));
    CHECK (s.plays (s.drums, s.saturn, out));
    CHECK (s.press (undoKey));
    CHECK (s.settle());
    CHECK (s.plays (s.drums, s.drumEq, out));

    // routing from the lane's menu
    const auto menu = s.probe->getMenuAt (s.title (s.drums).getCentre());
    CHECK_MSG (menu.joinIntoString ("|").contains ("Rename"), menu.joinIntoString ("|").toRawUTF8());
    CHECK (s.probe->chooseFromMenuAt (s.title (s.drums).getCentre(), "Routing > Parallel"));
    CHECK (s.settle());
    CHECK (s.drums.session->getEngine().getRouting() == Routing::parallel);

    // its plugin's window, by mouse and by key
    s.drums.rec.handleUi = true;

    for (const auto byKey : { false, true })
    {
        s.drums.rec.uiCalls.clear();

        if (byKey)
        {
            s.click (s.body (s.drumEq) + Point (0.0f, 14.0f));
            s.press (key (juce::KeyPress::returnKey));
        }
        else
        {
            s.doubleClick (s.body (s.drumEq) + Point (0.0f, 14.0f));
        }

        CHECK (waitUntil ([&] { return s.drums.rec.uiCalls.size() > 0; }));
        CHECK_MSG (s.drums.rec.uiCalls.joinIntoString ("|").startsWith ("showplugin|id:1"), s.drums.rec.uiCalls.joinIntoString ("|").toRawUTF8());
    }

    // the launcher for that rack
    s.click (s.button (s.drums, LaneButton::add));
    CHECK_MSG (s.dispatched.joinIntoString ("|").contains ("exec launcher @" + tr::link::toString (s.drums.id())), s.dispatched.joinIntoString ("|").toRawUTF8());
}

TEST_CASE ("ui/wiring/project: lanes are moved, collapsed and renamed")
{
    Three s;

    s.press (s.title (s.keys).getCentre());
    s.moveTo (s.title (s.drums).getCentre() + Point (0.0f, -30.0f));
    s.release (s.title (s.drums).getCentre() + Point (0.0f, -30.0f));
    CHECK (s.settle());
    CHECK ((s.probe->getLaneOrder() == std::vector<InstanceId> { s.keys.id(), s.drums.id(), s.bass.id() }));

    // Collapsed: slim, but its plugins can still be wired.
    const auto height = s.title (s.keys).getHeight();
    s.click (s.button (s.keys, LaneButton::toggle));
    CHECK (s.title (s.keys).getHeight() < height * 0.7f);
    s.drag (s.port (s.drumEq, Port::audioOut), s.body (s.room));
    CHECK (s.settle());
    CHECK (s.plays (s.keys, s.drumEq, s.room));
    s.click (s.button (s.keys, LaneButton::toggle));
    CHECK (s.title (s.keys).getHeight() > height * 0.9f);

    // Escape gives up the name, not the panel; Enter takes it.
    s.doubleClick (s.title (s.drums).getCentre());
    auto* editor = s.probe->getRenameEditor();
    REQUIRE (editor != nullptr);
    CHECK (s.title (s.drums).contains (editor->getBounds().toFloat()));
    editor->setText ("Nope");
    CHECK (s.press (key (juce::KeyPress::escapeKey)));
    CHECK (s.probe->getRenameEditor() == nullptr);
    CHECK_EQ (s.closes, 0);
    s.doubleClick (s.title (s.drums).getCentre());
    editor = s.probe->getRenameEditor();
    REQUIRE (editor != nullptr);
    editor->setText ("Drum Bus, wet");
    CHECK (s.press (key (juce::KeyPress::returnKey)));
    CHECK (s.settle());
    CHECK_EQ (s.drums.self().name, juce::String ("Drum Bus, wet"));
}

TEST_CASE ("ui/wiring/project: a rack that disappears ends the drag, whatever it was")
{
    for (int what = 0; what < 4; ++what)
    {
        Three s;

        if (what == 0)          s.press (s.port (s.drumEq, Port::audioOut));
        else if (what == 1)     s.press (s.port (s.comp, Port::sidechainIn));
        else if (what == 2)     s.press (s.body (s.drumEq));
        else                    s.press (s.title (s.drums).getCentre());

        s.moveTo (s.port (s.comp, Port::audioIn) + Point (-20.0f, 60.0f));
        CHECK (s.probe->isDragging());
        s.project.remove (s.drums);
        CHECK (s.settle());
        CHECK_EQ ((int) s.probe->getLaneOrder().size(), 2);
        CHECK (s.probe->isDragging() == (what == 1));       // both ends of this one are still there
        s.moveTo ({ 600.0f, 300.0f });
        s.release ({ 600.0f, 300.0f });
        CHECK (! s.probe->isDragging());
        CHECK (s.settle());
        CHECK (s.bass.self().incoming.empty());
        s.press (undoKey);
    }
}

TEST_CASE ("ui/wiring/project: what another rack refuses is taken back, with the reason")
{
    Three s;
    const Wire wire { s.drumEq, s.room, WireType::audio };

    // The plugin is closed there; this rack doesn't know yet.
    const auto from = s.port (s.drumEq, Port::audioOut), to = s.port (s.room, Port::audioIn);
    CHECK (s.keys.session->dispatch ("closewindow", "id:" + juce::String ((juce::int64) s.room.id)));
    s.drag (from, to);
    juce::String shown;
    waitUntil ([&] { shown = s.status(); return shown.containsIgnoreCase ("Keys") && ! shown.startsWith ("Connected"); }, 5000);
    std::printf ("    refused: %s\n", shown.toRawUTF8());
    CHECK_MSG (! shown.startsWith ("Connected"), shown.toRawUTF8());
    CHECK (s.settle());
    CHECK (! s.probe->getWireMidpoint (wire).has_value());
    CHECK (! s.probe->getNodeBounds (s.room).has_value());
    CHECK (s.keys.self().incoming.empty());
}

TEST_CASE ("ui/wiring/project: sources from other tracks in the view of one rack")
{
    Three s;
    s.drag (s.port (s.drumEq, Port::audioOut), s.port (s.comp, Port::sidechainIn));
    s.drag (s.port (s.bassEq, Port::audioOut), s.port (s.ducker, Port::sidechainIn));
    CHECK (s.settle());
    s.press (key ('T'));

    // The chip stands left of what it goes into and can be used like a node.
    const auto chip = s.probe->getNodeBounds (s.drumEq);
    REQUIRE (chip.has_value());
    CHECK (chip->getRight() < s.probe->getNodeBounds (s.comp)->getX());
    s.hover (chip->getCentre());
    CHECK_MSG (s.status().contains ("Drums"), s.status().toRawUTF8());
    s.drag (s.port (s.drumEq, Port::audioOut), s.port (s.at (s.bass, out), Port::audioIn));
    CHECK (s.plays (s.bass, s.drumEq, out));
    s.press (undoKey);
    CHECK (! s.plays (s.bass, s.drumEq, out));

    // Without its last wire it is gone.
    s.click (s.middle ({ s.drumEq, s.comp, WireType::sidechain }));
    s.press (key (juce::KeyPress::deleteKey));
    CHECK (s.settle());
    CHECK (! s.probe->getNodeBounds (s.drumEq).has_value());
    CHECK (s.plays (s.keys, NodeRef::remote (s.bass.id(), s.bassEq), s.ducker, WireType::sidechain));
}

TEST_CASE ("ui/wiring/project: exec wiring project opens, switches and closes")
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
    const auto showsAll = [&]
    {
        auto* probe = dynamic_cast<tr::ui::WiringPanelProbe*> (overlay.getPanel());
        return probe != nullptr && probe->showsAllTracks();
    };

    CHECK (editor.runDispatcher ("exec", "wiring project"));
    CHECK (overlay.isOpen() && showsAll());
    CHECK (editor.runDispatcher ("exec", "wiring project"));
    CHECK (! overlay.isOpen());
    CHECK (editor.runDispatcher ("exec", "wiring rack"));
    CHECK (overlay.isOpen() && ! showsAll());
    CHECK (editor.runDispatcher ("exec", "wiring project"));
    CHECK (overlay.isOpen() && showsAll());
    CHECK (editor.runDispatcher ("exec", "wiring"));
    CHECK (! overlay.isOpen());
    CHECK (editor.runDispatcher ("exec", "wiring"));        // as it was
    CHECK (overlay.isOpen() && showsAll());
}

TEST_CASE ("ui/wiring/project: 30 racks of 8 plugins stay fluent")
{
    Song s;
    std::vector<Rack*> racks;

    for (int i = 0; i < 30; ++i)
        racks.push_back (&s.add ("Track " + juce::String (i + 1), juce::Colour::fromHSV ((float) i / 30.0f, 0.6f, 0.9f, 1.0f),
                                 { "Pro-Q 4", "Pro-C 3", "Saturn 2", "Pro-L 2", "Pro-Q 4", "Pro-C 3", "ValhallaRoom", "Trackspacer" }));

    s.open (*racks[10], 1600, 900);

    for (int i = 0; i + 1 < 30; ++i)
        CHECK (racks[(size_t) i + 1]->session->dispatchLine ("wire " + racks[(size_t) i]->ref (i % 2 == 0 ? "id:3" : "out") + " id:2 sidechain"));

    CHECK (s.settle());
    CHECK_EQ ((int) s.probe->getLaneOrder().size(), 30);

    const auto measure = [] (const char* what, int times, auto&& f)
    {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        for (int i = 0; i < times; ++i)
            f (i);
        const auto ms = (juce::Time::getMillisecondCounterHiRes() - start) / times;
        std::printf ("    %-34s %.2f ms\n", what, ms);
        return ms;
    };

    const auto paint = [&] { s.canvas().createComponentSnapshot (s.canvas().getLocalBounds(), true, 1.0f); };
    const auto a = measure ("painting, as opened", 10, [&] (int) { paint(); });
    const auto from = s.port (s.plugin (*racks[10], 0), Port::audioOut);
    s.press (from);
    const auto b = measure ("a wire dragged (no painting)", 50, [&] (int i) { s.moveTo (from + Point ((float) i * 5.0f, 40.0f + (float) i)); });
    s.press (key (juce::KeyPress::escapeKey));
    s.release (from);
    const auto body = s.body (s.plugin (*racks[10], 2));
    s.press (body);
    const auto c = measure ("a node dragged (no painting)", 50, [&] (int i) { s.moveTo (body + Point ((float) i, (float) i)); });
    s.press (key (juce::KeyPress::escapeKey));
    s.release (body);
    const auto d = measure ("a change in one rack", 10, [&] (int) { s.press (key ('T')); s.press (key ('T')); }) * 0.5;
    s.press (key ('F'));
    const auto e = measure ("painting, zoomed out", 10, [&] (int) { paint(); });
    s.picture ("thirty");

    // Generous: other builds may be running on this machine.
    CHECK (a < 120.0 && e < 120.0);
    CHECK (b < 30.0 && c < 40.0 && d < 120.0);
}
