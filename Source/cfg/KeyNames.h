// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Key and modifier names used by binds (docs/SPEC.md 4.3). Key codes are Windows virtual-key codes (also on other
// platforms, where the input layer translates), plus the pseudo codes in Config.h for mouse buttons and the wheel.

#include <juce_core/juce_core.h>

namespace tr::cfg
{

/** Case-insensitive. Letters A-Z, digits 0-9, F1-F24, RETURN/ENTER, SPACE, TAB, ESCAPE/ESC, BACKSPACE, DELETE,
    INSERT, HOME, END, PRIOR/PAGE_UP, NEXT/PAGE_DOWN, left/right/up/down, comma, period, minus, equal/plus, slash,
    backslash, semicolon, apostrophe, grave, bracketleft, bracketright, KP_0..KP_9, KP_Add, KP_Subtract,
    KP_Multiply, KP_Divide, KP_Enter, mouse:272/273/274, mouse_up, mouse_down, "code:NN" (raw VK, decimal).
    Returns 0 for unknown names. */
int parseKeyName (const juce::String& name);

/** Display name for the help overlay ("Q", "Enter", "Left", "LMB", "Wheel up"). */
juce::String keyCodeToDisplayName (int keyCode);

/** "SUPER SHIFT", "ALT_CTRL", "CTRL+ALT", "" (none). Names: SHIFT, CTRL/CONTROL, ALT/MOD1, SUPER/WIN/MOD4/LOGO.
    Sets ok = false if any token is unknown. */
int parseModifiers (const juce::String& text, bool& ok);

/** "ALT + SHIFT" style for display. */
juce::String modifiersToDisplayString (int mods);

} // namespace tr::cfg
