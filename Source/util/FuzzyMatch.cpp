// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "FuzzyMatch.h"

#include <algorithm>
#include <limits>

namespace tr::util
{

namespace
{
    constexpr int kScoreMatch        = 16;
    constexpr int kBonusStart        = 10;   // first character of the text
    constexpr int kBonusBoundary     = 8;    // after a separator
    constexpr int kBonusCamel        = 7;    // lower -> upper case change
    constexpr int kBonusDigitLetter  = 6;    // letter <-> digit change ("Pro-C3", "Serum2")
    constexpr int kBonusConsecutive  = 5;
    constexpr int kBonusExactCase    = 1;
    constexpr int kFirstCharBonusMul = 2;    // boundary bonuses count double for the first pattern character
    constexpr int kPenaltyGapStart   = 3;
    constexpr int kPenaltyGapExtend  = 1;
    constexpr int kPenaltyGapMax     = 8;    // capped, so a word start far away still beats a nearby mid-word letter
    constexpr int kNoMatch           = std::numeric_limits<int>::min() / 2;

    bool isSeparator (juce::juce_wchar c)
    {
        return c == ' ' || c == '-' || c == '_' || c == '.' || c == '/' || c == '\\' || c == '(' || c == ')'
            || c == '[' || c == ']' || c == ':' || c == ',' || c == '+' || c == '&' || c == '\t';
    }

    int positionBonus (const std::vector<juce::juce_wchar>& text, size_t i)
    {
        if (i == 0)
            return kBonusStart;

        const auto prev = text[i - 1];
        const auto c = text[i];

        if (isSeparator (prev))
            return kBonusBoundary;

        if (juce::CharacterFunctions::isLowerCase (prev) && juce::CharacterFunctions::isUpperCase (c))
            return kBonusCamel;

        const bool prevDigit = juce::CharacterFunctions::isDigit (prev);
        const bool curDigit = juce::CharacterFunctions::isDigit (c);

        if (prevDigit != curDigit && juce::CharacterFunctions::isLetterOrDigit (prev)
             && juce::CharacterFunctions::isLetterOrDigit (c))
            return kBonusDigitLetter;

        return 0;
    }

    std::vector<juce::juce_wchar> toChars (const juce::String& s)
    {
        std::vector<juce::juce_wchar> chars;
        chars.reserve ((size_t) s.length());

        for (auto p = s.getCharPointer(); ! p.isEmpty(); ++p)
            chars.push_back (*p);

        return chars;
    }

    /** Best alignment of one term (no spaces) in text: dynamic programming over (pattern index, text index). */
    FuzzyResult matchTerm (const std::vector<juce::juce_wchar>& term, const std::vector<juce::juce_wchar>& text,
                           const std::vector<juce::juce_wchar>& lowerText, const std::vector<int>& bonus)
    {
        FuzzyResult result;
        const auto m = term.size();
        const auto n = text.size();

        if (m == 0)
        {
            result.matched = true;
            return result;
        }

        if (m > n)
            return result;

        std::vector<juce::juce_wchar> lowerTerm (m);

        for (size_t j = 0; j < m; ++j)
            lowerTerm[j] = juce::CharacterFunctions::toLowerCase (term[j]);

        // Quick reject: is it a subsequence at all?
        {
            size_t j = 0;

            for (size_t i = 0; i < n && j < m; ++i)
                if (lowerText[i] == lowerTerm[j])
                    ++j;

            if (j < m)
                return result;
        }

        // score[j][i] = best score with term[j] matched at text[i]; from[j][i] = text index of term[j-1].
        std::vector<std::vector<int>> score (m, std::vector<int> (n, kNoMatch));
        std::vector<std::vector<int>> from (m, std::vector<int> (n, -1));

        for (size_t j = 0; j < m; ++j)
        {
            for (size_t i = j; i < n; ++i)
            {
                if (lowerText[i] != lowerTerm[j])
                    continue;

                const int charScore = kScoreMatch + (text[i] == term[j] ? kBonusExactCase : 0);

                if (j == 0)
                {
                    score[0][i] = charScore + bonus[i] * kFirstCharBonusMul;
                    continue;
                }

                int best = kNoMatch, bestFrom = -1;

                for (size_t k = j - 1; k < i; ++k)
                {
                    const auto prev = score[j - 1][k];

                    if (prev == kNoMatch)
                        continue;

                    int s = prev + charScore;

                    if (k + 1 == i)
                    {
                        s += kBonusConsecutive + bonus[i];
                    }
                    else
                    {
                        const auto gap = (int) (i - k - 1);
                        s += bonus[i] - juce::jmin (kPenaltyGapMax, kPenaltyGapStart + (gap - 1) * kPenaltyGapExtend);
                    }

                    if (s > best)
                    {
                        best = s;
                        bestFrom = (int) k;
                    }
                }

                score[j][i] = best;
                from[j][i] = bestFrom;
            }
        }

        int bestEnd = -1, bestScore = kNoMatch;

        for (size_t i = 0; i < n; ++i)
        {
            if (score[m - 1][i] > bestScore)
            {
                bestScore = score[m - 1][i];
                bestEnd = (int) i;
            }
        }

        if (bestEnd < 0)
            return result;

        result.matched = true;
        result.score = bestScore;
        result.positions.resize (m);

        int i = bestEnd;

        for (int j = (int) m - 1; j >= 0; --j)
        {
            result.positions[(size_t) j] = i;
            i = from[(size_t) j][(size_t) i];
        }

        return result;
    }
}

FuzzyResult fuzzyMatch (const juce::String& pattern, const juce::String& text)
{
    FuzzyResult result;
    result.matched = true;

    juce::StringArray terms;
    terms.addTokens (pattern, " \t", {});
    terms.removeEmptyStrings();

    if (terms.isEmpty())
        return result;

    const auto chars = toChars (text);
    std::vector<juce::juce_wchar> lower (chars.size());
    std::vector<int> bonus (chars.size());

    for (size_t i = 0; i < chars.size(); ++i)
    {
        lower[i] = juce::CharacterFunctions::toLowerCase (chars[i]);
        bonus[i] = positionBonus (chars, i);
    }

    for (auto& term : terms)
    {
        const auto r = matchTerm (toChars (term), chars, lower, bonus);

        if (! r.matched)
            return {};

        result.score += r.score;
        result.positions.insert (result.positions.end(), r.positions.begin(), r.positions.end());
    }

    std::sort (result.positions.begin(), result.positions.end());
    result.positions.erase (std::unique (result.positions.begin(), result.positions.end()), result.positions.end());
    return result;
}

} // namespace tr::util
