// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "PopoutWindows.h"
#include "NativeWindowing.h"

#include <map>

namespace tr::ui
{

namespace
{
    constexpr int kMinWidth = 160, kMinHeight = 100;
    constexpr int kFitIntervalMs = 60;              // while the user drags the window's edge
    constexpr int kCascade = 28;                    // offset of every further window
    const juce::Point<int> kOutOfSight { -20000, 0 };

    juce::String windowTitle (const juce::String& plugin, const juce::String& rack)
    {
        const auto dash = juce::String::charToString ((juce::juce_wchar) 0x2014);
        return plugin + " " + dash + " " + rack;
    }

    /** Where windows may go on the screen 'place' is on (the main one if it is empty). */
    juce::Rectangle<int> screenAreaFor (juce::Rectangle<int> place)
    {
        const auto& displays = juce::Desktop::getInstance().getDisplays();
        const auto* display = place.isEmpty() ? displays.getPrimaryDisplay() : displays.getDisplayForRect (place);
        return display != nullptr ? display->userBounds.toNearestInt() : juce::Rectangle<int> (0, 0, 1280, 720);
    }
}

//==============================================================================
struct PopoutWindows::Window final : public juce::DocumentWindow,
                                     private juce::Timer
{
    Window (Impl& i, wm::WindowId w);
    ~Window() override;

    int getDesktopWindowStyleFlags() const override;
    void closeButtonPressed() override;
    void resized() override;
    void timerCallback() override       { fitNow(); }

    /** Plugins lay themselves out anew for every size: not for every pixel of a drag. */
    void fitNow()
    {
        stopTimer();
        lastFit = juce::Time::getMillisecondCounterHiRes();
        frame.fitEditor();
    }

    bool isUserResizable() const        { return frame.isEditorResizable(); }

    /** The window without the title bar and borders Windows adds. */
    void setContentBounds (juce::Rectangle<int> bounds)
    {
        setBounds (bounds);
        fitNow();
    }

    juce::BorderSize<int> nativeBorder() const
    {
        if (auto* peer = getPeer())
            if (const auto border = peer->getFrameSizeIfPresent())
                return *border;

        return {};
    }

    /** What the plugin wants, but no more than the screen has: fixed-size editors are then scaled down as in a tile. */
    juce::Point<int> wantedSize (juce::Rectangle<int> area) const
    {
        const auto room = nativeBorder().subtractedFrom (area);
        const auto natural = frame.getNaturalFrameSize();
        const juce::Point<int> size { juce::jmin (natural.x, juce::jmax (kMinWidth, room.getWidth())),
                                      juce::jmin (natural.y, juce::jmax (kMinHeight, room.getHeight())) };
        return size == natural ? size : frame.getFittedFrameSize (size);
    }

    Impl& owner;
    const wm::WindowId id;
    FrameContent frame;
    double lastFit = 0.0;
    std::unique_ptr<native::PeerDestroyGuard> guard;
};

//==============================================================================
struct PopoutWindows::Impl
{
    Impl (PopoutWindows& p, RackSession& s) : popouts (p), session (s) {}

    Theme theme() const
    {
        // The native title bar is all the decoration there is.
        auto t = Theme::fromConfig (session.getConfig());
        t.titlebars = false;
        t.groupbar = false;
        return t;
    }

    juce::String titleFor (wm::WindowId id) const
    {
        return windowTitle (session.getWindowTitle (id), session.getRackName());
    }

    void updateTitles()
    {
        for (auto& [id, w] : windows)
            w->setName (titleFor (id));
    }

    /** Closing destroys native windows: never from inside their own messages. */
    void closeLater (wm::WindowId id)
    {
        closing.addIfNotAlreadyThere (id);
        popouts.triggerAsyncUpdate();
    }

