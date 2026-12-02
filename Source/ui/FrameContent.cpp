// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "FrameContent.h"
#include "EmbeddedSurface.h"
#include "FitMath.h"
#include "NativeWindowing.h"

// Fit traces for the demo harness: dev builds only (TILERACK_DEV_TOOLS); in a release build the message isn't even built.
#if TILERACK_DEV_TOOLS
 #define TR_FIT_TRACE(message)  do { if (FrameContent::fitTrace != nullptr) FrameContent::fitTrace (message); } while (false)
#else
 #define TR_FIT_TRACE(message)  do {} while (false)
#endif

namespace tr::ui
{

namespace
{
    constexpr int kButtonSize = 22;
    constexpr int kButtonGap = 2;
    constexpr int kMissingCardW = 520;
    constexpr int kMissingCardH = 300;
    constexpr int kPanBarSize = 10;     // scroll strips along the edges of an editor larger than its tile

    /** A plugin-initiated resize this soon after our own fit is treated as the plugin snapping to its constraints
        (asynchronously), not as a change of its natural size. */
    constexpr double kSnapWindowMs = 400.0;

    enum MenuIds
    {
        idBypass = 1, idFloating, idPseudo, idFullscreen, idMaximize,
        idWorkspaceBase = 100, idSpecial = 199,
        idChainEarlier = 201, idChainLater,
        idToggleGroup = 301, idMoveOutOfGroup,
        idMoveIntoGroupLeft, idMoveIntoGroupRight, idMoveIntoGroupUp, idMoveIntoGroupDown,
        idLearn = 401,
        idClose = 501
    };

    juce::String formatLatency (int samples, double sampleRate)
    {
        if (samples <= 0 || sampleRate <= 0.0)
            return {};

        const auto ms = (double) samples * 1000.0 / sampleRate;
        return ms >= 100.0 ? juce::String (juce::roundToInt (ms)) + " ms"
                           : juce::String (ms, 1) + " ms";
    }

