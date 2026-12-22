// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Linked racks in the UI around the wiring editor: the bar's "N racks", the launcher with a target rack, dispatcher
// descriptions, binds and config highlighting. The components are never put on the desktop.

#include "unit/session/SessionLinkUtils.h"
#include "ui/Bar.h"
#include "ui/ConfigTokeniser.h"
#include "ui/OverlayCommon.h"

using namespace tr;
using namespace tr::test;
using sessiontest::Project;
using sessiontest::Rack;
using sessiontest::pumpMessages;
using sessiontest::waitUntil;

namespace
{
    std::vector<FakePlugin::Spec> linkSpecs()
    {
        return { { .name = "Pro-Q 4", .manufacturer = "FabFilter", .latency = 64 },
                 { .name = "Pro-C 3", .manufacturer = "FabFilter", .sidechain = true },
                 { .name = "Neutron 5 Compressor", .manufacturer = "iZotope" } };
    }

    /** What TileRackEditor forwards to the bar. */
    struct BarForwarder : RackSession::Listener
    {
        BarForwarder (RackSession& s, ui::Bar& b) : session (s), bar (b)    { session.addListener (this); }
        ~BarForwarder() override                                            { session.removeListener (this); }
        void linkChanged() override                                         { bar.racksChanged(); }
        RackSession& session;
        ui::Bar& bar;
    };

    void click (juce::Component& c, juce::Point<float> p)
    {
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys::leftButtonModifier,
                                  juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                  juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                                  juce::MouseInputSource::defaultTiltY, &c, &c, now, p, now, 1, false);
        c.mouseDown (e);
        c.mouseUp (e);
    }

    juce::StringArray clickAlongBar (ui::Bar& bar)
    {
        juce::StringArray commands;
        bar.onDispatch = [&] (const juce::String& d, const juce::String& a) { commands.addIfNotAlreadyThere ((d + " " + a).trim()); };

        for (int x = 0; x < bar.getWidth(); x += 3)
            click (bar, { (float) x, (float) bar.getHeight() * 0.5f });

        return commands;
    }

    juce::TextEditor* findTextEditor (juce::Component& parent)
    {
        for (auto* c : parent.getChildren())
            if (auto* t = dynamic_cast<juce::TextEditor*> (c))
                return t;

        return nullptr;
    }

    /** A launcher whose dispatches and close requests are recorded. */
    struct LauncherRig
    {
        LauncherRig (RackSession& s, const juce::String& argument)
            : panel (ui::createLauncherPanel (s, ui::Theme::fromConfig (s.getConfig()), argument))
        {
            panel->dispatch = [this] (const juce::String& d, const juce::String& a) { commands.add ((d + " " + a).trim()); };
            panel->requestClose = [this] { ++closed; };
            panel->setBounds (panel->getPreferredBounds ({ 0, 32, 1600, 868 }).withZeroOrigin());
        }

        bool press (int key, int modifiers = 0)
        {
            return findTextEditor (*panel)->keyPressed (juce::KeyPress (key, juce::ModifierKeys (modifiers), 0));
        }

        std::unique_ptr<ui::OverlayPanel> panel;
        juce::StringArray commands;
        int closed = 0;
    };

    bool writePng (juce::Component& c, const juce::File& file)
    {
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f, juce::SoftwareImageType());
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && juce::PNGImageFormat().writeImageToStream (image, out);
    }
}

//==============================================================================
TEST_CASE ("ui/bar/the number of racks shows only while there are others, and opens all of them")
{
    Project p (linkSpecs(), cfg::Config::defaultConfigText());
    auto& drums = p.add();

    ui::Bar bar (*drums.session);
    BarForwarder forwarder (*drums.session, bar);
    bar.setSize (1600, 32);
    CHECK (! clickAlongBar (bar).contains ("exec wiring project"));

    auto& bass = p.add();
    p.load (bass, "Pro-Q 4");
    REQUIRE (p.settle());
    pumpMessages (150);

    for (auto width : { 1600, 900, 720 })
    {
        bar.setSize (width, 32);
        const auto commands = clickAlongBar (bar);
        CHECK_MSG (commands.contains ("exec wiring project"), juce::String (width) + ": " + commands.joinIntoString (", "));
        CHECK_MSG (commands.contains ("routing next"), juce::String (width));
    }

    p.remove (bass);
    REQUIRE (waitUntil ([&] { return ! drums.session->isLinked(); }));
    pumpMessages (200);
    CHECK (! clickAlongBar (bar).contains ("exec wiring project"));
}

