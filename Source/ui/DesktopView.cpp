// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "DesktopView.h"
#include "Animator.h"
#include "DropPreview.h"
#include "InputHook.h"
#include "NativeWindowing.h"
#include "Wallpaper.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

namespace tr::ui
{

namespace
{
    constexpr int kFastTickMs = 16;                 // animations, drags (~60 Hz)
    constexpr int kSlowTickMs = 33;                 // focus follows mouse, borderangle loop (~30 Hz)
    constexpr double kFollowMousePollMs = 30.0;
    constexpr double kFitThrottleMs = 100.0;        // fitEditor during live drags / editor resizes (~10 Hz)
    constexpr double kSettleFitDelayMs = 150.0;     // final fit after the last live layout change
    constexpr int kDragThreshold = 5;
    constexpr int kFloatDragThreshold = 2;
    constexpr int kNativeHitSlop = 4;
    const juce::Point<int> kMinFloatingSize { 120, 80 };

    double nowMs()
    {
        return juce::Time::getMillisecondCounterHiRes();
    }

    juce::MouseCursor cursorForEdges (int edges)
    {
        const auto l = (edges & anim::edgeLeft) != 0, r = (edges & anim::edgeRight) != 0;
        const auto t = (edges & anim::edgeTop) != 0, b = (edges & anim::edgeBottom) != 0;

        if (l && t)     return juce::MouseCursor::TopLeftCornerResizeCursor;
        if (r && t)     return juce::MouseCursor::TopRightCornerResizeCursor;
        if (l && b)     return juce::MouseCursor::BottomLeftCornerResizeCursor;
        if (r && b)     return juce::MouseCursor::BottomRightCornerResizeCursor;
        if (l || r)     return juce::MouseCursor::LeftRightResizeCursor;
        if (t || b)     return juce::MouseCursor::UpDownResizeCursor;
        return juce::MouseCursor::NormalCursor;
    }

    int chebyshev (juce::Point<int> d)
    {
        return juce::jmax (std::abs (d.x), std::abs (d.y));
    }

    /** Content of a floating frame's border-ring window. The ring belongs to the desktop's border grab area, so its
        mouse events go to the DesktopView (resize_on_border keeps working on the ring itself). */
    class BorderRing : public juce::Component
    {
    public:
        explicit BorderRing (juce::Component& desktop) : target (desktop)
        {
            setWantsKeyboardFocus (false);
            setMouseClickGrabsKeyboardFocus (false);
        }

        std::function<void (juce::Graphics&)> painter;

        void paint (juce::Graphics& g) override
        {
            if (painter != nullptr)
                painter (g);
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            target.mouseMove (e.getEventRelativeTo (&target));
            setMouseCursor (target.getMouseCursor());
        }

        void mouseDown (const juce::MouseEvent& e) override    { target.mouseDown (e.getEventRelativeTo (&target)); }
        void mouseDrag (const juce::MouseEvent& e) override    { target.mouseDrag (e.getEventRelativeTo (&target)); }
        void mouseUp (const juce::MouseEvent& e) override      { target.mouseUp (e.getEventRelativeTo (&target)); }

    private:
        juce::Component& target;
    };
}

//==============================================================================
struct DesktopView::Impl
{
    /** One window: its native surface + content and the animation state of its frame and border. */
    struct Frame
    {
        explicit Frame (wm::WindowId w) : id (w) {}

        wm::WindowId id;
        std::unique_ptr<FrameContent> content;
        std::unique_ptr<EmbeddedSurface> surface;

        wm::Placement placement;            // the last target from the window manager
        bool hasPlacement = false;
        bool shown = false;                 // visible in the current layout
        bool hideWhenDone = false;          // sliding out with its workspace, hidden when the slide ends
        bool isNew = false;                 // windowsIn on its first visible layout
        bool wasAnimating = false;
        bool errorLook = false;             // crashed / missing: error-coloured border

        anim::RectAnimation rect;
        anim::ValueAnimation focus { 0.0f };    // 0 = inactive border, 1 = active border
        anim::ValueAnimation appear { 1.0f };   // border/shadow alpha (windowsIn)
        double angleStart = -1.0;               // borderangle sweep (window opened)

        juce::Rectangle<int> appliedSurface, appliedVirtual;
        bool surfaceShown = false;

        juce::Point<int> fittedSize;        // frame size the editor was last fitted to
        bool needsFit = false;

        std::unique_ptr<BorderRing> ring;               // floating frames: native border ring (updateRing)
        std::unique_ptr<EmbeddedSurface> ringSurface;
        bool ringShown = false;
        juce::Rectangle<int> ringApplied, ringOuter;    // surface bounds; ring outer rect relative to the surface
        bool decorWasAnimating = false;                 // border colour/angle animated on the previous tick
    };

    /** windowsOut: the frame (and editor) died immediately, its border ring shrinks and fades. */
    struct Ghost
    {
        juce::Rectangle<float> rect;
        cfg::Gradient gradient;
        float angle = 0.0f;
        double start = 0.0;
        anim::Curve curve;
        float endScale = 1.0f;
    };

    enum class DragMode { none, split, borderResize, floatingMove, tiledDrop, tiledResize };

    struct Drag
    {
        DragMode mode = DragMode::none;
        wm::WindowId window = wm::kNoWindow;
        bool fromBind = false;              // mod+drag bind: tracked by polling the button state
        int button = 0;
        juce::Point<int> startScreen;
        wm::Rect startBounds;
        bool active = false;                // passed the drag threshold
        int edges = 0;                      // borderResize
        wm::SplitHandle split;              // split
        wm::DropTarget drop;                // tiledDrop
        int sideX = 0, sideY = 0;           // tiledResize: -1 left/top boundary, +1 right/bottom, 0 none
        juce::Point<int> startBoundary;     // tiledResize: gap centres at the start
    };

    //==========================================================================
    Impl (DesktopView& o, RackSession& s) : owner (o), session (s)
    {
        const auto& config = s.getConfig();
        applyConfig (Theme::fromConfig (config), config);
        loopEpoch = nowMs();
    }

    ~Impl()
    {
        hideDropPreview();
        dropSurface.reset();
        dropContent.reset();

        for (auto& entry : frames)
            destroyFrameObjects (*entry.second);

        frames.clear();
    }

    wm::WindowManager& wmgr()      { return session.getWindowManager(); }

    Frame* find (wm::WindowId id) const
    {
        const auto it = frames.find (id);
        return it != frames.end() ? it->second.get() : nullptr;
    }

    juce::Point<int> toLocal (juce::Point<int> screen) const
    {
        return owner.getLocalPoint (nullptr, screen);
    }

    void dispatch (const juce::String& dispatcher, const juce::String& args)
    {
        if (owner.onDispatch != nullptr)
            owner.onDispatch (dispatcher, args);
        else
            session.dispatch (dispatcher, args);
    }

    void focusWindow (wm::WindowId id)
    {
        auto& wm = wmgr();

        if (id != wm::kNoWindow && wm.getWindow (id) != nullptr && wm.getFocusedWindow() != id)
            wm.focusWindow (id);
    }

    //== config ==================================================================================================
    void applyConfig (const Theme& t, const cfg::Config& c)
    {
        theme = t;
        followMouse = c.followMouse == 1;
        resizeOnBorder = c.resizeOnBorder;
        mouseBindsOverPlugins = c.mouseBindsOverPlugins;
        borderGrab = juce::jmax (0, c.extendBorderGrabArea);
        showSplash = c.showSplash;
        autoPseudo = c.autoPseudo;

        moveCurve = anim::Curve::fromConfig (c, "windowsMove");
        inCurve = anim::Curve::fromConfig (c, "windowsIn");
        outCurve = anim::Curve::fromConfig (c, "windowsOut");
        borderCurve = anim::Curve::fromConfig (c, "border");
        angleCurve = anim::Curve::fromConfig (c, "borderangle");
        workspaceCurve = anim::Curve::fromConfig (c, "workspaces");
        specialCurve = anim::Curve::fromConfig (c, "specialWorkspace");
        angleLoop = ! angleCurve.isInstant() && angleCurve.style.trim().startsWithIgnoreCase ("loop");

        inactiveGradient = anim::dimmed (theme.inactiveBorder, theme.inactiveDim);
        hints = anim::splashHints (c.binds);
        wallpaper.setSource (theme, c.wallpaper);
    }

