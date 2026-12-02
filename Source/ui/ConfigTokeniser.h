// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Syntax colouring for tilerack.conf (Hyprland config syntax, docs/SPEC.md 4.1) in the config panel.

#include "Theme.h"
#include <juce_gui_extra/juce_gui_extra.h>

namespace tr::ui
{

class HyprConfTokeniser : public juce::CodeTokeniser
{
public:
    enum TokenType
    {
        tokenPlain = 0,
        tokenComment,
        tokenKeyword,           // bind*, unbind, windowrule*, exec-once, bezier, animation, source ...
        tokenSection,           // "general" in "general {"
        tokenKey,               // "gaps_in" / "general:gaps_in" before '='
        tokenVariable,          // $mainMod
        tokenNumber,            // 5, -40, 0.75, 45deg, 87%
        tokenColour,            // rgba(33ccffee), rgb(...), 0xee33ccff
        tokenPunctuation,       // { } = , ( )
        tokenBoolean,           // true/false/yes/no/on/off
        tokenDispatcher,        // the dispatcher field of a bind, animation names, exec-once dispatchers
        tokenModifier,          // SHIFT / CTRL / ALT / SUPER in a bind's first field
        tokenBindKey,           // the key field of a bind
        numTokenTypes
    };

    HyprConfTokeniser() = default;

    int readNextToken (juce::CodeDocument::Iterator&) override;
    juce::CodeEditorComponent::ColourScheme getDefaultColourScheme() override;

    /** Scheme matching the TileRack theme (accent colours from the config). */
    static juce::CodeEditorComponent::ColourScheme makeColourScheme (const Theme&);

    /** For tests / other callers: classify a whole line into (start, length, type) runs. */
    struct Run
    {
        int start = 0, length = 0, type = tokenPlain;
    };
    static std::vector<Run> tokeniseLine (const juce::String& line);

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HyprConfTokeniser)
};

} // namespace tr::ui
