// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "WmTestUtils.h"

using namespace tr::wm;
using namespace tr::wm::test;

TEST_CASE ("wm/mouse/computeDropTarget zones")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();                             // b cell (805, 52, 775, 828)

    auto t = f.wm.computeDropTarget (a, { 1192, 466 });  // centre of b
    CHECK_EQ (t.target, b);
    CHECK (t.zone == DropZone::center);
    CHECK_RECT (t.highlight, 805, 52, 775, 828);

    t = f.wm.computeDropTarget (a, { 820, 466 });
    CHECK (t.zone == DropZone::left);
    CHECK_RECT (t.highlight, 805, 52, 387, 828);

    t = f.wm.computeDropTarget (a, { 1570, 466 });
    CHECK (t.zone == DropZone::right);
    CHECK_RECT (t.highlight, 1192, 52, 388, 828);

    t = f.wm.computeDropTarget (a, { 1192, 60 });
    CHECK (t.zone == DropZone::top);
    CHECK_RECT (t.highlight, 805, 52, 775, 414);

    t = f.wm.computeDropTarget (a, { 1192, 870 });
    CHECK (t.zone == DropZone::bottom);
    CHECK_RECT (t.highlight, 805, 466, 775, 414);

    t = f.wm.computeDropTarget (a, { 815, 60 });          // corner: the closest edge wins (left: 10/775 < top: 8/828? no)
    CHECK (t.zone == DropZone::top || t.zone == DropZone::left);

    // The dragged window itself, gaps and floating windows are never targets.
    CHECK_EQ (f.wm.computeDropTarget (b, { 1192, 466 }).target, kNoWindow);
    CHECK_EQ (f.wm.computeDropTarget (a, { 800, 466 }).target, kNoWindow);
    CHECK (f.wm.computeDropTarget (a, { 800, 466 }).zone == DropZone::none);
}

TEST_CASE ("wm/mouse/dropWindow center swaps")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    CHECK (f.wm.dropWindow (a, f.wm.computeDropTarget (a, { 1192, 466 })));
    CHECK_RECT (f.cell (b), 20, 52, 775, 828);
    CHECK_RECT (f.cell (a), 805, 52, 775, 828);
}

TEST_CASE ("wm/mouse/dropWindow inserts on each side")
{
    struct Case { Point p; DropZone zone; };
    const Case cases[] = { { { 820, 256 }, DropZone::left }, { { 1570, 256 }, DropZone::right },
                           { { 1192, 60 }, DropZone::top }, { { 1192, 455 }, DropZone::bottom } };

    for (auto& c : cases)
    {
        Fixture f;
        const auto a = f.add();
        const auto b = f.add();
        const auto d = f.add();                         // [a | b / d]
        const auto t = f.wm.computeDropTarget (a, c.p);
        REQUIRE (t.zone == c.zone);
        REQUIRE (t.target == b);
        CHECK (f.wm.dropWindow (a, t));

        // a left the left half: b/d now fill it and a sits on the requested side of b.
        const auto fa = f.frame (a), fb = f.frame (b);

        switch (c.zone)
        {
            case DropZone::left:   CHECK_LT (fa.getRight(), fb.getX()); CHECK_EQ (fa.getY(), fb.getY()); break;
            case DropZone::right:  CHECK_GT (fa.getX(), fb.getRight()); CHECK_EQ (fa.getY(), fb.getY()); break;
            case DropZone::top:    CHECK_LT (fa.getBottom(), fb.getY()); CHECK_EQ (fa.getX(), fb.getX()); break;
            case DropZone::bottom: CHECK_GT (fa.getY(), fb.getBottom()); CHECK_EQ (fa.getX(), fb.getX()); break;
            default: break;
        }

        CHECK_EQ (checkInvariants (f.wm), juce::String());
        juce::ignoreUnused (d);
    }
}

TEST_CASE ("wm/mouse/dropWindow master layout edges insert before and after")
{
    auto s = defaultSettings();
    s.layout = LayoutKind::master;
    Fixture f (s);
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();
    const auto t = f.wm.computeDropTarget (c, { 300, 466 });   // a's cell, centre
    CHECK_EQ (t.target, a);
    CHECK (f.wm.dropWindow (c, t));
    CHECK (layoutRefs (f.wm).master[1] == (std::vector<WindowId> { c, b, a }));

    const auto t2 = f.wm.computeDropTarget (c, { 1200, 455 }); // bottom edge of b (first stack window)
    REQUIRE (t2.target == b);
    CHECK (t2.zone == DropZone::bottom);
    CHECK (f.wm.dropWindow (c, t2));
    CHECK (layoutRefs (f.wm).master[1] == (std::vector<WindowId> { b, c, a }));

    const auto t3 = f.wm.computeDropTarget (c, { 1200, 870 });  // bottom edge of a
    REQUIRE (t3.target == a);
    CHECK (f.wm.dropWindow (c, t3));
    CHECK (layoutRefs (f.wm).master[1] == (std::vector<WindowId> { b, a, c }));
}