    juce::Colour textOn (juce::Colour fill, const Theme& theme)
    {
        return fill.getPerceivedBrightness() > 0.55f ? theme.background : theme.text;
    }
}

//==============================================================================
namespace
{

/** Small round icon button of the title bar (hover circle, hyprbars style). */
class TitleButton : public juce::Component,
                    public juce::SettableTooltipClient
{
public:
    TitleButton (Icon i, bool danger) : icon (i), isDanger (danger)
    {
        setMouseClickGrabsKeyboardFocus (false);
        setWantsKeyboardFocus (false);
        setRepaintsOnMouseActivity (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void setTheme (const Theme* t)            { theme = t; repaint(); }
    void setLit (bool shouldBeLit)
    {
        if (lit != shouldBeLit)
        {
            lit = shouldBeLit;
            repaint();
        }
    }

    std::function<void()> onMouseDown, onClick;

    void paint (juce::Graphics& g) override
    {
        if (theme == nullptr)
            return;

        const auto b = getLocalBounds().toFloat();
        const auto d = juce::jmin (b.getWidth(), b.getHeight()) - 2.0f;
        const auto circle = juce::Rectangle<float> (d, d).withCentre (b.getCentre());
        const auto hover = isMouseOver (true);
        const auto down = hover && isMouseButtonDown();

        auto iconColour = lit ? theme->bypassed : theme->textDim;

        if (hover)
        {
            if (isDanger)
            {
                g.setColour (theme->error.withAlpha (down ? 0.75f : 0.9f));
                g.fillEllipse (circle);
                iconColour = theme->surface;
            }
            else
            {
                g.setColour (down ? theme->surfaceHover.brighter (0.15f) : theme->surfaceHover);
                g.fillEllipse (circle);
                iconColour = lit ? theme->bypassed : theme->text;
            }
        }

        drawIcon (g, icon, circle.reduced (d * 0.22f), iconColour, 1.6f);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (onMouseDown != nullptr)
            onMouseDown();

        if (e.mods.isPopupMenu())
            return;

        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        repaint();

        if (e.mods.isPopupMenu() || ! getLocalBounds().contains (e.getPosition()))
            return;

        if (onClick != nullptr)
            onClick();
    }

private:
    Icon icon;
    bool isDanger = false;
    bool lit = false;
    const Theme* theme = nullptr;
};

//==============================================================================
/** Slim scroll strip shown along the bottom / right edge of a frame whose plugin editor is larger than the tile
    (the editor can't shrink further and can't be scaled): the hidden part stays reachable and visibly so. */
class PanBar : public juce::Component,
               public juce::SettableTooltipClient
{
public:
    explicit PanBar (bool isVertical) : vertical (isVertical)
    {
        setMouseClickGrabsKeyboardFocus (false);
        setWantsKeyboardFocus (false);
        setRepaintsOnMouseActivity (true);
    }

    void setTheme (const Theme* t)    { theme = t; repaint(); }

    void setRange (int newTotal, int newVisible, int newPosition)
    {
        if (newTotal != total || newVisible != visible || newPosition != position)
        {
            total = newTotal;
            visible = newVisible;
            position = newPosition;
            repaint();
        }
    }

    std::function<void (int newPosition)> onScroll;

    void paint (juce::Graphics& g) override
    {
        if (theme == nullptr)
            return;

        g.fillAll (theme->surface);

        // Hairline towards the editor, like the title bar's bottom line.
        g.setColour (theme->surfaceHover.withAlpha (0.6f));

        if (vertical)
            g.fillRect (0, 0, 1, getHeight());
        else
            g.fillRect (0, 0, getWidth(), 1);

        const auto thumb = thumbBounds();

        if (thumb.isEmpty())
            return;

        auto colour = theme->textFaint;

        if (dragging)                   colour = theme->accent;
        else if (isMouseOver (true))    colour = theme->textDim;

        fillPill (g, thumb, colour);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        const auto thumb = thumbBounds();
        const auto p = along (e.position);

        if (thumb.contains (e.position))
        {
            dragging = true;
            dragStartPosition = position;
            dragStartMouse = p;
        }
        else
        {
            // Page towards the click.
            const auto before = p < (vertical ? thumb.getY() : thumb.getX());
            scrollTo (position + (before ? -visible : visible) * 9 / 10);
        }

        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (! dragging)
            return;

        const auto track = trackLength();
        const auto thumbLen = thumbLength();

        if (track - thumbLen <= 0.0f)
            return;

        const auto delta = along (e.position) - dragStartMouse;
        scrollTo (dragStartPosition + juce::roundToInt (delta * (float) (total - visible) / (track - thumbLen)));
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        dragging = false;
        repaint();
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& wheel) override
    {
        const auto d = vertical ? wheel.deltaY : (! juce::approximatelyEqual (wheel.deltaX, 0.0f) ? wheel.deltaX : wheel.deltaY);
        scrollTo (position - juce::roundToInt (d * 160.0f));
    }

private:
    float along (juce::Point<float> p) const   { return vertical ? p.y : p.x; }
    float trackLength() const                   { return (float) (vertical ? getHeight() : getWidth()) - 4.0f; }

    float thumbLength() const
    {
        if (total <= 0)
            return 0.0f;

        return juce::jmin (trackLength(), juce::jmax (24.0f, trackLength() * (float) visible / (float) total));
    }

    juce::Rectangle<float> thumbBounds() const
    {
        const auto track = trackLength();
        const auto len = thumbLength();

        if (total <= visible || len <= 0.0f)
            return {};

        const auto start = 2.0f + (track - len) * (float) position / (float) juce::jmax (1, total - visible);
        const auto thickness = 4.0f;

        if (vertical)
            return { ((float) getWidth() - thickness) * 0.5f + 0.5f, start, thickness, len };

        return { start, ((float) getHeight() - thickness) * 0.5f + 0.5f, len, thickness };
    }

    void scrollTo (int newPosition)
    {
        newPosition = juce::jlimit (0, juce::jmax (0, total - visible), newPosition);

        if (newPosition != position && onScroll != nullptr)
            onScroll (newPosition);
    }

    const bool vertical;
    const Theme* theme = nullptr;
    int total = 0, visible = 0, position = 0;
    bool dragging = false;
    int dragStartPosition = 0;
    float dragStartMouse = 0.0f;
};

/** Holds the hosted editor inside its own native child window (EmbeddedSurface), which clips the plugin's view to
    the visible part of the content area so the pan bars next to it stay visible. */
struct EditorHolder : public juce::Component
{
    EditorHolder()
    {
        setWantsKeyboardFocus (false);
        setMouseClickGrabsKeyboardFocus (false);
    }

    void paint (juce::Graphics& g) override     { g.fillAll (background); }

    juce::Colour background { 0xff181825 };
};

} // namespace

//==============================================================================
struct FrameContent::Impl : private juce::ComponentListener
{
    //==========================================================================
    struct TitleBar : public juce::Component
    {
        explicit TitleBar (Impl& i) : impl (i)
        {
            setMouseClickGrabsKeyboardFocus (false);
            setWantsKeyboardFocus (false);
        }

        void paint (juce::Graphics& g) override        { impl.paintTitleBar (g, getLocalBounds()); }
        void resized() override                         { impl.layoutTitleBar(); }
        void mouseDown (const juce::MouseEvent& e) override       { impl.titleMouseDown (e); }
        void mouseDrag (const juce::MouseEvent& e) override       { impl.titleMouseDrag (e); }
        void mouseUp (const juce::MouseEvent& e) override         { impl.titleMouseUp (e); }
        void mouseDoubleClick (const juce::MouseEvent& e) override { impl.titleDoubleClick (e); }

        Impl& impl;
    };

    struct GroupBar : public juce::Component
    {
        explicit GroupBar (Impl& i) : impl (i)
        {
            setMouseClickGrabsKeyboardFocus (false);
            setWantsKeyboardFocus (false);
            setRepaintsOnMouseActivity (true);
        }

        void paint (juce::Graphics& g) override                   { impl.paintGroupBar (g, getLocalBounds()); }
        void mouseDown (const juce::MouseEvent& e) override       { impl.groupMouseDown (e); }

        Impl& impl;
    };

    //==========================================================================
    Impl (FrameContent& o, RackSession& s, wm::WindowId w)
        : owner (o), session (s), id (w)
    {
        for (auto* b : { &bypassButton, &floatButton, &maxButton, &closeButton })
        {
            b->setTheme (&theme);
            b->onMouseDown = [this] { activate(); };
            titleBar.addAndMakeVisible (*b);
        }

        bypassButton.setTooltip ("Bypass");
        floatButton.setTooltip ("Toggle floating");
        maxButton.setTooltip ("Maximize");
        closeButton.setTooltip ("Close");

        bypassButton.onClick = [this] { dispatch ("bypass", idArg()); };
        floatButton.onClick  = [this] { dispatchFocused ("togglefloating", {}); };
        maxButton.onClick    = [this] { dispatchFocused ("fullscreen", "1"); };
        closeButton.onClick  = [this] { dispatch ("closewindow", idArg()); };

        owner.addChildComponent (groupBar);
        owner.addChildComponent (titleBar);

        for (auto* bar : { &hBar, &vBar })
        {
            bar->setTheme (&theme);
            bar->setTooltip ("This plugin's editor is larger than its tile: scroll here, or maximize the window");
            owner.addChildComponent (*bar);
        }

        hBar.onScroll = [this] (int x) { pan.x = x; placeEditor(); };
        vBar.onScroll = [this] (int y) { pan.y = y; placeEditor(); };

        readSessionState();
        createEditor();
    }

    ~Impl() override
    {
        deleteEditor();
        destroyHolder();
    }

    void destroyHolder()
    {
        // The holder's window dies before the holder component (EmbeddedSurface contract).
        holderSurface.reset();
    }

    //==========================================================================
    void createEditor()
    {
        JUCE_ASSERT_MESSAGE_THREAD

        missing = session.isMissing (id);
        auto* plugin = missing ? nullptr : session.getPlugin (id);

        if (plugin == nullptr)
            return;

        auto& instance = plugin->getInstance();

        if (instance.hasEditor())
        {
            // createEditorAndMakeActive registers the editor as the processor's active editor (deleting it
            // unregisters). If somebody else still owns an active editor of this plugin we must not adopt it, so
            // the generic editor is shown instead.
            if (instance.getActiveEditor() == nullptr)
            {
                // A VST3/VST editor's plugin view window must not grab the activation (and the keyboard focus) when
                // it gets embedded (see makeChildStyle).
                const auto windowsBefore = native::unembeddedPeerWindows();
                editor.reset (instance.createEditorAndMakeActive());
                native::makeNewPeerWindowsChildStyle (windowsBefore);
            }
        }

        if (editor == nullptr)
        {
            editor = std::make_unique<juce::GenericAudioProcessorEditor> (instance);
            isGeneric = true;
        }

        editor->setMouseClickGrabsKeyboardFocus (true);
        naturalSize = { juce::jmax (1, editor->getWidth()), juce::jmax (1, editor->getHeight()) };

        if (! isGeneric)
            registerOwnSize (instance);

        // The editor lives in its own clipping child window inside this frame (see EditorHolder).
        holder.background = theme.surfaceAlt;
        holder.addAndMakeVisible (*editor);
        holderSurface = std::make_unique<EmbeddedSurface> (holder, true);
        owner.addAndMakeVisible (*holderSurface);

        editor->addComponentListener (this);
        placeEditor();
    }

    void deleteEditor()
    {
        if (editor == nullptr)
            return;

        editor->removeComponentListener (this);
        restoreNaturalSize();
        unregisterOwnSize();

        // Deleted while still in place (like JUCE's own plugin windows): the VST3 view gets removed() and
        // setFrame (nullptr) while its parent window still exists, and the processor's active editor is cleared.
        // ~Component then takes it out of our child list.
        editor.reset();
        currentScale = 1.0f;
    }

    /** Many resizable plugins remember their last editor size globally and reopen at it in every host (FabFilter
        keeps it in the registry). Every path that deletes a hosted editor comes through deleteEditor, which first
        puts a resizable editor back to the size the plugin chose itself (naturalSize ignores our fits and late
        snaps) at content scale 1, so what the plugin persists is its own size and never a tile size. Hidden first,
        so nothing jumps during the close animation. Synchronous and cheap: one scale reset + one setSize. Skipped
        when the plugin can't safely take it: crashed, or its window is already gone (a host that destroyed our
        window before deleting the editor normally leaves it alive, see native::PeerDestroyGuard).
        Several editors of the same plugin (in this TileRack or another one in the same host process) restore the
        plugin's shared own size (see registerOwnSize), so whichever closes last leaves the plugin's own size. */
    void restoreNaturalSize()
    {
        if (editor == nullptr || isGeneric || missing || ! editor->isResizable())
            return;

        const auto target = restoreTarget();
        const auto scaleBefore = currentScale;
        const auto scaled = ! juce::approximatelyEqual (scaleBefore, 1.0f);
        const auto before = currentEditorSize();

        if (! scaled && before == target)
            return;

        const auto* plugin = session.getPlugin (id);

        if (crashed || (plugin != nullptr && plugin->hasCrashed()) || holderSurface == nullptr
            || ! native::hasLiveWindow (holder))
        {
            TR_FIT_TRACE (title + " closing: natural size not restored (plugin crashed or window gone)");

            return;
        }

        holderSurface->setVisible (false);     // hides the holder's window, and the plugin view inside it

        const juce::ScopedValueSetter<bool> svs (inOwnFit, true);

        if (scaled)
            applyScale (1.0f);

        if (currentEditorSize() != target)
            editor->setSize (target.x, target.y);

        TR_FIT_TRACE (title + " closing: restored natural size " + juce::String (target.x) + "x"
                      + juce::String (target.y) + " (was " + juce::String (before.x) + "x"
                      + juce::String (before.y) + " at scale " + juce::String (scaleBefore, 2)
                      + ", now " + juce::String (editor->getWidth()) + "x"
                      + juce::String (editor->getHeight()) + ")");
    }

    //==========================================================================
    /** One "own size" per plugin, shared by every hosted editor of it in this process (all TileRack instances of a
        host share the plugin DLL and its global size memory). A plugin like FabFilter persists every resize
        globally and opens new editors at the stored size, so an editor created while another editor of the same
        plugin sits in a tile opens at that tile size: it must not become this editor's natural size, or restoring
        it on close would write a tile size again. Message thread only. */
    struct SharedOwnSize
    {
        juce::Point<int> size;              // the plugin's own size (first editor's size / plugin-initiated resizes)
        std::vector<Impl*> editors;         // live editors registered under this key
    };

    static std::map<juce::String, SharedOwnSize>& sharedOwnSizes()
    {
        static std::map<juce::String, SharedOwnSize> map;
        return map;
    }

    SharedOwnSize* findSharedOwnSize() const
    {
        if (ownSizeKey.isEmpty())
            return nullptr;

        auto& map = sharedOwnSizes();
        const auto it = map.find (ownSizeKey);
        return it != map.end() ? &it->second : nullptr;
    }

    void registerOwnSize (juce::AudioPluginInstance& instance)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        unregisterOwnSize();
        ownSizeKey = instance.getPluginDescription().createIdentifierString();

        if (ownSizeKey.isEmpty())
            return;

        auto& entry = sharedOwnSizes()[ownSizeKey];

        if (entry.editors.empty() || naturalSize == entry.size)
        {
            // The first editor of this plugin defines its own size (a later one opening at it agrees).
            if (entry.editors.empty())
                entry.size = naturalSize;

            followsSharedSize = true;
        }
        else if (openedAtSiblingHostSize (entry))
        {
            // Opened at the size a live sibling was given by a host (our fit): remembered globally by the plugin,
            // not chosen by it. The plugin's own size is the shared one.
            TR_FIT_TRACE (title + " opened at another instance's size " + juce::String (naturalSize.x)
                          + "x" + juce::String (naturalSize.y) + ": natural size is the plugin's own "
                          + juce::String (entry.size.x) + "x" + juce::String (entry.size.y));

            naturalSize = entry.size;
            followsSharedSize = true;
        }
        else
        {
            // A size of its own (e.g. kept in this instance's state): restored as is, the shared size stays.
            followsSharedSize = false;
        }

        entry.editors.push_back (this);
    }

    /** True if the size this editor opened at is the current size of another live editor of the same plugin. */
    bool openedAtSiblingHostSize (const SharedOwnSize& entry) const
    {
        const auto within2 = [] (juce::Point<int> a, juce::Point<int> b)
        {
            return std::abs (a.x - b.x) <= 2 && std::abs (a.y - b.y) <= 2;
        };

        for (const auto* other : entry.editors)
        {
            if (other == this || other->editor == nullptr)
                continue;

            if (within2 (naturalSize, other->currentEditorSize())
                || within2 (naturalSize, { other->editor->getWidth(), other->editor->getHeight() }))
                return true;
        }

        return false;
    }

    void unregisterOwnSize()
    {
        if (ownSizeKey.isEmpty())
            return;

        auto& map = sharedOwnSizes();
        const auto it = map.find (ownSizeKey);

        if (it != map.end())
        {
            auto& editors = it->second.editors;
            editors.erase (std::remove (editors.begin(), editors.end(), this), editors.end());

            if (editors.empty())
                map.erase (it);
        }

        ownSizeKey = {};
        followsSharedSize = false;
    }

    /** The plugin chose a new size itself (not a late snap): it is the plugin's own size from now on. */
    void ownSizeChanged()
    {
        if (! followsSharedSize)
            return;

        if (auto* entry = findSharedOwnSize())
            entry->size = naturalSize;
    }

    /** The size a closing editor goes back to: the plugin's shared own size, or this editor's own natural size. */
    juce::Point<int> restoreTarget() const
    {
        if (followsSharedSize)
            if (const auto* entry = findSharedOwnSize())
                return entry->size;

        return naturalSize;
    }

    //==========================================================================
    void readSessionState()
    {
        const auto* w = session.getWindowManager().getWindow (id);
        auto* plugin = session.getPlugin (id);

        auto newTitle = session.getWindowTitle (id);

        if (newTitle.isEmpty() && w != nullptr)
            newTitle = w->title;

        auto newManufacturer = w != nullptr ? w->klass : juce::String();

        if (newManufacturer.isEmpty() && plugin != nullptr)
            newManufacturer = plugin->getInstance().getPluginDescription().manufacturerName;

        const auto newMissing = session.isMissing (id);
        const auto newBypassed = plugin != nullptr && plugin->isBypassed();
        const auto newCrashed = plugin != nullptr && plugin->hasCrashed();

        juce::String newLatency;

        if (plugin != nullptr)
            newLatency = formatLatency (plugin->getLatencySamples(), plugin->getInstance().getSampleRate());

        const auto changed = newTitle != title || newManufacturer != manufacturer || newMissing != missing
                             || newBypassed != bypassed || newCrashed != crashed || newLatency != latencyText;

        title = newTitle;
        manufacturer = newManufacturer;
        missing = newMissing;
        bypassed = newBypassed;
        crashed = newCrashed;
        latencyText = newLatency;

        bypassButton.setLit (bypassed);
        bypassButton.setTooltip (bypassed ? "Bypassed (click to enable)" : "Bypass");
        owner.setTitle (title);

        if (changed)
        {
            layoutTitleBar();
            titleBar.repaint();

            if (editor == nullptr)
                owner.repaint();
        }
    }

    //==========================================================================
    int groupBarHeight() const
    {
        return theme.groupbar && ! groupTitles.isEmpty() ? juce::jmax (0, theme.groupbarHeight) : 0;
    }

    int titleBarHeight() const
    {
        return theme.titlebars ? juce::jmax (0, theme.titlebarHeight) : 0;
    }

    int decorationHeight() const    { return groupBarHeight() + titleBarHeight(); }

    juce::Rectangle<int> virtualFrame() const
    {
        return virtualFrameOverride.isEmpty() ? owner.getLocalBounds() : virtualFrameOverride;
    }

    juce::Rectangle<int> contentArea() const
    {
        auto r = virtualFrame();
        r.removeFromTop (juce::jmin (r.getHeight(), decorationHeight()));
        return r;
    }

    void layoutDecorations()
    {
        auto r = virtualFrame();

        const auto gh = juce::jmin (r.getHeight(), groupBarHeight());
        groupBar.setVisible (gh > 0);
        groupBar.setBounds (r.removeFromTop (gh));

        const auto th = juce::jmin (r.getHeight(), titleBarHeight());
        titleBar.setVisible (th > 0);
        titleBar.setBounds (r.removeFromTop (th));
    }

    //==========================================================================
    /** Cheap: keeps the editor's current size and only positions it in the content area (used while frames animate
        and after plugin-initiated resizes): centred on an axis where it fits, top/left-aligned (clipped by the
        frame) where it doesn't - the same rule fitEditor uses. */
    void placeEditor()
    {
        if (editor == nullptr || holderSurface == nullptr)
        {
            for (auto* bar : { &hBar, &vBar })
                bar->setVisible (false);

            if (holderSurface != nullptr)
                holderSurface->setVisible (false);

            return;
        }

        // Pan bars along the edges where the editor overflows the content area (reserving one may make the other
        // axis overflow too).
        const auto area = contentArea();
        const auto size = currentEditorSize();
        auto needH = size.x > area.getWidth() + 1;
        auto needV = size.y > area.getHeight() + 1;

        if (needH && ! needV)   needV = size.y > area.getHeight() - kPanBarSize + 1;
        if (needV && ! needH)   needH = size.x > area.getWidth() - kPanBarSize + 1;

        // Too small to be useful: just clip.
        if (area.getWidth() < 3 * kPanBarSize || area.getHeight() < 3 * kPanBarSize)
            needH = needV = false;

        auto view = area;
        juce::Rectangle<int> hStrip, vStrip;

        if (needH)  hStrip = view.removeFromBottom (kPanBarSize);
        if (needV)  vStrip = view.removeFromRight (kPanBarSize);

        if (needH && needV)
            hStrip = hStrip.withWidth (view.getWidth());

        pan.x = needH ? juce::jlimit (0, juce::jmax (0, size.x - view.getWidth()), pan.x) : 0;
        pan.y = needV ? juce::jlimit (0, juce::jmax (0, size.y - view.getHeight()), pan.y) : 0;

        hBar.setVisible (needH);
        vBar.setVisible (needV);

        if (needH)
        {
            hBar.setBounds (hStrip);
            hBar.setRange (size.x, view.getWidth(), pan.x);
        }

        if (needV)
        {
            vBar.setBounds (vStrip);
            vBar.setRange (size.y, view.getHeight(), pan.y);
        }

        holderSurface->setBounds (view);
        holderSurface->setVisible (true);

        const auto bounds = fit::placeInArea (view.withZeroOrigin(), size) - pan;

        if (editor->getPosition() != bounds.getPosition())
        {
            const juce::ScopedValueSetter<bool> svs (inOwnFit, true);
            editor->setTopLeftPosition (bounds.getPosition());
        }
    }

    /** The editor's on-screen size in our coordinates (transforms included). */
    juce::Point<int> currentEditorSize() const
    {
        if (editor == nullptr)
            return {};

        if (editor->isTransformed())
        {
            const auto b = editor->getBoundsInParent();
            return { b.getWidth(), b.getHeight() };
        }

        return { editor->getWidth(), editor->getHeight() };
    }

    bool isResizableEditor() const
    {
        if (editor == nullptr)
            return true;   // the placeholder card takes any size

        return isGeneric || editor->isResizable();
    }

    void applyScale (float scale)
    {
        if (editor == nullptr || isGeneric || juce::approximatelyEqual (scale, currentScale))
            return;

        editor->setScaleFactor (scale);
        currentScale = scale;
    }

    void fitEditor()
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (editor == nullptr)
            return;

        const juce::ScopedValueSetter<bool> svs (inOwnFit, true);
        const auto area = contentArea();
        const auto mode = fit::parseMode (session.getConfig().fit);
        const auto resizable = isResizableEditor();

        const auto result = fit::computeFit (area, naturalSize, resizable, mode, ! scaleUnsupported && ! isGeneric);

        if (result.resize)
        {
            fitResizable (area, mode);
        }
        else
        {
            // center mode with a resizable editor: show it at its natural size.
            if (resizable && currentScale == 1.0f && currentEditorSize() != naturalSize)
                editor->setSize (naturalSize.x, naturalSize.y);

            if (! juce::approximatelyEqual (result.scale, currentScale))
            {
                applyScale (result.scale);

                if (! juce::approximatelyEqual (result.scale, 1.0f) && ! scaleWasHonoured (result.scale))
                {
                    if (editor->isTransformed())
                    {
                        // AudioProcessorEditor's default setScaleFactor (a component transform): not wanted.
                        scaleUnsupported = true;
                        applyScale (1.0f);
                        postNaturalSizeChanged();   // a pseudotiled frame sized for the scaled editor grows back
                    }
                    else
                    {
                        // Some plugins apply a content scale asynchronously (IPlugFrame::resizeView later on).
                        verifyScaleLater (result.scale);
                    }
                }
            }

            placeEditor();
        }

        lastFitTime = juce::Time::getMillisecondCounterHiRes();
        updateFitBadge (area);

        TR_FIT_TRACE ("fitEditor " + owner.describeFit());
    }