    void open (wm::WindowId id, void* ownerWindow)
    {
        auto w = std::make_unique<Window> (*this, id);
        w->setName (titleFor (id));
        w->addToDesktop (w->getDesktopWindowStyleFlags());
        native::setOwnerWindow (*w, ownerWindow);

        const auto ownerBounds = native::getWindowBounds (native::topLevelWindowOf (ownerWindow));
        const auto place = places.find (id);
        const auto area = screenAreaFor (place != places.end() ? place->second : ownerBounds);
        auto size = w->wantedSize (area);

        if (place != places.end() && w->isUserResizable())
            size = { place->second.getWidth(), place->second.getHeight() };

        // The place is that of the whole window with its native title bar.
        const auto border = w->nativeBorder();
        const auto outer = border.addedTo (juce::Rectangle<int> (size.x, size.y));
        const auto bounds = place != places.end()
            ? border.addedTo (place->second.withSize (size.x, size.y)).constrainedWithin (area)
            : placeWindow ({ outer.getWidth(), outer.getHeight() }, ownerBounds, area, (int) windows.size());

        w->setContentBounds (border.subtractedFrom (bounds) + offset);
        w->guard = std::make_unique<native::PeerDestroyGuard> (*w, [this, id] { closeLater (id); });
        w->setVisible (true);

        auto* window = w.get();
        windows[id] = std::move (w);
        show (*window);
    }

    void show (Window& w)
    {
        if (outOfSight)
            return;

        w.toFront (true);
        native::activateWindow (w);
    }

    void close (wm::WindowId id)
    {
        const auto it = windows.find (id);

        if (it == windows.end())
            return;

        const auto w = std::move (it->second);
        windows.erase (it);
        places[id] = w->getBounds() - offset;
    }

    void closeAll()
    {
        while (! windows.empty())
            close (windows.begin()->first);
    }

    /** The plugin has changed its size itself. */
    void adoptNaturalSize (Window& w)
    {
        const auto bounds = w.getBounds() - offset;
        const auto area = screenAreaFor (bounds);
        const auto size = w.wantedSize (area);
        const auto border = w.nativeBorder();
        const auto outer = border.addedTo (bounds.withSize (size.x, size.y)).constrainedWithin (area);
        w.setContentBounds (border.subtractedFrom (outer) + offset);
    }

    PopoutWindows& popouts;
    RackSession& session;
    std::map<wm::WindowId, std::unique_ptr<Window>> windows;
    std::map<wm::WindowId, juce::Rectangle<int>> places;        // where a window was when it closed
    juce::Array<wm::WindowId> closing;
    juce::Point<int> offset;
    bool editorOpen = false, outOfSight = false;
};

//==============================================================================
PopoutWindows::Window::Window (Impl& i, wm::WindowId w)
    : juce::DocumentWindow ({}, juce::Colours::black, juce::DocumentWindow::closeButton, false),
      owner (i), id (w), frame (i.session, w)
{
    const auto theme = i.theme();
    setBackgroundColour (theme.surfaceAlt);
    frame.setTheme (theme);
    frame.callbacks.naturalSizeChanged = [this] { owner.adoptNaturalSize (*this); };

    setUsingNativeTitleBar (true);
    setContentNonOwned (&frame, false);
    setResizable (isUserResizable(), false);
    setResizeLimits (kMinWidth, kMinHeight, 16384, 16384);
}

int PopoutWindows::Window::getDesktopWindowStyleFlags() const
{
    // It belongs to the window it was opened from: no taskbar button of its own.
    const auto style = juce::DocumentWindow::getDesktopWindowStyleFlags() & ~juce::ComponentPeer::windowAppearsOnTaskbar;

    // JUCE activates windows when they appear, except these.
    return owner.outOfSight ? style | juce::ComponentPeer::windowIgnoresKeyPresses : style;
}

PopoutWindows::Window::~Window()
{
    stopTimer();
    guard.reset();

    // While the plugin's view still has its parent windows (see FrameContent::deleteHostedEditor).
    frame.deleteHostedEditor();
    clearContentComponent();
}

void PopoutWindows::Window::closeButtonPressed()
{
    owner.closeLater (id);
}

void PopoutWindows::Window::resized()
{
    juce::DocumentWindow::resized();

    if (juce::Time::getMillisecondCounterHiRes() - lastFit >= kFitIntervalMs)
        fitNow();
    else
        startTimer (kFitIntervalMs);
}

//==============================================================================
PopoutWindows::PopoutWindows (RackSession& s)
    : impl (std::make_unique<Impl> (*this, s))
{
    s.addListener (this);
}

PopoutWindows::~PopoutWindows()
{
    impl->session.removeListener (this);
    cancelPendingUpdate();
    impl->closeAll();
}

void PopoutWindows::setEditorOpen (bool open)
{
    impl->editorOpen = open;

    if (open)
        impl->closeAll();
}

bool PopoutWindows::isEditorOpen() const noexcept       { return impl->editorOpen; }
int PopoutWindows::getNumOpen() const noexcept          { return (int) impl->windows.size(); }
void PopoutWindows::close (wm::WindowId id)             { impl->close (id); }
void PopoutWindows::closeAll()                          { impl->closeAll(); }

bool PopoutWindows::show (wm::WindowId id, void* ownerWindow)
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (impl->editorOpen || impl->session.getPlugin (id) == nullptr)
        return false;

