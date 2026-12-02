// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// fzf-like subsequence matching for the launcher (docs/SPEC.md 6.3).

#include <juce_core/juce_core.h>
#include <vector>

namespace tr::util
{

struct FuzzyResult
{
    bool matched = false;
    int score = 0;                    // higher is better; only comparable for the same pattern
    std::vector<int> positions;       // matched character indices in text (for highlighting)
};

/** Case-insensitive subsequence match. Empty pattern matches everything with score 0. Bonuses: match at the start
    of the text or of a word (after space, '-', '_', '.', or a lower->upper case change), consecutive matches,
    exact-case; penalty for gaps. A pattern with spaces matches each space-separated term independently (all must
    match, scores add up). */
FuzzyResult fuzzyMatch (const juce::String& pattern, const juce::String& text);

} // namespace tr::util
