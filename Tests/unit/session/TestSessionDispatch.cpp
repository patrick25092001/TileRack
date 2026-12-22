// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionTestUtils.h"

using namespace tr::test;
using namespace tr::test::sessiontest;

namespace
{
    juce::String idArg (WindowId id)   { return "id:" + juce::String ((juce::int64) id); }
}

//==============================================================================
TEST_CASE ("session/dispatch killactive and closewindow id:N")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    const auto c = rig.load ("Gamma");

    CHECK (rig.session->dispatch ("killactive", ""));
    CHECK (rig.wm().getWindow (c) == nullptr);
    CHECK (rig.session->getPlugin (c) == nullptr);

    CHECK (rig.session->dispatch ("closewindow", idArg (a)));
    CHECK (rig.wm().getWindow (a) == nullptr);
    CHECK (rig.wm().getWindow (b) != nullptr);

    CHECK (rig.session->dispatch ("KillActive", idArg (b)));   // names are case-insensitive
    CHECK_EQ (rig.wm().getNumWindows(), 0);

    // Nothing focused: handled, nothing happens. Unknown id: error.
    rig.rec.clear();
    CHECK (rig.session->dispatch ("killactive", ""));
    CHECK (rig.rec.notes.empty());
    CHECK (rig.session->dispatch ("closewindow", "id:77"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "id:77"), 1);
}

TEST_CASE ("session/dispatch reopenclosed brings the last closed plugin back with its state and chain position")
{
    Rig rig ({ .configText = "bind = ALT SHIFT, T, reopenclosed\n" });
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    const auto c = rig.load ("Gamma");

    rig.fake (b)->customState = "beta tuned";
    rig.session->getPlugin (b)->setBypassed (true);
    rig.session->getPlugin (b)->setMix (0.25f);
    rig.session->getPlugin (b)->setGainDb (-6.0f);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("killactive", idArg (b)));
    CHECK (rig.session->getPlugin (b) == nullptr);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "Closed Beta"), 1);
    CHECK (rig.rec.lastNoteText().contains ("T to reopen"));       // the hint names the user's bind

    rig.wm().focusWindow (a);
    rig.rec.clear();
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (rig.wm().getNumWindows(), 3);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success, "Reopened Beta"), 1);

    const auto n = rig.wm().getWindowIds().back();
    auto* p = rig.session->getPlugin (n);
    REQUIRE (p != nullptr);
    REQUIRE (rig.fake (n) != nullptr);
    CHECK_EQ (rig.fake (n)->customState, juce::String ("beta tuned"));
    CHECK (p->isBypassed());
    CHECK_NEAR (p->getMix(), 0.25, 1.0e-6);
    CHECK_NEAR (p->getGainDb(), -6.0, 1.0e-6);
    CHECK (rig.engine().getChainOrder() == (std::vector<WindowId> { a, n, c }));
    CHECK_EQ (rig.wm().getFocusedWindow(), n);
    CHECK_EQ (rig.rec.layoutBeforeAdded, 0);

    // Nothing left to reopen: a hint, nothing else.
    rig.rec.clear();
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (rig.wm().getNumWindows(), 3);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "no closed plugin"), 1);
}