TEST_CASE ("wm/mouse/dropWindow rejects floating and invalid targets")
{
    Fixture f;
    const auto a = f.add();
    const auto fl = f.addFloating ({ 300, 200 });
    DropTarget t;
    t.target = a;
    t.zone = DropZone::center;
    CHECK (! f.wm.dropWindow (fl, t));
    t.target = fl;
    CHECK (! f.wm.dropWindow (a, t));
    t.target = a;
    CHECK (! f.wm.dropWindow (a, t));
    t.target = 999;
    CHECK (! f.wm.dropWindow (a, t));
}

TEST_CASE ("wm/mouse/hitTestSplit and dragSplit dwindle")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto c = f.add();                             // [a | b / c]

    auto h = f.wm.hitTestSplit ({ 800, 300 }, 12);
    REQUIRE (h.has_value());
    CHECK (h->layout == LayoutKind::dwindle);
    CHECK (! h->horizontalBoundary);
    CHECK_RECT (h->box, 0, 32, 1600, 868);
    CHECK_RECT (h->gapRect, 795, 32, 10, 868);

    f.wm.dragSplit (*h, { 1000, 300 });
    CHECK_EQ (f.cell (a).getWidth(), 1000 - 25);
    CHECK_EQ (f.cell (b).getX(), 1005);

    auto h2 = f.wm.hitTestSplit ({ 1300, 466 }, 12);    // the deeper top/bottom split
    REQUIRE (h2.has_value());
    CHECK (h2->horizontalBoundary);
    CHECK_NE (h2->nodeId, h->nodeId);
    f.wm.dragSplit (*h2, { 1300, 300 });
    CHECK_EQ (f.cell (b).getHeight(), 268 - 25);
    CHECK_EQ (f.cell (c).getY(), 305);

    f.wm.dragSplit (*h2, { 1300, -500 });               // clamped to 0.05
    CHECK_EQ (f.cell (b).getHeight(), 43 - 25);

    CHECK (! f.wm.hitTestSplit ({ 400, 400 }, 12).has_value());
    CHECK (! f.wm.hitTestSplit ({ 1300, 200 }, 2).has_value());

    f.run ("fullscreen", "0");                          // no splits under a fullscreen window
    CHECK (! f.wm.hitTestSplit ({ 800, 300 }, 12).has_value());
}

TEST_CASE ("wm/mouse/windowAt")
{
    Fixture f;
    const auto a = f.add();
    const auto b = f.add();
    const auto fl = f.addFloating ({ 300, 200 });       // (650, 366, 300, 200) on top of both
    CHECK_EQ (f.wm.windowAt ({ 100, 100 }), a);
    CHECK_EQ (f.wm.windowAt ({ 1500, 100 }), b);
    CHECK_EQ (f.wm.windowAt ({ 700, 400 }), fl);
    CHECK_EQ (f.wm.windowAt ({ 800, 466 }), fl);
    CHECK_EQ (f.wm.windowAt ({ 800, 100 }), kNoWindow);  // gap
    CHECK_EQ (f.wm.windowAt ({ 797, 100 }, 8), a);       // frame grown by the tolerance (a ends at 793)
    CHECK_EQ (f.wm.windowAt ({ 5, 5 }), kNoWindow);

    f.run ("workspace", "2");
    CHECK_EQ (f.wm.windowAt ({ 100, 100 }), kNoWindow);  // hidden workspaces are not hit
}

TEST_CASE ("wm/mouse/setFloatingBounds and setPreferredSize")
{
    Fixture f;
    const auto fl = f.addFloating ({ 400, 300 });
    f.wm.setFloatingBounds (fl, { 100, 100, 10, 10 });
    CHECK_RECT (f.frame (fl), 100, 100, 120, 80);

    f.wm.setPreferredSize (fl, { 640, 480 }, true);     // plugin resized itself: floating frame follows
    CHECK_RECT (f.frame (fl), 100, 100, 640, 480);
    CHECK_EQ (f.wm.getWindow (fl)->preferredSize, Point (640, 480));

    const auto t = f.add();
    const auto before = f.frame (t);
    f.wm.setPreferredSize (t, { 300, 300 }, false);     // tiled, not pseudo: no geometry change
    CHECK_EQ (str (f.frame (t)), str (before));
    CHECK (! f.wm.getWindow (t)->resizable);
}
