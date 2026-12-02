// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Hosted editors go back to their natural size before they are deleted (docs/SPEC.md 8.3): many
// resizable plugins (FabFilter) remember their last editor size globally, so a tile size must never be the last size
// they see. Fake plugins with a recording editor; hidden native windows only.

#include "unit/session/SessionTestUtils.h"
#include "ui/DesktopView.h"
#include "ui/FrameContent.h"
#include "ui/NativeWindowing.h"

using namespace tr::test;

namespace
{
    using sessiontest::pumpMessages;
    using EditorLog = FakePlugin::EditorLog;

    juce::String str (juce::Point<int> p)    { return juce::String (p.x) + "x" + juce::String (p.y); }

    /** Resizable, content-scalable, with a minimum: fitted into a small tile it is resized AND scaled down. */
    FakePlugin::Spec stretchy (const std::shared_ptr<EditorLog>& log, const juce::String& name = "Stretchy")
    {
        return { .name = name, .hasEditor = true, .editorWidth = 640, .editorHeight = 420, .editorResizable = true,
                 .editorMinWidth = 500, .editorMinHeight = 300, .editorScalable = true, .editorLog = log };
    }

    /** Forwards what TileRackEditor forwards for these tests: the hosted editor dies before the plugin. */
    struct Forwarder : public tr::RackSession::Listener
    {
        Forwarder (tr::RackSession& s, tr::ui::DesktopView& d) : session (s), desktop (d)   { session.addListener (this); }
        ~Forwarder() override                                                               { session.removeListener (this); }
        void windowAboutToClose (tr::wm::WindowId id) override { desktop.windowAboutToClose (id); }
        tr::RackSession& session;
        tr::ui::DesktopView& desktop;
    };

    /** Fits the frame's editor into a tile much smaller than its natural size (360 x 240 content area). */
    void fitIntoSmallTile (tr::ui::FrameContent& frame)
    {
        frame.setVirtualFrame ({});
        frame.setBounds (0, 0, 360, 240 + frame.getDecorationHeight());
        frame.fitEditor();
    }

    /** The fitted editor really differs from its natural 640 x 420 (resized and content-scaled). */
    void requireTiled (tr::ui::FrameContent& frame)
    {
        auto* editor = frame.getHostedEditor();
        REQUIRE (editor != nullptr);
        TEST_INFO (frame.describeFit());
        CHECK_NE (str ({ editor->getWidth(), editor->getHeight() }), juce::String ("640x420"));
        CHECK (! frame.describeFit().contains ("scale 1.00"));
    }
}

