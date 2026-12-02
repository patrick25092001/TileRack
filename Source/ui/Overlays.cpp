// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Overlays.h"
#include "OverlayCommon.h"

namespace tr::ui
{

//==============================================================================
// The host is a lightweight placeholder; the panel itself is the content of an EmbeddedSurface (own native child
// window), so it shows above hosted plugin editors. Closing hides the surface immediately but destroys panel and
// surface asynchronously (owned by the host, never by a pending message, so a plugin DLL unload can't leave a
// dangling callback): close() is typically called from inside the panel's own key/mouse handler.
struct OverlayHost::Impl : private juce::AsyncUpdater,
                           private juce::ComponentListener
{
    explicit Impl (OverlayHost& o) : owner (o)
    {
        owner.addComponentListener (this);
    }

    ~Impl() override
    {
        owner.removeComponentListener (this);
        cancelPendingUpdate();
        destroy (surface, panel);

        // Explicitly, in the right order: the editor closes the open overlay right before destroying this host, so
        // the graveyard usually still holds a panel here.
        for (auto& entry : graveyard)
            destroy (entry.surface, entry.panel);

        graveyard.clear();
    }

    static void destroy (std::unique_ptr<EmbeddedSurface>& s, std::unique_ptr<OverlayPanel>& p)
    {
        s.reset();          // the surface references the panel: it goes first
        p.reset();
    }

    void raise()
    {
        if (surface != nullptr && owner.isShowing())
            surface->raiseToTop();
    }

    void requestOpenedCallback()
    {
        openPending = true;
        triggerAsyncUpdate();
    }

    void bury()
    {
        if (surface == nullptr && panel == nullptr)
            return;

        if (surface != nullptr)
            surface->setVisible (false);

        graveyard.push_back ({ std::move (panel), std::move (surface) });
        triggerAsyncUpdate();
    }

    void handleAsyncUpdate() override
    {
        // Destroy closed panels (oldest first).
        auto old = std::move (graveyard);
        graveyard.clear();

        for (auto& entry : old)
            destroy (entry.surface, entry.panel);

        if (openPending && panel != nullptr && surface != nullptr)
        {
            openPending = false;
            raise();
            panel->panelOpened();
        }
    }

    void componentBroughtToFront (juce::Component&) override        { raise(); }
    void componentVisibilityChanged (juce::Component&) override     { raise(); }
    void componentParentHierarchyChanged (juce::Component&) override { raise(); }

    struct Buried
    {
        // Members are destroyed in reverse order: the surface (which references the panel) must go first, so it is
        // declared last. destroy() is still used everywhere; this only keeps an implicit destruction safe too.
        std::unique_ptr<OverlayPanel> panel;
        std::unique_ptr<EmbeddedSurface> surface;
    };

    OverlayHost& owner;
    std::unique_ptr<OverlayPanel> panel;
    std::unique_ptr<EmbeddedSurface> surface;
    juce::String name;
    std::vector<Buried> graveyard;
    bool openPending = false;
};

//==============================================================================
OverlayHost::OverlayHost()
{
    impl = std::make_unique<Impl> (*this);
    setInterceptsMouseClicks (false, true);
    setOpaque (false);
}

OverlayHost::~OverlayHost()
{
    impl.reset();
}

void OverlayHost::show (std::unique_ptr<OverlayPanel> panel, const juce::String& name)
{
    JUCE_ASSERT_MESSAGE_THREAD

    // Replacing a panel doesn't count as closing the overlay (no onClosed).
    impl->bury();
    impl->name = {};

    if (panel == nullptr)
    {
        setVisible (false);
        return;
    }

    if (! panel->requestClose)
    {
        juce::Component::SafePointer<OverlayHost> safe (this);
        auto* p = panel.get();

        panel->requestClose = [safe, p]
        {
            if (safe != nullptr && safe->getPanel() == p)
                safe->close();
        };
    }

    float radius = 10.0f;

    if (auto* base = dynamic_cast<overlay::PanelBase*> (panel.get()))
        radius = base->getTheme().rounding;

    impl->panel = std::move (panel);
    impl->name = name;
    impl->surface = std::make_unique<EmbeddedSurface> (*impl->panel, true);
    impl->surface->setCornerRadius (radius);

    addAndMakeVisible (*impl->surface);
    setVisible (true);
    resized();

    impl->raise();
    impl->requestOpenedCallback();
}

void OverlayHost::close()
{
    JUCE_ASSERT_MESSAGE_THREAD

    if (impl->panel == nullptr)
        return;

    const auto hadFocus = impl->panel->hasKeyboardFocus (true);

    impl->openPending = false;
    impl->bury();
    impl->name = {};
    setVisible (false);

    // Give the keyboard back to the editor (the panel's native window had it). The desktop hands it on to the
    // focused plugin if that one had it before the overlay opened (DesktopView::setOverlayActive).
    if (hadFocus)
        if (auto* top = getTopLevelComponent(); top != nullptr && top != this && top->isShowing()
                                                && top->getWantsKeyboardFocus())
            top->grabKeyboardFocus();

    if (onClosed)
        onClosed();
}

bool OverlayHost::isOpen() const noexcept
{
    return impl->panel != nullptr;
}

juce::String OverlayHost::getOpenName() const
{
    return impl->panel != nullptr ? impl->name : juce::String();
}

OverlayPanel* OverlayHost::getPanel() const noexcept
{
    return impl->panel.get();
}

void OverlayHost::resized()
{
    if (impl->surface != nullptr)
    {
        impl->surface->setBounds (getLocalBounds());
        impl->raise();
    }
}

} // namespace tr::ui