    /** Resizable editors fill the area. Many plugins stop at a minimum size, which would cut off the bottom/right
        part of their UI in a small tile: the minimum is learned from the size the editor snaps to, and the plugin is
        scaled down (VST3 content scale) until that minimum fits (fit::scaleForMinimum). When the tile grows again the
        scale goes back up (to 1 once the minimum fits). Plugins without content-scale support are clipped, and the
        title bar says so ("clipped" badge). */
    void fitResizable (juce::Rectangle<int> area, fit::Mode mode)
    {
        if (area.getWidth() <= 0 || area.getHeight() <= 0)
        {
            placeEditor();
            return;
        }

        const auto canScale = ! scaleUnsupported && ! isGeneric;

        for (int attempt = 0; attempt < 3; ++attempt)
        {
            const auto wanted = fit::scaleForMinimum (area, learnedMinimum, mode, canScale);
            const auto sizeBefore = currentEditorSize();
            const auto rescaled = ! juce::approximatelyEqual (wanted, currentScale);

            if (rescaled)
                applyScale (wanted);

            editor->setSize (area.getWidth(), area.getHeight());

            TR_FIT_TRACE (title + " attempt " + juce::String (attempt) + " scale "
                          + juce::String (currentScale, 2) + " asked " + juce::String (area.getWidth())
                          + "x" + juce::String (area.getHeight()) + " got "
                          + juce::String (currentEditorSize().x) + "x"
                          + juce::String (currentEditorSize().y));

            // A plugin that ignores the scale (or applies it later) keeps its old snapped size: don't escalate,
            // verifyResizableScaleLater decides.
            if (rescaled && attempt > 0 && currentEditorSize() == sizeBefore)
                break;

            learnMinimum (area);

            // Done when the (possibly updated) minimum doesn't ask for a smaller scale than the current one.
            if (fit::scaleForMinimum (area, learnedMinimum, mode, canScale) >= currentScale - 0.005f)
                break;
        }

        // Still overflowing on exactly one axis: the pan bar along that edge takes kPanBarSize from the other axis,
        // so ask for that much less there (otherwise the strip would cut off the editor's other edge as well).
        {
            const auto size = currentEditorSize();
            const auto overX = size.x > area.getWidth() + 1;
            const auto overY = size.y > area.getHeight() + 1;

            if (overX != overY && area.getWidth() >= 3 * kPanBarSize && area.getHeight() >= 3 * kPanBarSize)
            {
                if (overY)
                    editor->setSize (area.getWidth() - kPanBarSize, area.getHeight());
                else
                    editor->setSize (area.getWidth(), area.getHeight() - kPanBarSize);
            }
        }

        // The plugin may have snapped to its own size constraints: centre a smaller result, pan a larger one.
        placeEditor();

        if (currentScale < 0.995f && isClippedIn (area))
            verifyResizableScaleLater (currentScale);
    }

