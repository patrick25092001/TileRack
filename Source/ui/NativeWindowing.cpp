// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "NativeWindowing.h"

#include <algorithm>

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <dwmapi.h>
 #include <commctrl.h>
 #pragma comment (lib, "dwmapi.lib")
 #pragma comment (lib, "comctl32.lib")
 #pragma comment (lib, "gdi32.lib")
 #pragma comment (lib, "user32.lib")
#endif

namespace tr::ui::native
{

#if JUCE_WINDOWS

namespace
{
    /** Temporarily switches the calling thread to the DPI awareness of a window, so window rects and screen DCs
        are in that window's (physical, for per-monitor aware windows) coordinates. Same idea as JUCE's internal
        ScopedThreadDPIAwarenessSetter; the functions are looked up dynamically like JUCE does. */
    class ScopedDpiAwareness
    {
    public:
        explicit ScopedDpiAwareness (HWND hwnd)
        {
            using GetWindowCtxFn = DPI_AWARENESS_CONTEXT (WINAPI*) (HWND);
            using SetThreadCtxFn = DPI_AWARENESS_CONTEXT (WINAPI*) (DPI_AWARENESS_CONTEXT);

            static const auto user32 = GetModuleHandleW (L"user32.dll");
            static const auto getWindowCtx = user32 != nullptr
                ? reinterpret_cast<GetWindowCtxFn> (reinterpret_cast<void*> (GetProcAddress (user32, "GetWindowDpiAwarenessContext")))
                : nullptr;
            static const auto setThreadCtx = user32 != nullptr
                ? reinterpret_cast<SetThreadCtxFn> (reinterpret_cast<void*> (GetProcAddress (user32, "SetThreadDpiAwarenessContext")))
                : nullptr;

            setter = setThreadCtx;

            if (hwnd != nullptr && getWindowCtx != nullptr && setThreadCtx != nullptr)
                if (auto ctx = getWindowCtx (hwnd))
                    previous = setThreadCtx (ctx);
        }

        ~ScopedDpiAwareness()
        {
            if (previous != nullptr && setter != nullptr)
                setter (previous);
        }

    private:
        DPI_AWARENESS_CONTEXT (WINAPI* setter) (DPI_AWARENESS_CONTEXT) = nullptr;
        DPI_AWARENESS_CONTEXT previous = nullptr;

        JUCE_DECLARE_NON_COPYABLE (ScopedDpiAwareness)
    };

    constexpr UINT zOrderFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;

    HWND toHwnd (void* h) noexcept    { return static_cast<HWND> (h); }

    bool isValid (void* h) noexcept   { return h != nullptr && IsWindow (toHwnd (h)) != FALSE; }

