// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "AppInfo.h"
#include "BuildInfo.h"

namespace tr::about
{

juce::String getVersionString()     { return TILERACK_VERSION_STRING; }
juce::String getProductLine()       { return "TileRack " + getVersionString(); }
juce::String getCopyrightLine()     { return "Copyright (C) 2026 The TileRack authors"; }
juce::String getSourceUrl()         { return juce::String (TILERACK_SOURCE_URL).trim(); }
juce::String getSourceArchiveName() { return "TileRack-" + getVersionString() + "-src.zip"; }

std::vector<NoticeSection> getLegalNotices (const juce::String& sourceUrlIn)
{
    const auto sourceUrl = sourceUrlIn.trim();
    std::vector<NoticeSection> sections;

    sections.push_back ({ "Licence",
        "TileRack is free software: you can redistribute it and/or modify it under the terms of the GNU Affero "
        "General Public License as published by the Free Software Foundation, either version 3 of the License, or "
        "(at your option) any later version. The full licence text (LICENSE) is installed next to the TileRack "
        "app; if it is missing, see https://www.gnu.org/licenses/." });

    sections.push_back ({ "No warranty",
        "TileRack is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the "
        "implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU Affero General Public "
        "License for more details." });

    juce::String source;
    source << "The complete corresponding source code of this version is published with every release as "
           << getSourceArchiveName() << ", next to the installer (it includes the JUCE sources needed to build "
              "it).";

    if (sourceUrl.isNotEmpty())
        source << " It is also available at " << sourceUrl << ".";

    sections.push_back ({ "Source code", source });

    sections.push_back ({ "Third-party software",
        "Built with JUCE (Copyright Raw Material Software Limited), used under the GNU Affero General Public "
        "License v3. Includes the Steinberg VST3 SDK (Copyright Steinberg Media Technologies GmbH), MIT licence. "
        "VST is a registered trademark of Steinberg Media Technologies GmbH. All notices and licence texts are in "
        "THIRD_PARTY_NOTICES.md, installed next to the TileRack app." });

    return sections;
}

std::vector<NoticeSection> getLegalNotices()
{
    return getLegalNotices (getSourceUrl());
}

juce::String getLegalNoticesText (const juce::String& sourceUrl)
{
    juce::String text;
    text << getProductLine() << "\n" << getCopyrightLine() << "\n";

    for (const auto& s : getLegalNotices (sourceUrl))
        text << "\n" << s.title << "\n" << s.text << "\n";

    return text;
}

} // namespace tr::about
