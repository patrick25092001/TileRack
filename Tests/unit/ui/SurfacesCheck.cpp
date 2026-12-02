// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// "--surfaces [outDir]": an interactive-free on-screen check of the native surface plumbing (EmbeddedSurface,
// NativeWindowing, InputHook) without the plugin: opens a window with two overlapping rounded surfaces, verifies
// regions / z-order / content bounds, drives the input hook with posted messages, captures screenshots and tears
// everything down. Not a TEST_CASE because it shows a window (run it by hand or from the integration task).

#include "framework/TestFramework.h"
#include "ui/EmbeddedSurface.h"
#include "ui/InputHook.h"
#include "ui/NativeWindowing.h"
#include "ui/Theme.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

#include <cstdio>

using namespace tr;
using namespace tr::ui;

#if JUCE_WINDOWS

namespace
{
    struct Card : public juce::Component
    {
        Card (juce::String n, juce::Colour c, Icon i) : name (std::move (n)), colour (c), icon (i) {}

        void paint (juce::Graphics& g) override
        {
            const Theme theme;
            g.fillAll (theme.surface);
            g.setColour (colour);
            g.fillRect (getLocalBounds().removeFromTop (26));
            g.setColour (theme.background);
            g.setFont (theme.font (13.0f, true));
            g.drawText (name, getLocalBounds().removeFromTop (26).reduced (10, 0), juce::Justification::centredLeft);
            drawIcon (g, icon, getLocalBounds().withTrimmedTop (26).toFloat().reduced (40.0f), colour, 2.0f);
        }

        void mouseDown (const juce::MouseEvent&) override   { ++mouseDowns; }

        juce::String name;
        juce::Colour colour;
        Icon icon;
        int mouseDowns = 0;
    };

    struct Desk : public juce::Component
    {
        void paint (juce::Graphics& g) override
        {
            const Theme theme;
            g.setGradientFill (juce::ColourGradient (theme.background, 0.0f, 0.0f,
                                                     juce::Colour (0xff1e2a3a), (float) getWidth(), (float) getHeight(), false));
            g.fillAll();

            for (auto* s : surfaces)
                if (s->isVisible())
                    drawGradientBorder (g, s->getBounds().toFloat(), 10.0f, 2.0f, theme.activeBorder.colours.size() > 1
                                                                                     ? theme.activeBorder
                                                                                     : cfg::Config().activeBorder);
        }

        std::vector<EmbeddedSurface*> surfaces;
    };

    struct RecordingHandler : public InputHook::Handler
    {
        bool hookKeyDown (int vk, int mods, bool isRepeat) override
        {
            ++keys; lastVk = vk; lastMods = mods; lastRepeat = isRepeat;
            return swallowKeys;
        }

        bool hookMouseDown (int button, int mods, juce::Point<int> screenPos) override
        {
            ++downs; lastButton = button; lastMods = mods; lastPos = screenPos;
            return swallowMouse;
        }

        bool hookMouseWheel (int wheelCode, int mods, juce::Point<int> screenPos, int wheelDelta) override
        {
            ++wheels; lastWheel = wheelCode; lastMods = mods; lastPos = screenPos; lastWheelDelta = wheelDelta;
            return true;
        }

        int keys = 0, downs = 0, wheels = 0;
        int lastVk = 0, lastMods = 0, lastButton = 0, lastWheel = 0, lastWheelDelta = 0;
        bool lastRepeat = false, swallowKeys = false, swallowMouse = false;
        juce::Point<int> lastPos;
    };

    int failures = 0;

    void expect (bool ok, const juce::String& what)
    {
        std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());

        if (! ok)
            ++failures;
    }

    void pump (int ms)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
    }

    void saveCapture (juce::Component& c, const juce::File& file)
    {
        const auto image = native::captureWindowOnScreen (c);
        expect (image.isValid(), "capture " + file.getFileName());

        if (! image.isValid())
            return;

        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat png;
        expect (out.openedOk() && png.writeImageToStream (image, out), "write " + file.getFullPathName());
    }

    bool regionContains (HWND h, int x, int y)
    {
        auto rgn = CreateRectRgn (0, 0, 0, 0);
        const auto type = GetWindowRgn (h, rgn);
        const auto inside = type != ERROR && type != NULLREGION && PtInRegion (rgn, x, y) != FALSE;
        DeleteObject (rgn);
        return inside;
    }

    HWND topChildOf (HWND parent)
    {
        return GetWindow (parent, GW_CHILD);   // first child = top of the z-order
    }
}