    /** Learns the editor's minimum size (at scale 1) from what it did with the size we asked for. */
    void learnMinimum (juce::Rectangle<int> area)
    {
        const auto size = currentEditorSize();
        const auto s = currentScale > 0.0f ? (double) currentScale : 1.0;

        const auto unscaled = juce::approximatelyEqual (currentScale, 1.0f);

        const auto learnAxis = [s, unscaled] (int& minimum, int& snap, int actual, int wanted)
        {
            if (actual > wanted)
            {
                minimum = juce::jmax (minimum, (int) std::ceil (actual / s - 0.01));

                if (unscaled)
                    snap = actual;
            }
            else if (minimum > 0 && actual < (int) std::floor (minimum * s) - 2)
            {
                minimum = 0;    // it got smaller than we thought it could: forget the old minimum
                snap = 0;
            }
        };

        learnAxis (learnedMinimum.x, unscaledSnap.x, size.x, area.getWidth());
        learnAxis (learnedMinimum.y, unscaledSnap.y, size.y, area.getHeight());
    }

    bool isClippedIn (juce::Rectangle<int> area) const
    {
        const auto size = currentEditorSize();
        return size.x > area.getWidth() + 1 || size.y > area.getHeight() + 1;
    }

    /** A resizable editor that still overflows after we scaled it down: either the plugin applies the content scale
        asynchronously (fit again), or it ignores it (stop scaling it, clip instead). */
    void verifyResizableScaleLater (float scale)
    {
        juce::Component::SafePointer<FrameContent> safe (&owner);

        juce::Timer::callAfterDelay (500, [safe, scale]
        {
            auto* f = safe.getComponent();

            if (f == nullptr || f->impl == nullptr)
                return;

            auto& i = *f->impl;

            if (i.editor == nullptr || ! juce::approximatelyEqual (i.currentScale, scale))
                return;

            const auto area = i.contentArea();

            if (! i.isClippedIn (area))
                return;

            // Still (about) as big as it was at scale 1: the plugin ignores the content scale.
            const auto size = i.currentEditorSize();
            const auto ignored = (i.unscaledSnap.x > 0 && size.x >= (int) std::floor (i.unscaledSnap.x * 0.97))
                              || (i.unscaledSnap.y > 0 && size.y >= (int) std::floor (i.unscaledSnap.y * 0.97));

            TR_FIT_TRACE (i.title + " still clipped 500 ms after scaling: " + f->describeFit()
                          + (ignored ? " -> content scale ignored" : " -> refit"));

            if (ignored)
            {
                i.scaleUnsupported = true;
                i.learnedMinimum = i.unscaledSnap;
            }
            else if (area == i.retriedArea && juce::approximatelyEqual (scale, i.retriedScale))
            {
                // Already re-fitted once for this tile and scale and it still overflows (e.g. even the smallest
                // scale is too big for a tiny tile): stay clipped instead of re-fitting every 500 ms (flicker).
                return;
            }

            i.retriedArea = area;
            i.retriedScale = scale;
            i.fitEditor();
        });
    }

