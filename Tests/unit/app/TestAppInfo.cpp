// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "framework/TestFramework.h"
#include "AppInfo.h"
#include "BuildInfo.h"
#include "PluginProcessor.h"

// The version number (single source: project() in CMakeLists.txt) and the legal notices of the About view.

namespace
{
    /** The repository's CMakeLists.txt, found from this source file's path (empty if the tree moved). */
    juce::File findRootCMakeLists()
    {
        auto dir = juce::File (juce::String (__FILE__)).getParentDirectory();

        for (int i = 0; i < 6 && dir.exists(); ++i, dir = dir.getParentDirectory())
            if (auto f = dir.getChildFile ("CMakeLists.txt"); f.existsAsFile() && dir.getChildFile ("Source").isDirectory())
                return f;

        return {};
    }
}

TEST_CASE ("app/version string: three numbers, the same everywhere")
{
    const auto v = tr::about::getVersionString();
    CHECK_EQ (v, juce::String (TILERACK_VERSION_STRING));
    CHECK_EQ (v, juce::String (tr::kVersionString));

    juce::StringArray parts;
    parts.addTokens (v, ".", {});
    REQUIRE (parts.size() == 3);

    for (const auto& p : parts)
        CHECK (p.isNotEmpty() && p.containsOnly ("0123456789"));

    CHECK_EQ (v, juce::String (TILERACK_VERSION_MAJOR) + "." + juce::String (TILERACK_VERSION_MINOR) + "."
                     + juce::String (TILERACK_VERSION_PATCH));
    CHECK_EQ (tr::about::getProductLine(), "TileRack " + v);
    CHECK_EQ (tr::about::getSourceArchiveName(), "TileRack-" + v + "-src.zip");
}

TEST_CASE ("app/version string matches project() in CMakeLists.txt")
{
    const auto cmakeLists = findRootCMakeLists();

    if (! cmakeLists.existsAsFile())
        SKIP_TEST ("source tree not found next to the test binary's sources");

    juce::String declared;

    for (const auto& line : juce::StringArray::fromLines (cmakeLists.loadFileAsString()))
    {
        const auto t = line.trim();

        if (t.startsWith ("project(TileRack VERSION "))
            declared = t.fromFirstOccurrenceOf ("VERSION ", false, false).upToFirstOccurrenceOf (" ", false, false);
    }

    REQUIRE (declared.isNotEmpty());
    CHECK_EQ (tr::about::getVersionString(), declared);
}

TEST_CASE ("app/legal notices: copyright, licence, no warranty, source, credits")
{
    const auto text = tr::about::getLegalNoticesText ({});
    TEST_INFO (text);

    CHECK (text.contains ("TileRack " + tr::about::getVersionString()));
    CHECK (text.contains ("Copyright (C) 2026 The TileRack authors"));
    CHECK (text.contains ("GNU Affero General Public License"));
    CHECK (text.contains ("either version 3 of the License, or (at your option) any later version"));
    CHECK (text.contains ("WITHOUT ANY WARRANTY"));
    CHECK (text.contains (tr::about::getSourceArchiveName()));
    CHECK (text.contains ("JUCE"));
    CHECK (text.contains ("MIT"));
    CHECK (text.contains ("VST is a registered trademark of Steinberg Media Technologies GmbH"));
    CHECK (! text.contains ("It is also available at"));

    const auto sections = tr::about::getLegalNotices ({});
    REQUIRE (sections.size() >= 4);

    for (const auto& s : sections)
        CHECK (s.title.isNotEmpty() && s.text.isNotEmpty());

    // With a public source URL (CMake -DTILERACK_SOURCE_URL=...), the notice names it too.
    const auto withUrl = tr::about::getLegalNoticesText ("https://example.org/tilerack");
    CHECK (withUrl.contains ("It is also available at https://example.org/tilerack."));

    // The configured URL is either empty or used as given.
    CHECK_EQ (tr::about::getSourceUrl(), juce::String (TILERACK_SOURCE_URL).trim());
}
