// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Hosted plugins in windows of their own ("showplugin" while the TileRack editor is closed). Fake plugins with a
// recording editor; the windows are far off the screen and never activated.

#include "unit/session/SessionTestUtils.h"
#include "PluginEditor.h"
#include "ui/NativeWindowing.h"
#include "ui/PopoutWindows.h"

using namespace tr;
using namespace tr::test;
using sessiontest::Rig;
using sessiontest::pumpMessages;
using ui::PopoutWindows;

namespace
{
    using EditorLog = FakePlugin::EditorLog;

    juce::String str (juce::Point<int> p)       { return juce::String (p.x) + "x" + juce::String (p.y); }
    juce::String sizeOf (const juce::Component& c)  { return str ({ c.getWidth(), c.getHeight() }); }
    juce::String idArg (wm::WindowId id)        { return "id:" + juce::String ((juce::int64) id); }

    juce::String handleOf (juce::Component& c)
    {
        return juce::String ((juce::int64) reinterpret_cast<juce::pointer_sized_int> (c.getPeer()->getNativeHandle()));
    }

    FakePlugin::Spec stretchy (const std::shared_ptr<EditorLog>& log)
    {
        return { .name = "Stretchy", .hasEditor = true, .editorWidth = 640, .editorHeight = 420, .editorResizable = true,
                 .editorMinWidth = 300, .editorMinHeight = 200, .editorScalable = true, .editorLog = log };
    }

    FakePlugin::Spec fixed (const std::shared_ptr<EditorLog>& log)
    {
        return { .name = "Fixed", .hasEditor = true, .editorWidth = 400, .editorHeight = 300, .editorLog = log };
    }

    /** A session with pop-outs, like the processor's. */
    struct PopoutRig
    {
        PopoutRig()
            : rig ({ .specs = { stretchy (stretchyLog), fixed (fixedLog), { .name = "Faceless" } } }),
              popouts (std::make_unique<PopoutWindows> (*rig.session))
        {
            popouts->keepOutOfSightForTests();
        }

        bool ask (const juce::String& args)     { return rig.session->dispatch ("showplugin", args); }
        int errors() const                      { return rig.rec.countNotes (Notification::Kind::error); }

        std::shared_ptr<EditorLog> stretchyLog = std::make_shared<EditorLog>(), fixedLog = std::make_shared<EditorLog>();
        Rig rig;
        std::unique_ptr<PopoutWindows> popouts;
    };

    /** A window like the one of another rack, off the screen. */
    struct OwnerWindow : juce::Component
    {
        OwnerWindow()
        {
            setBounds (-20000, 100, 800, 600);
            addToDesktop (0);
        }
    };
}

//==============================================================================
TEST_CASE ("ui/popouts/requests")
{
    const auto parse = [] (const juce::String& args) { return PopoutWindows::parseRequest (args); };

    REQUIRE (parse ("id:12").has_value());
    CHECK_EQ (parse ("id:12")->id, (wm::WindowId) 12);
    CHECK (parse ("id:12")->owner == nullptr);
    CHECK (parse ("id:3 4711")->owner == reinterpret_cast<void*> ((juce::pointer_sized_int) 4711));

    for (auto* wrong : { "", "12", "id:", "id:x", "foo id:3" })
        CHECK_MSG (! parse (wrong).has_value(), wrong);
}

TEST_CASE ("ui/popouts/place on the screen")
{
    const juce::Rectangle<int> screen (0, 0, 1920, 1040), owner (400, 200, 1000, 600);
    const auto place = PopoutWindows::placeWindow;

    CHECK (place ({ 600, 400 }, owner, screen, 0).getCentre() == owner.getCentre());
    CHECK (place ({ 600, 400 }, {}, screen, 0).getCentre() == screen.getCentre());
    CHECK (place ({ 600, 400 }, owner, screen, 1).getPosition() != place ({ 600, 400 }, owner, screen, 0).getPosition());

    // never beyond the edge, wherever the owner is
    for (auto& o : { owner.withPosition (1700, 900), owner.withPosition (-900, -500) })
        for (int i = 0; i < 12; ++i)
            CHECK (screen.contains (place ({ 600, 400 }, o, screen, i)));
}