    void updateFitBadge (juce::Rectangle<int> area)
    {
        juce::String text;
        auto clipped = false;

        if (editor != nullptr && area.getWidth() > 0 && area.getHeight() > 0)
        {
            if (isClippedIn (area))
            {
                text = "clipped";
                clipped = true;
            }
            else if (currentScale < 0.995f || currentScale > 1.005f)
            {
                text = juce::String (juce::roundToInt (currentScale * 100.0f)) + "%";
            }
        }

        if (text != fitBadge || clipped != fitClipped)
        {
            fitBadge = text;
            fitClipped = clipped;
            titleBar.repaint();
        }
    }

    /** If the plugin still hasn't taken the content scale after a moment, it doesn't support it (no VST3
        IPlugViewContentScaleSupport, or it ignores it): go back to 1 for good and let the frame clip instead. */
    void verifyScaleLater (float scale)
    {
        juce::Component::SafePointer<FrameContent> safe (&owner);

        juce::Timer::callAfterDelay (500, [safe, scale]
        {
            auto* f = safe.getComponent();

            if (f == nullptr || f->impl == nullptr)
                return;

            auto& i = *f->impl;

            if (i.editor == nullptr || ! juce::approximatelyEqual (i.currentScale, scale) || i.scaleWasHonoured (scale))
                return;

            i.scaleUnsupported = true;
            i.postNaturalSizeChanged();     // a pseudotiled frame sized for the scaled editor must grow back

            {
                const juce::ScopedValueSetter<bool> svs (i.inOwnFit, true);
                i.applyScale (1.0f);
            }

            i.placeEditor();
            i.updateFitBadge (i.contentArea());
        });
    }

    bool scaleWasHonoured (float scale) const
    {
        if (editor == nullptr || editor->isTransformed())
            return false;

        const auto expected = fit::scaledSize (naturalSize, scale);
        const auto actual = currentEditorSize();
        const auto tolerance = juce::jmax (3, juce::roundToInt (0.03 * juce::jmax (expected.x, expected.y)));
        return std::abs (actual.x - expected.x) <= tolerance && std::abs (actual.y - expected.y) <= tolerance;
    }

    //==========================================================================
    void componentMovedOrResized (juce::Component& c, bool, bool wasResized) override
    {
        if (&c != editor.get() || ! wasResized || inOwnFit)
            return;

        const auto now = juce::Time::getMillisecondCounterHiRes();
        // Also fixed editors that apply a content scale asynchronously (resizeView shortly after our fit).
        const auto isLateSnap = (isResizableEditor() || ! juce::approximatelyEqual (currentScale, 1.0f))
                                && now - lastFitTime < kSnapWindowMs;

        TR_FIT_TRACE (title + " plugin resized itself to " + juce::String (editor->getWidth()) + "x"
                      + juce::String (editor->getHeight()) + (isLateSnap ? " (late snap)" : ""));

        if (! isLateSnap)
        {
            auto size = juce::Point<int> (editor->getWidth(), editor->getHeight());

            if (currentScale != 1.0f && currentScale > 0.0f)
                size = { juce::roundToInt (size.x / currentScale), juce::roundToInt (size.y / currentScale) };

            size = { juce::jmax (1, size.x), juce::jmax (1, size.y) };

            // Unscaling a scaled size is only exact to about 1 / scale px: within that it is the same natural size
            // (otherwise rounding could feed back into the layout over and over).
            const auto tolerance = currentScale > 0.0f && currentScale < 1.0f
                                     ? (int) std::ceil (1.0 / currentScale) : 0;

            if (std::abs (size.x - naturalSize.x) > tolerance || std::abs (size.y - naturalSize.y) > tolerance)
            {
                naturalSize = size;
                ownSizeChanged();
                postNaturalSizeChanged();
            }
        }

        // Plugins resize from inside their own callbacks (IPlugFrame::resizeView): re-position asynchronously.
        juce::Component::SafePointer<FrameContent> safe (&owner);
        juce::MessageManager::callAsync ([safe]
        {
            if (auto* f = safe.getComponent())
                f->impl->placeEditor();
        });
    }

    void postNaturalSizeChanged()
    {
        if (naturalChangePending)
            return;

        naturalChangePending = true;
        juce::Component::SafePointer<FrameContent> safe (&owner);

        juce::MessageManager::callAsync ([safe]
        {
            if (auto* f = safe.getComponent())
            {
                f->impl->naturalChangePending = false;

                if (f->callbacks.naturalSizeChanged != nullptr)
                    f->callbacks.naturalSizeChanged();
            }
        });
    }

    //==========================================================================
    juce::String idArg() const      { return "id:" + juce::String ((juce::int64) id); }

    void activate()
    {
        if (owner.callbacks.activated != nullptr)
            owner.callbacks.activated();
    }

    void dispatch (const juce::String& dispatcher, const juce::String& args)
    {
        if (owner.callbacks.dispatch != nullptr)
            owner.callbacks.dispatch (dispatcher, args);
    }

    /** WM dispatchers act on the focused window: make sure it is this one (focus may have moved meanwhile). */
    void dispatchFocused (const juce::String& dispatcher, const juce::String& args)
    {
        activate();
        dispatch (dispatcher, args);
    }

    //== title bar ===============================================================================================
    void titleMouseDown (const juce::MouseEvent& e)
    {
        activate();

        if (e.mods.isPopupMenu())
        {
            showMenu();
            return;
        }

        draggingTitle = true;

        if (owner.callbacks.titleMouseDown != nullptr)
            owner.callbacks.titleMouseDown (e.getEventRelativeTo (&owner));
    }

