// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "KeyNames.h"
#include "Config.h"

namespace tr::cfg
{

namespace
{
    struct NamedKey
    {
        const char* name;
        int code;
    };

    // Windows virtual-key codes. The first entry for a code is the canonical config name.
    constexpr NamedKey namedKeys[] =
    {
        { "RETURN", 0x0D },       { "ENTER", 0x0D },        { "KP_Enter", 0x0D },
        { "SPACE", 0x20 },        { "TAB", 0x09 },
        { "ESCAPE", 0x1B },       { "ESC", 0x1B },
        { "BACKSPACE", 0x08 },
        { "DELETE", 0x2E },       { "DEL", 0x2E },
        { "INSERT", 0x2D },       { "INS", 0x2D },
        { "HOME", 0x24 },         { "END", 0x23 },
        { "PRIOR", 0x21 },        { "PAGE_UP", 0x21 },      { "PAGEUP", 0x21 },       { "PGUP", 0x21 },
        { "NEXT", 0x22 },         { "PAGE_DOWN", 0x22 },    { "PAGEDOWN", 0x22 },     { "PGDN", 0x22 },
        { "left", 0x25 },         { "up", 0x26 },           { "right", 0x27 },        { "down", 0x28 },
        { "comma", 0xBC },        { "period", 0xBE },       { "minus", 0xBD },
        { "equal", 0xBB },        { "plus", 0xBB },
        { "slash", 0xBF },        { "backslash", 0xDC },    { "semicolon", 0xBA },
        { "apostrophe", 0xDE },   { "grave", 0xC0 },
        { "bracketleft", 0xDB },  { "bracketright", 0xDD },
        { "KP_Multiply", 0x6A },  { "KP_Add", 0x6B },       { "KP_Subtract", 0x6D },
        { "KP_Decimal", 0x6E },   { "KP_Divide", 0x6F },
        { "PAUSE", 0x13 },        { "PRINT", 0x2C },
        { "mouse:272", kKeyMouseLeft },
        { "mouse:273", kKeyMouseRight },
        { "mouse:274", kKeyMouseMiddle },
        { "mouse_down", kKeyWheelDown },
        { "mouse_up", kKeyWheelUp },
        // single-character spellings of the punctuation keys
        { ",", 0xBC }, { ".", 0xBE }, { "-", 0xBD }, { "=", 0xBB }, { "/", 0xBF }, { "\\", 0xDC }, { ";", 0xBA },
        { "'", 0xDE }, { "`", 0xC0 }, { "[", 0xDB }, { "]", 0xDD },
        // display names (keyCodeToDisplayName) parse back too
        { "Num *", 0x6A }, { "Num +", 0x6B }, { "Num -", 0x6D }, { "Num .", 0x6E }, { "Num /", 0x6F },
        { "LMB", kKeyMouseLeft }, { "RMB", kKeyMouseRight }, { "MMB", kKeyMouseMiddle },
        { "Wheel down", kKeyWheelDown }, { "Wheel up", kKeyWheelUp }
    };