TEST_CASE ("ui/popouts/showplugin opens the plugin's editor at its natural size, one window per plugin")
{
    PopoutRig r;
    const auto a = r.rig.load ("Stretchy"), b = r.rig.load ("Fixed"), c = r.rig.load ("Faceless");
    const auto* focusBefore = ui::native::getFocusWindow();

    CHECK (r.ask (idArg (a)));
    REQUIRE (r.popouts->getWindow (a) != nullptr);
    auto& window = *r.popouts->getWindow (a);
    CHECK (window.isVisible());
    CHECK (window.isResizable());
    CHECK (window.isUsingNativeTitleBar());
    CHECK_EQ (window.getName(), juce::String::fromUTF8 ("Stretchy \xe2\x80\x94 Rack 1"));
    CHECK_EQ (sizeOf (window), juce::String ("640x420"));
    REQUIRE (r.popouts->getFrame (a)->getHostedEditor() != nullptr);
    CHECK_EQ (sizeOf (*r.popouts->getFrame (a)->getHostedEditor()), juce::String ("640x420"));

    // again: the same window
    CHECK (r.ask (idArg (a)));
    CHECK (r.popouts->getWindow (a) == &window);
    CHECK_EQ (r.stretchyLog->created, 1);

    CHECK (r.ask (idArg (b)));
    REQUIRE (r.popouts->getWindow (b) != nullptr);
    CHECK (! r.popouts->getWindow (b)->isResizable());
    CHECK_EQ (sizeOf (*r.popouts->getWindow (b)), juce::String ("400x300"));

    // without an editor of its own: the generic one
    CHECK (r.ask (idArg (c)));
    REQUIRE (r.popouts->getWindow (c) != nullptr);
    CHECK (r.popouts->getFrame (c)->getHostedEditor() != nullptr);
    CHECK_EQ (r.popouts->getNumOpen(), 3);

    pumpMessages (50);
    CHECK (ui::native::getFocusWindow() == focusBefore);
    CHECK_EQ (r.errors(), 0);

    r.ask ("id:99");
    CHECK_EQ (r.popouts->getNumOpen(), 3);
    CHECK_EQ (r.errors(), 1);

    // the rack's name is in the title
    r.rig.session->startLink ("test." + link::toString (link::parseInstanceId ("00000000000000ab").value()));
    r.rig.session->dispatch ("rackname", "Drums");
    pumpMessages (150);
    CHECK_EQ (window.getName(), juce::String::fromUTF8 ("Stretchy \xe2\x80\x94 Drums"));
}