//==============================================================================
TEST_CASE ("ui/restore size/closing a frame leaves the editor at its natural size and scale 1")
{
    auto log = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { stretchy (log) } });

    tr::ui::DesktopView desktop (*rig.session);
    desktop.setBounds (0, 0, 1200, 800);
    Forwarder forwarder (*rig.session, desktop);

    const auto id = rig.load ("Stretchy");
    REQUIRE (id != tr::wm::kNoWindow);
    desktop.syncAllWindows();

    auto* frame = desktop.getFrame (id);
    REQUIRE (frame != nullptr);
    fitIntoSmallTile (*frame);
    requireTiled (*frame);

    REQUIRE (rig.session->dispatch ("killactive", {}));     // the focused (= only) window
    CHECK (desktop.getFrame (id) == nullptr);
    CHECK_EQ (log->destroyed, 1);
    CHECK_EQ (str (log->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (log->scaleAtDestruction, 1.0, 1.0e-6);
}

TEST_CASE ("ui/restore size/unloading plugins (close, close all) restores every resizable editor")
{
    auto logA = std::make_shared<EditorLog>(), logB = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { stretchy (logA, "Stretchy A"), stretchy (logB, "Stretchy B") } });

    tr::ui::DesktopView desktop (*rig.session);
    desktop.setBounds (0, 0, 1200, 800);
    Forwarder forwarder (*rig.session, desktop);

    const auto a = rig.load ("Stretchy A");
    const auto b = rig.load ("Stretchy B");
    REQUIRE (a != tr::wm::kNoWindow);
    REQUIRE (b != tr::wm::kNoWindow);
    desktop.syncAllWindows();

    for (auto id : { a, b })
    {
        auto* frame = desktop.getFrame (id);
        REQUIRE (frame != nullptr);
        fitIntoSmallTile (*frame);
        requireTiled (*frame);
    }

    rig.session->closeWindow (a);                       // unload one plugin
    CHECK_EQ (logA->destroyed, 1);
    CHECK_EQ (str (logA->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (logA->scaleAtDestruction, 1.0, 1.0e-6);
    CHECK_EQ (logB->destroyed, 0);

    rig.session->closeAllWindows();                     // session reset
    CHECK_EQ (logB->destroyed, 1);
    CHECK_EQ (str (logB->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (logB->scaleAtDestruction, 1.0, 1.0e-6);
}

TEST_CASE ("ui/restore size/destroying the whole editor after the host destroyed its window")
{
    // TileRack's own editor closed by the DAW: the desktop (and with it every frame) is deleted, possibly after the
    // host already destroyed the window (lifecycle-3: PeerDestroyGuard keeps our child windows alive).
    auto log = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { stretchy (log) } });

    juce::Component top;
    top.setBounds (100, 100, 1200, 800);
    top.addToDesktop (0);       // hidden

    {
        auto desktop = std::make_unique<tr::ui::DesktopView> (*rig.session);
        desktop->setBounds (0, 0, 1200, 800);
        top.addAndMakeVisible (*desktop);

        const auto id = rig.load ("Stretchy");
        REQUIRE (id != tr::wm::kNoWindow);
        desktop->syncAllWindows();

        auto* frame = desktop->getFrame (id);
        REQUIRE (frame != nullptr);
        fitIntoSmallTile (*frame);
        requireTiled (*frame);

        {
            tr::ui::native::PeerDestroyGuard guard (top);
            top.removeFromDesktop();                    // the host's DestroyWindow comes first
        }

        desktop.reset();                                // then the editor (and the desktop) is deleted
    }

    CHECK_EQ (log->destroyed, 1);
    CHECK_EQ (str (log->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (log->scaleAtDestruction, 1.0, 1.0e-6);
}

TEST_CASE ("ui/restore size/the frame's own destructor restores too")
{
    auto log = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { stretchy (log) } });
    const auto id = rig.load ("Stretchy");
    REQUIRE (id != tr::wm::kNoWindow);

    {
        tr::ui::FrameContent frame (*rig.session, id);
        fitIntoSmallTile (frame);
        requireTiled (frame);
    }

    CHECK_EQ (log->destroyed, 1);
    CHECK_EQ (str (log->sizeAtDestruction), juce::String ("640x420"));
    CHECK_NEAR (log->scaleAtDestruction, 1.0, 1.0e-6);
}

TEST_CASE ("ui/restore size/a fixed-size editor is left alone")
{
    // Scaled down into a small tile (content scale), but fixed-size plugins don't persist a size: no extra calls.
    auto log = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { { .name = "Fixed", .hasEditor = true, .editorWidth = 640, .editorHeight = 420,
                                         .editorScalable = true, .editorLog = log } } });
    const auto id = rig.load ("Fixed");
    REQUIRE (id != tr::wm::kNoWindow);

    {
        tr::ui::FrameContent frame (*rig.session, id);
        fitIntoSmallTile (frame);

        auto* editor = frame.getHostedEditor();
        REQUIRE (editor != nullptr);
        REQUIRE (! editor->isResizable());
        TEST_INFO (frame.describeFit());
        REQUIRE (editor->getWidth() < 640);             // scaled down to fit

        const auto sizeBefore = str ({ editor->getWidth(), editor->getHeight() });
        const auto resizesBefore = log->resizes;

        frame.deleteHostedEditor();

        CHECK_EQ (log->destroyed, 1);
        CHECK_EQ (log->resizesAtDestruction, resizesBefore);
        CHECK_EQ (str (log->sizeAtDestruction), sizeBefore);
        CHECK_LT (log->scaleAtDestruction, 1.0f);
    }
}

TEST_CASE ("ui/restore size/an editor already at its natural size is not touched")
{
    auto log = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { stretchy (log) } });
    const auto id = rig.load ("Stretchy");
    REQUIRE (id != tr::wm::kNoWindow);

    {
        tr::ui::FrameContent frame (*rig.session, id);
        frame.setBounds (0, 0, 640, 420 + frame.getDecorationHeight());
        frame.fitEditor();
        REQUIRE (frame.getHostedEditor() != nullptr);

        const auto resizesBefore = log->resizes;
        frame.deleteHostedEditor();
        CHECK_EQ (log->resizesAtDestruction, resizesBefore);
        CHECK_EQ (str (log->sizeAtDestruction), juce::String ("640x420"));
    }
}