    bool isAllDigits (const juce::String& s)
    {
        return s.isNotEmpty() && s.containsOnly ("0123456789");
    }
}

int parseKeyName (const juce::String& nameIn)
{
    const auto name = nameIn.trim();

    if (name.isEmpty())
        return 0;

    // A-Z and 0-9
    if (name.length() == 1)
    {
        const auto c = juce::CharacterFunctions::toUpperCase (name[0]);

        if (c >= 'A' && c <= 'Z')
            return (int) c;

        if (c >= '0' && c <= '9')
            return (int) c;
    }

    // F1..F24
    if ((name[0] == 'F' || name[0] == 'f') && isAllDigits (name.substring (1)))
    {
        const auto n = name.substring (1).getIntValue();

        if (n >= 1 && n <= 24)
            return 0x70 + n - 1;

        return 0;
    }

    // KP_0..KP_9 (and the display form "Num 0")
    if (name.startsWithIgnoreCase ("KP_") && name.length() == 4 && juce::CharacterFunctions::isDigit (name[3]))
        return 0x60 + (int) (name[3] - '0');

    if (name.startsWithIgnoreCase ("Num ") && name.length() == 5 && juce::CharacterFunctions::isDigit (name[4]))
        return 0x60 + (int) (name[4] - '0');

    // code:NN (raw virtual-key code, decimal)
    if (name.startsWithIgnoreCase ("code:"))
    {
        const auto digits = name.substring (5).trim();

        if (! isAllDigits (digits))
            return 0;

        const auto code = digits.getIntValue();
        return (code > 0 && code < 256) ? code : 0;
    }

    for (const auto& k : namedKeys)
        if (name.equalsIgnoreCase (k.name))
            return k.code;

    return 0;
}

juce::String keyCodeToDisplayName (int keyCode)
{
    if ((keyCode >= 'A' && keyCode <= 'Z') || (keyCode >= '0' && keyCode <= '9'))
        return juce::String::charToString ((juce::juce_wchar) keyCode);

    if (keyCode >= 0x70 && keyCode <= 0x87)
        return "F" + juce::String (keyCode - 0x70 + 1);

    if (keyCode >= 0x60 && keyCode <= 0x69)
        return "Num " + juce::String (keyCode - 0x60);

    switch (keyCode)
    {
        case 0x0D:              return "Enter";
        case 0x20:              return "Space";
        case 0x09:              return "Tab";
        case 0x1B:              return "Esc";
        case 0x08:              return "Backspace";
        case 0x2E:              return "Delete";
        case 0x2D:              return "Insert";
        case 0x24:              return "Home";
        case 0x23:              return "End";
        case 0x21:              return "PgUp";
        case 0x22:              return "PgDn";
        case 0x25:              return "Left";
        case 0x26:              return "Up";
        case 0x27:              return "Right";
        case 0x28:              return "Down";
        case 0xBC:              return ",";
        case 0xBE:              return ".";
        case 0xBD:              return "-";
        case 0xBB:              return "=";
        case 0xBF:              return "/";
        case 0xDC:              return "\\";
        case 0xBA:              return ";";
        case 0xDE:              return "'";
        case 0xC0:              return "`";
        case 0xDB:              return "[";
        case 0xDD:              return "]";
        case 0x6A:              return "Num *";
        case 0x6B:              return "Num +";
        case 0x6D:              return "Num -";
        case 0x6E:              return "Num .";
        case 0x6F:              return "Num /";
        case 0x13:              return "Pause";
        case 0x2C:              return "Print";
        case kKeyMouseLeft:     return "LMB";
        case kKeyMouseRight:    return "RMB";
        case kKeyMouseMiddle:   return "MMB";
        case kKeyWheelDown:     return "Wheel down";
        case kKeyWheelUp:       return "Wheel up";
        default:                break;
    }

    return keyCode > 0 ? "code:" + juce::String (keyCode) : juce::String();
}

int parseModifiers (const juce::String& text, bool& ok)
{
    ok = true;
    int mods = 0;

    juce::StringArray tokens;
    tokens.addTokens (text, " \t_+", {});
    tokens.removeEmptyStrings();

    for (auto& token : tokens)
    {
        const auto t = token.toUpperCase();

        if (t == "SHIFT")
            mods |= modShift;
        else if (t == "CTRL" || t == "CONTROL")
            mods |= modCtrl;
        else if (t == "ALT" || t == "MOD1")
            mods |= modAlt;
        else if (t == "SUPER" || t == "WIN" || t == "MOD4" || t == "LOGO")
            mods |= modSuper;
        else
            ok = false;
    }

    return mods;
}

juce::String modifiersToDisplayString (int mods)
{
    juce::StringArray parts;

    if (mods & modSuper)  parts.add ("SUPER");
    if (mods & modCtrl)   parts.add ("CTRL");
    if (mods & modAlt)    parts.add ("ALT");
    if (mods & modShift)  parts.add ("SHIFT");

    return parts.joinIntoString (" + ");
}

} // namespace tr::cfg