    HWND topLevelOf (juce::Component& component)
    {
        if (auto* peer = component.getPeer())
            if (auto h = toHwnd (peer->getNativeHandle()))
                return GetAncestor (h, GA_ROOT);

        return nullptr;
    }
}

void setRoundedRegion (void* hwnd, float logicalRadius, float scaleFactor)
{
    if (! isValid (hwnd))
        return;

    const auto h = toHwnd (hwnd);

    if (logicalRadius <= 0.0f)
    {
        SetWindowRgn (h, nullptr, TRUE);
        return;
    }

    RECT r {};

    {
        const ScopedDpiAwareness dpi (h);
        GetWindowRect (h, &r);
    }

    const auto w = (int) (r.right - r.left);
    const auto hgt = (int) (r.bottom - r.top);

    if (w <= 0 || hgt <= 0)
        return;

    const auto scale = scaleFactor > 0.0f ? scaleFactor : 1.0f;
    const auto radius = juce::jlimit (0, juce::jmin (w, hgt) / 2, juce::roundToInt (logicalRadius * scale));

    if (radius <= 0)
    {
        SetWindowRgn (h, nullptr, TRUE);
        return;
    }

    // CreateRoundRectRgn excludes the right and bottom edges, hence the +1. The ellipse size is the diameter.
    if (auto rgn = CreateRoundRectRgn (0, 0, w + 1, hgt + 1, radius * 2, radius * 2))
        if (SetWindowRgn (h, rgn, TRUE) == 0)
            DeleteObject (rgn);   // on success the system owns the region
}

void setRoundedRegionAt (void* hwnd, juce::Rectangle<int> rect, float logicalRadius, float scaleFactor)
{
    if (! isValid (hwnd))
        return;

    const auto scale = scaleFactor > 0.0f ? scaleFactor : 1.0f;
    const auto x = juce::roundToInt ((float) rect.getX() * scale), y = juce::roundToInt ((float) rect.getY() * scale);
    const auto r = juce::roundToInt ((float) rect.getRight() * scale), b = juce::roundToInt ((float) rect.getBottom() * scale);

    if (r <= x || b <= y)
        return;

    const auto radius = juce::jlimit (0, juce::jmin (r - x, b - y) / 2, juce::roundToInt (logicalRadius * scale));

    // Same construction as setRoundedRegion (+1: CreateRoundRectRgn excludes the right and bottom edges).
    if (auto rgn = CreateRoundRectRgn (x, y, r + 1, b + 1, radius * 2, radius * 2))
        if (SetWindowRgn (toHwnd (hwnd), rgn, TRUE) == 0)
            DeleteObject (rgn);
}

void raiseToTop (void* hwnd)
{
    if (isValid (hwnd))
        SetWindowPos (toHwnd (hwnd), HWND_TOP, 0, 0, 0, 0, zOrderFlags);
}

void lowerToBottom (void* hwnd)
{
    if (isValid (hwnd))
        SetWindowPos (toHwnd (hwnd), HWND_BOTTOM, 0, 0, 0, 0, zOrderFlags);
}

void placeAbove (void* hwnd, void* other)
{
    if (! isValid (hwnd) || ! isValid (other) || hwnd == other)
        return;

    const auto h = toHwnd (hwnd);
    const auto o = toHwnd (other);

    if (GetParent (h) != GetParent (o))
        return;

    // SetWindowPos inserts *below* hWndInsertAfter, so insert below the window that is currently above 'other'.
    const auto above = GetWindow (o, GW_HWNDPREV);

    if (above == h)
        return;   // already directly above

    SetWindowPos (h, above != nullptr ? above : HWND_TOP, 0, 0, 0, 0, zOrderFlags);
}

void makeChildStyle (void* hwnd)
{
    if (! isValid (hwnd))
        return;

    const auto h = toHwnd (hwnd);

    // Already embedded somewhere: leave it alone.
    if (GetAncestor (h, GA_PARENT) != GetDesktopWindow())
        return;

    const auto style = GetWindowLongPtr (h, GWL_STYLE);

    if ((style & WS_POPUP) != 0 || (style & WS_CHILD) == 0)
        SetWindowLongPtr (h, GWL_STYLE, (style & ~(LONG_PTR) WS_POPUP) | (LONG_PTR) WS_CHILD);
}

std::vector<void*> unembeddedPeerWindows()
{
    std::vector<void*> result;

    for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
        if (auto* peer = juce::ComponentPeer::getPeer (i))
            if (auto h = toHwnd (peer->getNativeHandle()); h != nullptr && GetAncestor (h, GA_PARENT) == GetDesktopWindow())
                result.push_back (h);

    return result;
}

void makeNewPeerWindowsChildStyle (const std::vector<void*>& before)
{
    for (auto* h : unembeddedPeerWindows())
        if (std::find (before.begin(), before.end(), h) == before.end()
            && IsWindowVisible (toHwnd (h)) == FALSE && GetWindow (toHwnd (h), GW_OWNER) == nullptr)
            makeChildStyle (h);
}

bool isSameOrDescendant (void* root, void* hwnd)
{
    if (root == nullptr || hwnd == nullptr)
        return false;

    return root == hwnd || IsChild (toHwnd (root), toHwnd (hwnd)) != FALSE;
}

void* getFocusWindow()
{
    return GetFocus();
}

bool hasLiveWindow (juce::Component& component)
{
    auto* peer = component.getPeer();
    return peer != nullptr && isValid (peer->getNativeHandle());
}

bool focusWindowIfInside (void* hwnd, juce::Component& root)
{
    auto* peer = root.getPeer();

    if (peer == nullptr || ! isValid (hwnd) || IsWindowVisible (toHwnd (hwnd)) == FALSE
        || ! isSameOrDescendant (peer->getNativeHandle(), hwnd))
        return false;

    if (GetFocus() != toHwnd (hwnd))
        SetFocus (toHwnd (hwnd));

    return GetFocus() == toHwnd (hwnd);
}

juce::Image captureWindowOnScreen (juce::Component& component)
{
    const auto top = topLevelOf (component);

    if (top == nullptr)
        return {};

    const ScopedDpiAwareness dpi (top);

    RECT r {};

    // The extended frame bounds exclude the invisible resize borders of top-level windows on Windows 10/11.
    if (FAILED (DwmGetWindowAttribute (top, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof (r))))
        GetWindowRect (top, &r);

    const auto w = (int) (r.right - r.left);
    const auto h = (int) (r.bottom - r.top);

    if (w <= 0 || h <= 0 || w > 16384 || h > 16384)
        return {};

    auto screenDC = GetDC (nullptr);

    if (screenDC == nullptr)
        return {};

    juce::Image result;
    auto memDC = CreateCompatibleDC (screenDC);

    BITMAPINFO bmi {};
    bmi.bmiHeader.biSize = sizeof (BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;   // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    auto dib = memDC != nullptr ? CreateDIBSection (screenDC, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;

    if (dib != nullptr && bits != nullptr)
    {
        auto old = SelectObject (memDC, dib);

        if (BitBlt (memDC, 0, 0, w, h, screenDC, r.left, r.top, SRCCOPY | CAPTUREBLT) != FALSE)
        {
            GdiFlush();
            result = juce::Image (juce::Image::ARGB, w, h, false);
            const juce::Image::BitmapData data (result, juce::Image::BitmapData::writeOnly);
            const auto* src = static_cast<const juce::uint8*> (bits);

            for (int y = 0; y < h; ++y)
            {
                const auto* row = src + (size_t) y * (size_t) w * 4;

                for (int x = 0; x < w; ++x)
                {
                    const auto* p = row + x * 4;   // B, G, R, (unused)
                    data.setPixelColour (x, y, juce::Colour (p[2], p[1], p[0]));
                }
            }
        }

        SelectObject (memDC, old);
    }

    if (dib != nullptr)    DeleteObject (dib);
    if (memDC != nullptr)  DeleteDC (memDC);
    ReleaseDC (nullptr, screenDC);

    return result;
}

void bringToForeground (juce::Component& component)
{
    const auto top = topLevelOf (component);

    if (top == nullptr)
        return;

    if (IsIconic (top))
        ShowWindow (top, SW_RESTORE);

    // Toggling TOPMOST raises the window even when the foreground lock refuses SetForegroundWindow.
    SetWindowPos (top, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetWindowPos (top, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    BringWindowToTop (top);
    SetForegroundWindow (top);
}

void* topLevelWindowOf (void* hwnd)
{
    return isValid (hwnd) ? GetAncestor (toHwnd (hwnd), GA_ROOT) : nullptr;
}

juce::Rectangle<int> getWindowBounds (void* hwnd)
{
    RECT r {};

    if (! isValid (hwnd) || GetWindowRect (toHwnd (hwnd), &r) == FALSE)
        return {};

    return juce::Desktop::getInstance().getDisplays()
        .physicalToLogical (juce::Rectangle<int>::leftTopRightBottom (r.left, r.top, r.right, r.bottom));
}

void setOwnerWindow (juce::Component& window, void* owner)
{
    const auto h = topLevelOf (window);
    const auto o = toHwnd (topLevelWindowOf (owner));

    // A window can't own itself, not even through others.
    for (auto w = o; w != nullptr; w = GetWindow (w, GW_OWNER))
        if (w == h)
            return;

    if (h == nullptr || GetWindow (h, GW_OWNER) == o)
        return;

    SetWindowLongPtr (h, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR> (o));

    // The new owner's level counts from the next change of the z-order on.
    const auto topmost = o != nullptr && (GetWindowLongPtr (o, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos (h, topmost ? HWND_TOPMOST : HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void* getOwnerWindow (juce::Component& window)
{
    const auto h = topLevelOf (window);
    return h != nullptr ? GetWindow (h, GW_OWNER) : nullptr;
}

bool isWindowVisible (juce::Component& component)
{
    auto* peer = component.getPeer();
    return peer != nullptr && IsWindowVisible (toHwnd (peer->getNativeHandle())) != FALSE;
}

void activateWindow (juce::Component& component)
{
    const auto top = topLevelOf (component);

    if (top == nullptr)
        return;

    if (IsIconic (top))
        ShowWindow (top, SW_RESTORE);

    // Also inside the host's window: some keep the plugin windows as children in it.
    for (auto h = toHwnd (component.getPeer()->getNativeHandle()); h != nullptr && h != top; h = GetAncestor (h, GA_PARENT))
        BringWindowToTop (h);

    SetWindowPos (top, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow (top);
}

//==============================================================================
struct PeerDestroyGuard::Impl : private juce::ComponentMovementWatcher
{
    Impl (juce::Component& c, std::function<void()> callback)
        : juce::ComponentMovementWatcher (&c), component (c), onDestroy (std::move (callback))
    {
        follow();
    }

    ~Impl() override
    {
        unsubclass();
    }

    void follow()
    {
        auto* peer = component.getPeer();
        const auto h = peer != nullptr ? static_cast<HWND> (peer->getNativeHandle()) : nullptr;

        if (h == hwnd)
            return;

        unsubclass();

        if (h != nullptr && SetWindowSubclass (h, &subclassProc, reinterpret_cast<UINT_PTR> (this),
                                               reinterpret_cast<DWORD_PTR> (this)))
            hwnd = h;
    }

    void unsubclass()
    {
        if (hwnd != nullptr && IsWindow (hwnd))
            RemoveWindowSubclass (hwnd, &subclassProc, reinterpret_cast<UINT_PTR> (this));

        hwnd = nullptr;
    }

    /** WM_DESTROY reaches the parent while its children still exist: take this module's JUCE peers (the embedded
        surfaces: frames, holders, overlays, toasts) out of the window before Windows destroys the whole tree. */
    void detachOurChildWindows()
    {
        std::vector<HWND> ours;

        for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
            if (auto* p = juce::ComponentPeer::getPeer (i))
                if (auto child = static_cast<HWND> (p->getNativeHandle()); child != nullptr && GetParent (child) == hwnd)
                    ours.push_back (child);

        // Same as HWNDComponent does when its peer goes away; it re-parents them if the component gets a new peer.
        for (auto child : ours)
        {
            ShowWindow (child, SW_HIDE);
            SetParent (child, nullptr);
        }
    }

    static LRESULT CALLBACK subclassProc (HWND h, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR ref)
    {
        if (msg == WM_DESTROY)
        {
            auto* self = reinterpret_cast<Impl*> (ref);

            if (self->hwnd == h)
            {
                self->detachOurChildWindows();
                self->unsubclass();

                if (self->onDestroy != nullptr)
                    self->onDestroy();
            }
        }

        return DefSubclassProc (h, msg, wParam, lParam);
    }

    void componentPeerChanged() override                        { follow(); }
    void componentVisibilityChanged() override                  { follow(); }
    void componentMovedOrResized (bool, bool) override          {}
    using juce::ComponentMovementWatcher::componentVisibilityChanged;
    using juce::ComponentMovementWatcher::componentMovedOrResized;

    juce::Component& component;
    std::function<void()> onDestroy;
    HWND hwnd = nullptr;
};

PeerDestroyGuard::PeerDestroyGuard (juce::Component& c, std::function<void()> onDestroy)
    : impl (std::make_unique<Impl> (c, std::move (onDestroy))) {}
PeerDestroyGuard::~PeerDestroyGuard() = default;

#else

struct PeerDestroyGuard::Impl {};
PeerDestroyGuard::PeerDestroyGuard (juce::Component&, std::function<void()>) : impl (std::make_unique<Impl>()) {}
PeerDestroyGuard::~PeerDestroyGuard() = default;

void setRoundedRegion (void*, float, float) {}
void setRoundedRegionAt (void*, juce::Rectangle<int>, float, float) {}
void raiseToTop (void*) {}
void lowerToBottom (void*) {}
void placeAbove (void*, void*) {}
void makeChildStyle (void*) {}
std::vector<void*> unembeddedPeerWindows() { return {}; }
void makeNewPeerWindowsChildStyle (const std::vector<void*>&) {}

bool isSameOrDescendant (void* root, void* hwnd)
{
    return root != nullptr && root == hwnd;
}

void* getFocusWindow() { return nullptr; }
bool hasLiveWindow (juce::Component& component) { return component.getPeer() != nullptr; }
bool focusWindowIfInside (void*, juce::Component&) { return false; }

juce::Image captureWindowOnScreen (juce::Component& component)
{
    if (auto* top = component.getTopLevelComponent())
        return top->createComponentSnapshot (top->getLocalBounds(), true);

    return {};
}

void bringToForeground (juce::Component& component)
{
    if (auto* top = component.getTopLevelComponent())
        top->toFront (true);
}

void* topLevelWindowOf (void* hwnd) { return hwnd; }
juce::Rectangle<int> getWindowBounds (void*) { return {}; }
void setOwnerWindow (juce::Component&, void*) {}
void* getOwnerWindow (juce::Component&) { return nullptr; }
bool isWindowVisible (juce::Component& component) { return component.isShowing(); }
void activateWindow (juce::Component& component) { bringToForeground (component); }

#endif

} // namespace tr::ui::native
