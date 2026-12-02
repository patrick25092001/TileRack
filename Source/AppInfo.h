// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Product identity and the "Appropriate Legal Notices" (GNU AGPLv3 section 0 / 5d) shown in the About view of the
// help panel: version, copyright, licence, no-warranty statement, where the source code is, third-party credits.
// The version comes from project() in CMakeLists.txt (generated BuildInfo.h); nothing else may hard-code it.

#include <juce_core/juce_core.h>
#include <vector>

namespace tr::about
{

juce::String getVersionString();        // "1.0.0"
juce::String getProductLine();          // "TileRack 1.0.0"
juce::String getCopyrightLine();        // "Copyright (C) 2026 The TileRack authors"
juce::String getSourceUrl();            // the configured TILERACK_SOURCE_URL, or empty
juce::String getSourceArchiveName();    // "TileRack-1.0.0-src.zip" (shipped next to every installer)

struct NoticeSection
{
    juce::String title;
    juce::String text;
};

/** The legal notices, in display order. sourceUrl (may be empty) is where the source is published online. */
std::vector<NoticeSection> getLegalNotices (const juce::String& sourceUrl);
std::vector<NoticeSection> getLegalNotices();       // with getSourceUrl()

/** Everything above as plain text (product line, copyright, then each section). */
juce::String getLegalNoticesText (const juce::String& sourceUrl);

} // namespace tr::about