    void setTheme (const Theme& t, const cfg::Config& c)
    {
        applyConfig (t, c);

        for (auto& entry : frames)
        {
            auto& f = *entry.second;

            if (f.content == nullptr)
                continue;

            f.content->setTheme (theme);
            f.surface->setCornerRadius (theme.rounding);

            if (f.ringSurface != nullptr)
            {
                f.ringSurface->setCornerRadius (ringRadius());
                f.ringApplied = {};     // border size may have changed: re-shape on the next geometry pass
            }

            // Decorations (title bar / group bar height) may have changed: refit everything once it settles.
            f.fittedSize = {};

            if (f.shown)
                markNeedsFit (f);
        }

        if (dropContent != nullptr)
        {
            dropContent->setTheme (theme);
            dropSurface->setCornerRadius (theme.rounding);
        }

        lastLayoutTime = nowMs();
        owner.repaint();
        updateTicking();
    }

    //== frames ==================================================================================================
    Frame* createFrame (wm::WindowId id, bool isNew)
    {
        if (auto* existing = find (id))
            return existing;

        if (wmgr().getWindow (id) == nullptr)
            return nullptr;

        auto f = std::make_unique<Frame> (id);
        f->isNew = isNew;
        f->content = std::make_unique<FrameContent> (session, id);
        f->content->setTheme (theme);
        setCallbacks (*f);

        f->surface = std::make_unique<EmbeddedSurface> (*f->content, true);
        f->surface->setCornerRadius (theme.rounding);
        owner.addChildComponent (*f->surface);
        f->errorLook = computeErrorLook (id);

        auto* raw = f.get();
        frames[id] = std::move (f);
        stackDirty = true;

        // The window manager needs the natural size for pseudotiled/floating frames (may re-enter layoutChanged).
        updatePreferredSize (*raw);
        return find (id);
    }

    void setCallbacks (Frame& f)
    {
        const auto id = f.id;
        auto& cb = f.content->callbacks;

        cb.activated = [this, id] { focusWindow (id); };
        cb.dispatch = [this] (const juce::String& d, const juce::String& a) { dispatch (d, a); };

        cb.titleMouseDown = [this, id] (const juce::MouseEvent& e) { beginTitleDrag (id, e.getScreenPosition()); };

        cb.titleMouseDrag = [this, id] (const juce::MouseEvent& e)
        {
            if (drag.window == id && ! drag.fromBind)
                dragTo (e.getScreenPosition());
        };

        cb.titleMouseUp = [this, id] (const juce::MouseEvent&)
        {
            if (drag.window == id && ! drag.fromBind)
                endDrag (true);
        };

        cb.titleDoubleClick = [this, id]
        {
            cancelDrag();
            focusWindow (id);
            dispatch ("fullscreen", "1");
        };

        cb.naturalSizeChanged = [this, id]
        {
            if (auto* fr = find (id))
                updatePreferredSize (*fr);

            // A pseudotiled frame wraps its scaled editor (shrinkPseudoFrame): re-layout when that may change.
            if (auto* fr = find (id); fr != nullptr && fr->hasPlacement && fr->placement.pseudo)
                applyLayout (true);
        };
    }

    void updatePreferredSize (Frame& f)
    {
        const auto* w = wmgr().getWindow (f.id);

        if (w == nullptr || f.content == nullptr)
            return;

        const auto natural = f.content->getNaturalFrameSize();
        const auto resizable = f.content->isEditorResizable();

        if (w->preferredSize != natural || w->resizable != resizable)
            wmgr().setPreferredSize (f.id, natural, resizable);
    }

    static void destroyFrameObjects (Frame& f)
    {
        // Order matters (see FrameContent / EmbeddedSurface): the plugin view dies while its parent window still
        // exists, then the surface, then the content.
        if (f.content != nullptr)
            f.content->deleteHostedEditor();

        f.ringSurface.reset();
        f.ring.reset();
        f.surface.reset();
        f.content.reset();
    }

    //== keyboard ================================================================================================
    // The WM focus never moves the Win32 keyboard focus by itself (SPEC 8: focus follows mouse is WM focus only), but
    // the keyboard must not stay in a plugin the user can't see: a plugin view that had it when its frame was hidden
    // (other workspace, special workspace, closed) hands it to the editor, and gets it back when its frame is shown
    // and focused again while the editor still has it. Same after an overlay: the plugin the user was typing into
    // gets the keyboard back if it is still the focused window.

    void* editorWindow() const
    {
        auto* peer = owner.getPeer();
        return peer != nullptr ? peer->getNativeHandle() : nullptr;
    }

    bool keyboardIsInside (const Frame& f) const
    {
        auto* focus = native::getFocusWindow();
        return focus != nullptr && f.surface != nullptr && native::isSameOrDescendant (f.surface->getNativeHandle(), focus);
    }

    void giveKeyboardToEditor()
    {
        for (auto* c = owner.getParentComponent(); c != nullptr; c = c->getParentComponent())
        {
            if (c->getWantsKeyboardFocus())
            {
                c->grabKeyboardFocus();
                return;
            }
        }
    }

    /** f is being hidden or closed. */
    void parkKeyboard (Frame& f, bool remember)
    {
        if (! keyboardIsInside (f))
            return;

        parkedKeyboard = { remember ? f.id : wm::kNoWindow, remember ? native::getFocusWindow() : nullptr };
        giveKeyboardToEditor();
    }

    /** f is visible again (after applyGeometry, and from tick() until its window shows). */
    void unparkKeyboard (Frame& f)
    {
        if (parkedKeyboard.window != f.id || ! f.placement.visible)
            return;

        // Shown but not the focused window: the keyboard stays with the editor.
        if (! f.placement.focused)
        {
            parkedKeyboard = {};
            return;
        }

        if (! f.surfaceShown)
            return;     // its native window shows a few ticks later (workspace slide)

        const auto parked = std::exchange (parkedKeyboard, {});

        // Only if nobody moved the keyboard meanwhile.
        if (native::getFocusWindow() == editorWindow() && ! overlayActive)
            native::focusWindowIfInside (parked.hwnd, owner);
    }

    void overlayOpened()
    {
        keyboardBeforeOverlay = native::getFocusWindow();
    }

    void overlayClosed()
    {
        // Deferred: a panel closes first and then runs its command (e.g. the launcher loads a plugin, which takes
        // the WM focus); the keyboard only goes back if its window is still the focused one after that.
        juce::Component::SafePointer<DesktopView> safe (&owner);

        juce::MessageManager::callAsync ([safe]
        {
            if (safe == nullptr)
                return;

            auto& self = *safe->impl;
            const auto before = std::exchange (self.keyboardBeforeOverlay, nullptr);

            if (self.overlayActive || before == nullptr || native::getFocusWindow() != self.editorWindow())
                return;

            if (auto* f = self.find (self.wmgr().getFocusedWindow()); f != nullptr && f->surface != nullptr
                                                                       && f->placement.visible
                                                                       && native::isSameOrDescendant (f->surface->getNativeHandle(), before))
                native::focusWindowIfInside (before, self.owner);
        });
    }

    void destroyFrame (wm::WindowId id, bool withGhost)
    {
        const auto it = frames.find (id);

        if (it == frames.end())
            return;

        if (drag.window == id)
            cancelDrag();

        auto& f = *it->second;
        parkKeyboard (f, false);

        if (parkedKeyboard.window == id)
            parkedKeyboard = {};
        const auto now = nowMs();

        if (withGhost && f.surfaceShown && f.hasPlacement && f.placement.drawBorder && ! outCurve.isInstant())
        {
            Ghost g;
            g.rect = anim::toPixels (f.rect.valueAt (now)).toFloat();
            g.gradient = borderGradient (f, now);
            g.angle = borderAngle (f, now);
            g.start = now;
            g.curve = outCurve;
            g.endScale = anim::parseStyleFraction (outCurve.style, "popin", 0.8f).value_or (1.0f);
            ghosts.push_back (std::move (g));
        }

        destroyFrameObjects (f);
        frames.erase (it);
        stackOrder.erase (std::remove (stackOrder.begin(), stackOrder.end(), id), stackOrder.end());

        owner.repaint();
        updateTicking();
    }

    bool computeErrorLook (wm::WindowId id) const
    {
        if (session.isMissing (id))
            return true;

        auto* plugin = session.getPlugin (id);
        return plugin != nullptr && plugin->hasCrashed();
    }

    void applyGroupTabs (Frame& f, const wm::Placement& p)
    {
        if (p.groupMembers.empty())
        {
            f.content->setGroupTabs ({}, -1);
            return;
        }

        juce::StringArray titles;

        for (auto member : p.groupMembers)
            titles.add (session.getWindowTitle (member));

        f.content->setGroupTabs (titles, p.groupActive);
    }

