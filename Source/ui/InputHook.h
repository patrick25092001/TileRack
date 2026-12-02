// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Keyboard/mouse binds that work while a hosted plugin has keyboard focus (docs/SPEC.md 8.7).
//
// Windows: a thread-local WH_GETMESSAGE hook on the message thread sees every key/mouse message before the host's
// message loop dispatches (or accelerator-translates) it - as long as it is the newest hook of the thread: hooks
// installed later (hosted JUCE plugins have one) run first, so the editor calls bringToFront() after it adds a
// plugin window. Handlers only decide whether to swallow; anything that can delete windows or unload a plugin must
// be deferred until the hook returned (a plugin's hook may be on the stack below ours). Messages aimed at windows
// inside 'root' (our editor and
// every native child: frames, hosted plugin views, overlays) are offered to the handler; swallowed ones become
// WM_NULL. One process-wide hook serves all registered roots. Swallowing a key that was pressed with ALT also
// swallows the following ALT key-up, so Windows doesn't enter menu mode.
//
// Other platforms: no hook (the editor falls back to JUCE key events).

#include <juce_gui_basics/juce_gui_basics.h>

namespace tr::ui
{

class InputHook
{
public:
    struct Handler
    {
        virtual ~Handler() = default;
        /** vk = Windows virtual-key code, mods = cfg::Mod mask. Return true to swallow. */
        virtual bool hookKeyDown (int vk, int mods, bool isRepeat) = 0;
        /** button = cfg::kKeyMouseLeft/Right/Middle; logical screen coordinates. Called for EVERY button press
            inside root (used for click-to-focus too). Return true to swallow (mod+drag binds). */
        virtual bool hookMouseDown (int button, int mods, juce::Point<int> screenPos) = 0;
        /** wheelCode = cfg::kKeyWheelUp / kKeyWheelDown, wheelDelta = the raw delta (WHEEL_DELTA = 120 per notch;
            touchpads and smooth wheels send smaller steps). Return true to swallow. */
        virtual bool hookMouseWheel (int wheelCode, int mods, juce::Point<int> screenPos, int wheelDelta) = 0;
    };

    /** root must have a peer by the time messages arrive (registration is lazy: the native handle is looked up on
        every message, so creating this before the editor is on screen is fine). */
    InputHook (juce::Component& root, Handler&);
    ~InputHook();

    /** Puts the (shared) hook back at the head of the thread's hook chain, ahead of hooks that hosted plugins
        installed since. Deferred (and repeated once a little later): safe to call from anywhere. */
    void bringToFront();

    /** cfg::Mod mask of the modifier keys held right now (GetKeyState / ModifierKeys elsewhere). */
    static int getCurrentModifiers();
    /** Physical button state (GetAsyncKeyState) - used to track mod+drag without mouse capture. */
    static bool isMouseButtonDown (int button);
    /** Logical screen coordinates of the mouse. */
    static juce::Point<int> getMouseScreenPosition();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InputHook)
};

} // namespace tr::ui