//==============================================================================
TEST_CASE ("ui/launcher/with a target rack the plugin is loaded there")
{
    Project p (linkSpecs(), cfg::Config::defaultConfigText());
    auto& drums = p.add();
    auto& bass = p.add();
    drums.session->dispatch ("rackname", "Drums");
    bass.session->dispatch ("rackname", "Bass Bus");
    REQUIRE (p.settle());

    LauncherRig l (*drums.session, "@\"bass bus\" pro-c");
    CHECK_EQ (findTextEditor (*l.panel)->getText(), juce::String ("pro-c"));

    // renamed while the launcher is open: still the same rack
    bass.session->dispatch ("rackname", "Low End");
    REQUIRE (p.settle());

    CHECK (l.press (juce::KeyPress::returnKey));
    CHECK_EQ (l.closed, 1);
    CHECK_EQ (l.commands.joinIntoString (", "), juce::String ("exec wiring project"));
    REQUIRE (waitUntil ([&] { return bass.self().getNumPlugins() == 1; }));
    CHECK_EQ (bass.self().nodes[2].name, juce::String ("Pro-C 3"));
    CHECK_EQ (drums.self().getNumPlugins(), 0);

    // floating and "new workspace" don't exist over there: they load too
    LauncherRig byId (*drums.session, "@" + link::toString (bass.id()) + " neutron");
    CHECK (byId.press (juce::KeyPress::returnKey, juce::ModifierKeys::ctrlModifier));
    REQUIRE (waitUntil ([&] { return bass.self().getNumPlugins() == 2; }));

    // the own rack: like without a target
    LauncherRig own (*drums.session, "@Drums pro-q");
    CHECK (own.press (juce::KeyPress::returnKey));
    REQUIRE (own.commands.size() == 1);
    CHECK (own.commands[0].startsWith ("load "));

    // commands always run here
    LauncherRig command (*drums.session, "@" + link::toString (bass.id()) + " > togglebar");
    CHECK (command.press (juce::KeyPress::returnKey));
    CHECK_EQ (command.commands.joinIntoString (", "), juce::String ("togglebar"));
}

TEST_CASE ("ui/launcher/without its target rack nothing is loaded")
{
    Project p (linkSpecs(), cfg::Config::defaultConfigText());
    auto& drums = p.add();
    auto& bass = p.add();
    REQUIRE (p.settle());

    const auto refuses = [&] (LauncherRig& l, const juce::String& reason)
    {
        drums.rec.clear();
        CHECK (l.press (juce::KeyPress::returnKey));
        CHECK_EQ (l.closed, 0);
        CHECK (l.commands.isEmpty());
        CHECK_MSG (drums.rec.countNotes (Notification::Kind::error, reason) == 1, drums.rec.lastNoteText());
    };

    LauncherRig unknown (*drums.session, "@Vocals pro-q");
    refuses (unknown, "there is no rack Vocals");

    LauncherRig gone (*drums.session, "@" + link::toString (bass.id()) + " pro-q");
    p.remove (bass);
    REQUIRE (waitUntil ([&] { return ! drums.session->isLinked(); }));
    refuses (gone, "no longer in the project");

    auto& a = p.add();
    auto& b = p.add();
    a.session->dispatch ("rackname", "Synth");
    b.session->dispatch ("rackname", "Synth");
    REQUIRE (p.settle());
    LauncherRig ambiguous (*drums.session, "@synth pro-q");
    refuses (ambiguous, "several racks");
    CHECK_EQ (drums.self().getNumPlugins(), 0);
}

//==============================================================================
TEST_CASE ("ui/overlays/rack arguments and the dispatchers for linked racks")
{
    using ui::overlay::describeDispatcher;
    using ui::overlay::splitRackArgument;

    CHECK_EQ (splitRackArgument ("@Drums pro-q 4").rack, juce::String ("Drums"));
    CHECK_EQ (splitRackArgument ("@Drums pro-q 4").rest, juce::String ("pro-q 4"));
    CHECK_EQ (splitRackArgument ("@\"Drum Bus\" x").rack, juce::String ("Drum Bus"));
    CHECK_EQ (splitRackArgument ("\"@Drum Bus\"").rack, juce::String());
    CHECK_EQ (splitRackArgument ("@\"Drum").rack, juce::String ("Drum"));
    CHECK_EQ (splitRackArgument ("@").rack, juce::String());
    CHECK_EQ (splitRackArgument ("> on @Drums x").rest, juce::String ("> on @Drums x"));

    juce::StringArray names;

    for (auto& d : ui::overlay::getKnownDispatchers())
        names.add (d.name);

    for (auto* name : { "on", "rackname", "showplugin" })
        CHECK_MSG (names.contains (name), name);

    CHECK_EQ (describeDispatcher ("exec", "wiring project"), juce::String ("wire the racks of all tracks"));
    CHECK_EQ (describeDispatcher ("exec", "wiring"), juce::String ("wire the plugins"));
    CHECK_EQ (describeDispatcher ("exec", "launcher"), juce::String ("open the launcher"));
    CHECK_EQ (describeDispatcher ("exec", "launcher @\"Drum Bus\""), juce::String ("load a plugin into Drum Bus"));
    CHECK_EQ (describeDispatcher ("on", "@Drums routing next"), juce::String ("Drums: next routing mode"));
    CHECK_EQ (describeDispatcher ("on", "Drums routing next"), juce::String ("Drums: next routing mode"));
    CHECK_EQ (describeDispatcher ("on", ""), juce::String ("run a dispatcher in another rack"));
    CHECK_EQ (describeDispatcher ("rackname", "Drums"), juce::String ("name the rack Drums"));
    CHECK_EQ (describeDispatcher ("showplugin", "id:3 1234"), juce::String ("show the editor of id:3"));
    CHECK_EQ (describeDispatcher ("wire", "@Drums/out id:2 sidechain"), juce::String ("wire @Drums/out to id:2 (sidechain)"));

    // the default bind is what the bar's tooltip and the help find
    const auto config = cfg::Config::defaults();
    CHECK (ui::overlay::findBind (config, "exec", "wiring project") != nullptr);
    CHECK (ui::overlay::findBind (config, "exec", "wiring") != ui::overlay::findBind (config, "exec", "wiring project"));
}