    void titleMouseDrag (const juce::MouseEvent& e)
    {
        if (draggingTitle && owner.callbacks.titleMouseDrag != nullptr)
            owner.callbacks.titleMouseDrag (e.getEventRelativeTo (&owner));
    }

    void titleMouseUp (const juce::MouseEvent& e)
    {
        if (! draggingTitle)
            return;

        draggingTitle = false;

        if (owner.callbacks.titleMouseUp != nullptr)
            owner.callbacks.titleMouseUp (e.getEventRelativeTo (&owner));
    }

    void titleDoubleClick (const juce::MouseEvent& e)
    {
        if (e.mods.isPopupMenu())
            return;

        if (owner.callbacks.titleDoubleClick != nullptr)
            owner.callbacks.titleDoubleClick();
    }

    void layoutTitleBar()
    {
        auto r = titleBar.getLocalBounds().reduced (0, juce::jmax (0, (titleBar.getHeight() - kButtonSize) / 2));
        r.removeFromRight (6);

        for (auto* b : { &closeButton, &maxButton, &floatButton, &bypassButton })
        {
            b->setBounds (r.removeFromRight (kButtonSize));
            r.removeFromRight (kButtonGap);
        }

        // Hide the buttons that would overlap the name when the frame is very narrow (close stays).
        const auto minLeft = 10 + 8 + 8 + 40;
        bypassButton.setVisible (bypassButton.getX() >= minLeft);
        floatButton.setVisible (floatButton.getX() >= minLeft);
        maxButton.setVisible (maxButton.getX() >= minLeft);

        auto leftmost = closeButton.getX();

        for (auto* b : { &maxButton, &floatButton, &bypassButton })
            if (b->isVisible())
                leftmost = juce::jmin (leftmost, b->getX());

        buttonsLeft = leftmost;
    }

    void paintTitleBar (juce::Graphics& g, juce::Rectangle<int> bounds)
    {
        g.setColour (theme.surface);
        g.fillRect (bounds);

        auto r = bounds.toFloat();
        const auto h = r.getHeight();

        if (focused && theme.activeBorder.colours.size() > 0)
        {
            const auto line = r.withTop (r.getBottom() - 2.0f);

            if (theme.activeBorder.colours.size() > 1)
                g.setGradientFill (theme.activeBorder.toColourGradient (line));
            else
                g.setColour (theme.activeBorder.first());

            g.fillRect (line);
        }
        else
        {
            g.setColour (theme.surfaceHover.withAlpha (0.6f));
            g.fillRect (r.withTop (r.getBottom() - 1.0f));
        }

        // Status dot.
        auto dotColour = focused ? theme.accent : theme.textFaint;

        if (bypassed)           dotColour = theme.bypassed;
        if (crashed || missing) dotColour = theme.error;

        auto x = 10.0f;
        const auto dot = 7.0f;
        g.setColour (dotColour);
        g.fillEllipse (x, (h - dot) * 0.5f, dot, dot);
        x += dot + 8.0f;

        // Badges (right, before the buttons): latency, then the fit state ("80%" scaled down / "clipped").
        auto right = (float) buttonsLeft - 6.0f;

        const auto drawBadge = [&] (const juce::String& text, juce::Colour fill, juce::Colour ink)
        {
            if (text.isEmpty())
                return;

            const auto badgeFont = theme.font (11.0f);
            const auto tw = juce::GlyphArrangement::getStringWidth (badgeFont, text);
            const auto bw = std::ceil (tw) + 12.0f;
            const auto bh = juce::jmin (16.0f, h - 6.0f);

            if (right - bw > x + 60.0f)
            {
                const auto badge = juce::Rectangle<float> (right - bw, (h - bh) * 0.5f, bw, bh);
                fillPill (g, badge, fill);
                g.setColour (ink);
                g.setFont (badgeFont);
                g.drawText (text, badge, juce::Justification::centred, false);
                right = badge.getX() - 6.0f;
            }
        };

        drawBadge (latencyText, theme.surfaceHover, theme.textDim);

        if (fitClipped)
            drawBadge (fitBadge, theme.warning.withAlpha (0.18f), theme.warning);
        else
            drawBadge (fitBadge, theme.surfaceHover, theme.textDim);

        right -= 2.0f;

        // Name (bold) + manufacturer (dim), truncated.
        const auto nameFont = theme.font (13.0f, true);
        const auto makerFont = theme.font (12.0f);
        const auto avail = juce::jmax (0.0f, right - x);
        auto text = title.isNotEmpty() ? title : juce::String ("plugin");

        if (crashed)
            text << "  (crashed)";
        else if (missing)
            text << "  (missing)";

        const auto nameW = juce::jmin (avail, std::ceil (juce::GlyphArrangement::getStringWidth (nameFont, text)) + 1.0f);

        g.setFont (nameFont);
        g.setColour ((crashed || missing) ? theme.error : (focused ? theme.text : theme.textDim));
        g.drawText (text, juce::Rectangle<float> (x, 0.0f, nameW, h), juce::Justification::centredLeft, true);

        const auto makerX = x + nameW + 8.0f;

        if (manufacturer.isNotEmpty() && right - makerX > 24.0f)
        {
            g.setFont (makerFont);
            g.setColour (theme.textFaint);
            g.drawText (manufacturer, juce::Rectangle<float> (makerX, 0.0f, right - makerX, h),
                        juce::Justification::centredLeft, true);
        }

        if (! focused && theme.inactiveDim > 0.0f)
        {
            g.setColour (juce::Colours::black.withAlpha (juce::jlimit (0.0f, 0.8f, theme.inactiveDim * 0.6f)));
            g.fillRect (bounds);
        }
    }

    //== group bar ===============================================================================================
    juce::Rectangle<int> tabBounds (int index, juce::Rectangle<int> bounds) const
    {
        const auto n = groupTitles.size();

        if (n <= 0)
            return {};

        const auto x0 = bounds.getX() + (bounds.getWidth() * index) / n;
        const auto x1 = bounds.getX() + (bounds.getWidth() * (index + 1)) / n;
        return { x0, bounds.getY(), x1 - x0, bounds.getHeight() };
    }

    void paintGroupBar (juce::Graphics& g, juce::Rectangle<int> bounds)
    {
        g.setColour (theme.surfaceAlt);
        g.fillRect (bounds);

        const auto font = theme.font (12.0f, false);
        const auto mouse = groupBar.getMouseXYRelative();
        const auto hovering = groupBar.isMouseOver (true);

        for (int i = 0; i < groupTitles.size(); ++i)
        {
            const auto tab = tabBounds (i, bounds).toFloat().reduced (1.5f, 2.0f);

            if (tab.getWidth() < 4.0f || tab.getHeight() < 4.0f)
                continue;

            const auto active = i == groupActive;
            const auto& gradient = active ? theme.groupActive : theme.groupInactive;
            auto fill = gradient.first();

            if (! active && hovering && tab.contains (mouse.toFloat()))
                fill = fill.brighter (0.25f);

            if (gradient.colours.size() > 1)
                g.setGradientFill (gradient.toColourGradient (tab));
            else
                g.setColour (fill);

            g.fillRoundedRectangle (tab, 4.0f);

            g.setFont (active ? theme.font (12.0f, true) : font);
            g.setColour (active ? textOn (fill, theme) : theme.textDim);
            g.drawText (groupTitles[i], tab.reduced (6.0f, 0.0f), juce::Justification::centred, true);
        }
    }

