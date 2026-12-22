// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// The wired routing mode in the UI around the wiring editor: bar, rack panel, dispatcher list and descriptions,
// config highlighting. The components are never put on the desktop.

#include "unit/session/SessionTestUtils.h"
#include "ui/Bar.h"
#include "ui/ConfigTokeniser.h"
#include "ui/OverlayCommon.h"

using namespace tr;
using namespace tr::test;
using sessiontest::Rig;
using sessiontest::RigOptions;

namespace
{
    RigOptions chromeOptions()
    {
        return { .specs = { { .name = "Pro-Q 4", .manufacturer = "FabFilter", .latency = 64 },
                            { .name = "Pro-C 3", .manufacturer = "FabFilter", .sidechain = true },
                            { .name = "Neutron 5 Compressor", .manufacturer = "iZotope" } },
                 .configText = cfg::Config::defaultConfigText() };
    }

    void loadAll (Rig& rig)
    {
        rig.session->prepare (sessiontest::kRate, sessiontest::kBlock, 2, 0);

        for (auto* name : { "Pro-Q 4", "Pro-C 3", "Neutron 5 Compressor" })
            rig.load (name);
    }

    juce::String idArg (wm::WindowId id)   { return "id:" + juce::String ((juce::int64) id); }

    /** Clicks a component at p (its own coordinates), like a real press and release. */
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

    /** What clicking everywhere along the bar dispatches ("exec wiring", ...). */
    juce::StringArray clickAlongBar (ui::Bar& bar)
    {
        juce::StringArray commands;
        bar.onDispatch = [&] (const juce::String& d, const juce::String& a) { commands.addIfNotAlreadyThere ((d + " " + a).trim()); };

        for (int x = 0; x < bar.getWidth(); x += 4)
            click (bar, { (float) x, (float) bar.getHeight() * 0.5f });

        return commands;
    }

    juce::Button* findButton (juce::Component& parent, const juce::String& textStart)
    {
        for (auto* c : parent.getChildren())
            if (auto* b = dynamic_cast<juce::Button*> (c); b != nullptr && b->getButtonText().startsWith (textStart))
                return b;

        return nullptr;
    }

    bool writePng (juce::Component& c, const juce::File& file)
    {
        const auto image = c.createComponentSnapshot (c.getLocalBounds(), true, 2.0f, juce::SoftwareImageType());
        file.deleteFile();
        juce::FileOutputStream out (file);
        return out.openedOk() && juce::PNGImageFormat().writeImageToStream (image, out);
    }
}

//==============================================================================
TEST_CASE ("ui/bar/wired mode: the chain module opens the wiring editor, the routing module still cycles")
{
    Rig rig (chromeOptions());
    loadAll (rig);

    ui::Bar bar (*rig.session);
    bar.setSize (1600, 32);

    auto commands = clickAlongBar (bar);
    CHECK (! commands.contains ("exec wiring"));
    CHECK (commands.contains ("routing next"));
    CHECK (commands.contains ("focuswindow id:1"));

    REQUIRE (rig.session->dispatch ("routing", "wired"));
    bar.refresh();

    for (auto width : { 1600, 900, 720 })
    {
        bar.setSize (width, 32);
        commands = clickAlongBar (bar);
        CHECK_MSG (commands.contains ("exec wiring"), "width " + juce::String (width) + ": " + commands.joinIntoString (", "));
        CHECK (! commands.contains ("focuswindow id:1"));
    }

    bar.setSize (1600, 32);
    CHECK (clickAlongBar (bar).contains ("routing next"));

    // also without plugins, and without a custom wiring
    rig.session->closeAllWindows();
    bar.refresh();
    CHECK (clickAlongBar (bar).contains ("exec wiring"));
}

TEST_CASE ("ui/rack/four routing modes and the wiring button, at every width")
{
    Rig rig (chromeOptions());
    loadAll (rig);

    const ui::Theme theme = ui::Theme::fromConfig (rig.session->getConfig());
    auto panel = ui::createRackPanel (*rig.session, theme);
    juce::StringArray commands;
    auto closed = 0;
    panel->dispatch = [&] (const juce::String& d, const juce::String& a)
    {
        commands.add (d + " " + a);

        if (d == "routing")
            rig.session->dispatch (d, a);
    };
    panel->requestClose = [&] { ++closed; };

    auto* wiring = findButton (*panel, "Wiring");
    REQUIRE (wiring != nullptr);

    for (auto editorWidth : { 1600, 720, 560 })
    {
        panel->setSize (panel->getPreferredBounds ({ 0, 32, editorWidth, 500 }).getWidth(), 420);
        auto* selector = panel->getChildComponent (0);
        const auto what = "editor width " + juce::String (editorWidth);

        CHECK_MSG (panel->getLocalBounds().contains (wiring->getBounds()), what);
        CHECK_MSG (! selector->getBounds().intersects (wiring->getBounds()), what);
        CHECK_MSG (selector->getWidth() > 300, what);

        // the last segment is Wired, the first one Serial
        const auto y = (float) selector->getHeight() * 0.5f;
        commands.clear();
        click (*selector, { (float) selector->getWidth() - 20.0f, y });
        click (*selector, { 20.0f, y });
        CHECK_EQ (commands.joinIntoString (", "), juce::String ("routing wired, routing serial"));
    }

    commands.clear();
    wiring->onClick();
    CHECK_EQ (commands.joinIntoString (", "), juce::String ("exec wiring"));
    CHECK_EQ (closed, 1);

    CHECK (panel->keyPressed (juce::KeyPress ('w', juce::ModifierKeys(), 'w')));
    CHECK_EQ (commands.size(), 2);
    CHECK_EQ (closed, 2);
}