TEST_CASE ("ui/config/the lines for linked racks are highlighted")
{
    using Tokeniser = ui::HyprConfTokeniser;

    auto typeOf = [] (const juce::String& line, const juce::String& word)
    {
        const auto start = line.indexOf (word);

        for (auto& r : Tokeniser::tokeniseLine (line))
            if (r.start == start && r.length == word.length())
                return r.type;

        return -1;
    };

    CHECK_EQ (typeOf ("bind = $mainMod SHIFT, N, exec, wiring project", "exec"), (int) Tokeniser::tokenDispatcher);
    CHECK_EQ (typeOf ("bind = $mainMod, X, on, @Drums bypass id:2", "on"), (int) Tokeniser::tokenDispatcher);
    CHECK_EQ (typeOf ("exec-once = rackname Drums", "rackname"), (int) Tokeniser::tokenDispatcher);
    CHECK_EQ (typeOf ("    link = false", "link"), (int) Tokeniser::tokenKey);
    CHECK_EQ (typeOf ("    link = false", "false"), (int) Tokeniser::tokenBoolean);
    CHECK_EQ (typeOf ("    link_latency = 1024", "link_latency"), (int) Tokeniser::tokenKey);
    CHECK_EQ (typeOf ("    link_latency = 1024", "1024"), (int) Tokeniser::tokenNumber);
}

//==============================================================================
// Visual check without the plugin: the bar and the launcher in a project with several racks, as PNGs (2x).
TEST_COMMAND ("--chrome-link", "<dir>  render the bar, launcher and help with linked racks")
{
    const auto dir = args.isEmpty() ? outputDirectory() : juce::File::getCurrentWorkingDirectory().getChildFile (args[0]);
    dir.createDirectory();

    Project p (linkSpecs(), cfg::Config::defaultConfigText());
    auto& drums = p.add();
    auto& bass = p.add();
    auto& bus = p.add();
    p.prepare();
    drums.session->setTrackProperties (juce::String ("Drums"), juce::Colour (0xffe06c75));
    bass.session->setTrackProperties (juce::String ("Bass"), juce::Colour (0xff61afef));
    bus.session->dispatch ("rackname", "Everything that goes through the big parallel compressor bus");

    for (auto* name : { "Pro-Q 4", "Pro-C 3", "Neutron 5 Compressor" })
        p.load (drums, name);

    p.load (bass, "Pro-Q 4");
    p.settle();

    const auto theme = ui::Theme::fromConfig (drums.session->getConfig());
    auto ok = true;

    for (auto* mode : { "serial", "wired" })
    {
        drums.session->dispatch ("routing", mode);

        for (auto width : { 1600, 900, 720, 560 })
        {
            ui::Bar bar (*drums.session);
            bar.setSize (width, 32);
            ok = writePng (bar, dir.getChildFile (juce::String ("link-bar-") + mode + "-" + juce::String (width) + ".png")) && ok;
        }
    }

    const std::vector<std::pair<juce::String, juce::String>> targets { { "bass", "@Bass" }, { "long", "@" + link::toString (bus.id()) },
                                                                      { "own", "@Drums" }, { "missing", "@Vocals" } };

    for (auto& [name, argument] : targets)
        for (auto width : { 1600, 420 })
        {
            auto panel = ui::createLauncherPanel (*drums.session, theme, argument);
            panel->setBounds (panel->getPreferredBounds ({ 0, 32, width, 868 }).withZeroOrigin());
            ok = writePng (*panel, dir.getChildFile ("link-launcher-" + name + "-" + juce::String (width) + ".png")) && ok;
        }

    auto help = ui::createHelpPanel (*drums.session, theme);
    help->setBounds (help->getPreferredBounds ({ 0, 32, 1600, 868 }).withZeroOrigin());
    ok = writePng (*help, dir.getChildFile ("link-help.png")) && ok;

    auto commands = ui::createLauncherPanel (*drums.session, theme, ">on");
    commands->setBounds (commands->getPreferredBounds ({ 0, 32, 1600, 868 }).withZeroOrigin());
    ok = writePng (*commands, dir.getChildFile ("link-commands.png")) && ok;

    std::printf ("wrote %s\n", dir.getFullPathName().toRawUTF8());
    return ok ? 0 : 1;
}