TEST_CASE ("ui/popouts/the editor follows the window and leaves its natural size behind")
{
    PopoutRig r;
    const auto a = r.rig.load ("Stretchy");
    REQUIRE (r.ask (idArg (a)));

    auto* window = r.popouts->getWindow (a);
    window->setSize (900, 600);
    pumpMessages (150);
    CHECK_EQ (sizeOf (*r.popouts->getFrame (a)->getHostedEditor()), juce::String ("900x600"));

    window->closeButtonPressed();
    CHECK_EQ (r.popouts->getNumOpen(), 1);      // not inside the window's own message
    pumpMessages (50);
    CHECK_EQ (r.popouts->getNumOpen(), 0);
    CHECK_EQ (r.stretchyLog->destroyed, 1);
    CHECK_EQ (str (r.stretchyLog->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (r.stretchyLog->scaleAtDestruction, 1.0, 1.0e-6);

    // smaller than the plugin gets: scaled down, and back
    REQUIRE (r.ask (idArg (a)));
    r.popouts->getWindow (a)->setSize (200, 150);
    pumpMessages (150);
    CHECK_LE (r.popouts->getFrame (a)->getHostedEditor()->getWidth(), 200);
    r.popouts->close (a);
    CHECK_EQ (str (r.stretchyLog->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (r.stretchyLog->scaleAtDestruction, 1.0, 1.0e-6);
}

TEST_CASE ("ui/popouts/a window comes back where it was, and grows with its plugin")
{
    PopoutRig r;
    const auto a = r.rig.load ("Stretchy"), b = r.rig.load ("Fixed");
    REQUIRE (r.ask (idArg (a)));
    REQUIRE (r.ask (idArg (b)));

    const auto moved = r.popouts->getWindow (a)->getBounds().translated (40, 30).withSize (700, 500);
    r.popouts->getWindow (a)->setBounds (moved);
    const auto movedFixed = r.popouts->getWindow (b)->getBounds().translated (-30, 20);
    r.popouts->getWindow (b)->setBounds (movedFixed);
    pumpMessages (150);
    r.popouts->closeAll();

    REQUIRE (r.ask (idArg (a)));
    REQUIRE (r.ask (idArg (b)));
    CHECK_EQ (r.popouts->getWindow (a)->getBounds().toString(), moved.toString());
    CHECK_EQ (sizeOf (*r.popouts->getFrame (a)->getHostedEditor()), juce::String ("700x500"));
    CHECK_EQ (r.popouts->getWindow (b)->getBounds().toString(), movedFixed.toString());

    // the plugin resizes itself (not right after a fit, that would be a late snap)
    pumpMessages (500);
    r.popouts->getFrame (b)->getHostedEditor()->setSize (520, 340);
    pumpMessages (100);
    CHECK_EQ (sizeOf (*r.popouts->getWindow (b)), juce::String ("520x340"));
}

TEST_CASE ("ui/popouts/closing the plugin, unloading all and destroying the instance close the windows")
{
    PopoutRig r;
    const auto a = r.rig.load ("Stretchy"), b = r.rig.load ("Fixed");
    REQUIRE (r.ask (idArg (a)));
    REQUIRE (r.ask (idArg (b)));

    r.rig.session->closeWindow (b);
    CHECK (r.popouts->getWindow (b) == nullptr);
    CHECK_EQ (r.fixedLog->destroyed, 1);
    CHECK_EQ (r.popouts->getNumOpen(), 1);

    r.popouts->getWindow (a)->setSize (800, 500);
    r.popouts.reset();
    CHECK_EQ (r.stretchyLog->destroyed, 1);
    CHECK_EQ (str (r.stretchyLog->sizeAtDestruction), juce::String ("640x420"));
}

TEST_CASE ("ui/popouts/a window belongs to the one it was opened from")
{
    PopoutRig r;
    const auto a = r.rig.load ("Stretchy");
    auto first = std::make_unique<OwnerWindow>(), second = std::make_unique<OwnerWindow>();

    REQUIRE (r.ask (idArg (a) + " " + handleOf (*first)));
    CHECK (ui::native::getOwnerWindow (*r.popouts->getWindow (a)) == first->getPeer()->getNativeHandle());

    // asked for from another one
    REQUIRE (r.ask (idArg (a) + " " + handleOf (*second)));
    CHECK (ui::native::getOwnerWindow (*r.popouts->getWindow (a)) == second->getPeer()->getNativeHandle());
    first.reset();
    pumpMessages (50);
    CHECK_EQ (r.popouts->getNumOpen(), 1);

    // Windows destroys it with its owner: the plugin's editor is still torn down properly
    r.popouts->getWindow (a)->setSize (900, 600);
    second.reset();
    pumpMessages (50);
    CHECK_EQ (r.popouts->getNumOpen(), 0);
    CHECK_EQ (r.stretchyLog->destroyed, 1);
    CHECK_EQ (str (r.stretchyLog->sizeAtDestruction), juce::String ("640x420"));

    // and asked for again before that was dealt with
    OwnerWindow third;
    auto fourth = std::make_unique<OwnerWindow>();
    REQUIRE (r.ask (idArg (a) + " " + handleOf (*fourth)));
    fourth.reset();
    REQUIRE (r.ask (idArg (a) + " " + handleOf (third)));
    pumpMessages (50);
    CHECK_EQ (r.popouts->getNumOpen(), 1);
    CHECK (ui::native::hasLiveWindow (*r.popouts->getWindow (a)));

    // a window that is gone is no owner
    r.popouts->closeAll();
    CHECK (r.ask (idArg (a) + " 4"));
    CHECK (ui::native::getOwnerWindow (*r.popouts->getWindow (a)) == nullptr);
    CHECK_EQ (r.errors(), 0);
}

//==============================================================================
TEST_CASE ("ui/popouts/the processor's TileRack editor takes over and gives back")
{
    auto log = std::make_shared<EditorLog>(), otherLog = std::make_shared<EditorLog>();
    sessiontest::TempDataDir dir;
    juce::SharedResourcePointer<cfg::ConfigManager> config;
    sessiontest::writeCatalogCache (dir.dir.getChildFile ("plugins.xml"), {});
    config->setTextForTesting (cfg::Config::defaultConfigText());

    FakeInstanceFactory factory;
    const auto stretchyDesc = factory.add (stretchy (log)), fixedDesc = factory.add (fixed (otherLog));
    TileRackProcessor processor (&factory);
    auto& session = processor.getSession();
    auto& popouts = processor.getPopouts();
    popouts.keepOutOfSightForTests();

    sessiontest::Recorder rec;
    session.addListener (&rec);
    auto a = wm::kNoWindow, b = wm::kNoWindow;
    session.loadPlugin (stretchyDesc, {}, &a);
    session.loadPlugin (fixedDesc, {}, &b);

    CHECK (session.dispatch ("showplugin", idArg (a)));
    CHECK_EQ (popouts.getNumOpen(), 1);

    {
        TileRackEditor editor (processor);
        CHECK (popouts.isEditorOpen());
        CHECK_EQ (popouts.getNumOpen(), 0);
        CHECK_EQ (log->destroyed, 1);
        CHECK_EQ (str (log->sizeAtDestruction), juce::String ("640x420"));
        REQUIRE (editor.getDesktop().getFrame (a) != nullptr);
        CHECK (dynamic_cast<juce::GenericAudioProcessorEditor*> (editor.getDesktop().getFrame (a)->getHostedEditor()) == nullptr);

        // the host has hidden the window: nobody would see the plugin
        editor.setTopLeftPosition (-20000, 0);
        editor.addToDesktop (0);
        editor.setVisible (false);
        session.dispatch ("showplugin", idArg (a));
        CHECK_EQ (rec.countNotes (Notification::Kind::error, "can't be shown"), 1);

        editor.setVisible (true);
        editor.openOverlay ("rack");
        CHECK_EQ (session.getWindowManager().getFocusedWindow(), b);
        CHECK (session.dispatch ("showplugin", idArg (a) + " 1234"));
        CHECK_EQ (session.getWindowManager().getFocusedWindow(), a);
        CHECK (! editor.isOverlayOpen());
        CHECK_EQ (popouts.getNumOpen(), 0);
        CHECK_EQ (rec.countNotes (Notification::Kind::error), 1);
    }

    CHECK (! popouts.isEditorOpen());
    CHECK (session.dispatch ("showplugin", idArg (b)));
    CHECK_EQ (popouts.getNumOpen(), 1);
    session.removeListener (&rec);
}   // the processor goes with a window open

TEST_CASE ("ui/popouts/opening the TileRack editor closes them, and it takes the plugins over")
{
    PopoutRig r;
    const auto a = r.rig.load ("Stretchy");
    REQUIRE (r.ask (idArg (a)));
    r.popouts->getWindow (a)->setSize (900, 600);

    r.popouts->setEditorOpen (true);
    CHECK_EQ (r.popouts->getNumOpen(), 0);
    CHECK_EQ (str (r.stretchyLog->sizeAtDestruction), juce::String ("640x420"));

    {
        ui::FrameContent frame (*r.rig.session, a);
        REQUIRE (frame.getHostedEditor() != nullptr);
        CHECK (dynamic_cast<juce::GenericAudioProcessorEditor*> (frame.getHostedEditor()) == nullptr);
        CHECK (! r.popouts->show (a));
    }

    r.popouts->setEditorOpen (false);
    CHECK (r.popouts->show (a));
}