    //== session events ==========================================================================================
    void syncAllWindows()
    {
        const auto ids = wmgr().getWindowIds();

        std::vector<wm::WindowId> stale;

        for (auto& entry : frames)
            if (std::find (ids.begin(), ids.end(), entry.first) == ids.end())
                stale.push_back (entry.first);

        for (auto id : stale)
            destroyFrame (id, false);

        for (auto id : ids)
            createFrame (id, false);

        applyLayout (false);
    }

    void windowAdded (wm::WindowId id)
    {
        const auto* before = wmgr().getWindow (id);
        const auto sizeWasUnknown = before != nullptr && before->preferredSize == wm::Point();

        auto* f = createFrame (id, true);

        if (f == nullptr || f->content == nullptr)
            return;

        // rack:auto_pseudo: the session can't know whether the editor is resizable before it exists, so a freshly
        // loaded (size never known) fixed-size editor is pseudotiled here.
        const auto* w = wmgr().getWindow (id);

        if (autoPseudo && sizeWasUnknown && w != nullptr && ! f->content->isEditorResizable()
            && ! w->floating && ! w->pseudo && w->fullscreen == wm::FullscreenMode::none
            && wmgr().getSettings().pseudotile && wmgr().getFocusedWindow() == id)
        {
            dispatch ("pseudo", {});
        }
    }

    void chainChanged()
    {
        for (auto& entry : frames)
        {
            auto& f = *entry.second;

            if (f.content == nullptr)
                continue;

            f.content->refreshFromSession();

            const auto error = computeErrorLook (f.id);

            if (error != f.errorLook)
            {
                f.errorLook = error;
                repaintRing (f);
            }
        }
    }

    //== layout ==================================================================================================
    bool isLiveDrag() const
    {
        return drag.mode == DragMode::split || drag.mode == DragMode::borderResize
            || drag.mode == DragMode::floatingMove || drag.mode == DragMode::tiledResize;
    }

    void applyLayout (bool animate)
    {
        if (inLayout)
        {
            layoutPending = true;
            pendingAnimate = pendingAnimate && animate;
            return;
        }

        const juce::ScopedValueSetter<bool> svs (inLayout, true);

        for (int guard = 0; guard < 8; ++guard)
        {
            layoutPending = false;
            pendingAnimate = true;
            applyLayoutOnce (animate && ! suppressAnimation && ! isLiveDrag());

            if (! layoutPending)
                break;

            animate = animate && pendingAnimate;
        }
    }

    void applyLayoutOnce (bool animate)
    {
        auto& wm = wmgr();
        const auto placements = wm.computePlacements();
        const auto now = nowMs();
        const auto monitor = owner.getLocalBounds();
        const auto live = isLiveDrag() || suppressAnimation;
        lastLayoutTime = now;

        // Workspace switches slide (Hyprland "workspaces" / "specialWorkspace" animations).
        const auto visibleWs = wm.isSpecialVisible() ? wm::kSpecialWorkspace : wm.getActiveWorkspace();
        const auto oldWs = lastVisibleWs;
        const auto switched = hasVisibleWs && visibleWs != oldWs;
        lastVisibleWs = visibleWs;
        hasVisibleWs = true;

        juce::Point<int> offset;
        anim::Curve slideCurve;

        if (switched && animate)
        {
            const auto special = visibleWs == wm::kSpecialWorkspace || oldWs == wm::kSpecialWorkspace;
            slideCurve = special ? specialCurve : workspaceCurve;

            if (! slideCurve.isInstant())
                offset = anim::slideOffset (anim::parseWorkspaceSlide (slideCurve.style, special),
                                            anim::slideDirection (oldWs, visibleWs), monitor);
        }

        const auto sliding = offset != juce::Point<int>();
        const auto moveC = animate ? moveCurve : anim::Curve();
        const auto slideDelta = offset.toFloat();

        std::vector<wm::WindowId> order;
        std::vector<wm::WindowId> toFit;
        std::vector<wm::WindowId> shownAgain;   // the frame with the parked keyboard is visible again

        for (const auto& placed : placements)
        {
            auto* f = find (placed.id);

            if (f == nullptr)
                f = createFrame (placed.id, false);

            if (f == nullptr || f->content == nullptr)
                continue;

            auto p = placed;
            shrinkPseudoFrame (*f, p);
            order.push_back (p.id);

            const auto target = p.frame.toFloat();
            const auto wasShown = f->shown;
            const auto wasSlidingOut = f->hideWhenDone && f->rect.isRunning (now);
            const auto hadPlacement = f->hasPlacement;
            const auto wasFocused = hadPlacement && f->placement.focused;
            f->placement = p;
            f->hasPlacement = true;

            if (p.visible)
            {
                f->hideWhenDone = false;

                if (! wasShown)
                {
                    if (wasSlidingOut)
                        f->rect.animateTo (target, now, sliding ? slideCurve : moveC);   // switched back mid-slide
                    else if (sliding && p.workspace == visibleWs)
                        f->rect.animate (target + slideDelta, target, now, slideCurve);
                    else if (f->isNew && animate)
                        startWindowIn (*f, target, now);
                    else
                        f->rect.jumpTo (target);

                    if (parkedKeyboard.window == p.id)
                        shownAgain.push_back (p.id);
                }
                else
                {
                    f->rect.animateTo (target, now, moveC);
                }

                f->shown = true;
            }
            else
            {
                if (wasShown && sliding && p.workspace == oldWs)
                {
                    f->rect.animate (f->rect.valueAt (now), f->rect.getTarget() - slideDelta, now, slideCurve);
                    f->hideWhenDone = f->rect.isRunning (now);
                }
                else if (! (f->hideWhenDone && f->rect.isRunning (now)))
                {
                    f->hideWhenDone = false;
                    f->rect.jumpTo (target);
                }

                if (wasShown)
                    parkKeyboard (*f, true);

                f->shown = false;
            }

            f->isNew = false;
            f->wasAnimating = f->rect.isRunning (now);

            if (! hadPlacement)
                f->focus.jumpTo (p.focused ? 1.0f : 0.0f);
            else if (p.focused != wasFocused)
                f->focus.animateTo (p.focused ? 1.0f : 0.0f, now, animate ? borderCurve : anim::Curve());

            f->content->refreshFromSession();
            f->content->setFocusedLook (p.focused);

            const auto decoration = f->content->getDecorationHeight();
            applyGroupTabs (*f, p);

            if (decoration != f->content->getDecorationHeight())
                f->fittedSize = {};

            f->errorLook = computeErrorLook (p.id);

            if (p.visible)
            {
                const juce::Point<int> size (p.frame.getWidth(), p.frame.getHeight());

                if (size != f->fittedSize || f->needsFit)
                {
                    if (live)
                        markNeedsFit (*f);
                    else
                        toFit.push_back (p.id);
                }
            }
        }

        if (owner.getPeer() != lastPeer)
        {
            lastPeer = owner.getPeer();
            stackDirty = true;
        }

        applyGeometry (now);

        for (auto id : shownAgain)
            if (auto* f = find (id))
                unparkKeyboard (*f);

        // fitEditor once at the start of a move, with the target size (plugins re-layout once).
        for (auto id : toFit)
            if (auto* f = find (id))
                fitAtTarget (*f);

        if (order != stackOrder || stackDirty)
            restack (order);

        if (live && fitsPending && fitThrottle.tryRun (now))
            runPendingFits();

        owner.repaint();
        updateTicking();
    }

    /** A pseudotiled window's frame is its natural size clamped to the cell on each axis. When the fixed-size editor
        then gets scaled down to fit (fit=auto/scale), that frame would leave empty bands beside the scaled editor:
        shrink it to wrap the editor, centred where it was, keeping the aspect ratio as Hyprland does. */
    static void shrinkPseudoFrame (const Frame& f, wm::Placement& p)
    {
        if (! p.pseudo || p.floating || p.fullscreen != wm::FullscreenMode::none || ! p.groupMembers.empty()
            || f.content == nullptr)
            return;

        const auto size = f.content->getFittedFrameSize ({ p.frame.getWidth(), p.frame.getHeight() });

        if (size.x < p.frame.getWidth() || size.y < p.frame.getHeight())
            p.frame = p.frame.withSizeKeepingCentre (size.x, size.y);
    }

