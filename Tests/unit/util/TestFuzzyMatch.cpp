// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "util/FuzzyMatch.h"

#include <algorithm>

using namespace tr;
using tr::util::fuzzyMatch;

namespace
{
    const juce::StringArray catalog
    {
        "Pro-Q 4", "Pro-C 3", "Pro-L 2", "Pro-R 2", "Pro-MB", "Pro-DS", "Pro-G", "Saturn 2", "Timeless 3",
        "Volcano 3", "Twin 3", "Simplon", "Micro", "One", "FabFilter Saturn 2",
        "Ozone 12 Maximizer", "Ozone 12 Equalizer", "Ozone 12 Dynamics", "Ozone 12", "Neutron 5", "Neutron 5 Compressor",
        "kHs Compressor", "kHs Transient Shaper", "Phase Plant", "Serum 2", "Spire", "Phaser", "Multipass"
    };

    /** Matching catalog entries, best first (stable for equal scores). */
    juce::StringArray rank (const juce::String& pattern)
    {
        std::vector<std::pair<int, juce::String>> hits;

        for (auto& name : catalog)
            if (auto r = fuzzyMatch (pattern, name); r.matched)
                hits.push_back ({ r.score, name });

        std::stable_sort (hits.begin(), hits.end(), [] (auto& a, auto& b) { return a.first > b.first; });

        juce::StringArray out;

        for (auto& h : hits)
            out.add (h.second);

        return out;
    }

    juce::String highlight (const juce::String& text, const std::vector<int>& positions)
    {
        juce::String out;

        for (int i = 0; i < text.length(); ++i)
        {
            const bool hit = std::find (positions.begin(), positions.end(), i) != positions.end();
            out << (hit ? "[" : "") << juce::String::charToString (text[i]) << (hit ? "]" : "");
        }

        return out;
    }
}

TEST_CASE ("util/fuzzy/empty pattern matches everything")
{
    for (auto* p : { "", " ", "   \t" })
    {
        const auto r = fuzzyMatch (p, "Pro-Q 4");
        CHECK (r.matched);
        CHECK_EQ (r.score, 0);
        CHECK (r.positions.empty());
    }

    CHECK (fuzzyMatch ("", "").matched);
}

TEST_CASE ("util/fuzzy/subsequence, case-insensitive")
{
    CHECK (fuzzyMatch ("proq", "Pro-Q 4").matched);
    CHECK (fuzzyMatch ("PROQ", "pro-q 4").matched);
    CHECK (fuzzyMatch ("q4", "Pro-Q 4").matched);
    CHECK (! fuzzyMatch ("proq", "Pro-C 3").matched);
    CHECK (! fuzzyMatch ("qp", "Pro-Q 4").matched);    // order matters
    CHECK (! fuzzyMatch ("proqq", "Pro-Q 4").matched);
    CHECK (! fuzzyMatch ("x", "").matched);
}

TEST_CASE ("util/fuzzy/proq ranks Pro-Q 4 first")
{
    const auto r = rank ("proq");
    REQUIRE (! r.isEmpty());
    CHECK_EQ (r[0], juce::String ("Pro-Q 4"));
    CHECK (! r.contains ("Pro-C 3"));

    const auto q = fuzzyMatch ("proq", "Pro-Q 4");
    const auto c = fuzzyMatch ("pro", "Pro-C 3");
    CHECK (q.matched && c.matched);

    // a compact prefix beats letters scattered over several words
    CHECK (fuzzyMatch ("pro", "Pro-Q 4").score > fuzzyMatch ("pro", "Phase Plant Resonator").score);
}

TEST_CASE ("util/fuzzy/ozmax finds Ozone 12 Maximizer")
{
    const auto r = rank ("ozmax");
    REQUIRE (! r.isEmpty());
    CHECK_EQ (r[0], juce::String ("Ozone 12 Maximizer"));

    const auto m = fuzzyMatch ("ozmax", "Ozone 12 Maximizer");
    CHECK_EQ (highlight ("Ozone 12 Maximizer", m.positions), juce::String ("[O][z]one 12 [M][a][x]imizer"));
}

TEST_CASE ("util/fuzzy/c3 finds Pro-C 3")
{
    const auto r = rank ("c3");
    REQUIRE (! r.isEmpty());
    CHECK_EQ (r[0], juce::String ("Pro-C 3"));

    const auto m = fuzzyMatch ("c3", "Pro-C 3");
    CHECK ((m.positions == std::vector<int> { 4, 6 }));
}

TEST_CASE ("util/fuzzy/multi-term patterns")
{
    const auto r = rank ("fab sat");
    REQUIRE (! r.isEmpty());
    CHECK_EQ (r[0], juce::String ("FabFilter Saturn 2"));
    CHECK_EQ (r.size(), 1);   // plain "Saturn 2" lacks "fab"

    const auto m = fuzzyMatch ("fab sat", "FabFilter Saturn 2");
    CHECK_EQ (highlight ("FabFilter Saturn 2", m.positions), juce::String ("[F][a][b]Filter [S][a][t]urn 2"));
    CHECK (m.score == fuzzyMatch ("fab", "FabFilter Saturn 2").score + fuzzyMatch ("sat", "FabFilter Saturn 2").score);

    // term order doesn't matter, every term must match
    CHECK (fuzzyMatch ("sat fab", "FabFilter Saturn 2").matched);
    CHECK (! fuzzyMatch ("fab zzz", "FabFilter Saturn 2").matched);

    // overlapping terms: positions are unique and sorted
    const auto o = fuzzyMatch ("pro pro", "Pro-Q 4");
    CHECK ((o.positions == std::vector<int> { 0, 1, 2 }));
}

TEST_CASE ("util/fuzzy/positions point at the matched characters")
{
    const juce::String text ("kHs Transient Shaper");
    const auto m = fuzzyMatch ("ts", text);
    REQUIRE (m.matched);
    REQUIRE (m.positions.size() == 2);
    CHECK (std::is_sorted (m.positions.begin(), m.positions.end()));

    for (size_t i = 0; i < m.positions.size(); ++i)
        CHECK (juce::CharacterFunctions::toLowerCase (text[m.positions[i]]) == juce::String ("ts")[(int) i]);

    // word starts win over earlier mid-word letters: T(ransient) S(haper), not (kH)s ... (Tran)s
    CHECK_EQ (highlight (text, m.positions), juce::String ("kHs [T]ransient [S]haper"));
}

TEST_CASE ("util/fuzzy/scoring bonuses")
{
    // start of text beats a later word start
    CHECK (fuzzyMatch ("ser", "Serum 2").score > fuzzyMatch ("ser", "Phaser").score);
    // consecutive beats scattered
    CHECK (fuzzyMatch ("neu", "Neutron 5").score > fuzzyMatch ("neu", "Nebula").score);
    // word boundary beats mid-word
    CHECK (fuzzyMatch ("m", "Pro-MB").score > fuzzyMatch ("m", "Simplon").score);
    // camel case boundary: "kHs" -> H is a word start
    CHECK (fuzzyMatch ("h", "kHs").score > fuzzyMatch ("h", "khs").score);
    // exact case gets a small bonus
    CHECK (fuzzyMatch ("P", "Pro-Q 4").score > fuzzyMatch ("p", "Pro-Q 4").score);
    // shorter gaps are better
    CHECK (fuzzyMatch ("pt", "Pat").score > fuzzyMatch ("pt", "Paint").score);
}