TEST_CASE ("ui/restore size/a size the plugin chose itself is what gets restored")
{
    auto log = std::make_shared<EditorLog>();
    sessiontest::Rig rig ({ .specs = { { .name = "Free", .hasEditor = true, .editorWidth = 640, .editorHeight = 420,
                                         .editorResizable = true, .editorLog = log } } });
    const auto id = rig.load ("Free");
    REQUIRE (id != tr::wm::kNoWindow);

    {
        tr::ui::FrameContent frame (*rig.session, id);
        auto* editor = frame.getHostedEditor();
        REQUIRE (editor != nullptr);

        // The user enlarges the plugin's UI with its own size control (not right after one of our fits).
        editor->setSize (720, 500);
        CHECK_EQ (str ({ frame.getNaturalFrameSize().x, frame.getNaturalFrameSize().y - frame.getDecorationHeight() }),
                  juce::String ("720x500"));

        // Tiled bigger; the plugin snapping right after our fit is not a size of its own (late-snap filter).
        frame.setBounds (0, 0, 1000, 700 + frame.getDecorationHeight());
        frame.fitEditor();
        CHECK_EQ (str ({ editor->getWidth(), editor->getHeight() }), juce::String ("1000x700"));
        editor->setSize (990, 690);
        CHECK_EQ (str ({ frame.getNaturalFrameSize().x, frame.getNaturalFrameSize().y - frame.getDecorationHeight() }),
                  juce::String ("720x500"));

        frame.deleteHostedEditor();
    }

    pumpMessages (20);      // the frame's async callbacks find it gone
    CHECK_EQ (log->destroyed, 1);
    CHECK_EQ (str (log->sizeAtDestruction), juce::String ("720x500"));
    CHECK_NEAR (log->scaleAtDestruction, 1.0, 1.0e-6);
}

TEST_CASE ("ui/restore size/a crashed plugin's editor is not touched")
{
    auto log = std::make_shared<EditorLog>();
    auto spec = stretchy (log);
    spec.crashOnProcess = true;
    sessiontest::Rig rig ({ .specs = { spec } });
    rig.session->prepare (sessiontest::kRate, sessiontest::kBlock, 2, 0);
    const auto id = rig.load ("Stretchy");
    REQUIRE (id != tr::wm::kNoWindow);

    {
        tr::ui::FrameContent frame (*rig.session, id);
        fitIntoSmallTile (frame);
        requireTiled (frame);

        sessiontest::runDc (*rig.session, 0.5f, 2);
        REQUIRE (rig.session->getPlugin (id)->hasCrashed());

        const auto resizesBefore = log->resizes;
        frame.deleteHostedEditor();
        CHECK_EQ (log->destroyed, 1);
        CHECK_EQ (log->resizesAtDestruction, resizesBefore);
    }

    rig.session->release();
}

//==============================================================================
// Several instances of one plugin that remembers its editor size globally (FabFilter keeps it in the registry and
// writes it on every resize): a second editor opened while the first one is tiled opens at that tile size. It must
// not take that as its natural size, so whichever instance closes last leaves the plugin's own size behind.
namespace
{
    FakePlugin::Spec remembering (const std::shared_ptr<EditorLog>& log, const std::shared_ptr<juce::Point<int>>& remembered)
    {
        return { .name = "Remembering", .hasEditor = true, .editorWidth = 640, .editorHeight = 420,
                 .editorResizable = true, .editorLog = log, .rememberedEditorSize = remembered };
    }

    juce::Point<int> naturalEditorSize (tr::ui::FrameContent& frame)
    {
        const auto n = frame.getNaturalFrameSize();
        return { n.x, n.y - frame.getDecorationHeight() };
    }

    struct TwoInstances
    {
        TwoInstances()
        {
            desktop.setBounds (0, 0, 1200, 800);

            a = rig.load ("Remembering");
            REQUIRE (a != tr::wm::kNoWindow);
            desktop.syncAllWindows();
            auto* frameA = desktop.getFrame (a);
            REQUIRE (frameA != nullptr);
            CHECK_EQ (str (naturalEditorSize (*frameA)), juce::String ("640x420"));
            fitIntoSmallTile (*frameA);
            REQUIRE (str (*remembered) == "360x240");      // the plugin now remembers A's tile size

            b = rig.load ("Remembering");                   // opens at A's tile size, like FabFilter
            REQUIRE (b != tr::wm::kNoWindow);
            desktop.syncAllWindows();
            auto* frameB = desktop.getFrame (b);
            REQUIRE (frameB != nullptr);
            CHECK_EQ (str (naturalEditorSize (*frameB)), juce::String ("640x420"));   // not A's tile size

            fitIntoSmallTile (*frameA);
            fitIntoSmallTile (*frameB);
            frameB->setBounds (0, 0, 300, 200 + frameB->getDecorationHeight());   // a different tile size
            frameB->fitEditor();
            REQUIRE (str (*remembered) == "300x200");
            ok = true;
        }