    void startWindowIn (Frame& f, juce::Rectangle<float> target, double now)
    {
        if (inCurve.isInstant())
        {
            f.rect.jumpTo (target);
            return;
        }

        auto start = target;

        if (const auto fraction = anim::parseStyleFraction (inCurve.style, "popin", 0.8f))
        {
            start = anim::scaledAboutCentre (target, *fraction);
        }
        else if (inCurve.style.trim().startsWithIgnoreCase ("slide"))
        {
            // From the nearest monitor edge.
            const auto m = owner.getLocalBounds().toFloat();
            const auto c = target.getCentre();
            const auto dl = c.x - m.getX(), dr = m.getRight() - c.x, dt = c.y - m.getY(), db = m.getBottom() - c.y;
            const auto best = juce::jmin (dl, dr, dt, db);

            if (best == dl)         start = target.withX (m.getX() - target.getWidth());
            else if (best == dr)    start = target.withX (m.getRight());
            else if (best == dt)    start = target.withY (m.getY() - target.getHeight());
            else                    start = target.withY (m.getBottom());
        }

        f.rect.animate (start, target, now, inCurve);
        f.appear.jumpTo (0.0f);
        f.appear.animateTo (1.0f, now, inCurve);

        if (! angleCurve.isInstant() && ! angleLoop)
            f.angleStart = now;
    }

    /** Positions every surface at its animated rect (clipped to the monitor, content laid out in the full rect).
        Only fullscreen(0) frames may cover the bar's strip: everything else is clipped to the desktop area, so a
        frame sliding in/out vertically (special workspace, slidevert, popin near the edge) passes UNDER the bar like
        Hyprland's windows pass under waybar (the bar is lightweight: a native frame would paint over it). */
    void applyGeometry (double now)
    {
        frameTime = now;
        const auto monitor = owner.getLocalBounds();
        const auto desktopArea = wmgr().getDesktopArea().getIntersection (monitor);

        for (auto& entry : frames)
        {
            auto& f = *entry.second;

            if (f.content == nullptr || f.surface == nullptr)
                continue;

            if (f.hideWhenDone && ! f.rect.isRunning (now))
            {
                f.hideWhenDone = false;

                if (f.hasPlacement)
                    f.rect.jumpTo (f.placement.frame.toFloat());
            }

            if (! f.hasPlacement || ! (f.shown || f.hideWhenDone))
            {
                setSurfaceShown (f, false);
                hideRing (f);
                continue;
            }

            const auto coversBar = f.placement.fullscreen == wm::FullscreenMode::fullscreen || desktopArea.isEmpty();
            const auto clipArea = coversBar ? monitor : desktopArea;
            const auto pixels = anim::toPixels (f.rect.valueAt (now));
            const auto clip = anim::clipToMonitor (pixels, clipArea);

            if (! clip.visible)
            {
                setSurfaceShown (f, false);
                hideRing (f);
                continue;
            }

            updateRing (f, now, pixels, clipArea);

            if (clip.surface != f.appliedSurface)
            {
                f.surface->setBounds (clip.surface);
                f.appliedSurface = clip.surface;
            }

            if (clip.virtualFrame != f.appliedVirtual)
            {
                f.content->setVirtualFrame (clip.virtualFrame);
                f.appliedVirtual = clip.virtualFrame;
            }

            setSurfaceShown (f, true);
        }
    }

    static void setSurfaceShown (Frame& f, bool show)
    {
        if (f.surfaceShown != show)
        {
            f.surface->setVisible (show);
            f.surfaceShown = show;
        }
    }

    //== border rings =============================================================================================
    /** Border rings are native windows, not desktop painting:
        * the desktop paints BELOW every native frame, so where a floating frame overlaps tiled ones its border was
          hidden under their plugin windows (the focused floating window lost most of its gradient border);
        * the desktop is painted by Direct2D, which presents on a later vblank, while the frame windows move at
          once: during workspace slides and window moves the painted rings trailed their frames by 2-3 frames
          (~200 px early in a slide). (The software renderer would paint in sync, but JUCE's GDI path excludes the
          bounding rect of every child window from the parent's paint, so the corners outside the frames' rounded
          regions would keep stale pixels.)
        Each bordered frame therefore gets a native window stacked right below it, moved in the same tick: the
        rounded rect of the ring's outer edge (window region) filled with the border gradient; the frame covers all
        of it but the ring (no hole needed, so no seam where two rounded regions meet). Not during the popin (the
        desktop-painted ring fades in there; a native window can't fade) and not for fullscreen(0) / no-border. */
    bool wantsRing (const Frame& f, double now) const
    {
        const auto& p = f.placement;
        return f.hasPlacement && p.fullscreen != wm::FullscreenMode::fullscreen && p.drawBorder
            && theme.borderSize > 0 && ! f.appear.isRunning (now);
    }

    /** drawGradientBorder's outer radius. */
    float ringRadius() const
    {
        return theme.rounding > 0.0f ? theme.rounding + (float) theme.borderSize : 0.0f;
    }

    void hideRing (Frame& f)
    {
        if (f.ringSurface != nullptr && f.ringShown)
        {
            f.ringSurface->setVisible (false);
            f.ringShown = false;
            repaintRing (f);        // the desktop paints this ring again
        }
    }

    void updateRing (Frame& f, double now, juce::Rectangle<int> framePixels, juce::Rectangle<int> clipArea)
    {
        const auto outer = framePixels.expanded (theme.borderSize);
        const auto visible = outer.getIntersection (clipArea);

        if (! wantsRing (f, now) || visible.isEmpty())
        {
            hideRing (f);
            return;
        }

        if (f.ringSurface == nullptr)
        {
            f.ring = std::make_unique<BorderRing> (owner);
            const auto id = f.id;
            f.ring->painter = [this, id] (juce::Graphics& g) { paintRingSurface (id, g); };
            f.ringSurface = std::make_unique<EmbeddedSurface> (*f.ring, true);
            f.ringSurface->setCornerRadius (ringRadius());
            owner.addChildComponent (*f.ringSurface);
            f.ringApplied = {};
        }

        if (visible != f.ringApplied || outer - visible.getPosition() != f.ringOuter)
        {
            // A pure move keeps the window's pixels; a new size or clipping needs a new gradient.
            const auto reshaped = visible.getWidth() != f.ringApplied.getWidth()
                               || visible.getHeight() != f.ringApplied.getHeight()
                               || outer - visible.getPosition() != f.ringOuter;
            f.ringApplied = visible;
            f.ringOuter = outer - visible.getPosition();
            f.ringSurface->setBounds (visible);
            f.ringSurface->setRegionRect (f.ringOuter);

            if (reshaped)
                f.ring->repaint();
        }

        if (! f.ringShown)
        {
            f.ringSurface->setVisible (true);
            f.ringShown = true;
            stackDirty = true;      // must sit right below its frame
            repaintRing (f);        // the desktop stops painting it (its anti-aliased fringe would trail moves)
        }
    }

    void paintRingSurface (wm::WindowId id, juce::Graphics& g) const
    {
        const auto* f = find (id);

        if (f == nullptr || f->ring == nullptr)
            return;

        const auto t = frameTime > 0.0 ? frameTime : nowMs();
        const auto gradient = borderGradient (*f, t);

        // The frame covers the middle; it gets the frame body colour, which is what shows for a moment where a
        // growing frame (sliding in at the monitor edge, resized) hasn't painted its new area yet. The window region
        // cuts the outer shape; translucent border colours are blended over the desktop colour.
        g.fillAll (theme.surfaceAlt);
        g.reduceClipRegion (ringStrips (*f));
        g.fillAll (theme.background);

        if (gradient.colours.size() > 1)
            g.setGradientFill (gradient.toColourGradient (f->ringOuter.toFloat(), borderAngle (*f, t)));
        else
            g.setColour (gradient.first());

        g.fillRect (f->ring->getLocalBounds());
    }

    void restack (const std::vector<wm::WindowId>& order)
    {
        EmbeddedSurface* below = nullptr;

        for (auto id : order)
        {
            auto* f = find (id);

            if (f == nullptr || f->surface == nullptr)
                continue;

            if (f->ringSurface != nullptr)
            {
                if (below == nullptr)
                    f->ringSurface->lowerToBottom();
                else
                    f->ringSurface->placeAbove (*below);

                below = f->ringSurface.get();
            }

            if (below == nullptr)
                f->surface->lowerToBottom();
            else
                f->surface->placeAbove (*below);

            below = f->surface.get();
        }

        stackOrder = order;
        stackDirty = false;

        if (dropSurface != nullptr && dropSurface->isVisible())
            dropSurface->raiseToTop();

        if (owner.onRestacked != nullptr)
            owner.onRestacked();
    }