TEST_CASE ("session/dispatch reopenclosed restores workspace and floating bounds, and keeps the last 10")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    rig.session->dispatch ("togglefloating", "");
    rig.wm().setFloatingBounds (a, { 100, 120, 500, 400 });
    rig.session->dispatch ("movetoworkspacesilent", "3");
    CHECK_EQ (rig.wm().getActiveWorkspace(), 1);

    rig.session->closeWindow (a);
    CHECK (rig.rec.lastNoteText().contains ("reopenclosed"));      // no bind: the hint names the dispatcher
    CHECK (rig.session->dispatch ("reopenclosed", ""));

    const auto n = rig.wm().getWindowIds().back();
    auto* w = rig.wm().getWindow (n);
    REQUIRE (w != nullptr);
    CHECK (w->floating);
    CHECK_EQ (w->workspace, 3);
    CHECK (w->floatingBounds == tr::wm::Rect (100, 120, 500, 400));
    CHECK_EQ (rig.wm().getActiveWorkspace(), 3);                   // reopening shows the window
    CHECK_EQ (rig.wm().getFocusedWindow(), n);

    // closeAllWindows is remembered too; only the 10 most recent plugins are kept, newest first.
    rig.session->closeAllWindows();

    for (int i = 0; i < 12; ++i)
    {
        const auto id = rig.load ("Delta");
        rig.fake (id)->customState = "delta " + juce::String (i);
        rig.session->closeWindow (id);
    }

    for (int i = 11; i >= 2; --i)
    {
        CHECK (rig.session->dispatch ("reopenclosed", ""));
        const auto id = rig.wm().getWindowIds().back();
        REQUIRE (rig.fake (id) != nullptr);
        CHECK_EQ (rig.fake (id)->customState, "delta " + juce::String (i));
    }

    CHECK_EQ (rig.wm().getNumWindows(), 10);
    rig.session->dispatch ("reopenclosed", "");
    CHECK_EQ (rig.wm().getNumWindows(), 10);

    // A plugin that can't be created any more is reported, not reopened.
    const auto last = rig.wm().getWindowIds().back();
    rig.session->closeWindow (last);
    rig.factory.remove ("Delta");
    rig.rec.clear();
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (rig.wm().getNumWindows(), 9);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 1);
}

TEST_CASE ("session/dispatch reopenclosed rejoins a group only if the plugin was a tab")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");                              // its own tile
    rig.session->closeWindow (b);

    rig.wm().focusWindow (a);
    rig.session->dispatch ("togglegroup", "");                    // the focused window is a group now
    REQUIRE (rig.wm().getWindow (a)->group != tr::wm::kNoGroup);

    CHECK (rig.session->dispatch ("reopenclosed", ""));
    const auto n = rig.wm().getWindowIds().back();
    REQUIRE (rig.wm().getWindow (n) != nullptr);
    CHECK (rig.wm().getWindow (n)->group == tr::wm::kNoGroup);     // back as its own tile, not as a tab of a

    // A closed tab (its group keeps the focus) comes back as a tab of that group.
    rig.wm().focusWindow (a);
    const auto c = rig.load ("Gamma");                             // auto_group: joins a's group
    REQUIRE (rig.wm().getWindow (c)->group == rig.wm().getWindow (a)->group);
    rig.session->closeWindow (c);

    CHECK (rig.session->dispatch ("reopenclosed", ""));
    const auto m = rig.wm().getWindowIds().back();
    REQUIRE (rig.wm().getWindow (m) != nullptr);
    CHECK_EQ (rig.wm().getWindow (m)->group, rig.wm().getWindow (a)->group);
}

TEST_CASE ("session/dispatch load and loadfloat resolve names through the catalog")
{
    Rig rig;

    CHECK (rig.session->dispatch ("load", "Alpha"));
    REQUIRE (rig.wm().getNumWindows() == 1);
    const auto a = rig.wm().getWindowIds().front();
    CHECK (! rig.wm().getWindow (a)->floating);
    CHECK_EQ (rig.session->getWindowTitle (a), juce::String ("Alpha"));

    CHECK (rig.session->dispatch ("loadfloat", "other audio gamma"));   // "Manufacturer Name", any case
    REQUIRE (rig.wm().getNumWindows() == 2);
    const auto g = rig.wm().getWindowIds().back();
    CHECK_EQ (rig.session->getWindowTitle (g), juce::String ("Gamma"));
    CHECK (rig.wm().getWindow (g)->floating);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("load", "Zzzzqqq Nothing"));
    CHECK_EQ (rig.wm().getNumWindows(), 2);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "Zzzzqqq Nothing"), 1);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("load", ""));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 1);
}

TEST_CASE ("session/dispatch bypass: focused toggle, id:N, all, none")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    rig.rec.clear();

    CHECK (rig.session->dispatch ("bypass", ""));
    CHECK (rig.session->getPlugin (b)->isBypassed());
    CHECK (! rig.session->getPlugin (a)->isBypassed());
    CHECK_EQ (rig.rec.count ("chain"), 1);

    CHECK (rig.session->dispatch ("bypass", ""));
    CHECK (! rig.session->getPlugin (b)->isBypassed());

    CHECK (rig.session->dispatch ("bypass", idArg (a)));
    CHECK (rig.session->getPlugin (a)->isBypassed());
    CHECK (! rig.session->getPlugin (b)->isBypassed());

    CHECK (rig.session->dispatch ("bypass", "all"));
    CHECK (rig.session->getPlugin (a)->isBypassed());
    CHECK (rig.session->getPlugin (b)->isBypassed());

    CHECK (rig.session->dispatch ("bypass", "none"));
    CHECK (! rig.session->getPlugin (a)->isBypassed());
    CHECK (! rig.session->getPlugin (b)->isBypassed());

    rig.rec.clear();
    CHECK (rig.session->dispatch ("bypass", "sideways"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "bypass"), 1);
}

