// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The waybar-like status bar (docs/SPEC.md 8.5): translucent strip over the wallpaper with rounded module "islands".
// With other racks in the project the routing module also says how many there are.
// Modules (config bar:modules_left/center/right): workspaces, window, chain, routing, layout, latency, cpu, tempo,
// scan, buttons. Lightweight component (frames never overlap it except fullscreen 0).

#include "Theme.h"
#include "../session/RackSession.h"

namespace tr::ui
{

class Bar : public juce::Component,
            private juce::Timer,
            private juce::ChangeListener
{
public:
    explicit Bar (RackSession&);
    ~Bar() override;

    void setTheme (const Theme&, const cfg::Config&);
    /** Workspaces / focused window / chain changed. Cheap; repaints. */
    void refresh();
    /** The racks of the project changed (RackSession::Listener::linkChanged, often): read with the next poll. */
    void racksChanged();

    /** workspace N, exec launcher|rack|config|help, routing next, setlayout toggle, focuswindow <id> ... */
    std::function<void (const juce::String& dispatcher, const juce::String& args)> onDispatch;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

private:
    void timerCallback() override;                              // cpu / latency / tempo / scan progress
    void changeListenerCallback (juce::ChangeBroadcaster*) override;   // catalog scan progress

    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Bar)
};

} // namespace tr::ui