    void scheduleRestack()
    {
        stackDirty = true;
        juce::Component::SafePointer<DesktopView> safe (&owner);

        juce::MessageManager::callAsync ([safe]
        {
            if (auto* d = safe.getComponent())
                if (d->impl != nullptr && d->impl->stackDirty)
                    d->impl->restack (d->impl->stackOrder);
        });
    }

    //== editor fitting ==========================================================================================
    void markNeedsFit (Frame& f)
    {
        f.needsFit = true;
        fitsPending = true;
    }

    /** fitEditor with the target frame size, whatever the frame's animated size is right now. */
    void fitAtTarget (Frame& f)
    {
        if (f.content == nullptr || ! f.hasPlacement)
            return;

        const juce::Point<int> size (f.placement.frame.getWidth(), f.placement.frame.getHeight());
        f.needsFit = false;

        if (size.x <= 0 || size.y <= 0)
            return;

        auto& content = *f.content;
        const auto current = content.getVirtualFrame();
        content.setVirtualFrame ({ current.getX(), current.getY(), size.x, size.y });
        content.fitEditor();
        content.setVirtualFrame (current);
        f.fittedSize = size;
    }

    void runPendingFits()
    {
        fitsPending = false;
        const auto now = nowMs();

        for (auto& entry : frames)
        {
            auto& f = *entry.second;

            if (! f.needsFit)
                continue;

            if (! f.shown)
            {
                f.needsFit = false;
                f.fittedSize = {};      // fitted when it shows again
                continue;
            }

            if (f.rect.isRunning (now))
                continue;               // fitted when its animation ends

            fitAtTarget (f);
        }
    }

    void onAnimationEnd (Frame& f)
    {
        if (! f.shown || ! f.hasPlacement)
            return;

        const juce::Point<int> size (f.placement.frame.getWidth(), f.placement.frame.getHeight());

        if (size != f.fittedSize || f.needsFit)
            fitAtTarget (f);
    }

    //== ticking =================================================================================================
    bool frameAnimating (const Frame& f, double now) const
    {
        return f.rect.isRunning (now) || f.focus.isRunning (now) || f.appear.isRunning (now)
            || (f.angleStart >= 0.0 && angleCurve.progress (now - f.angleStart) < 1.0f);
    }

    bool isAnimating() const
    {
        const auto now = nowMs();

        if (! ghosts.empty())
            return true;

        for (auto& entry : frames)
            if (frameAnimating (*entry.second, now) || entry.second->wasAnimating || entry.second->decorWasAnimating)
                return true;

        return false;
    }

    bool isSlidingWorkspace() const
    {
        for (auto& entry : frames)
            if (entry.second->hideWhenDone)
                return true;

        return false;
    }

    bool loopActive() const
    {
        if (! angleLoop)
            return false;

        for (auto& entry : frames)
            if (entry.second->surfaceShown && entry.second->placement.drawBorder)
                return true;

        return false;
    }

    void updateTicking()
    {
        int interval = 0;

        if (drag.mode != DragMode::none || isAnimating())
            interval = kFastTickMs;
        else if (loopActive() || followMouse || fitsPending)
            interval = kSlowTickMs;

        if (interval == 0)
        {
            owner.stopTimer();
            timerInterval = 0;
        }
        else if (interval != timerInterval || ! owner.isTimerRunning())
        {
            owner.startTimer (interval);
            timerInterval = interval;
        }
    }

    void tick()
    {
        const auto now = nowMs();

        //== drags: Escape cancels; mod+drag binds are tracked by polling (no mouse capture)
        if (drag.mode != DragMode::none)
        {
            if (juce::KeyPress::isKeyCurrentlyDown (juce::KeyPress::escapeKey))
                cancelDrag();
            else if (drag.fromBind)
            {
                if (! InputHook::isMouseButtonDown (drag.button))
                    endDrag (true);
                else
                    dragTo (InputHook::getMouseScreenPosition());
            }
        }

        //== animations
        auto moving = false, ringPending = false;

        for (auto& entry : frames)
        {
            const auto& f = *entry.second;

            if (f.wasAnimating || f.rect.isRunning (now))
                moving = true;
            else if (f.surfaceShown && ! f.ringShown && wantsRing (f, now))
                ringPending = true;     // a floating frame's popin ended: its native ring appears now
        }

        if (moving || ringPending)
            applyGeometry (now);
        else
            frameTime = now;

        if (stackDirty)
            restack (stackOrder);

        for (auto& entry : frames)
        {
            auto& f = *entry.second;
            const auto running = f.rect.isRunning (now);

            if (f.wasAnimating && ! running)
                onAnimationEnd (f);

            f.wasAnimating = running;
        }

        const auto hadGhosts = ! ghosts.empty();
        ghosts.erase (std::remove_if (ghosts.begin(), ghosts.end(),
                                      [now] (const Ghost& g) { return g.curve.progress (now - g.start) >= 1.0f; }),
                      ghosts.end());

        if (moving || hadGhosts)
            owner.repaint();

        // Border colour/angle animations: the native ring windows repaint themselves (also while frames move, e.g.
        // the focus moving to a freshly loaded window), and once more after the animation ended, so they show the
        // final colour (a repaint requested during the last running tick paints a colour shy of the end).
        for (auto& entry : frames)
        {
            auto& f = *entry.second;

            if (! f.surfaceShown)
            {
                f.decorWasAnimating = false;
                continue;
            }

            const auto sweeping = f.angleStart >= 0.0;

            if (sweeping && angleCurve.progress (now - f.angleStart) >= 1.0f)
                f.angleStart = -1.0;

            // (the endless borderangle loop isn't an animation that ends: not counted for isAnimating)
            const auto animatingNow = f.angleStart >= 0.0 || f.focus.isRunning (now) || f.appear.isRunning (now);

            if (angleLoop || animatingNow || f.decorWasAnimating)
                repaintRing (f);

            f.decorWasAnimating = animatingNow;
        }

        if (parkedKeyboard.window != wm::kNoWindow)
            if (auto* f = find (parkedKeyboard.window))
                unparkKeyboard (*f);

        //== editor fits after live changes settle
        if (fitsPending && ! isLiveDrag() && now - lastLayoutTime >= kSettleFitDelayMs)
            runPendingFits();

        //== focus follows mouse (and the cursor position dwindle's smart_split / force_split 0 split by)
        if (now - lastFollowPoll >= kFollowMousePollMs)
        {
            lastFollowPoll = now;
            reportCursor (InputHook::getMouseScreenPosition());

            if (followMouse)
                pollFollowMouse();
        }

        updateTicking();
    }

    //== painting ================================================================================================
    cfg::Gradient borderGradient (const Frame& f, double t) const
    {
        if (f.errorLook)
            return cfg::Gradient { { theme.error }, 0.0f };

        return anim::blendGradients (inactiveGradient, theme.activeBorder, f.focus.valueAt (t));
    }

    float borderAngle (const Frame& f, double t) const
    {
        if (angleCurve.isInstant())
            return 0.0f;

        if (angleLoop)
            return anim::loopAngle (t - loopEpoch, angleCurve.durationMs);

        if (f.angleStart >= 0.0)
            return angleCurve.ease (t - f.angleStart) * 360.0f;

        return 0.0f;
    }

    void repaintRing (const Frame& f)
    {
        if (! f.hasPlacement)
            return;

        const auto r = anim::toPixels (f.rect.valueAt (frameTime));
        const auto outer = r.expanded (theme.borderSize + 1);
        // The ring follows the rounded corners, so it reaches 'rounding' px into the frame rect.
        const auto thickness = theme.borderSize + 2 + (int) std::ceil (theme.rounding);

        owner.repaint (outer.withHeight (thickness));
        owner.repaint (outer.withTop (outer.getBottom() - thickness));
        owner.repaint (outer.withWidth (thickness));
        owner.repaint (outer.withLeft (outer.getRight() - thickness));

        if (f.ring != nullptr && f.ringShown)
            for (const auto& strip : ringStrips (f))
                f.ring->repaint (strip);
    }