TEST_CASE ("session/dispatch mix and gain with optional id:N")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");

    CHECK (rig.session->dispatch ("mix", "50"));
    CHECK_NEAR (rig.session->getPlugin (b)->getMix(), 0.5, 1.0e-6);
    CHECK_NEAR (rig.session->getPlugin (a)->getMix(), 1.0, 1.0e-6);

    CHECK (rig.session->dispatch ("mix", "25% " + idArg (a)));
    CHECK_NEAR (rig.session->getPlugin (a)->getMix(), 0.25, 1.0e-6);

    CHECK (rig.session->dispatch ("mix", "150"));
    CHECK_NEAR (rig.session->getPlugin (b)->getMix(), 1.0, 1.0e-6);

    CHECK (rig.session->dispatch ("gain", "-6"));
    CHECK_NEAR (rig.session->getPlugin (b)->getGainDb(), -6.0, 1.0e-6);

    CHECK (rig.session->dispatch ("gain", "+3.5dB " + idArg (a)));
    CHECK_NEAR (rig.session->getPlugin (a)->getGainDb(), 3.5, 1.0e-6);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("mix", "loud"));
    CHECK (rig.session->dispatch ("gain", ""));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 2);
    CHECK_NEAR (rig.session->getPlugin (b)->getGainDb(), -6.0, 1.0e-6);
}

TEST_CASE ("session/dispatch routing: names, next/prev, errors")
{
    Rig rig;
    using tr::engine::Routing;
    CHECK (rig.engine().getRouting() == Routing::serial);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("routing", "parallel"));
    CHECK (rig.engine().getRouting() == Routing::parallel);
    CHECK_EQ (rig.rec.count ("chain"), 1);

    CHECK (rig.session->dispatch ("routing", "next"));
    CHECK (rig.engine().getRouting() == Routing::workspaces);
    CHECK (rig.session->dispatch ("routing", "next"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK (rig.session->dispatch ("routing", "next"));
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK (rig.session->dispatch ("routing", "prev"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK (rig.session->dispatch ("routing", "prev"));
    CHECK (rig.engine().getRouting() == Routing::workspaces);
    CHECK (rig.session->dispatch ("routing", "Serial"));
    CHECK (rig.engine().getRouting() == Routing::serial);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("routing", "diagonal"));
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "routing"), 1);
    CHECK (rig.rec.lastNoteText().contains ("wired"));
}

TEST_CASE ("session/new sessions start with the config's routing")
{
    Rig rig ({ .configText = "rack:routing = parallel\n" });
    CHECK (rig.engine().getRouting() == tr::engine::Routing::parallel);
}

TEST_CASE ("session/dispatch chainmove, chainorder, chainfocus")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    const auto c = rig.load ("Gamma");
    using Order = std::vector<WindowId>;

    REQUIRE (rig.engine().getChainOrder() == Order ({ a, b, c }));

    CHECK (rig.session->dispatch ("chainmove", "-1"));   // focused = c
    CHECK (rig.engine().getChainOrder() == Order ({ a, c, b }));

    CHECK (rig.session->dispatch ("chainmove", "+1 " + idArg (a)));
    CHECK (rig.engine().getChainOrder() == Order ({ c, a, b }));

    CHECK (rig.session->dispatch ("chainmove", "5 " + idArg (c)));   // clamped
    CHECK (rig.engine().getChainOrder() == Order ({ a, b, c }));

    CHECK (rig.session->dispatch ("chainorder", "3,1,2"));
    CHECK (rig.engine().getChainOrder() == Order ({ c, a, b }));

    CHECK (rig.session->dispatch ("chainorder", "id:2, id:3, id:1"));
    CHECK (rig.engine().getChainOrder() == Order ({ b, c, a }));

    rig.rec.clear();
    CHECK (rig.session->dispatch ("chainorder", "1,2"));          // incomplete
    CHECK (rig.session->dispatch ("chainorder", "1,banana,3"));   // not an id
    CHECK (rig.session->dispatch ("chainmove", "up"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 3);
    CHECK (rig.engine().getChainOrder() == Order ({ b, c, a }));

    // chainfocus walks the chain order (b, c, a) with wrap-around.
    rig.wm().focusWindow (b);
    CHECK (rig.session->dispatch ("chainfocus", "+1"));
    CHECK_EQ (rig.wm().getFocusedWindow(), c);
    CHECK (rig.session->dispatch ("chainfocus", "+1"));
    CHECK_EQ (rig.wm().getFocusedWindow(), a);
    CHECK (rig.session->dispatch ("chainfocus", "+1"));
    CHECK_EQ (rig.wm().getFocusedWindow(), b);
    CHECK (rig.session->dispatch ("chainfocus", "-1"));
    CHECK_EQ (rig.wm().getFocusedWindow(), a);
}

