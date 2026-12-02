// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Hyprland-style notifications (docs/SPEC.md 8.8): stacked toasts in the top-right corner of the desktop area and a
// red banner listing config errors (like Hyprland's config error bar). Each lives in a native surface above frames.

#include "EmbeddedSurface.h"
#include "Theme.h"
#include "../session/RackSession.h"

namespace tr::ui
{

class NotificationLayer : public juce::Component,
                          private juce::Timer
{
public:
    NotificationLayer();
    ~NotificationLayer() override;

    void setTheme (const Theme&);
    /** Area (parent coordinates) the toasts and banner may use - the desktop area. */
    void setDesktopArea (juce::Rectangle<int>);

    void post (const Notification&);
    /** Slides out the visible toast with exactly this text, if any (an instruction that no longer applies). */
    void dismiss (const juce::String& text);
    void setConfigErrors (const std::vector<cfg::ConfigMessage>&);   // empty = hide the banner
    int getNumVisibleToasts() const;

private:
    void timerCallback() override;

    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace tr::ui
