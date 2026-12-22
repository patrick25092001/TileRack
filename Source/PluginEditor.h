// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// TileRack's editor = the "monitor" (docs/SPEC.md section 9): DesktopView (wallpaper, frames, borders) + Bar on top +
// overlays + notifications, the input hook that turns binds into dispatchers, and the demo/screenshot harness.

#include "PluginProcessor.h"
#include "ui/DesktopView.h"
#include "ui/Bar.h"
#include "ui/Overlays.h"
#include "ui/NotificationLayer.h"
#include "ui/InputHook.h"

class TileRackEditor : public juce::AudioProcessorEditor
{
public:
    explicit TileRackEditor (TileRackProcessor&);
    ~TileRackEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;

    //== used by the demo harness and overlays ==================================================================
    /** Routes a dispatcher: UI dispatchers (exec launcher|help|rack|wiring|config|scan, togglebar, closeoverlay) here,
        everything else to the session. */
    bool runDispatcher (const juce::String& dispatcher, const juce::String& args);
    void openOverlay (const juce::String& name, const juce::String& argument = {});   // launcher|help|rack|config
    void closeOverlay();
    bool isOverlayOpen() const;

    tr::ui::DesktopView& getDesktop() noexcept;
    tr::ui::Bar& getBar() noexcept;
    tr::ui::OverlayHost& getOverlayHost() noexcept;
    /** What the input hook calls (tests drive binds through it without posting window messages). */
    tr::ui::InputHook::Handler& getInputHandler() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TileRackEditor)
};
