// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionTestUtils.h"

using namespace tr::test;
using namespace tr::test::sessiontest;

//==============================================================================
TEST_CASE ("session/load opens a window, adds the plugin and notifies")
{
    Rig rig;
    const auto id = rig.load ("Alpha");

    REQUIRE (id != tr::wm::kNoWindow);
    REQUIRE (rig.session->getPlugin (id) != nullptr);
    CHECK_EQ (rig.session->getPlugin (id)->getName(), juce::String ("Alpha"));

    auto* w = rig.wm().getWindow (id);
    REQUIRE (w != nullptr);
    CHECK_EQ (w->title, juce::String ("Alpha"));
    CHECK_EQ (w->klass, juce::String ("Acme"));
    CHECK_EQ (rig.wm().getFocusedWindow(), id);
    CHECK_EQ (rig.session->getWindowTitle (id), juce::String ("Alpha"));
    CHECK (! rig.session->isMissing (id));
    CHECK_EQ ((int) rig.engine().getChainOrder().size(), 1);
    CHECK_EQ (rig.factory.getNumCreated(), 1);

    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success, "Loaded Alpha"), 1);

    const auto recent = rig.session->getCatalog().getRecent();
    REQUIRE (! recent.isEmpty());
    CHECK_EQ (recent.getFirst().name, juce::String ("Alpha"));
}

TEST_CASE ("session/listener order on load: windowAdded before layoutChanged, then chainChanged")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");

    const auto addedA = rig.rec.indexOf ("added:" + juce::String ((juce::int64) a));
    const auto addedB = rig.rec.indexOf ("added:" + juce::String ((juce::int64) b));

    REQUIRE (addedA >= 0);
    REQUIRE (addedB > addedA);
    CHECK_EQ (rig.rec.layoutBeforeAdded, 0);

    // Exactly one layoutChanged and one chainChanged per load, after windowAdded.
    CHECK_EQ (rig.rec.count ("layout"), 2);
    CHECK_EQ (rig.rec.count ("chain"), 2);
    CHECK_EQ (rig.rec.events[addedA + 1], juce::String ("layout"));
    CHECK_EQ (rig.rec.events[addedA + 2], juce::String ("chain"));
    CHECK_EQ (rig.rec.events[addedB + 1], juce::String ("layout"));
    CHECK_EQ (rig.rec.events[addedB + 2], juce::String ("chain"));
}

TEST_CASE ("session/load failure posts an error and changes nothing")
{
    Rig rig;
    auto desc = rig.desc ("Alpha");
    desc.name = "Not Installed";
    desc.fileOrIdentifier = "fake:Not Installed";

    tr::wm::WindowId id = 99;
    const auto result = rig.session->loadPlugin (desc, {}, &id);

    CHECK (result.failed());
    CHECK (result.getErrorMessage().contains ("Not Installed"));
    CHECK_EQ (id, tr::wm::kNoWindow);
    CHECK_EQ (rig.wm().getNumWindows(), 0);
    CHECK (rig.engine().getChainOrder().empty());
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "Not Installed"), 1);
    CHECK_EQ (rig.rec.count ("layout"), 0);
}

TEST_CASE ("session/close: windowAboutToClose while the plugin is alive, then layout + chain")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    rig.rec.clear();

    rig.session->closeWindow (a);

    CHECK_EQ (rig.rec.closedAfterPluginDied, 0);
    CHECK_EQ (rig.rec.lastClosingName, juce::String ("Alpha"));
    REQUIRE (rig.rec.events.size() == 3);
    CHECK_EQ (rig.rec.events[0], "close:" + juce::String ((juce::int64) a));
    CHECK_EQ (rig.rec.events[1], juce::String ("layout"));
    CHECK_EQ (rig.rec.events[2], juce::String ("chain"));

    CHECK (rig.session->getPlugin (a) == nullptr);
    CHECK (rig.wm().getWindow (a) == nullptr);
    CHECK (rig.session->getPlugin (b) != nullptr);
    CHECK_EQ ((int) rig.engine().getChainOrder().size(), 1);

    // Unknown ids are ignored.
    rig.rec.clear();
    rig.session->closeWindow (12345);
    rig.session->closeWindow (tr::wm::kNoWindow);
    CHECK (rig.rec.events.isEmpty());
}

TEST_CASE ("session/closeAllWindows: one close per window, a single layout + chain")
{
    Rig rig;
    rig.load ("Alpha");
    rig.load ("Beta");
    rig.load ("Gamma");
    rig.rec.clear();

    rig.session->closeAllWindows();

    CHECK_EQ (rig.rec.closedAfterPluginDied, 0);
    CHECK_EQ (rig.rec.count ("close:1") + rig.rec.count ("close:2") + rig.rec.count ("close:3"), 3);
    CHECK_EQ (rig.rec.count ("layout"), 1);
    CHECK_EQ (rig.rec.count ("chain"), 1);
    CHECK_EQ (rig.rec.events.indexOf ("layout"), 3);
    CHECK_EQ (rig.wm().getNumWindows(), 0);
    CHECK (rig.engine().getChainOrder().empty());

    rig.rec.clear();
    rig.session->closeAllWindows();
    CHECK (rig.rec.events.isEmpty());
}