    void groupMouseDown (const juce::MouseEvent& e)
    {
        activate();

        if (e.mods.isPopupMenu())
        {
            showMenu();
            return;
        }

        for (int i = 0; i < groupTitles.size(); ++i)
        {
            if (! tabBounds (i, groupBar.getLocalBounds()).contains (e.getPosition()))
                continue;

            if (owner.callbacks.groupTabClicked != nullptr)
                owner.callbacks.groupTabClicked (i);
            else
                dispatch ("changegroupactive", juce::String (i + 1));

            return;
        }
    }

    //== context menu ============================================================================================
    void showMenu()
    {
        const auto* w = session.getWindowManager().getWindow (id);
        const auto isFloating = w != nullptr && w->floating;
        const auto isPseudo = w != nullptr && w->pseudo;
        const auto fs = w != nullptr ? w->fullscreen : wm::FullscreenMode::none;
        const auto grouped = w != nullptr && w->group != wm::kNoGroup;
        const auto hasPlugin = session.getPlugin (id) != nullptr;
        const auto& settings = session.getWindowManager().getSettings();

        juce::PopupMenu menu;
        menu.addSectionHeader (title.isNotEmpty() ? title : juce::String ("plugin"));
        menu.addItem (idBypass, "Bypass", hasPlugin, bypassed);
        menu.addSeparator();
        menu.addItem (idFloating, "Floating", true, isFloating);
        menu.addItem (idPseudo, "Pseudotile", ! isFloating && settings.pseudotile, isPseudo);
        menu.addItem (idFullscreen, "Fullscreen", true, fs == wm::FullscreenMode::fullscreen);
        menu.addItem (idMaximize, "Maximize", true, fs == wm::FullscreenMode::maximize);

        juce::PopupMenu workspaces;
        const auto count = juce::jlimit (1, wm::kMaxWorkspaces, settings.workspaceCount);

        for (int n = 1; n <= count; ++n)
            workspaces.addItem (idWorkspaceBase + n, "Workspace " + juce::String (n), true,
                                w != nullptr && w->workspace == n);

        workspaces.addSeparator();
        workspaces.addItem (idSpecial, "Special (scratchpad)", true,
                            w != nullptr && w->workspace == wm::kSpecialWorkspace);
        menu.addSubMenu ("Move to workspace", workspaces);

        juce::PopupMenu chain;
        chain.addItem (idChainEarlier, "Move earlier", hasPlugin);
        chain.addItem (idChainLater, "Move later", hasPlugin);
        menu.addSubMenu ("Chain", chain);

        juce::PopupMenu group;
        group.addItem (idToggleGroup, grouped ? "Dissolve group" : "Make group", ! isFloating);
        group.addItem (idMoveOutOfGroup, "Move out of group", grouped);

        // Always enabled: the window manager ignores a direction without a group next to it.
        juce::PopupMenu into;
        into.addItem (idMoveIntoGroupLeft, "Left", ! isFloating);
        into.addItem (idMoveIntoGroupRight, "Right", ! isFloating);
        into.addItem (idMoveIntoGroupUp, "Up", ! isFloating);
        into.addItem (idMoveIntoGroupDown, "Down", ! isFloating);
        group.addSubMenu ("Move into group", into, ! isFloating);
        menu.addSubMenu ("Group", group);

        menu.addSeparator();
        menu.addItem (idLearn, "Learn macro from this plugin", hasPlugin && session.getMacroBank() != nullptr);
        menu.addSeparator();
        menu.addItem (idClose, "Close");

        juce::Component::SafePointer<FrameContent> safe (&owner);

        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&titleBar)
                                                     .withMousePosition()
                                                     .withDeletionCheck (owner),
                            [safe] (int result)
                            {
                                if (auto* f = safe.getComponent(); f != nullptr && result != 0)
                                    f->impl->menuItemChosen (result);
                            });
    }

    void menuItemChosen (int result)
    {
        if (result > idWorkspaceBase && result <= idWorkspaceBase + wm::kMaxWorkspaces)
        {
            dispatchFocused ("movetoworkspace", juce::String (result - idWorkspaceBase));
            return;
        }

        switch (result)
        {
            case idBypass:          dispatch ("bypass", idArg()); break;
            case idFloating:        dispatchFocused ("togglefloating", {}); break;
            case idPseudo:          dispatchFocused ("pseudo", {}); break;
            case idFullscreen:      dispatchFocused ("fullscreen", "0"); break;
            case idMaximize:        dispatchFocused ("fullscreen", "1"); break;
            case idSpecial:         dispatchFocused ("movetoworkspace", "special"); break;
            case idChainEarlier:    dispatch ("chainmove", "-1 " + idArg()); break;
            case idChainLater:      dispatch ("chainmove", "+1 " + idArg()); break;
            case idToggleGroup:     dispatchFocused ("togglegroup", {}); break;
            case idMoveOutOfGroup:  dispatchFocused ("moveoutofgroup", {}); break;
            case idMoveIntoGroupLeft:   dispatchFocused ("moveintogroup", "l"); break;
            case idMoveIntoGroupRight:  dispatchFocused ("moveintogroup", "r"); break;
            case idMoveIntoGroupUp:     dispatchFocused ("moveintogroup", "u"); break;
            case idMoveIntoGroupDown:   dispatchFocused ("moveintogroup", "d"); break;
            case idLearn:           dispatchFocused ("learn", {}); break;
            case idClose:           dispatch ("closewindow", idArg()); break;
            default:                break;
        }
    }

    //== body ====================================================================================================
    void paintBody (juce::Graphics& g)
    {
        g.fillAll (theme.surfaceAlt);

        if (editor != nullptr || editorDeleted)
            return;

        const auto area = contentArea();

        if (area.getWidth() < 40 || area.getHeight() < 40)
            return;

        const auto card = area.toFloat()
                              .withSizeKeepingCentre (juce::jmin ((float) area.getWidth() - 24.0f, 420.0f),
                                                      juce::jmin ((float) area.getHeight() - 24.0f, 170.0f));

        if (card.getWidth() < 60.0f || card.getHeight() < 40.0f)
            return;

        g.setColour (theme.surface);
        g.fillRoundedRectangle (card, juce::jmax (4.0f, theme.rounding * 0.8f));
        g.setColour (theme.surfaceHover);
        g.drawRoundedRectangle (card.reduced (0.5f), juce::jmax (4.0f, theme.rounding * 0.8f), 1.0f);

        auto inner = card.reduced (18.0f, 14.0f);
        const auto iconSize = juce::jmin (34.0f, inner.getHeight() * 0.35f);
        drawIcon (g, missing ? Icon::warning : Icon::missing,
                  inner.removeFromTop (iconSize).withSizeKeepingCentre (iconSize, iconSize),
                  missing ? theme.warning : theme.textFaint, 1.8f);
        inner.removeFromTop (10.0f);

        auto name = title.isNotEmpty() ? title : juce::String ("This plugin");

        if (missing)
        {
            const auto description = session.getMissingDescription (id);

            if (description.isNotEmpty())
                name = description.upToLastOccurrenceOf (" (", false, false).trim();

            if (name.isEmpty())
                name = title;
        }

        g.setColour (theme.text);
        g.setFont (theme.font (14.0f, true));
        g.drawFittedText (missing ? name + " is not installed" : name + " is not available",
                          inner.removeFromTop (22.0f).toNearestInt(), juce::Justification::centred, 1);

        g.setColour (theme.textDim);
        g.setFont (theme.font (12.0f));
        g.drawFittedText (missing ? juce::String ("Its settings are kept in the project")
                                  : juce::String ("The plugin could not be opened"),
                          inner.removeFromTop (20.0f).toNearestInt(), juce::Justification::centred, 1);
    }

    //==========================================================================
    FrameContent& owner;
    RackSession& session;
    const wm::WindowId id;
    Theme theme;

    TitleBar titleBar { *this };
    GroupBar groupBar { *this };
    TitleButton bypassButton { Icon::power, false }, floatButton { Icon::floating, false },
                maxButton { Icon::maximize, false }, closeButton { Icon::close, true };
    int buttonsLeft = 0;

    PanBar hBar { false }, vBar { true };
    juce::Point<int> pan;                               // scroll offset of an editor larger than the content area

    // Declared before the editor and its surface: the holder outlives both (see destroyHolder / deleteEditor).
    EditorHolder holder;
    std::unique_ptr<EmbeddedSurface> holderSurface;

    std::unique_ptr<juce::AudioProcessorEditor> editor;
    bool isGeneric = false;
    bool editorDeleted = false;     // deleteHostedEditor() was called (the frame is closing)
    juce::Point<int> naturalSize { kMissingCardW, kMissingCardH };
    juce::String ownSizeKey;            // plugin identifier in sharedOwnSizes (empty: not registered)
    bool followsSharedSize = false;     // restores the plugin's shared own size rather than its own naturalSize
    float currentScale = 1.0f;
    bool scaleUnsupported = false;
    juce::Point<int> learnedMinimum;    // resizable editors: smallest size at scale 1 (0 = unknown), see fitResizable
    juce::Point<int> unscaledSnap;      // the size a resizable editor snapped to at scale 1 (0 = never seen)
    juce::Rectangle<int> retriedArea;   // verifyResizableScaleLater re-fits at most once per (area, scale)
    float retriedScale = 0.0f;
    juce::String fitBadge;              // title bar: "80%" (scaled) / "clipped"
    bool fitClipped = false;
    bool inOwnFit = false;
    bool naturalChangePending = false;
    double lastFitTime = 0.0;

    juce::String title, manufacturer, latencyText;
    bool missing = false, bypassed = false, crashed = false, focused = false;
    bool draggingTitle = false;

    juce::StringArray groupTitles;
    int groupActive = -1;

    juce::Rectangle<int> virtualFrameOverride;

    friend class FrameContent;
};