TEST_COMMAND ("--surfaces", "[outDir]  on-screen check of EmbeddedSurface / InputHook (opens a window briefly)")
{
    const auto outDir = args.isEmpty() ? juce::File::getCurrentWorkingDirectory()
                                       : juce::File::getCurrentWorkingDirectory().getChildFile (args[0]);
    outDir.createDirectory();

    const Theme theme;
    Card a ("A  surface", theme.accent, Icon::layoutDwindle), b ("B  surface", juce::Colour (0xff00ff99), Icon::gear);
    Card stray ("stray", theme.error, Icon::close);
    Desk desk;
    desk.setSize (640, 420);

    auto sa = std::make_unique<EmbeddedSurface> (a);
    auto sb = std::make_unique<EmbeddedSurface> (b);
    desk.surfaces = { sa.get(), sb.get() };
    desk.addAndMakeVisible (*sa);
    desk.addAndMakeVisible (*sb);
    sa->setBounds (40, 40, 320, 220);
    sb->setBounds (240, 150, 340, 230);
    sa->setCornerRadius (10.0f);
    sb->setCornerRadius (10.0f);

    juce::DocumentWindow window ("TileRack surfaces check", theme.background, juce::DocumentWindow::closeButton);
    window.setUsingNativeTitleBar (true);
    window.setContentNonOwned (&desk, true);
    window.centreWithSize (window.getWidth(), window.getHeight());
    window.setVisible (true);
    native::bringToForeground (window);
    pump (500);

    std::printf ("EmbeddedSurface\n");
    const auto ha = static_cast<HWND> (sa->getNativeHandle());
    const auto hb = static_cast<HWND> (sb->getNativeHandle());
    const auto deskHwnd = desk.getPeer() != nullptr ? static_cast<HWND> (desk.getPeer()->getNativeHandle()) : nullptr;

    expect (ha != nullptr && hb != nullptr && deskHwnd != nullptr, "native handles exist");

    if (ha == nullptr || hb == nullptr || deskHwnd == nullptr)
        return 1;

    expect (GetParent (ha) == deskHwnd && GetParent (hb) == deskHwnd, "surfaces are children of the editor window");
    expect ((GetWindowLongPtr (ha, GWL_STYLE) & WS_CHILD) != 0, "surface window is WS_CHILD");
    expect (IsWindowVisible (ha) != FALSE && IsWindowVisible (hb) != FALSE, "surface windows are visible");
    expect (a.isVisible() && b.isVisible(), "content components are visible");
    expect (a.getWidth() == 320 && a.getHeight() == 220, "content A follows the placeholder size ("
                                                          + a.getBounds().toString() + ")");
    expect (! regionContains (ha, 0, 0) && regionContains (ha, 20, 20) && regionContains (ha, 160, 0),
            "A has a rounded window region");

    sb->raiseToTop();
    pump (150);
    expect (topChildOf (deskHwnd) == hb, "raiseToTop puts B on top");
    saveCapture (desk, outDir.getChildFile ("surfaces_b_on_top.png"));

    sa->placeAbove (*sb);
    pump (150);
    expect (topChildOf (deskHwnd) == ha, "placeAbove (B) puts A directly above B");
    saveCapture (desk, outDir.getChildFile ("surfaces_a_on_top.png"));

    sa->lowerToBottom();
    pump (50);
    expect (GetWindow (deskHwnd, GW_CHILD) != ha, "lowerToBottom moves A down");

    // Resize: the region must follow the new physical size.
    sb->setBounds (240, 150, 300, 200);
    pump (150);
    expect (b.getWidth() == 300 && b.getHeight() == 200, "content B follows a resize (" + b.getBounds().toString() + ")");
    {
        RECT r {};
        GetWindowRect (hb, &r);
        const auto w = (int) (r.right - r.left);
        expect (! regionContains (hb, w - 1, 0) && regionContains (hb, w - 20, 20), "B's region follows the resize");
    }

    sb->setCornerRadius (0.0f);
    pump (50);
    expect (! regionContains (hb, 0, 0), "radius 0 removes the region (GetWindowRgn -> ERROR)");
    sb->setCornerRadius (10.0f);

    // Hide / show.
    sb->setVisible (false);
    pump (50);
    expect (IsWindowVisible (hb) == FALSE, "hiding the placeholder hides the window");
    sb->setVisible (true);
    pump (50);
    expect (IsWindowVisible (hb) != FALSE, "showing the placeholder shows the window");

    std::printf ("InputHook\n");
    {
        RecordingHandler handler;
        InputHook hook (desk, handler);

        stray.setSize (120, 80);
        stray.addToDesktop (0);
        const auto strayHwnd = static_cast<HWND> (stray.getPeer()->getNativeHandle());

        // Swallowed keys: an unswallowed key would be offered again when JUCE forwards it to the parent window
        // (also inside root), see the last key check.
        handler.swallowKeys = true;
        PostMessage (ha, WM_KEYDOWN, VK_F7, 1);
        pump (100);
        expect (handler.keys == 1 && handler.lastVk == VK_F7 && ! handler.lastRepeat,
                "key down inside root reaches the handler (keys " + juce::String (handler.keys) + ", vk "
                    + juce::String (handler.lastVk) + ")");

        PostMessage (ha, WM_KEYDOWN, VK_F7, (LPARAM) (1 | (1 << 30)));
        pump (100);
        expect (handler.keys == 2 && handler.lastRepeat, "repeat flag from lParam bit 30");

        PostMessage (strayHwnd, WM_KEYDOWN, VK_F7, 1);
        pump (100);
        expect (handler.keys == 2, "windows outside root are ignored");

        PostMessage (ha, WM_KEYDOWN, VK_SHIFT, 1);
        pump (50);
        expect (handler.keys == 2, "modifier keys alone are not offered");

        // Mouse: not swallowed -> the content still gets it; swallowed -> it doesn't.
        const auto physical = juce::Point<int> (30, 50);
        PostMessage (ha, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (physical.x, physical.y));
        PostMessage (ha, WM_LBUTTONUP, 0, MAKELPARAM (physical.x, physical.y));
        pump (150);
        expect (handler.downs == 1 && handler.lastButton == cfg::kKeyMouseLeft, "mouse down reaches the handler");
        expect (a.mouseDowns == 1, "unswallowed click reaches the content (" + juce::String (a.mouseDowns) + ")");

        const auto scale = a.getPeer() != nullptr ? (float) a.getPeer()->getPlatformScaleFactor() : 1.0f;
        const auto expected = a.localPointToGlobal (physical.toFloat() / scale).roundToInt();
        expect (handler.lastPos.getDistanceFrom (expected) <= 2,
                "mouse position is logical screen coords (" + handler.lastPos.toString() + " vs " + expected.toString() + ")");

        handler.swallowMouse = true;
        PostMessage (ha, WM_RBUTTONDBLCLK, MK_RBUTTON, MAKELPARAM (physical.x, physical.y));
        PostMessage (ha, WM_RBUTTONUP, 0, MAKELPARAM (physical.x, physical.y));
        PostMessage (ha, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM (physical.x, physical.y));
        PostMessage (ha, WM_LBUTTONUP, 0, MAKELPARAM (physical.x, physical.y));
        pump (150);
        expect (handler.downs == 3 && handler.lastButton == cfg::kKeyMouseLeft, "double-click variants are offered too");
        expect (a.mouseDowns == 1, "swallowed clicks never reach the content (" + juce::String (a.mouseDowns) + ")");

        POINT screen { 0, 0 };
        ClientToScreen (ha, &screen);
        PostMessage (ha, WM_MOUSEWHEEL, MAKEWPARAM (0, WHEEL_DELTA), MAKELPARAM (screen.x + 10, screen.y + 10));
        PostMessage (ha, WM_MOUSEWHEEL, MAKEWPARAM (0, (WORD) (short) -WHEEL_DELTA), MAKELPARAM (screen.x + 10, screen.y + 10));
        pump (100);
        expect (handler.wheels == 2 && handler.lastWheel == cfg::kKeyWheelDown, "wheel up/down reach the handler");

        {
            RecordingHandler second;
            second.swallowKeys = true;
            InputHook nested (desk, second);
            PostMessage (ha, WM_KEYDOWN, VK_F8, 1);
            pump (100);
            expect (second.keys == 1 && handler.keys == 2, "the most recently registered root wins");
        }

        PostMessage (ha, WM_KEYDOWN, VK_F9, 1);
        pump (100);
        expect (handler.keys == 3 && handler.lastVk == VK_F9, "unregistering one root keeps the hook for the others");

        // Not swallowed: JUCE's peer re-posts unused keys to its parent window (inside root too); the hook must
        // not offer that copy again.
        handler.swallowKeys = false;
        PostMessage (ha, WM_KEYDOWN, VK_F10, 1);
        pump (100);
        expect (handler.keys == 4 && handler.lastVk == VK_F10,
                "unswallowed key is offered exactly once (" + juce::String (handler.keys - 3) + ")");

        PostMessage (ha, WM_KEYDOWN, VK_F10, 1);
        pump (100);
        expect (handler.keys == 5, "the same key pressed again is offered again");

        stray.removeFromDesktop();
    }

    std::printf ("Teardown\n");
    desk.surfaces.clear();
    sb.reset();
    sa.reset();
    pump (100);
    expect (! a.isOnDesktop() && ! b.isOnDesktop(), "contents left the desktop");
    expect (IsWindow (ha) == FALSE && IsWindow (hb) == FALSE, "surface windows were destroyed");

    window.setVisible (false);
    window.clearContentComponent();
    pump (50);

    std::printf ("%s: %d failure(s); screenshots in %s\n", failures == 0 ? "PASS" : "FAIL", failures,
                 outDir.getFullPathName().toRawUTF8());
    return failures == 0 ? 0 : 1;
}

#endif
