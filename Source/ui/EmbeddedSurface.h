// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// A lightweight placeholder component whose content lives in its OWN native child window (docs/SPEC.md 8.1).
//
// Why: hosted plugin editors are native child windows (HWNDs). Lightweight JUCE painting can never appear above them
// and they are not clipped by lightweight parents. Giving every plugin frame, overlay panel and toast its own native
// child window makes clipping (frames smaller than the editor), z-order (floating above tiled, overlays above all) and
// rounded corners (window regions) work. This is the same pattern JUCE uses for hosted VST3 views (an inner desktop
// component wrapped in an HWNDComponent), so DPI scaling and transforms follow JUCE's tested path.
//
// On non-Windows platforms the content is simply added as a normal child component.

#include <juce_gui_extra/juce_gui_extra.h>

namespace tr::ui
{

class EmbeddedSurface
   #if JUCE_WINDOWS
    : public juce::HWNDComponent
   #else
    : public juce::Component
   #endif
{
public:
    /** content must outlive this object. It is added to the desktop (own peer) and re-parented into whatever peer
        this placeholder ends up in; its bounds follow this component's bounds. */
    explicit EmbeddedSurface (juce::Component& content, bool contentIsOpaque = true);
    ~EmbeddedSurface() override;

    juce::Component& getContent() noexcept;

    /** Rounded corners via a window region (logical px; 0 = rectangular). Re-applied on every resize. */
    void setCornerRadius (float radius);

    /** The rounded rect the region is cut from, relative to this surface (it may extend beyond the surface when only
        part of the shape is shown). Empty (the default) = the surface's own bounds. */
    void setRegionRect (juce::Rectangle<int> rect);

    /** Z-order among sibling native windows (all surfaces + hosted views share the editor window as parent). */
    void raiseToTop();
    void lowerToBottom();
    /** Places this surface directly above another one (for stable stacking of frames by zOrder). */
    void placeAbove (EmbeddedSurface& other);

    /** The content's native window handle (HWND) or nullptr. */
    void* getNativeHandle() const;

    /** Re-checks the DPI scale the content window inherits from its parent now (also done on moves and every
        500 ms): when it changed, the content peer's scale listeners (a hosted VST3 view) are notified and the
        window's physical bounds and region are re-applied. */
    void refreshScale();

    void resized() override;

private:
    juce::Component& content;
    float cornerRadius = 0.0f;
    juce::Rectangle<int> regionRect;
    struct Native;
    std::unique_ptr<Native> native;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EmbeddedSurface)
};

} // namespace tr::ui