//==============================================================================
FrameContent::FrameContent (RackSession& s, wm::WindowId id)
{
    setOpaque (true);
    setWantsKeyboardFocus (false);
    setMouseClickGrabsKeyboardFocus (false);
    impl = std::make_unique<Impl> (*this, s, id);
}

FrameContent::~FrameContent()
{
    // The hosted editor must die before anything else (and long before the plugin instance).
    if (impl != nullptr)
        impl->deleteEditor();

    impl.reset();
}

wm::WindowId FrameContent::getWindowId() const noexcept
{
    return impl->id;
}

void FrameContent::setTheme (const Theme& t)
{
    const auto oldDecoration = impl->decorationHeight();
    impl->theme = t;

    if (impl->holder.background != t.surfaceAlt)
    {
        impl->holder.background = t.surfaceAlt;
        impl->holder.repaint();
    }

    impl->layoutDecorations();
    impl->layoutTitleBar();

    if (oldDecoration != impl->decorationHeight())
        impl->placeEditor();

    repaint();
    impl->titleBar.repaint();
    impl->groupBar.repaint();
}

void FrameContent::refreshFromSession()
{
    impl->readSessionState();
}

void FrameContent::setFocusedLook (bool focused)
{
    if (impl->focused != focused)
    {
        impl->focused = focused;
        impl->titleBar.repaint();
    }
}

void FrameContent::setGroupTabs (const juce::StringArray& titles, int activeIndex)
{
    const auto active = titles.isEmpty() ? -1 : juce::jlimit (0, titles.size() - 1, activeIndex);

    if (titles == impl->groupTitles && active == impl->groupActive)
        return;

    const auto oldDecoration = impl->decorationHeight();
    impl->groupTitles = titles;
    impl->groupActive = active;

    if (oldDecoration != impl->decorationHeight())
    {
        impl->layoutDecorations();
        impl->placeEditor();
        repaint();
    }

    impl->groupBar.repaint();
}

void FrameContent::setVirtualFrame (juce::Rectangle<int> fullFrame)
{
    // A frame equal to our own bounds (or an empty one) means "no clipping": follow getLocalBounds() from now on.
    if (fullFrame.isEmpty() || fullFrame == getLocalBounds())
        fullFrame = {};

    if (fullFrame == impl->virtualFrameOverride)
        return;

    impl->virtualFrameOverride = fullFrame;
    impl->layoutDecorations();
    impl->placeEditor();
    repaint();
}

juce::Rectangle<int> FrameContent::getVirtualFrame() const noexcept
{
    return impl->virtualFrame();
}

void FrameContent::fitEditor()
{
    impl->fitEditor();
}

juce::Point<int> FrameContent::getNaturalFrameSize() const
{
    const auto n = impl->naturalSize;
    return { juce::jmax (1, n.x), juce::jmax (1, n.y) + impl->decorationHeight() };
}

juce::Point<int> FrameContent::getFittedFrameSize (juce::Point<int> frameSize) const
{
    const auto& i = *impl;
    const auto deco = i.decorationHeight();

    if (i.editor == nullptr || i.isResizableEditor() || frameSize.x <= 0 || frameSize.y <= deco)
        return frameSize;

    const auto mode = fit::parseMode (i.session.getConfig().fit);
    const auto r = fit::computeFit ({ 0, 0, frameSize.x, frameSize.y - deco }, i.naturalSize, false, mode,
                                    ! i.scaleUnsupported && ! i.isGeneric);

    if (r.clipped || r.scale >= 1.0f)
        return frameSize;

    // Rounded up, so fitting into the shrunk frame yields the same scale again.
    const auto wrapped = fit::wrapScaled (i.naturalSize, r.scale);
    return { juce::jmin (frameSize.x, wrapped.x), juce::jmin (frameSize.y, wrapped.y + deco) };
}

bool FrameContent::isEditorResizable() const
{
    return impl->isResizableEditor();
}

int FrameContent::getDecorationHeight() const
{
    return impl->decorationHeight();
}

juce::AudioProcessorEditor* FrameContent::getHostedEditor() const noexcept
{
    return impl->editor.get();
}

bool FrameContent::isOverHostedEditor (juce::Point<int> screenPos) const
{
    const auto* surface = impl->holderSurface.get();

    if (impl->editor == nullptr || surface == nullptr || ! surface->isVisible())
        return false;

    // The holder fills its surface, so editor coordinates are relative to the surface's top-left; the surface clips.
    const auto view = surface->getScreenBounds();
    return view.getIntersection (impl->editor->getBounds() + view.getPosition()).contains (screenPos);
}

void FrameContent::deleteHostedEditor()
{
    impl->deleteEditor();
    impl->editorDeleted = true;
    repaint();
}

#if TILERACK_DEV_TOOLS
std::function<void (const juce::String&)> FrameContent::fitTrace;

juce::String FrameContent::describeFit() const
{
    const auto& i = *impl;
    const auto area = i.contentArea();
    const auto size = i.currentEditorSize();
    const auto pt = [] (juce::Point<int> p) { return juce::String (p.x) + "x" + juce::String (p.y); };

    return i.title + ": area " + pt ({ area.getWidth(), area.getHeight() })
         + " natural " + pt (i.naturalSize) + " editor " + pt (size)
         + " scale " + juce::String (i.currentScale, 2)
         + (i.isResizableEditor() ? " resizable" : " fixed")
         + " min " + pt (i.learnedMinimum) + " snap1 " + pt (i.unscaledSnap)
         + (i.scaleUnsupported ? " noscale" : "")
         + (i.fitBadge.isNotEmpty() ? " [" + i.fitBadge + "]" : "");
}
#endif

void FrameContent::paint (juce::Graphics& g)
{
    impl->paintBody (g);
}

void FrameContent::resized()
{
    if (impl == nullptr)
        return;

    impl->layoutDecorations();
    impl->placeEditor();
}

} // namespace tr::ui