TEST_CASE ("ui/overlays/the wiring dispatchers are listed and described")
{
    using ui::overlay::describeDispatcher;

    juce::StringArray names;

    for (auto& d : ui::overlay::getKnownDispatchers())
    {
        names.add (d.name);

        if (juce::String (d.name) == "routing")
            CHECK (juce::String (d.argsHint).contains ("wired"));

        if (juce::String (d.name) == "exec")
            CHECK (juce::String (d.argsHint).contains ("wiring"));
    }

    for (auto* name : { "wire", "unwire", "wiring" })
        CHECK_MSG (names.contains (name), name);

    CHECK_EQ (describeDispatcher ("exec", "wiring"), juce::String ("wire the plugins"));
    CHECK_EQ (describeDispatcher ("wire", "in, id:2"), juce::String ("wire in to id:2"));
    CHECK_EQ (describeDispatcher ("wire", "sc id:2 Sidechain"), juce::String ("wire sc to id:2 (sidechain)"));
    CHECK_EQ (describeDispatcher ("unwire", "id:1 out"), juce::String ("unwire id:1 to out"));
    CHECK_EQ (describeDispatcher ("wiring", "reset"), juce::String ("rewire as a serial chain"));
    CHECK_EQ (describeDispatcher ("wiring", "clear"), juce::String ("remove all wires"));
    CHECK_EQ (describeDispatcher ("routing", "prev"), juce::String ("previous routing mode"));
}

TEST_CASE ("ui/config/the wiring lines of the config are highlighted")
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

    CHECK_EQ (typeOf ("bind = $mainMod, N, exec, wiring", "exec"), (int) Tokeniser::tokenDispatcher);
    CHECK_EQ (typeOf ("bind = $mainMod, X, wire, in id:2", "wire"), (int) Tokeniser::tokenDispatcher);
    CHECK_EQ (typeOf ("exec-once = wiring reset", "wiring"), (int) Tokeniser::tokenDispatcher);
    CHECK_EQ (typeOf ("    auto_wire = true", "auto_wire"), (int) Tokeniser::tokenKey);
    CHECK_EQ (typeOf ("    auto_wire = true", "true"), (int) Tokeniser::tokenBoolean);
}

//==============================================================================
// Visual check without the plugin: the bar and the rack panel in the classic and the wired mode at several widths, and
// the help panel and the launcher's command mode, as PNGs (2x).
TEST_COMMAND ("--chrome", "<dir>  render the bar, rack panel, help and launcher with wiring")
{
    const auto dir = args.isEmpty() ? outputDirectory() : juce::File::getCurrentWorkingDirectory().getChildFile (args[0]);
    dir.createDirectory();

    Rig rig (chromeOptions());
    loadAll (rig);
    const ui::Theme theme = ui::Theme::fromConfig (rig.session->getConfig());
    auto ok = true;

    auto shoot = [&] (const juce::String& mode)
    {
        for (auto width : { 1600, 900, 720, 560 })
        {
            ui::Bar bar (*rig.session);
            bar.setSize (width, 32);
            ok = writePng (bar, dir.getChildFile ("bar-" + mode + "-" + juce::String (width) + ".png")) && ok;

            auto panel = ui::createRackPanel (*rig.session, theme);
            panel->setBounds (panel->getPreferredBounds ({ 0, 32, width, width * 9 / 16 }).withZeroOrigin());
            ok = writePng (*panel, dir.getChildFile ("rack-" + mode + "-" + juce::String (width) + ".png")) && ok;
        }
    };

    shoot ("serial");
    rig.session->dispatch ("routing", "wired");
    shoot ("wired");
    rig.session->dispatch ("unwire", "in " + idArg (1));
    rig.session->dispatch ("unwire", idArg (1) + " " + idArg (2));
    shoot ("unwired");

    auto help = ui::createHelpPanel (*rig.session, theme);
    help->setBounds (help->getPreferredBounds ({ 0, 32, 1600, 868 }).withZeroOrigin());
    ok = writePng (*help, dir.getChildFile ("help.png")) && ok;

    auto launcher = ui::createLauncherPanel (*rig.session, theme, ">wir");
    launcher->setBounds (launcher->getPreferredBounds ({ 0, 32, 1600, 868 }).withZeroOrigin());
    ok = writePng (*launcher, dir.getChildFile ("launcher.png")) && ok;

    std::printf ("wrote %s\n", dir.getFullPathName().toRawUTF8());
    return ok ? 0 : 1;
}