    impl->closing.removeFirstMatchingValue (id);        // asked for again before it was gone

    if (const auto it = impl->windows.find (id); it != impl->windows.end())
    {
        if (native::hasLiveWindow (*it->second))
        {
            if (ownerWindow != nullptr)
                native::setOwnerWindow (*it->second, ownerWindow);

            impl->show (*it->second);
            return true;
        }

        impl->close (id);       // it went with its owner a moment ago
    }

    impl->open (id, ownerWindow);
    return true;
}

juce::DocumentWindow* PopoutWindows::getWindow (wm::WindowId id) const
{
    const auto it = impl->windows.find (id);
    return it != impl->windows.end() ? it->second.get() : nullptr;
}

FrameContent* PopoutWindows::getFrame (wm::WindowId id) const
{
    const auto it = impl->windows.find (id);
    return it != impl->windows.end() ? &it->second->frame : nullptr;
}

void PopoutWindows::bringToFront (juce::Component& component)
{
    if (! impl->outOfSight)
        native::activateWindow (component);
}

void PopoutWindows::keepOutOfSightForTests()
{
    impl->outOfSight = true;
    impl->offset = kOutOfSight;
}

//==============================================================================
std::optional<PopoutWindows::Request> PopoutWindows::parseRequest (const juce::String& args)
{
    juce::StringArray tokens;
    tokens.addTokens (args, " ,", {});
    tokens.removeEmptyStrings();

    if (tokens.isEmpty() || ! tokens[0].startsWithIgnoreCase ("id:"))
        return std::nullopt;

    const auto number = tokens[0].substring (3);

    if (number.isEmpty() || ! number.containsOnly ("0123456789"))
        return std::nullopt;

    Request r;
    r.id = (wm::WindowId) number.getLargeIntValue();

    if (tokens.size() > 1 && tokens[1].containsOnly ("0123456789"))
        r.owner = reinterpret_cast<void*> ((juce::pointer_sized_int) tokens[1].getLargeIntValue());

    return r;
}

juce::Rectangle<int> PopoutWindows::placeWindow (juce::Point<int> size, juce::Rectangle<int> owner,
                                                 juce::Rectangle<int> area, int index)
{
    const auto centre = owner.isEmpty() ? area.getCentre() : owner.getCentre();
    const auto step = (index % 8) * kCascade;
    return juce::Rectangle<int> (size.x, size.y).withCentre (centre).translated (step, step).constrainedWithin (area);
}

//==============================================================================
void PopoutWindows::windowAboutToClose (wm::WindowId id)
{
    impl->close (id);
    impl->places.erase (id);
}

void PopoutWindows::chainChanged()
{
    for (auto& [id, w] : impl->windows)
        w->frame.refreshFromSession();
}

void PopoutWindows::configChanged()
{
    const auto theme = impl->theme();

    for (auto& [id, w] : impl->windows)
    {
        w->setBackgroundColour (theme.surfaceAlt);
        w->frame.setTheme (theme);
        w->fitNow();            // rack:fit
    }
}

void PopoutWindows::linkChanged()
{
    if (! impl->windows.empty())
        impl->updateTitles();
}

bool PopoutWindows::uiCommand (const juce::String& dispatcher, const juce::String& args)
{
    if (dispatcher != "showplugin")
        return false;

    const auto request = parseRequest (args);
    return request.has_value() && show (request->id, request->owner);
}

void PopoutWindows::handleAsyncUpdate()
{
    const auto closing = std::move (impl->closing);
    impl->closing.clear();

    for (auto id : closing)
        impl->close (id);
}

} // namespace tr::ui