        std::shared_ptr<EditorLog> log = std::make_shared<EditorLog>();
        std::shared_ptr<juce::Point<int>> remembered = std::make_shared<juce::Point<int>>();
        sessiontest::Rig rig { { .specs = { remembering (log, remembered) } } };
        tr::ui::DesktopView desktop { *rig.session };
        Forwarder forwarder { *rig.session, desktop };
        tr::wm::WindowId a = tr::wm::kNoWindow, b = tr::wm::kNoWindow;
        bool ok = false;        // the constructor's REQUIREs all passed
    };
}

TEST_CASE ("ui/restore size/two instances of a plugin with a global size: closing the first, then the second")
{
    TwoInstances t;
    REQUIRE (t.ok);
    t.rig.session->closeWindow (t.a);
    CHECK_EQ (str (*t.remembered), juce::String ("640x420"));
    t.rig.session->closeWindow (t.b);
    CHECK_EQ (t.log->destroyed, 2);
    CHECK_EQ (str (*t.remembered), juce::String ("640x420"));
}

TEST_CASE ("ui/restore size/two instances of a plugin with a global size: closing the second, then the first")
{
    TwoInstances t;
    REQUIRE (t.ok);
    t.rig.session->closeWindow (t.b);
    CHECK_EQ (str (*t.remembered), juce::String ("640x420"));
    t.rig.session->closeWindow (t.a);
    CHECK_EQ (t.log->destroyed, 2);
    CHECK_EQ (str (*t.remembered), juce::String ("640x420"));
}

TEST_CASE ("ui/restore size/two instances of a plugin with a global size: killactive twice")
{
    TwoInstances t;
    REQUIRE (t.ok);
    REQUIRE (t.rig.session->dispatch ("killactive", {}));
    REQUIRE (t.rig.session->dispatch ("killactive", {}));
    CHECK_EQ (t.log->destroyed, 2);
    CHECK_EQ (str (*t.remembered), juce::String ("640x420"));
}

TEST_CASE ("ui/restore size/two instances of a plugin with a global size: destroying the whole desktop")
{
    auto log = std::make_shared<EditorLog>();
    auto remembered = std::make_shared<juce::Point<int>>();
    sessiontest::Rig rig ({ .specs = { remembering (log, remembered) } });

    {
        tr::ui::DesktopView desktop (*rig.session);
        desktop.setBounds (0, 0, 1200, 800);

        const auto a = rig.load ("Remembering");
        desktop.syncAllWindows();
        REQUIRE (desktop.getFrame (a) != nullptr);
        fitIntoSmallTile (*desktop.getFrame (a));

        const auto b = rig.load ("Remembering");    // a higher window id: destroyed after A (std::map order)
        desktop.syncAllWindows();
        REQUIRE (desktop.getFrame (b) != nullptr);
        fitIntoSmallTile (*desktop.getFrame (b));
        REQUIRE (str (*remembered) != "640x420");
    }

    CHECK_EQ (log->destroyed, 2);
    CHECK_EQ (str (*remembered), juce::String ("640x420"));
}

TEST_CASE ("ui/restore size/a later instance with a size of its own keeps it, the plugin's shared size is untouched")
{
    TwoInstances t;
    REQUIRE (t.ok);

    // A third editor that opens at a size no live sibling has (e.g. kept in its own state) chose that size itself.
    *t.remembered = { 700, 500 };
    const auto c = t.rig.load ("Remembering");
    REQUIRE (c != tr::wm::kNoWindow);
    t.desktop.syncAllWindows();
    auto* frameC = t.desktop.getFrame (c);
    REQUIRE (frameC != nullptr);
    CHECK_EQ (str (naturalEditorSize (*frameC)), juce::String ("700x500"));
    fitIntoSmallTile (*frameC);

    t.rig.session->closeWindow (c);
    CHECK_EQ (str (t.log->sizeAtDestruction), juce::String ("700x500"));

    t.rig.session->closeWindow (t.a);
    t.rig.session->closeWindow (t.b);
    CHECK_EQ (str (*t.remembered), juce::String ("640x420"));
}

TEST_CASE ("ui/restore size/a plugin-initiated resize becomes the shared own size")
{
    TwoInstances t;
    REQUIRE (t.ok);

    // The user enlarges B with the plugin's own size control (not right after a fit): its new own size.
    pumpMessages (5);
    juce::Thread::sleep (450);      // outside the late-snap window of the fits above
    auto* editorB = t.desktop.getFrame (t.b)->getHostedEditor();
    REQUIRE (editorB != nullptr);
    editorB->setSize (720, 500);
    CHECK_EQ (str (naturalEditorSize (*t.desktop.getFrame (t.b))), juce::String ("720x500"));

    t.rig.session->closeWindow (t.b);
    t.rig.session->closeWindow (t.a);       // A closes last: the plugin's latest own size, not A's older one
    CHECK_EQ (str (*t.remembered), juce::String ("720x500"));
}