    /** The parts of a ring window that are visible around its frame: the ring plus the frame's rounded corners. */
    juce::RectangleList<int> ringStrips (const Frame& f) const
    {
        const auto b = f.ringOuter;
        const auto e = theme.borderSize;
        const auto c = juce::jmin (theme.borderSize + (int) std::ceil (theme.rounding) + 1, b.getWidth() / 2, b.getHeight() / 2);
        juce::RectangleList<int> strips;
        strips.add (b.withHeight (e));
        strips.add (b.withTop (b.getBottom() - e));
        strips.add (b.withWidth (e));
        strips.add (b.withLeft (b.getRight() - e));

        for (const auto& corner : { b.withSize (c, c), b.withLeft (b.getRight() - c).withHeight (c),
                                    b.withTop (b.getBottom() - c).withWidth (c),
                                    b.withLeft (b.getRight() - c).withTop (b.getBottom() - c) })
            strips.add (corner);

        return strips;
    }

    void paint (juce::Graphics& g)
    {
        const auto bounds = owner.getLocalBounds();
        wallpaper.draw (g, bounds, g.getInternalContext().getPhysicalPixelScaleFactor());

        const auto t = frameTime > 0.0 ? frameTime : nowMs();
        auto anyShown = false;

        for (auto id : stackOrder)
        {
            const auto* f = find (id);

            if (f == nullptr || ! f->hasPlacement || ! (f->shown || f->hideWhenDone))
                continue;

            anyShown = anyShown || f->shown || f->hideWhenDone;

            if (! f->placement.drawBorder)
                continue;

            const auto r = anim::toPixels (f->rect.valueAt (t)).toFloat();

            if (r.isEmpty() || ! r.expanded ((float) (theme.borderSize + theme.shadowRange)).intersects (bounds.toFloat()))
                continue;

            paintDecorations (g, *f, r, t);
        }

        for (const auto& ghost : ghosts)
        {
            const auto progress = ghost.curve.progress (t - ghost.start);

            if (progress >= 1.0f)
                continue;

            const auto e = juce::jlimit (0.0f, 1.0f, ghost.curve.ease (t - ghost.start));
            const auto r = anim::scaledAboutCentre (ghost.rect, anim::lerp (1.0f, ghost.endScale, e));
            drawGradientBorder (g, r, theme.rounding, (float) theme.borderSize, ghost.gradient, ghost.angle, 1.0f - e);
        }

        if (! anyShown && showSplash)
            paintSplash (g);
    }

    void paintDecorations (juce::Graphics& g, const Frame& f, juce::Rectangle<float> r, double t) const
    {
        const auto alpha = juce::jlimit (0.0f, 1.0f, f.appear.valueAt (t));
        const auto border = (float) theme.borderSize;

        if (theme.shadows && theme.shadowRange > 0)
            drawSoftShadow (g, r.expanded (border), theme.rounding + border, theme.shadowRange, theme.shadowPower,
                            theme.shadowColour.withMultipliedAlpha (alpha));

        // With a native ring window (updateRing) the desktop only adds the anti-aliased outer fringe of the corners,
        // and only while the frame rests: painted here it would trail a moving frame (Direct2D presents later).
        const auto resting = ! f.rect.isRunning (t) && drag.mode == DragMode::none;

        if (border > 0.0f && (! f.ringShown || resting))
            drawGradientBorder (g, r, theme.rounding, border, borderGradient (f, t), borderAngle (f, t), alpha);
    }

    void paintSplash (juce::Graphics& g) const
    {
        const auto area = session.getWindowManager().getDesktopArea().toFloat();

        if (area.getWidth() < 240.0f || area.getHeight() < 160.0f)
            return;

        const juce::String logo ("tilerack");
        const auto logoH = juce::jlimit (34.0f, 84.0f, area.getWidth() / 11.0f);
        const auto logoFont = theme.font (logoH, true);
        const auto logoW = juce::GlyphArrangement::getStringWidth (logoFont, logo);

        const auto hintH = 24.0f, hintGap = 8.0f, logoGap = logoH * 0.4f;
        const auto totalH = logoH + logoGap + (float) hints.size() * (hintH + hintGap);
        auto y = area.getCentreY() - totalH * 0.5f - area.getHeight() * 0.04f;

        const juce::Rectangle<float> logoRect (area.getCentreX() - logoW * 0.5f, y, logoW, logoH);

        if (theme.activeBorder.colours.size() > 1)
            g.setGradientFill (theme.activeBorder.toColourGradient (logoRect));
        else
            g.setColour (theme.accent);

        g.setFont (logoFont);
        g.drawText (logo, logoRect.expanded (8.0f, 0.0f), juce::Justification::centred, false);

        y = logoRect.getBottom() + logoGap;

        const auto comboFont = theme.font (13.0f, true);
        const auto textFont = theme.font (13.0f);

        for (const auto& hint : hints)
        {
            const auto comboW = std::ceil (juce::GlyphArrangement::getStringWidth (comboFont, hint.combo)) + 20.0f;
            const auto textW = std::ceil (juce::GlyphArrangement::getStringWidth (textFont, hint.text)) + 2.0f;
            const auto total = comboW + 12.0f + textW;
            const auto x = area.getCentreX() - total * 0.5f;

            const juce::Rectangle<float> pill (x, y, comboW, hintH);
            fillPill (g, pill, theme.surface.withAlpha (0.9f));
            g.setColour (theme.text);
            g.setFont (comboFont);
            g.drawText (hint.combo, pill, juce::Justification::centred, false);

            g.setColour (theme.textDim);
            g.setFont (textFont);
            g.drawText (hint.text, juce::Rectangle<float> (pill.getRight() + 12.0f, y, textW + 4.0f, hintH),
                        juce::Justification::centredLeft, false);

            y += hintH + hintGap;
        }
    }

    //== hit testing =============================================================================================
    /** The frame under the mouse cursor by native hit testing (respects real z-order, overlays and toasts):
        kNoWindow over the desktop/bar/overlays, nullopt if the cursor isn't over this editor (or not on Windows). */
    std::optional<wm::WindowId> nativeFrameUnderCursor() const
    {
       #if JUCE_WINDOWS
        POINT pt {};

        if (! GetCursorPos (&pt))
            return std::nullopt;

        auto* hit = (void*) WindowFromPoint (pt);
        auto* peer = owner.getPeer();

        if (hit == nullptr || peer == nullptr || ! native::isSameOrDescendant (peer->getNativeHandle(), hit))
            return std::nullopt;

        for (auto& entry : frames)
        {
            const auto& f = *entry.second;

            if (f.surface != nullptr && f.surfaceShown)
                if (auto* h = f.surface->getNativeHandle(); h != nullptr && native::isSameOrDescendant (h, hit))
                    return f.id;
        }

        return wm::kNoWindow;
       #else
        return std::nullopt;
       #endif
    }

    wm::WindowId windowAtScreenPos (juce::Point<int> screen) const
    {
        if (InputHook::getMouseScreenPosition().getDistanceFrom (screen) <= kNativeHitSlop)
            if (const auto hit = nativeFrameUnderCursor())
                return *hit;

        return session.getWindowManager().windowAt (toLocal (screen));
    }

    /** For focus changes: only what is really under the cursor in this editor (never a frame hidden behind another
        application's window). */
    wm::WindowId frameUnderMouse (juce::Point<int> screen) const
    {
       #if JUCE_WINDOWS
        juce::ignoreUnused (screen);
        return nativeFrameUnderCursor().value_or (wm::kNoWindow);
       #else
        return session.getWindowManager().windowAt (toLocal (screen));
       #endif
    }

    int splitTolerance() const
    {
        return theme.gapsIn + theme.borderSize + 3;
    }

    /** resize_on_border: the topmost floating frame whose border grab area contains p. */
    std::pair<wm::WindowId, int> floatingBorderAt (juce::Point<int> p) const
    {
        if (! resizeOnBorder)
            return { wm::kNoWindow, 0 };

        for (auto it = stackOrder.rbegin(); it != stackOrder.rend(); ++it)
        {
            const auto* f = find (*it);

            if (f == nullptr || ! f->shown || ! f->hasPlacement)
                continue;

            const auto& pl = f->placement;

            if (! pl.floating || pl.fullscreen != wm::FullscreenMode::none)
                continue;

            if (const auto edges = anim::borderEdgesAt (pl.frame, p, theme.borderSize + borderGrab); edges != 0)
                return { f->id, edges };
        }

        return { wm::kNoWindow, 0 };
    }

