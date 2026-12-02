// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// What one window shows inside its native frame (docs/SPEC.md 8.3): an optional group bar (tabs of grouped windows),
// an optional hyprbars-style title bar (name, manufacturer, latency badge, bypass/float/fullscreen/close buttons,
// right-click menu) and the hosted plugin's editor fitted into the rest. Missing plugins get a placeholder card,
// plugins without a GUI get juce::GenericAudioProcessorEditor.

#include "Theme.h"
#include "../session/RackSession.h"

namespace tr::ui
{

class FrameContent : public juce::Component
{
public:
    /** Creates the hosted editor immediately (message thread). */
    FrameContent (RackSession&, wm::WindowId);
    ~FrameContent() override;   // deletes the hosted editor before anything else

    wm::WindowId getWindowId() const noexcept;

    void setTheme (const Theme&);
    /** Re-reads title, bypass / crashed / missing state and latency from the session. */
    void refreshFromSession();
    void setFocusedLook (bool focused);
    /** Tabs for a group (empty titles = not grouped / hide the group bar). */
    void setGroupTabs (const juce::StringArray& titles, int activeIndex);

    //== geometry ===============================================================================================
    /** The full frame rect relative to this component. Normally getLocalBounds(); during animations the native
        window may show only part of the frame (e.g. {-30, 0, 800, 500} when 30 px are clipped on the left), and the
        decorations/editor are laid out inside the full rect, so the visible part looks like a sliding window. */
    void setVirtualFrame (juce::Rectangle<int> fullFrame);
    juce::Rectangle<int> getVirtualFrame() const noexcept;

    /** Fits the hosted editor into the content area of the virtual frame (rack:fit): resizable editors are resized
        (the plugin may snap to its own constraints; when its minimum size doesn't fit it is scaled down with the
        VST3 content scale until it does, back to 1 when the tile grows), fixed ones are centred, too-big fixed ones
        are scaled down (fit=auto/scale, if the plugin supports content scaling). What still doesn't fit (plugins
        that ignore the content scale, e.g. FabFilter) is never cut off silently: the title bar shows a "clipped"
        badge and slim scroll strips along the bottom/right edge pan the hidden part into view. Expensive (plugins
        re-layout): call when a layout settles, not every animation frame. */
    void fitEditor();

    /** Natural editor size + decorations, i.e. what a floating or pseudotiled window wants. */
    juce::Point<int> getNaturalFrameSize() const;
    /** The frame size a fixed-size editor really uses inside a frame of 'frameSize': when it gets scaled down to fit
        (rack:fit auto/scale, plugin with content-scale support) that is the scaled editor + decorations, i.e. the
        frame keeps the editor's aspect ratio (Hyprland's pseudotiling). Otherwise 'frameSize' unchanged. Pure, no
        plugin calls. */
    juce::Point<int> getFittedFrameSize (juce::Point<int> frameSize) const;
    bool isEditorResizable() const;
    int getDecorationHeight() const;                // group bar + title bar
    juce::AudioProcessorEditor* getHostedEditor() const noexcept;
    /** True if screenPos (logical screen coordinates) lies on the visible part of the hosted editor, i.e. the plugin's
        own UI rather than TileRack's decorations / pan strips / the holder background around a small editor. */
    bool isOverHostedEditor (juce::Point<int> screenPos) const;

    /** Deletes the hosted editor now (the frame then shows an empty body). Call it before destroying the
        EmbeddedSurface that shows this content, so the plugin's view is torn down while its parent window still
        exists (the destructor does it too, but a surface must be destroyed before its content). */
    void deleteHostedEditor();

   #if TILERACK_DEV_TOOLS
    //== diagnostics (demo scripts and tests; dev builds only) ====================================================
    /** One line describing the current fit: content area, natural / current editor size, scale, learned minimum. */
    juce::String describeFit() const;
    /** When set, every fit decision is reported here (DemoScript writes it to demo.log). Message thread only. */
    static std::function<void (const juce::String&)> fitTrace;
   #endif

    //== callbacks (set by DesktopView) ==========================================================================
    struct Callbacks
    {
        std::function<void (const juce::MouseEvent&)> titleMouseDown, titleMouseDrag, titleMouseUp;
        std::function<void()> titleDoubleClick;
        std::function<void()> activated;                                // mouse down anywhere on our decorations
        std::function<void (const juce::String& dispatcher, const juce::String& args)> dispatch;
        std::function<void (int memberIndex)> groupTabClicked;
        std::function<void()> naturalSizeChanged;                       // the plugin resized itself
    };

    Callbacks callbacks;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FrameContent)
};

} // namespace tr::ui
