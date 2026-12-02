// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Content of the drop preview surface shown while a tiled window is dragged by its title bar (docs/SPEC.md 8.2): a
// card in the accent colour at ~35 % over the background, 2 px accent border, an arrow icon and "swap" /
// "insert left|right|above|below". DesktopView shows it in an EmbeddedSurface at the drop highlight rect.

#include "Theme.h"
#include "../wm/WmTypes.h"

namespace tr::ui
{

class DropPreview : public juce::Component
{
public:
    DropPreview();

    void setTheme (const Theme&);
    void setZone (wm::DropZone);
    wm::DropZone getZone() const noexcept       { return zone; }

    static juce::String labelFor (wm::DropZone);

    void paint (juce::Graphics&) override;

private:
    Theme theme;
    wm::DropZone zone = wm::DropZone::none;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DropPreview)
};

} // namespace tr::ui