TEST_CASE ("session/chain index: after the focused plugin, explicit index, or append")
{
    {
        Rig rig;   // default config: insert_after_focused = true
        const auto a = rig.load ("Alpha");
        const auto b = rig.load ("Beta");
        const auto c = rig.load ("Gamma");

        rig.wm().focusWindow (a);
        const auto d = rig.load ("Delta");

        CHECK (rig.engine().getChainOrder() == std::vector<WindowId> ({ a, d, b, c }));

        RackSession::LoadOptions lo;
        lo.chainIndex = 0;
        const auto e = rig.load ("Alpha", lo);
        CHECK (rig.engine().getChainOrder() == std::vector<WindowId> ({ e, a, d, b, c }));
    }

    {
        Rig rig ({ .configText = "rack:insert_after_focused = false\n" });
        CHECK (! rig.session->getConfig().insertAfterFocused);

        const auto a = rig.load ("Alpha");
        const auto b = rig.load ("Beta");
        rig.wm().focusWindow (a);
        const auto c = rig.load ("Gamma");

        CHECK (rig.engine().getChainOrder() == std::vector<WindowId> ({ a, b, c }));
    }
}

TEST_CASE ("session/load options: floating, workspace, no focus, auto-pseudo")
{
    Rig rig;
    const auto a = rig.load ("Alpha");

    RackSession::LoadOptions floating;
    floating.floating = true;
    const auto b = rig.load ("Beta", floating);
    REQUIRE (rig.wm().getWindow (b) != nullptr);
    CHECK (rig.wm().getWindow (b)->floating);
    CHECK_EQ (rig.wm().getFocusedWindow(), b);

    RackSession::LoadOptions elsewhere;
    elsewhere.workspace = 3;
    elsewhere.focus = false;
    const auto c = rig.load ("Gamma", elsewhere);
    REQUIRE (rig.wm().getWindow (c) != nullptr);
    CHECK_EQ (rig.wm().getWindow (c)->workspace, 3);
    CHECK_EQ (rig.wm().getActiveWorkspace(), 1);
    CHECK_EQ (rig.wm().getFocusedWindow(), b);

    RackSession::LoadOptions fixedSize;
    fixedSize.resizable = false;
    fixedSize.preferredSize = { 500, 400 };
    const auto d = rig.load ("Delta", fixedSize);
    REQUIRE (rig.wm().getWindow (d) != nullptr);
    CHECK (rig.wm().getWindow (d)->pseudo);
    CHECK (! rig.wm().getWindow (d)->resizable);
    CHECK_EQ (rig.wm().getWindow (d)->preferredSize, tr::wm::Point (500, 400));
    CHECK (! rig.wm().getWindow (a)->pseudo);
}

TEST_CASE ("session/auto_pseudo = false keeps fixed-size editors tiled")
{
    Rig rig ({ .configText = "rack {\n    auto_pseudo = false\n}\n" });

    RackSession::LoadOptions fixedSize;
    fixedSize.resizable = false;
    const auto id = rig.load ("Alpha", fixedSize);

    REQUIRE (rig.wm().getWindow (id) != nullptr);
    CHECK (! rig.wm().getWindow (id)->pseudo);
}

TEST_CASE ("session/window rules from the config apply to loaded plugins")
{
    Rig rig ({ .configText = "windowrule = float, title:^(Beta)$\nwindowrule = workspace 4 silent, class:^(Other Audio)$\n" });

    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    const auto g = rig.load ("Gamma");

    CHECK (! rig.wm().getWindow (a)->floating);
    CHECK (rig.wm().getWindow (b)->floating);
    CHECK_EQ (rig.wm().getWindow (g)->workspace, 4);
    CHECK_EQ (rig.wm().getActiveWorkspace(), 1);
}

TEST_CASE ("session/plugins get the engine's sample rate, or 48 kHz when unprepared")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    REQUIRE (rig.fake (a) != nullptr);
    CHECK_NEAR (rig.fake (a)->getSampleRate(), 48000.0, 1.0e-9);

    rig.session->prepare (96000.0, 128, 2, 0);
    const auto b = rig.load ("Beta");
    REQUIRE (rig.fake (b) != nullptr);
    CHECK_NEAR (rig.fake (b)->getPreparedSampleRate(), 96000.0, 1.0e-9);
    CHECK_NEAR (rig.fake (a)->getPreparedSampleRate(), 96000.0, 1.0e-9);
    rig.session->release();
}

TEST_CASE ("session/notifications from other threads arrive on the message thread")
{
    Rig rig;
    std::thread t ([&rig]
    {
        rig.session->postNotification ({ Notification::Kind::warning, "from a worker", 1000 });
    });
    t.join();

    CHECK_EQ (rig.rec.countNotes (Notification::Kind::warning, "from a worker"), 0);
    pumpMessages (100);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::warning, "from a worker"), 1);

    rig.session->postNotification ({ Notification::Kind::info, "direct", 1000 });
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "direct"), 1);
}

TEST_CASE ("session/removed listeners get nothing; destroying a busy session is safe")
{
    Rig rig;
    Recorder other;
    rig.session->addListener (&other);
    rig.session->addListener (&other);   // duplicates ignored
    rig.load ("Alpha");
    CHECK_EQ (other.count ("added:1"), 1);

    rig.session->removeListener (&other);
    rig.load ("Beta");
    CHECK_EQ (other.count ("added:2"), 0);

    rig.load ("Gamma");
    rig.session->prepare (kRate, kBlock, 2, 0);
    runDc (*rig.session, 0.5f, 4);
    rig.session.reset();   // with plugins loaded and prepared
    CHECK (true);
}

TEST_CASE ("session/editor size is stored and clamped")
{
    Rig rig;
    CHECK_EQ (rig.session->getEditorSize(), tr::wm::Point());
    rig.session->setEditorSize ({ 1280, 720 });
    CHECK_EQ (rig.session->getEditorSize(), tr::wm::Point (1280, 720));
    rig.session->setEditorSize ({ -5, 300 });
    CHECK_EQ (rig.session->getEditorSize(), tr::wm::Point (0, 300));
}