    void updateHoverCursor (juce::Point<int> p)
    {
        if (drag.mode != DragMode::none)
            return;

        auto newCursor = juce::MouseCursor (juce::MouseCursor::NormalCursor);

        if (const auto [id, edges] = floatingBorderAt (p); id != wm::kNoWindow)
            newCursor = cursorForEdges (edges);
        else if (const auto h = wmgr().hitTestSplit (p, splitTolerance()))
            newCursor = h->horizontalBoundary ? juce::MouseCursor::UpDownResizeCursor
                                              : juce::MouseCursor::LeftRightResizeCursor;

        owner.setMouseCursor (newCursor);
    }

    //== focus ===================================================================================================
    static bool anyMouseButtonDown()
    {
        return InputHook::isMouseButtonDown (cfg::kKeyMouseLeft) || InputHook::isMouseButtonDown (cfg::kKeyMouseRight)
            || InputHook::isMouseButtonDown (cfg::kKeyMouseMiddle);
    }

    void pollFollowMouse()
    {
        const auto screen = InputHook::getMouseScreenPosition();
        const auto moved = ! hasLastMouse || screen != lastMouseScreen;
        lastMouseScreen = screen;
        hasLastMouse = true;

        // Only on motion, so keyboard focus changes aren't undone by a resting mouse.
        if (! moved || overlayActive || drag.mode != DragMode::none || ! owner.isShowing() || isSlidingWorkspace()
            || ! owner.getScreenBounds().contains (screen) || anyMouseButtonDown())
            return;

        const auto id = frameUnderMouse (screen);

        if (id != wm::kNoWindow)
            focusWindow (id);
    }

    /** Tells the window manager where the mouse is (desktop coordinates, the WM's own), or that it isn't over this
        editor. Cheap (no layout); polled with the focus-follows-mouse tick and reported on clicks and desktop moves. */
    void reportCursor (juce::Point<int> screen)
    {
        if (owner.isShowing() && owner.getScreenBounds().contains (screen))
            wmgr().setCursorPosition (toLocal (screen));
        else
            wmgr().setCursorPosition (std::nullopt);
    }

    void focusWindowAtScreenPos (juce::Point<int> screen)
    {
        reportCursor (screen);

        if (! owner.isShowing())
            return;

        const auto nearCursor = InputHook::getMouseScreenPosition().getDistanceFrom (screen) <= kNativeHitSlop;
        const auto id = nearCursor ? frameUnderMouse (screen) : windowAtScreenPos (screen);

        if (id != wm::kNoWindow)
            focusWindow (id);
    }

    //== drags ===================================================================================================
    void beginTitleDrag (wm::WindowId id, juce::Point<int> screen)
    {
        cancelDrag();

        const auto p = wmgr().getPlacement (id);

        if (! p.has_value() || ! p->visible || p->fullscreen != wm::FullscreenMode::none)
            return;

        drag = {};
        drag.window = id;
        drag.startScreen = screen;
        drag.startBounds = p->frame;
        drag.mode = p->floating ? DragMode::floatingMove : DragMode::tiledDrop;
        updateTicking();
    }

    bool beginMouseBind (const juce::String& dispatcher, int button, juce::Point<int> screen)
    {
        const auto name = dispatcher.trim().toLowerCase();

        if (name != "movewindow" && name != "resizewindow")
            return false;

        const auto id = windowAtScreenPos (screen);

        if (id == wm::kNoWindow || isMouseBindBlockedAt (id, screen))
            return false;

        cancelDrag();
        focusWindow (id);

        const auto p = wmgr().getPlacement (id);

        if (! p.has_value() || ! p->visible)
            return false;

        // Fullscreen windows don't move; the bind still owns the click.
        if (p->fullscreen != wm::FullscreenMode::none)
            return true;

        drag = {};
        drag.window = id;
        drag.fromBind = true;
        drag.button = button;
        drag.startScreen = screen;
        drag.startBounds = p->frame;

        if (name == "movewindow")
        {
            drag.mode = p->floating ? DragMode::floatingMove : DragMode::tiledDrop;
        }
        else if (p->floating)
        {
            drag.mode = DragMode::borderResize;
            drag.edges = anim::nearestCornerEdges (p->frame, toLocal (screen));
            drag.active = true;
        }
        else
        {
            const auto local = toLocal (screen);
            const auto frame = p->frame;
            drag.sideX = pickSide (id, true, local.x < frame.getCentreX() ? -1 : 1);
            drag.sideY = pickSide (id, false, local.y < frame.getCentreY() ? -1 : 1);

            if (drag.sideX == 0 && drag.sideY == 0)
            {
                drag = {};
                return true;
            }

            const auto off = theme.borderSize + theme.gapsIn;
            drag.startBoundary = { drag.sideX < 0 ? frame.getX() - off : frame.getRight() + off,
                                   drag.sideY < 0 ? frame.getY() - off : frame.getBottom() + off };
            drag.mode = DragMode::tiledResize;
            drag.active = true;
        }

        updateTicking();
        return true;
    }

    /** Mouse binds live on ALT, which plugins use themselves (ALT + click resets a knob, ALT + drag fine-tunes):
        unless input:mouse_binds_over_plugins is set, they leave the plugin's own UI alone and only act on TileRack's
        parts of a frame (title bar, group bar, border, pan strips) and the desktop around it. */
    bool isMouseBindBlockedAt (wm::WindowId id, juce::Point<int> screen) const
    {
        if (mouseBindsOverPlugins || id == wm::kNoWindow)
            return false;

        const auto* f = find (id);
        return f != nullptr && f->content != nullptr && f->surfaceShown && f->content->isOverHostedEditor (screen);
    }

    /** The split boundary next to window 'id' on one side (xAxis: left/right boundary), from its current frame. */
    std::optional<wm::SplitHandle> edgeSplit (wm::WindowId id, bool xAxis, int side)
    {
        const auto p = wmgr().getPlacement (id);

        if (! p.has_value() || side == 0)
            return std::nullopt;

        const auto f = p->frame;
        const auto off = theme.borderSize + theme.gapsIn;
        const auto probe = xAxis ? juce::Point<int> (side < 0 ? f.getX() - off : f.getRight() + off, f.getCentreY())
                                 : juce::Point<int> (f.getCentreX(), side < 0 ? f.getY() - off : f.getBottom() + off);

        if (auto h = wmgr().hitTestSplit (probe, splitTolerance()); h.has_value() && h->horizontalBoundary == ! xAxis)
            return h;

        return std::nullopt;
    }

    /** The preferred side if it has a boundary, else the other side, else 0. */
    int pickSide (wm::WindowId id, bool xAxis, int preferred)
    {
        if (edgeSplit (id, xAxis, preferred).has_value())
            return preferred;

        if (edgeSplit (id, xAxis, -preferred).has_value())
            return -preferred;

        return 0;
    }

    void dragTo (juce::Point<int> screen)
    {
        if (drag.mode == DragMode::none)
            return;

        const auto delta = screen - drag.startScreen;

        switch (drag.mode)
        {
            case DragMode::floatingMove:
                if (! drag.active && chebyshev (delta) < kFloatDragThreshold)
                    return;

                drag.active = true;
                wmgr().setFloatingBounds (drag.window, drag.startBounds + delta);
                break;

            case DragMode::borderResize:
                wmgr().setFloatingBounds (drag.window, anim::resizeFromEdges (drag.startBounds, drag.edges, delta,
                                                                              kMinFloatingSize));
                break;

            case DragMode::split:
                wmgr().dragSplit (drag.split, toLocal (screen));
                break;

            case DragMode::tiledDrop:
                if (! drag.active && chebyshev (delta) < kDragThreshold)
                    return;

                drag.active = true;
                updateDrop (toLocal (screen));
                break;

            case DragMode::tiledResize:
                if (drag.sideX != 0)
                    if (const auto h = edgeSplit (drag.window, true, drag.sideX))
                        wmgr().dragSplit (*h, { drag.startBoundary.x + delta.x, h->gapRect.getCentreY() });

                if (drag.sideY != 0)
                    if (const auto h = edgeSplit (drag.window, false, drag.sideY))
                        wmgr().dragSplit (*h, { h->gapRect.getCentreX(), drag.startBoundary.y + delta.y });
                break;

            case DragMode::none:
                break;
        }
    }

    void updateDrop (juce::Point<int> local)
    {
        drag.drop = wmgr().computeDropTarget (drag.window, local);

        if (drag.drop.target != wm::kNoWindow && drag.drop.zone != wm::DropZone::none && ! drag.drop.highlight.isEmpty())
            showDropPreview (drag.drop.highlight, drag.drop.zone);
        else
            hideDropPreview();
    }