TEST_CASE ("session/dispatch learn, learn cancel, unmap")
{
    Rig rig ({ .withMacros = true });
    const auto a = rig.load ("Alpha");
    auto& bank = *rig.bank;

    CHECK (rig.session->dispatch ("learn", "3"));
    CHECK (bank.isLearning());
    CHECK_EQ (bank.getLearnTarget(), 2);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "Macro 3"), 1);

    // Touching a hosted parameter maps it and posts a confirmation.
    auto* param = rig.fake (a)->getParameters()[1];
    param->beginChangeGesture();
    param->setValueNotifyingHost (0.7f);
    param->endChangeGesture();

    CHECK (! bank.isLearning());
    CHECK_EQ (bank.getMapping (2).window, a);
    CHECK_EQ (bank.getMapping (2).parameterIndex, 1);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success, "Macro 3"), 1);

    CHECK (rig.session->dispatch ("learn", ""));
    CHECK (bank.isLearning());
    CHECK_EQ (bank.getLearnTarget(), -1);
    CHECK (rig.session->dispatch ("learn", "cancel"));
    CHECK (! bank.isLearning());

    CHECK (rig.session->dispatch ("learn", "macro 64"));
    CHECK_EQ (bank.getLearnTarget(), 63);
    CHECK (rig.session->dispatch ("learn", "cancel"));

    CHECK (rig.session->dispatch ("unmap", "3"));
    CHECK_EQ (bank.getMapping (2).window, tr::wm::kNoWindow);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("learn", "65"));
    CHECK (rig.session->dispatch ("unmap", "0"));
    CHECK (rig.session->dispatch ("unmap", ""));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 3);
    CHECK (! bank.isLearning());
}

TEST_CASE ("session/macros: closing a window unmaps its macros; no bank -> learn is an error")
{
    {
        Rig rig ({ .withMacros = true });
        const auto a = rig.load ("Alpha");
        const auto b = rig.load ("Beta");
        REQUIRE (rig.bank->map (0, a, 0));
        REQUIRE (rig.bank->map (1, b, 1));

        rig.session->closeWindow (a);
        CHECK_EQ (rig.bank->getMapping (0).window, tr::wm::kNoWindow);
        CHECK_EQ (rig.bank->getMapping (1).window, b);
        CHECK (rig.session->getMacroBank() == rig.bank.get());
    }

    {
        Rig rig;
        CHECK (rig.session->getMacroBank() == nullptr);
        CHECK (rig.session->dispatch ("learn", ""));
        CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "learn"), 1);
    }
}

TEST_CASE ("session/dispatch notify, reload, rescan, exec scan")
{
    Rig rig;
    auto& catalog = rig.session->getCatalog();
    const auto emptyFolder = rig.dir.dir.getChildFile ("no-plugins");
    emptyFolder.createDirectory();
    catalog.setSearchPathsForTesting ({ emptyFolder.getFullPathName() });
    catalog.setScannerExecutableForTesting (rig.dir.dir.getChildFile ("missing-scanner.exe"));

    CHECK (rig.session->dispatch ("notify", "hello there"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "hello there"), 1);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("reload", ""));
    CHECK_EQ (rig.rec.count ("config"), 1);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success, "Config reloaded"), 1);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("rescan", ""));
    CHECK (catalog.waitForScanToFinish (5000));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "scan"), 1);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("exec", "scan"));
    CHECK (catalog.waitForScanToFinish (5000));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "scan"), 1);
    CHECK (rig.rec.uiCalls.isEmpty());
    pumpMessages (50);
}

