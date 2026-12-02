// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "ConfigTokeniser.h"

namespace tr::ui
{

namespace
{

struct Token
{
    int length = 1;
    int type = HyprConfTokeniser::tokenPlain;
};

bool isSpace (juce::juce_wchar c) noexcept        { return c == ' ' || c == '\t'; }
bool isDigit (juce::juce_wchar c) noexcept        { return c >= '0' && c <= '9'; }
bool isHex (juce::juce_wchar c) noexcept          { return isDigit (c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isLetter (juce::juce_wchar c) noexcept       { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

bool isWordChar (juce::juce_wchar c) noexcept
{
    return isLetter (c) || isDigit (c) || c == '_' || c == '.' || c == ':' || c == '-';
}

bool isKeyword (const juce::String& lw)
{
    if (lw.startsWith ("bind") && lw.containsOnly ("abcdefghijklmnopqrstuvwxyz"))
        return true;

    static const juce::StringArray words { "unbind", "windowrule", "windowrulev2", "layerrule", "exec", "exec-once",
                                           "execr", "execr-once", "exec-shutdown", "bezier", "animation", "source",
                                           "monitor", "env", "workspace", "plugin", "permission", "device" };
    return words.contains (lw);
}

bool isBoolean (const juce::String& lw)
{
    return lw == "true" || lw == "false" || lw == "yes" || lw == "no" || lw == "on" || lw == "off";
}

bool isModifierName (const juce::String& lw)
{
    static const juce::StringArray mods { "shift", "ctrl", "control", "alt", "mod1", "super", "win", "mod4", "logo" };

    juce::StringArray parts;
    parts.addTokens (lw, " _+", {});
    parts.removeEmptyStrings();

    if (parts.isEmpty())
        return false;

    for (auto& p : parts)
        if (! mods.contains (p))
            return false;

    return true;
}

/** What a value token means in the context of its line (bind fields, animation names, ...). */
int contextualType (const juce::String& line, int index, const juce::String& word, int fallback)
{
    const auto prefix = line.substring (0, index);
    const auto lineKey = prefix.upToFirstOccurrenceOf ("=", false, false).trim().toLowerCase();
    const auto valuePrefix = prefix.fromFirstOccurrenceOf ("=", false, false);
    const auto field = valuePrefix.retainCharacters (",").length();
    const auto atFieldStart = valuePrefix.fromLastOccurrenceOf (",", false, false).trim().isEmpty();
    const auto lw = word.toLowerCase();

    if (lineKey.startsWith ("bind") && lineKey.containsOnly ("abcdefghijklmnopqrstuvwxyz"))
    {
        // bindd has a description field before the dispatcher
        const auto dispatcherField = lineKey.substring (4).containsChar ('d') ? 3 : 2;

        if (field == 0)                   return isModifierName (lw) ? HyprConfTokeniser::tokenModifier : fallback;
        if (field == 1)                   return HyprConfTokeniser::tokenBindKey;
        if (field == dispatcherField)     return atFieldStart ? HyprConfTokeniser::tokenDispatcher : fallback;
        return fallback;
    }

    if (lineKey == "unbind")
    {
        if (field == 0)                   return isModifierName (lw) ? HyprConfTokeniser::tokenModifier : fallback;
        if (field == 1)                   return HyprConfTokeniser::tokenBindKey;
        return fallback;
    }

    if ((lineKey == "animation" || lineKey == "bezier") && field == 0 && atFieldStart)
        return HyprConfTokeniser::tokenDispatcher;

    if (lineKey.startsWith ("exec") && valuePrefix.trim().isEmpty())
        return HyprConfTokeniser::tokenDispatcher;

    if (lineKey.startsWith ("windowrule") && field == 0 && atFieldStart)
        return HyprConfTokeniser::tokenDispatcher;

    return fallback;
}

Token classifyAt (const juce::String& line, int i)
{
    const auto len = line.length();
    const auto c = line[i];
    const auto next = i + 1 < len ? line[i + 1] : (juce::juce_wchar) 0;

    if (isSpace (c))
    {
        auto j = i + 1;

        while (j < len && isSpace (line[j]))
            ++j;

        return { j - i, HyprConfTokeniser::tokenPlain };
    }

    const auto prefix = line.substring (0, i);

    if (c == '#')
    {
        // A line starting with '#' is a comment; elsewhere "##" is an escaped literal '#'.
        if (prefix.trim().isEmpty() || next != '#')
            return { len - i, HyprConfTokeniser::tokenComment };

        return { 2, HyprConfTokeniser::tokenPlain };
    }

    if (c == '$')
    {
        auto j = i + 1;

        while (j < len && (isLetter (line[j]) || isDigit (line[j]) || line[j] == '_'))
            ++j;

        return { j - i, HyprConfTokeniser::tokenVariable };
    }

    if (c == '{' || c == '}' || c == '=' || c == ',' || c == '(' || c == ')')
        return { 1, HyprConfTokeniser::tokenPunctuation };

    const auto inValue = prefix.containsChar ('=');

    if (isLetter (c) || c == '_')
    {
        auto j = i + 1;

        while (j < len && isWordChar (line[j]))
            ++j;

        const auto word = line.substring (i, j);
        const auto lw = word.toLowerCase();

        if (! inValue)
        {
            auto k = j;

            while (k < len && isSpace (line[k]))
                ++k;

            const auto after = k < len ? line[k] : (juce::juce_wchar) 0;

            if (after == '=')
                return { j - i, isKeyword (lw) ? HyprConfTokeniser::tokenKeyword : HyprConfTokeniser::tokenKey };

            if (after == '{')
                return { j - i, HyprConfTokeniser::tokenSection };

            return { j - i, HyprConfTokeniser::tokenPlain };
        }

        if ((lw == "rgba" || lw == "rgb") && j < len && line[j] == '(')
        {
            auto close = line.indexOfChar (j, ')');
            return { (close < 0 ? len : close + 1) - i, HyprConfTokeniser::tokenColour };
        }

        if (isBoolean (lw))
            return { j - i, contextualType (line, i, word, HyprConfTokeniser::tokenBoolean) };

        return { j - i, contextualType (line, i, word, HyprConfTokeniser::tokenPlain) };
    }

    if (inValue && (isDigit (c) || ((c == '-' || c == '+' || c == '.') && isDigit (next))))
    {
        if (c == '0' && (next == 'x' || next == 'X'))
        {
            auto j = i + 2;

            while (j < len && isHex (line[j]))
                ++j;

            return { j - i, j - i >= 8 ? HyprConfTokeniser::tokenColour : HyprConfTokeniser::tokenNumber };
        }

        auto j = i + 1;

        while (j < len && (isDigit (line[j]) || isLetter (line[j]) || line[j] == '.' || line[j] == '%'))
            ++j;

        const auto word = line.substring (i, j);
        return { j - i, contextualType (line, i, word, HyprConfTokeniser::tokenNumber) };
    }

    return { 1, HyprConfTokeniser::tokenPlain };
}

} // namespace

//==============================================================================
std::vector<HyprConfTokeniser::Run> HyprConfTokeniser::tokeniseLine (const juce::String& line)
{
    std::vector<Run> runs;

    for (int i = 0; i < line.length();)
    {
        const auto t = classifyAt (line, i);
        const auto n = juce::jmax (1, t.length);
        runs.push_back ({ i, n, t.type });
        i += n;
    }

    return runs;
}

int HyprConfTokeniser::readNextToken (juce::CodeDocument::Iterator& source)
{
    const auto c = source.peekNextChar();

    if (c == 0 || c == '\r' || c == '\n')
    {
        source.skip();
        return tokenPlain;
    }

    // The token's meaning depends on its line (key vs value, bind fields), so look at the whole line.
    auto it = source;
    it.skipToStartOfLine();

    juce::String line;
    int index = 0;

    while (! it.isEOF())
    {
        const auto ch = it.peekNextChar();

        if (ch == '\r' || ch == '\n' || ch == 0)
            break;

        if (it.getPosition() == source.getPosition())
            index = line.length();

        line += it.nextChar();
    }

    const auto token = classifyAt (line, index);

    for (int i = juce::jmax (1, token.length); --i >= 0;)
        source.skip();

    return token.type;
}

juce::CodeEditorComponent::ColourScheme HyprConfTokeniser::getDefaultColourScheme()
{
    return makeColourScheme (Theme());
}

juce::CodeEditorComponent::ColourScheme HyprConfTokeniser::makeColourScheme (const Theme& theme)
{
    // catppuccin mocha accents; sections and keys follow the config's own accent colours
    juce::CodeEditorComponent::ColourScheme cs;

    struct Entry { const char* name; juce::Colour colour; };

    const Entry entries[]
    {
        { "Plain",       theme.text },
        { "Comment",     theme.textFaint },
        { "Keyword",     juce::Colour (0xffcba6f7) },   // mauve
        { "Section",     theme.accent },
        { "Key",         juce::Colour (0xff89b4fa) },   // blue
        { "Variable",    juce::Colour (0xfff5c2e7) },   // pink
        { "Number",      juce::Colour (0xfffab387) },   // peach
        { "Colour",      juce::Colour (0xffa6e3a1) },   // green
        { "Punctuation", juce::Colour (0xff9399b2) },   // overlay2
        { "Boolean",     juce::Colour (0xfffab387) },
        { "Dispatcher",  theme.accent2 },
        { "Modifier",    juce::Colour (0xfff9e2af) },   // yellow
        { "BindKey",     juce::Colour (0xff94e2d5) },   // teal
    };

    static_assert (std::size (entries) == (size_t) numTokenTypes);

    for (auto& e : entries)
        cs.set (e.name, e.colour);

    return cs;
}

} // namespace tr::ui