    void endDrag (bool commit)
    {
        if (drag.mode == DragMode::none)
            return;

        const auto d = drag;
        drag = {};      // before touching the window manager: its changes re-enter layoutChanged
        hideDropPreview();

        if (commit && d.mode == DragMode::tiledDrop && d.active && d.drop.target != wm::kNoWindow
            && d.drop.zone != wm::DropZone::none && wmgr().getWindow (d.drop.target) != nullptr)
        {
            wmgr().dropWindow (d.window, d.drop);
        }

        if (fitsPending)
            runPendingFits();

        owner.repaint();    // the resting frames' ring fringes (paintDecorations)
        updateHoverCursor (owner.getMouseXYRelative());
        updateTicking();
    }

    void cancelDrag()
    {
        if (drag.mode == DragMode::none)
            return;

        // Live drags go back to where they started.
        if (isLiveDrag())
            dragTo (drag.startScreen);

        endDrag (false);
    }

    //== drop preview ============================================================================================
    void showDropPreview (wm::Rect r, wm::DropZone zone)
    {
        if (dropContent == nullptr)
        {
            dropContent = std::make_unique<DropPreview>();
            dropContent->setTheme (theme);
            dropSurface = std::make_unique<EmbeddedSurface> (*dropContent, true);
            dropSurface->setCornerRadius (theme.rounding);
            owner.addChildComponent (*dropSurface);
        }

        dropContent->setZone (zone);
        dropSurface->setBounds (r.getIntersection (owner.getLocalBounds()));

        if (! dropSurface->isVisible())
        {
            dropSurface->setVisible (true);
            dropSurface->raiseToTop();

            if (owner.onRestacked != nullptr)
                owner.onRestacked();
        }
    }

    void hideDropPreview()
    {
        if (dropSurface != nullptr && dropSurface->isVisible())
            dropSurface->setVisible (false);
    }

    //== desktop mouse (gaps, borders) ===========================================================================
    void mouseDown (const juce::MouseEvent& e)
    {
        if (! e.mods.isLeftButtonDown())
            return;

        cancelDrag();
        const auto p = e.getPosition();

        if (const auto [id, edges] = floatingBorderAt (p); id != wm::kNoWindow)
        {
            focusWindow (id);

            if (const auto pl = wmgr().getPlacement (id))
            {
                drag = {};
                drag.mode = DragMode::borderResize;
                drag.window = id;
                drag.edges = edges;
                drag.startScreen = e.getScreenPosition();
                drag.startBounds = pl->frame;
                drag.active = true;
            }
        }
        else if (const auto h = wmgr().hitTestSplit (p, splitTolerance()))
        {
            drag = {};
            drag.mode = DragMode::split;
            drag.split = *h;
            drag.startScreen = e.getScreenPosition();
            drag.active = true;
        }

        updateTicking();
    }

    //==========================================================================
    DesktopView& owner;
    RackSession& session;
    Theme theme;

    bool followMouse = true, resizeOnBorder = true, showSplash = true, autoPseudo = true;
    bool mouseBindsOverPlugins = false;     // input:mouse_binds_over_plugins
    int borderGrab = 15;
    anim::Curve moveCurve, inCurve, outCurve, borderCurve, angleCurve, workspaceCurve, specialCurve;
    bool angleLoop = false;
    cfg::Gradient inactiveGradient;
    std::vector<anim::SplashHint> hints;
    Wallpaper wallpaper;
    juce::BorderSize<int> reserved;

    std::map<wm::WindowId, std::unique_ptr<Frame>> frames;
    std::vector<wm::WindowId> stackOrder;       // bottom -> top, as last restacked
    bool stackDirty = true;
    juce::ComponentPeer* lastPeer = nullptr;
    std::vector<Ghost> ghosts;

    wm::WorkspaceId lastVisibleWs = 1;
    bool hasVisibleWs = false;
    bool inLayout = false, layoutPending = false, pendingAnimate = true;
    bool suppressAnimation = false;
    double frameTime = 0.0;                     // time the surfaces were last positioned (paint uses the same)
    double loopEpoch = 0.0;
    double lastLayoutTime = 0.0;

    anim::Throttle fitThrottle { kFitThrottleMs };
    bool fitsPending = false;

    Drag drag;
    std::unique_ptr<DropPreview> dropContent;
    std::unique_ptr<EmbeddedSurface> dropSurface;

    bool overlayActive = false;

    struct ParkedKeyboard
    {
        wm::WindowId window = wm::kNoWindow;    // the frame whose plugin had the keyboard when it was hidden
        void* hwnd = nullptr;                   // the window inside it that had it
    };

    ParkedKeyboard parkedKeyboard;
    void* keyboardBeforeOverlay = nullptr;

    juce::Point<int> lastMouseScreen;
    bool hasLastMouse = false;
    double lastFollowPoll = 0.0;
    int timerInterval = 0;
};

//==============================================================================
DesktopView::DesktopView (RackSession& s)
{
    setOpaque (true);
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
    impl = std::make_unique<Impl> (*this, s);
}

DesktopView::~DesktopView()
{
    stopTimer();
    impl.reset();
}

void DesktopView::setTheme (const Theme& theme, const cfg::Config& config)
{
    impl->setTheme (theme, config);
}

void DesktopView::setReservedArea (juce::BorderSize<int> reserved)
{
    impl->reserved = reserved;
    resized();
}

void DesktopView::syncAllWindows()                      { impl->syncAllWindows(); }
void DesktopView::windowAdded (wm::WindowId id)         { impl->windowAdded (id); }
void DesktopView::windowAboutToClose (wm::WindowId id)  { impl->destroyFrame (id, true); }
void DesktopView::layoutChanged()                       { impl->applyLayout (true); }
void DesktopView::chainChanged()                        { impl->chainChanged(); }

bool DesktopView::beginMouseBind (const juce::String& bindDispatcher, int button, juce::Point<int> screenPos)
{
    return impl->beginMouseBind (bindDispatcher, button, screenPos);
}

wm::WindowId DesktopView::windowAtScreenPos (juce::Point<int> screenPos) const
{
    return impl->windowAtScreenPos (screenPos);
}

bool DesktopView::isMouseBindBlockedAt (juce::Point<int> screenPos) const
{
    return impl->isMouseBindBlockedAt (impl->windowAtScreenPos (screenPos), screenPos);
}

void DesktopView::focusWindowAtScreenPos (juce::Point<int> screenPos)
{
    impl->focusWindowAtScreenPos (screenPos);
}

void DesktopView::setOverlayActive (bool active)
{
    if (active == impl->overlayActive)
        return;

    if (active)
        impl->overlayOpened();

    impl->overlayActive = active;

    if (! active)
        impl->overlayClosed();
}

FrameContent* DesktopView::getFrame (wm::WindowId id) const
{
    auto* f = impl->find (id);
    return f != nullptr ? f->content.get() : nullptr;
}

bool DesktopView::isAnimating() const
{
    return impl->isAnimating();
}

void DesktopView::paint (juce::Graphics& g)
{
    impl->paint (g);
}

void DesktopView::resized()
{
    // Editor resizes / bar changes are instant (no windowsMove), fits are throttled until it settles.
    {
        const juce::ScopedValueSetter<bool> svs (impl->suppressAnimation, true);
        impl->wmgr().setMonitor (getLocalBounds(), impl->reserved);
        impl->applyLayout (false);
    }

    impl->lastLayoutTime = juce::Time::getMillisecondCounterHiRes();
    impl->updateTicking();
}

void DesktopView::mouseMove (const juce::MouseEvent& e)
{
    impl->reportCursor (e.getScreenPosition());
    impl->updateHoverCursor (e.getPosition());
}

void DesktopView::mouseDown (const juce::MouseEvent& e)
{
    impl->mouseDown (e);
}

void DesktopView::mouseDrag (const juce::MouseEvent& e)
{
    if (! impl->drag.fromBind)
        impl->dragTo (e.getScreenPosition());
}

void DesktopView::mouseUp (const juce::MouseEvent&)
{
    if (! impl->drag.fromBind)
        impl->endDrag (true);
}

void DesktopView::mouseExit (const juce::MouseEvent&)
{
    if (impl->drag.mode == Impl::DragMode::none)
        setMouseCursor (juce::MouseCursor::NormalCursor);
}

void DesktopView::parentHierarchyChanged()
{
    impl->scheduleRestack();
}

void DesktopView::visibilityChanged()
{
    impl->scheduleRestack();
}

void DesktopView::timerCallback()
{
    impl->tick();
}

} // namespace tr::ui