TEST_CASE ("session/dispatch exec routes UI commands to listeners")
{
    Rig rig;

    rig.rec.handleUi = true;
    CHECK (rig.session->dispatch ("exec", "launcher"));
    CHECK (rig.session->dispatch ("exec", "help"));
    CHECK (rig.session->dispatch ("exec", "rack"));
    CHECK (rig.session->dispatch ("exec", "config"));
    CHECK_EQ (rig.rec.uiCalls.joinIntoString (";"), juce::String ("exec|launcher;exec|help;exec|rack;exec|config"));
    CHECK (rig.rec.notes.empty());

    // Nobody handles it -> error, not a shell command.
    rig.rec.handleUi = false;
    rig.rec.clear();
    CHECK (! rig.session->dispatch ("exec", "notepad.exe"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "notepad.exe"), 1);
}

TEST_CASE ("session/dispatch passes window-manager dispatchers through")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    const auto b = rig.load ("Beta");
    rig.rec.clear();

    CHECK (rig.session->dispatch ("togglefloating", ""));
    CHECK (rig.wm().getWindow (b)->floating);
    CHECK_EQ (rig.rec.count ("layout"), 1);

    // A trailing id:N focuses that window first.
    CHECK (rig.session->dispatch ("togglefloating", idArg (a)));
    CHECK (rig.wm().getWindow (a)->floating);
    CHECK_EQ (rig.wm().getFocusedWindow(), a);

    CHECK (rig.session->dispatch ("movetoworkspacesilent", "2 " + idArg (b)));
    CHECK_EQ (rig.wm().getWindow (b)->workspace, 2);
    CHECK_EQ (rig.wm().getActiveWorkspace(), 1);

    CHECK (rig.session->dispatch ("workspace", "2"));
    CHECK_EQ (rig.wm().getActiveWorkspace(), 2);
    CHECK_EQ (rig.wm().getFocusedWindow(), b);

    CHECK (rig.session->dispatch ("focuswindow", idArg (a)));
    CHECK_EQ (rig.wm().getFocusedWindow(), a);
    CHECK_EQ (rig.wm().getActiveWorkspace(), 1);

    // Errors from the window manager become error notifications (still handled).
    rig.rec.clear();
    CHECK (rig.session->dispatch ("movefocus", "sideways"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 1);
    CHECK (rig.rec.uiCalls.isEmpty());
}

TEST_CASE ("session/dispatch: uiCommand fallback, then unknown dispatcher error")
{
    Rig rig;

    rig.rec.handleUi = true;
    CHECK (rig.session->dispatch ("togglebar", ""));
    CHECK_EQ (rig.rec.uiCalls.joinIntoString (";"), juce::String ("togglebar|"));
    CHECK (rig.rec.notes.empty());

    rig.rec.handleUi = false;
    rig.rec.clear();
    CHECK (! rig.session->dispatch ("frobnicate", "now"));
    CHECK_EQ (rig.rec.uiCalls.joinIntoString (";"), juce::String ("frobnicate|now"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "Unknown dispatcher 'frobnicate'"), 1);

    rig.rec.clear();
    CHECK (! rig.session->dispatch ("", "x"));
    CHECK (rig.rec.notes.empty());
}

TEST_CASE ("session/dispatchLine splits the dispatcher from its arguments")
{
    Rig rig;

    CHECK (rig.session->dispatchLine ("load Alpha"));
    CHECK (rig.session->dispatchLine ("  load,   Beta "));
    CHECK_EQ (rig.wm().getNumWindows(), 2);

    CHECK (rig.session->dispatchLine ("workspace, 3"));
    CHECK_EQ (rig.wm().getActiveWorkspace(), 3);

    CHECK (rig.session->dispatchLine ("dispatch workspace 1"));
    CHECK_EQ (rig.wm().getActiveWorkspace(), 1);

    CHECK (rig.session->dispatchLine ("notify a, b, c"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::info, "a, b, c"), 1);

    CHECK (! rig.session->dispatchLine ("   "));
}
