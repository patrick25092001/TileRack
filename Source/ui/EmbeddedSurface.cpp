// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EmbeddedSurface.h"
#include "NativeWindowing.h"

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

#if JUCE_WINDOWS

//==============================================================================
// The content component lives in its own JUCE peer (an HWND). HWNDComponent re-parents that HWND into the peer of
// whatever window this placeholder ends up in (as WS_CHILD) and keeps it at this component's area in physical pixels.
// When HWNDComponent moves/resizes the HWND, the content's peer receives WM_WINDOWPOSCHANGED and updates the content
// component's bounds; that is the moment the window has its final physical size, so the rounded region is applied
// from a ComponentListener on the content.
//
// DPI: the content's peer is created as a parentless popup, so whatever watches its scale (a hosted VST3 view's
// NativeScaleFactorNotifier) first gets the DPI of the monitor that popup was created on. Once re-parented, the peer
// reports the parent's scale, but child windows get no WM_DPICHANGED and no scale listener fires; the same holds when
// the editor's scale changes later (host setContentScaleFactor, window moved to another monitor). checkScale (on
// moves/resizes and every 500 ms) notices the change, makes the content peer notify its listeners and re-applies
// the window's physical bounds and region for the new scale.
struct EmbeddedSurface::Native : private juce::ComponentListener,
                                 private juce::Timer
{
    Native (EmbeddedSurface& o, juce::Component& c) : owner (o), content (c)
    {
        content.addComponentListener (this);
        owner.addComponentListener (this);
        startTimer (kScalePollMs);
    }

    ~Native() override
    {
        stopTimer();
        owner.removeComponentListener (this);
        content.removeComponentListener (this);
    }

    /** Called right after the content got its peer: what its scale listeners were told. */
    void contentPeerCreated()
    {
        if (auto* peer = content.getPeer())
            notifiedScale = peer->getPlatformScaleFactor();
    }

    void checkScale()
    {
        auto* peer = content.getPeer();
        auto h = getHwnd();

        // Not embedded yet: the popup's own DPI means nothing.
        if (peer == nullptr || h == nullptr || ! isEmbedded (h) || checkingScale)
            return;

        const auto effective = peer->getPlatformScaleFactor();

        if (juce::approximatelyEqual (effective, notifiedScale))
            return;

        const juce::ScopedValueSetter<bool> svs (checkingScale, true);
        const auto previous = std::exchange (notifiedScale, effective);

        // ComponentPeer only notifies its ScaleFactorListeners when the custom scale changes the reported value:
        // report the value they already have, then hand back to the parent-derived one (-> listeners get 'effective').
        if (! peer->getCustomPlatformScaleFactor().has_value())
        {
            peer->setCustomPlatformScaleFactor (previous);
            peer->setCustomPlatformScaleFactor (std::nullopt);
        }

        owner.updateHWNDBounds();       // physical rect = logical bounds x the new scale
        applyRegion (true);
    }

    void timerCallback() override
    {
        checkScale();
    }

    /** Re-parented into another window by HWNDComponent. (GetParent can't tell: the window has the child style from
        the start, and GetParent of a child-style window without a real parent returns the desktop window.) */
    static bool isEmbedded (HWND h)
    {
        return GetAncestor (h, GA_PARENT) != GetDesktopWindow();
    }

    HWND getHwnd() const
    {
        if (auto* peer = content.getPeer())
            return static_cast<HWND> (peer->getNativeHandle());

        return nullptr;
    }

    float getScale() const
    {
        if (auto* peer = content.getPeer())
            return (float) peer->getPlatformScaleFactor();

        return 1.0f;
    }

    void applyRegion (bool force)
    {
        auto h = getHwnd();

        if (h == nullptr)
            return;

        RECT r {};
        GetWindowRect (h, &r);
        const auto size = juce::Point<int> ((int) (r.right - r.left), (int) (r.bottom - r.top));
        const auto scale = getScale();

        if (! force && size == lastSize && scale == lastScale && owner.cornerRadius == lastRadius)
            return;

        lastSize = size;
        lastScale = scale;
        lastRadius = owner.cornerRadius;

        if (! owner.regionRect.isEmpty())
            native::setRoundedRegionAt (h, owner.regionRect, owner.cornerRadius, scale);
        else
            native::setRoundedRegion (h, owner.cornerRadius, scale);
    }

    void componentMovedOrResized (juce::Component& c, bool, bool wasResized) override
    {
        if (&c != &content)
            return;

        // HWNDComponent positions the window right after re-parenting it: the first moment the real scale is known.
        checkScale();

        if (wasResized)
            applyRegion (false);
    }

    /** Normally the content peer's WM_SHOWWINDOW marks the content visible when HWNDComponent shows the HWND; this
        is a safety net so children of the content (hosted plugin views) see a showing hierarchy. Only done while
        the placeholder is showing, because Component::setVisible on a desktop component shows its window. */
    void ensureContentVisible()
    {
        if (! owner.isShowing() || ! content.isOnDesktop() || content.isVisible())
            return;

        // Only once HWNDComponent has re-parented the window, or it would flash up as a top-level popup.
        if (auto h = getHwnd(); h != nullptr && isEmbedded (h))
            content.setVisible (true);
    }

    void componentVisibilityChanged (juce::Component& c) override
    {
        if (&c == &owner)
            ensureContentVisible();
    }

    void componentParentHierarchyChanged (juce::Component& c) override
    {
        if (&c == &owner)
            ensureContentVisible();
    }

    /** Child HWNDs still attached to the content window (e.g. a hosted plugin view whose editor wasn't deleted yet)
        would be destroyed together with the content's peer. Hide and detach them first so their owners can tear
        them down normally later (JUCE's HWNDComponent does the same when its peer goes away). */
    void detachChildWindows()
    {
        auto h = getHwnd();

        if (h == nullptr)
            return;

        std::vector<HWND> children;

        for (auto child = GetWindow (h, GW_CHILD); child != nullptr; child = GetWindow (child, GW_HWNDNEXT))
            children.push_back (child);

        for (auto child : children)
        {
            ShowWindow (child, SW_HIDE);
            SetParent (child, nullptr);
        }
    }

    static constexpr int kScalePollMs = 500;     // like JUCE's own DPI poll for plugin editors

    EmbeddedSurface& owner;
    juce::Component& content;
    juce::Point<int> lastSize;
    float lastScale = 0.0f, lastRadius = -1.0f;
    double notifiedScale = 1.0;
    bool checkingScale = false;
};

