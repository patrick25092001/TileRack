// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// A hosted plugin's editor in a native window of its own (docs/SPEC.md 8.11): what "showplugin id:N" opens while this
// instance's TileRack editor is closed, usually because the user double-clicked the plugin in another rack's wiring
// editor. Owned by the processor. Each window is a FrameContent without decorations, so sizes, scaling, scroll strips
// and the natural size a closing editor goes back to follow the same rules as in the frames.
//
// A plugin has one editor only: while the TileRack editor is open it shows the plugins, and there are no pop-outs.

#include "FrameContent.h"

namespace tr::ui
{

class PopoutWindows : private RackSession::Listener,
                      private juce::AsyncUpdater
{
public:
    explicit PopoutWindows (RackSession&);
    ~PopoutWindows() override;

    /** The TileRack editor calls this before it creates and after it has deleted its frames. Opening closes all pop-outs,
        and until it closes 'showplugin' is the editor's business. */
    void setEditorOpen (bool);
    bool isEditorOpen() const noexcept;

    /** Opens the plugin's window or brings it to the front. ownerWindow (a native handle, maybe of another process):
        the pop-out stays above that window's top-level window and closes with it. */
    bool show (wm::WindowId, void* ownerWindow = nullptr);
    void close (wm::WindowId);
    void closeAll();

    int getNumOpen() const noexcept;
    /** nullptr if it isn't open. */
    juce::DocumentWindow* getWindow (wm::WindowId) const;
    FrameContent* getFrame (wm::WindowId) const;

    /** Shows and activates the top-level window a component is in (the host's window with the TileRack editor). */
    void bringToFront (juce::Component&);

    /** What 'showplugin' is called with: "id:N", then the window it was asked from (decimal), if any. */
    struct Request
    {
        wm::WindowId id = wm::kNoWindow;
        void* owner = nullptr;
    };

    static std::optional<Request> parseRequest (const juce::String& args);

    /** Where a window opens that has no place yet: over the middle of its owner, every further one ('index') a bit
        lower, and inside the screen area. */
    static juce::Rectangle<int> placeWindow (juce::Point<int> size, juce::Rectangle<int> owner, juce::Rectangle<int> area,
                                             int index);

    /** Tests: windows open far off the screen and nothing is ever activated. */
    void keepOutOfSightForTests();

private:
    void windowAboutToClose (wm::WindowId) override;
    void chainChanged() override;
    void configChanged() override;
    void linkChanged() override;
    bool uiCommand (const juce::String& dispatcher, const juce::String& args) override;
    void handleAsyncUpdate() override;

    struct Window;
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PopoutWindows)
};

} // namespace tr::ui