//==============================================================================
EmbeddedSurface::EmbeddedSurface (juce::Component& c, bool contentIsOpaque)
    : content (c)
{
    // The placeholder itself paints nothing and must not hide the parent's painting where the rounded window region
    // leaves the corners uncovered, nor steal clicks there (the desktop's border-resize handles live around frames).
    setOpaque (false);
    setInterceptsMouseClicks (false, false);

    native = std::make_unique<Native> (*this, content);

    // Created hidden (like JUCE's VST3 view): HWNDComponent shows the window (SW_SHOWNA) once this placeholder is
    // showing, and the content peer's WM_SHOWWINDOW handler then marks the content visible.
    content.setVisible (false);
    content.setOpaque (contentIsOpaque);
    content.addToDesktop (0);

    if (auto* peer = content.getPeer())
    {
        // Without this every new frame, ring, toast or overlay took the activation and the keyboard focus from
        // whatever the user was typing into (see makeChildStyle).
        native::makeChildStyle (peer->getNativeHandle());
        native->contentPeerCreated();

        // Software renderer: window regions and many sibling child windows are reliable with GDI.
        peer->setCurrentRenderingEngine (0);
        setHWND (peer->getNativeHandle());
    }
    else
    {
        jassertfalse;
    }
}

EmbeddedSurface::~EmbeddedSurface()
{
    setVisible (false);   // HWNDComponent hides the HWND

    if (native != nullptr)
        native->detachChildWindows();

    native.reset();

    // JUCE's ViewComponent order: the inner peer is destroyed first (its HWND is the peer's to destroy), then
    // HWNDComponent's pimpl lets go of the now dead handle (its DestroyWindow is a harmless no-op then).
    if (content.isOnDesktop())
        content.removeFromDesktop();

    setHWND (nullptr);
}

juce::Component& EmbeddedSurface::getContent() noexcept
{
    return content;
}

void EmbeddedSurface::setCornerRadius (float radius)
{
    radius = juce::jmax (0.0f, radius);

    if (! juce::approximatelyEqual (radius, cornerRadius))
    {
        cornerRadius = radius;

        if (native != nullptr)
            native->applyRegion (true);
    }
}

void EmbeddedSurface::setRegionRect (juce::Rectangle<int> rect)
{
    if (rect != regionRect)
    {
        regionRect = rect;

        if (native != nullptr)
            native->applyRegion (true);
    }
}

void EmbeddedSurface::raiseToTop()
{
    native::raiseToTop (getNativeHandle());
}

void EmbeddedSurface::lowerToBottom()
{
    native::lowerToBottom (getNativeHandle());
}

void EmbeddedSurface::placeAbove (EmbeddedSurface& other)
{
    if (&other != this)
        native::placeAbove (getNativeHandle(), other.getNativeHandle());
}

void* EmbeddedSurface::getNativeHandle() const
{
    return native != nullptr ? (void*) native->getHwnd() : nullptr;
}

void EmbeddedSurface::refreshScale()
{
    if (native != nullptr)
        native->checkScale();
}

void EmbeddedSurface::resized()
{
    // HWNDComponent moves the HWND after this (its movement watcher runs after resized()); the region follows from
    // the content's resize. If the physical size did not change (e.g. only a logical rounding difference), make
    // sure the region still matches the current radius.
    if (native != nullptr)
        native->applyRegion (false);
}

#else

//==============================================================================
struct EmbeddedSurface::Native {};

EmbeddedSurface::EmbeddedSurface (juce::Component& c, bool contentIsOpaque)
    : content (c)
{
    setOpaque (false);
    content.setOpaque (contentIsOpaque);
    addAndMakeVisible (content);
}

EmbeddedSurface::~EmbeddedSurface()
{
    removeChildComponent (&content);
}

juce::Component& EmbeddedSurface::getContent() noexcept    { return content; }

void EmbeddedSurface::setCornerRadius (float radius)
{
    cornerRadius = juce::jmax (0.0f, radius);
}

void EmbeddedSurface::setRegionRect (juce::Rectangle<int> rect)
{
    regionRect = rect;
}

void EmbeddedSurface::raiseToTop()                  { toFront (false); }
void EmbeddedSurface::lowerToBottom()               { toBack(); }
void EmbeddedSurface::placeAbove (EmbeddedSurface& other)
{
    if (&other != this && getParentComponent() == other.getParentComponent())
    {
        toBehind (&other);
        other.toBehind (this);
    }
}

void* EmbeddedSurface::getNativeHandle() const      { return nullptr; }
void EmbeddedSurface::refreshScale()                {}

void EmbeddedSurface::resized()
{
    content.setBounds (getLocalBounds());
}

#endif

} // namespace tr::ui
