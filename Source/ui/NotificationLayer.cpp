// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "NotificationLayer.h"
#include "../PluginEditor.h"

#include <cmath>

namespace tr::ui
{

namespace
{

constexpr int kToastWidth = 360;
constexpr int kMinToastWidth = 180;
constexpr int kMaxToasts = 4;
constexpr int kStackSpacing = 8;
constexpr int kBannerHeight = 30;
constexpr int kMaxTextChars = 400;
constexpr double kSlideInMs = 150.0;
constexpr double kSlideOutMs = 120.0;
constexpr double kMoveMs = 150.0;
constexpr double kKeepOnTopMs = 250.0;

// toast inner geometry
constexpr float kStripe = 4.0f;
constexpr float kPadY = 12.0f;
constexpr float kIconX = 16.0f;
constexpr float kIconSize = 16.0f;
constexpr float kTextX = 42.0f;
constexpr float kTextRightPad = 30.0f;     // room for the hover close icon / repeat count
constexpr float kMinToastHeight = 44.0f;
constexpr float kMaxToastHeight = 160.0f;

double nowMs()                          { return juce::Time::getMillisecondCounterHiRes(); }
float easeOutCubic (float t)            { t = 1.0f - juce::jlimit (0.0f, 1.0f, t); return 1.0f - t * t * t; }
float easeInCubic (float t)             { t = juce::jlimit (0.0f, 1.0f, t); return t * t * t; }

juce::Colour kindColour (const Theme& theme, Notification::Kind kind)
{
    switch (kind)
    {
        case Notification::Kind::info:      return theme.accent;
        case Notification::Kind::success:   return theme.success;
        case Notification::Kind::warning:   return theme.warning;
        case Notification::Kind::error:     return theme.error;
    }

    return theme.accent;
}

/** Circle + glyph icons in the same 1.6 px stroke style as the theme icons (Icon::warning for warnings). */
void drawKindIcon (juce::Graphics& g, Notification::Kind kind, juce::Rectangle<float> r, juce::Colour colour)
{
    if (kind == Notification::Kind::warning)
    {
        drawIcon (g, Icon::warning, r, colour);
        return;
    }

    const auto stroke = juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    const auto c = r.reduced (1.0f);
    const auto s = c.getWidth();
    auto px = [&] (float fx, float fy) { return juce::Point<float> (c.getX() + fx * s, c.getY() + fy * s); };

    g.setColour (colour);
    g.drawEllipse (c.reduced (0.8f), 1.6f);

    juce::Path p;

    if (kind == Notification::Kind::success)
    {
        p.startNewSubPath (px (0.30f, 0.52f));
        p.lineTo (px (0.45f, 0.66f));
        p.lineTo (px (0.71f, 0.38f));
        g.strokePath (p, stroke);
    }
    else if (kind == Notification::Kind::error)
    {
        p.startNewSubPath (px (0.35f, 0.35f));
        p.lineTo (px (0.65f, 0.65f));
        p.startNewSubPath (px (0.65f, 0.35f));
        p.lineTo (px (0.35f, 0.65f));
        g.strokePath (p, stroke);
    }
    else    // info
    {
        p.startNewSubPath (px (0.5f, 0.47f));
        p.lineTo (px (0.5f, 0.70f));
        g.strokePath (p, stroke);
        g.fillEllipse (juce::Rectangle<float> (2.0f, 2.0f).withCentre (px (0.5f, 0.31f)));
    }
}

//==============================================================================
class ToastContent : public juce::Component
{
public:
    ToastContent (const Theme& t, const Notification& n) : theme (&t), note (n)
    {
        note.text = note.text.trim();

        if (note.text.length() > kMaxTextChars)
            note.text = note.text.substring (0, kMaxTextChars - 1) + juce::String::charToString ((juce::juce_wchar) 0x2026);

        setOpaque (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    Notification note;
    int count = 1;
    bool hovered = false;
    std::function<void()> onClick;

    void setTheme (const Theme& t)          { theme = &t; repaint(); }

    int measureHeight (int width) const
    {
        const auto layout = makeLayout ((float) width - kTextX - kTextRightPad);
        return juce::roundToInt (juce::jlimit (kMinToastHeight, kMaxToastHeight, std::ceil (layout.getHeight()) + 2.0f * kPadY));
    }

    void paint (juce::Graphics& g) override
    {
        const auto& t = *theme;
        const auto bounds = getLocalBounds().toFloat();
        const auto radius = juce::jmin (t.rounding, bounds.getHeight() * 0.5f);
        const auto kc = kindColour (t, note.kind);

        g.fillAll (t.background);

        juce::Path shape;
        shape.addRoundedRectangle (bounds, radius);
        g.setColour (hovered ? t.surface.interpolatedWith (t.surfaceHover, 0.45f) : t.surface);
        g.fillPath (shape);

        {
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (shape);
            g.setColour (kc);
            g.fillRect (bounds.withWidth (kStripe));
        }

        g.setColour (t.surfaceHover);
        g.drawRoundedRectangle (bounds.reduced (0.5f), radius, 1.0f);

        const auto textArea = juce::Rectangle<float> (kTextX, kPadY, bounds.getWidth() - kTextX - kTextRightPad,
                                                      bounds.getHeight() - 2.0f * kPadY);
        const auto layout = makeLayout (textArea.getWidth());

        // the text block (first line top .. last line bottom, without the trailing line spacing) is centred
        // vertically, so a one-line toast at the 44 px minimum isn't top-heavy; the icon is centred on the first line
        auto iconCentreY = kPadY + 8.0f;
        auto dy = 0.0f;

        if (const auto n = layout.getNumLines(); n > 0)
        {
            const auto first = layout.getLine (0).getLineBoundsY();
            const auto last = layout.getLine (n - 1).getLineBoundsY();
            const auto inkH = last.getEnd() - first.getStart();

            if (inkH < textArea.getHeight())
                dy = (textArea.getHeight() - inkH) * 0.5f - first.getStart();

            iconCentreY = kPadY + dy + (first.getStart() + first.getEnd()) * 0.5f;
        }

        drawKindIcon (g, note.kind, juce::Rectangle<float> (kIconSize, kIconSize).withCentre ({ kIconX + kIconSize * 0.5f, iconCentreY }), kc);

        {
            juce::Graphics::ScopedSaveState state (g);
            g.reduceClipRegion (textArea.getSmallestIntegerContainer());
            layout.draw (g, textArea.translated (0.0f, dy).withHeight (juce::jmax (textArea.getHeight(), layout.getHeight())));
        }

        const auto corner = juce::Rectangle<float> (bounds.getRight() - 26.0f, 8.0f, 18.0f, 18.0f);

        if (hovered)
        {
            drawIcon (g, Icon::close, corner.reduced (3.0f), t.textDim);
        }
        else if (count > 1)
        {
            g.setColour (t.textFaint);
            g.setFont (t.font (11.0f, true));
            g.drawText (juce::String::charToString ((juce::juce_wchar) 0xd7) + juce::String (count),
                        corner.withX (corner.getX() - 10.0f).withWidth (28.0f), juce::Justification::centredRight, false);
        }
    }

    void mouseEnter (const juce::MouseEvent&) override  { hovered = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override   { hovered = false; repaint(); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (getLocalBounds().contains (e.getPosition()) && onClick != nullptr)
            onClick();
    }

private:
    juce::TextLayout makeLayout (float width) const
    {
        juce::AttributedString s;
        s.setWordWrap (juce::AttributedString::byWord);
        s.setJustification (juce::Justification::topLeft);
        s.setLineSpacing (2.0f);
        s.append (note.text, theme->font (13.0f), theme->text);

        juce::TextLayout layout;
        layout.createLayout (s, juce::jmax (40.0f, width));
        return layout;
    }

    const Theme* theme;
};

//==============================================================================
class BannerContent : public juce::Component
{
public:
    explicit BannerContent (const Theme& t) : theme (&t)
    {
        setOpaque (true);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    juce::String message, more;
    bool hovered = false;
    std::function<void()> onClick;

    void setTheme (const Theme& t)          { theme = &t; repaint(); }

    void paint (juce::Graphics& g) override
    {
        const auto& t = *theme;
        const auto ink = t.background;              // dark text on the error colour
        auto r = getLocalBounds().toFloat();

        g.fillAll (hovered ? t.error.brighter (0.08f) : t.error);

        r.removeFromLeft (12.0f);
        drawIcon (g, Icon::warning, r.removeFromLeft (16.0f).withSizeKeepingCentre (16.0f, 16.0f), ink);
        r.removeFromLeft (10.0f);
        r.removeFromRight (12.0f);

        const auto font = t.font (13.0f, true);
        const auto smallFont = t.font (12.0f);
        const auto hint = juce::String ("click to edit");
        const auto hintW = std::ceil (juce::GlyphArrangement::getStringWidth (smallFont, hint));
        const auto moreW = more.isEmpty() ? 0.0f : std::ceil (juce::GlyphArrangement::getStringWidth (font, more)) + 12.0f;
        const auto msgW = std::ceil (juce::GlyphArrangement::getStringWidth (font, message));

        // the hint goes first when space runs out, then the message is truncated (the "+K more" stays)
        if (msgW + moreW + hintW + 24.0f <= r.getWidth())
        {
            g.setFont (smallFont);
            g.setColour (ink.withAlpha (0.65f));
            g.drawText (hint, r.removeFromRight (hintW), juce::Justification::centredRight, false);
            r.removeFromRight (24.0f);
        }

        g.setFont (font);
        g.setColour (ink);
        const auto msgArea = r.removeFromLeft (juce::jmin (msgW, juce::jmax (0.0f, r.getWidth() - moreW)));
        g.drawText (message, msgArea, juce::Justification::centredLeft, true);

        if (more.isNotEmpty())
        {
            g.setColour (ink.withAlpha (0.7f));
            g.drawText (more, r.withTrimmedLeft (12.0f), juce::Justification::centredLeft, false);
        }
    }

    void mouseEnter (const juce::MouseEvent&) override  { hovered = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override   { hovered = false; repaint(); }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (getLocalBounds().contains (e.getPosition()) && onClick != nullptr)
            onClick();
    }

private:
    const Theme* theme;
};

//==============================================================================
struct Toast
{
    enum class Phase { entering, shown, leaving };

    ~Toast()
    {
        surface.reset();    // the surface must go before its content
        content.reset();
    }

    std::unique_ptr<ToastContent> content;
    std::unique_ptr<EmbeddedSurface> surface;

    Phase phase = Phase::entering;
    double phaseStartMs = 0.0;
    double remainingMs = 0.0;
    int height = (int) kMinToastHeight;

    bool placed = false;
    float y = 0.0f, fromY = 0.0f, toY = 0.0f;
    double moveStartMs = -1.0;
};

} // namespace

//==============================================================================
struct NotificationLayer::Impl : private juce::ComponentListener
{
    explicit Impl (NotificationLayer& o) : owner (o)
    {
        owner.addComponentListener (this);
    }

    ~Impl() override
    {
        owner.removeComponentListener (this);
        toasts.clear();
        bannerSurface.reset();
        bannerContent.reset();
    }

    NotificationLayer& owner;
    Theme theme;
    juce::Rectangle<int> desktopArea;                   // parent coordinates
    std::vector<std::unique_ptr<Toast>> toasts;         // newest first
    std::unique_ptr<BannerContent> bannerContent;
    std::unique_ptr<EmbeddedSurface> bannerSurface;
    double lastTickMs = 0.0, lastRaiseMs = 0.0;

    //==========================================================================
    juce::Rectangle<int> localArea() const
    {
        return desktopArea - owner.getPosition();
    }

    int margin() const                      { return juce::jlimit (8, 48, theme.gapsOut); }

    int toastWidth() const
    {
        const auto area = localArea();
        return juce::jmax (juce::jmin (kMinToastWidth, area.getWidth()), juce::jmin (kToastWidth, area.getWidth() - 2 * margin()));
    }

    float offscreenOffset() const           { return (float) (toastWidth() + margin() + 8); }

    juce::Rectangle<int> bannerBounds() const
    {
        const auto area = localArea();
        return area.withHeight (juce::jmin (kBannerHeight, area.getHeight()));
    }

    //==========================================================================
    void post (const Notification& n)
    {
        if (n.text.trim().isEmpty())
            return;

        const auto now = nowMs();

        // the same message again: bump the visible copy (wherever it sits in the stack) and move it to the top
        // instead of stacking a second copy (seen: two "Plugin scan finished" toasts with another one in between)
        for (auto it = toasts.begin(); it != toasts.end(); ++it)
        {
            auto& existing = **it;

            if (existing.phase == Toast::Phase::leaving || existing.content->note.kind != n.kind
                 || existing.content->note.text != n.text.trim())
                continue;

            existing.content->count++;
            existing.content->note.durationMs = n.durationMs;
            existing.remainingMs = (double) n.durationMs;
            existing.content->repaint();

            if (it != toasts.begin())
            {
                std::rotate (toasts.begin(), it, it + 1);
                layout (true);
                applyPositions();
            }

            ensureTimer();
            return;
        }

        auto toast = std::make_unique<Toast>();
        toast->content = std::make_unique<ToastContent> (theme, n);
        toast->surface = std::make_unique<EmbeddedSurface> (*toast->content, true);
        toast->surface->setCornerRadius (theme.rounding);
        toast->phaseStartMs = now;
        toast->remainingMs = (double) n.durationMs;

        auto* raw = toast.get();
        toast->content->onClick = [this, raw] { dismiss (raw); };

        toasts.insert (toasts.begin(), std::move (toast));

        // too many: the oldest still-visible toast leaves
        int alive = 0;

        for (auto& t : toasts)
            if (t->phase != Toast::Phase::leaving && ++alive > kMaxToasts)
                startLeaving (*t);

        layout (true);
        owner.addAndMakeVisible (*raw->surface);
        applyPositions();
        raiseAll();
        ensureTimer();
    }

    void dismiss (Toast* toast)
    {
        for (auto& t : toasts)
            if (t.get() == toast)
                startLeaving (*t);

        ensureTimer();
    }

    void startLeaving (Toast& t)
    {
        if (t.phase == Toast::Phase::leaving)
            return;

        // leaving from a half-finished slide-in continues from where it is
        const auto now = nowMs();
        auto shownFraction = 1.0f;

        if (t.phase == Toast::Phase::entering)
            shownFraction = easeOutCubic ((float) ((now - t.phaseStartMs) / kSlideInMs));

        t.phase = Toast::Phase::leaving;
        t.phaseStartMs = now - kSlideOutMs * (1.0 - std::cbrt ((double) shownFraction)) ;
    }

    //==========================================================================
    void setConfigErrors (const std::vector<cfg::ConfigMessage>& messages)
    {
        std::vector<cfg::ConfigMessage> errors;

        for (auto& msg : messages)
            if (msg.isError)
                errors.push_back (msg);

        if (errors.empty())
        {
            bannerSurface.reset();
            bannerContent.reset();
        }
        else
        {
            if (bannerContent == nullptr)
            {
                bannerContent = std::make_unique<BannerContent> (theme);
                bannerContent->onClick = [this] { openConfig(); };
                bannerSurface = std::make_unique<EmbeddedSurface> (*bannerContent, true);
                bannerSurface->setCornerRadius (0.0f);
                owner.addAndMakeVisible (*bannerSurface);
            }

            const auto& first = errors.front();
            bannerContent->message = (first.line > 0 ? "Config error (line " + juce::String (first.line) + "): "
                                                     : juce::String ("Config error: "))
                                     + first.text.trim();
            bannerContent->more = errors.size() > 1 ? "(+" + juce::String ((int) errors.size() - 1) + " more)" : juce::String();
            bannerContent->repaint();
        }

        layout (true);
        applyPositions();
        raiseAll();
        ensureTimer();
    }

    void openConfig()
    {
        // async: opening the config panel may re-enter setConfigErrors and delete the banner we're clicking
        juce::Component::SafePointer<NotificationLayer> safe (&owner);

        juce::MessageManager::callAsync ([safe]
        {
            if (safe != nullptr)
                if (auto* editor = safe->findParentComponentOfClass<TileRackEditor>())
                    editor->runDispatcher ("exec", "config");
        });
    }

    //==========================================================================
    /** Computes each toast's target y (newest on top) and starts move animations. */
    void layout (bool animated)
    {
        const auto area = localArea();
        const auto width = toastWidth();
        auto top = (float) (area.getY() + margin());

        if (bannerSurface != nullptr)
        {
            const auto b = bannerBounds();
            bannerSurface->setBounds (b);
            top = juce::jmax (top, (float) (b.getBottom() + kStackSpacing));
        }

        const auto now = nowMs();
        const auto bottom = (float) (area.getBottom() - margin());
        auto y = top;
        auto first = true;

        for (auto& t : toasts)
        {
            t->height = t->content->measureHeight (width);

            // small editors: older toasts that would hang off the bottom of the desktop leave early
            if (! first && t->phase != Toast::Phase::leaving && y + (float) t->height > bottom)
                startLeaving (*t);

            first = false;

            if (! t->placed || ! animated)
            {
                t->y = t->fromY = t->toY = y;
                t->moveStartMs = -1.0;
                t->placed = true;
            }
            else if (std::abs (t->toY - y) > 0.5f)
            {
                t->fromY = t->y;
                t->toY = y;
                t->moveStartMs = now;
            }

            y += (float) (t->height + kStackSpacing);
        }
    }

    /** Moves the native surfaces to their animated positions. Returns true while anything still animates. */
    bool applyPositions()
    {
        const auto area = localArea();
        const auto width = toastWidth();
        const auto x = area.getRight() - margin() - width;
        const auto now = nowMs();
        auto animating = false;

        for (auto& t : toasts)
        {
            if (t->moveStartMs >= 0.0)
            {
                const auto p = (float) ((now - t->moveStartMs) / kMoveMs);

                if (p >= 1.0f)
                {
                    t->y = t->toY;
                    t->moveStartMs = -1.0;
                }
                else
                {
                    t->y = t->fromY + (t->toY - t->fromY) * easeOutCubic (p);
                    animating = true;
                }
            }

            auto offset = 0.0f;
            const auto phaseT = (float) ((now - t->phaseStartMs) / (t->phase == Toast::Phase::leaving ? kSlideOutMs : kSlideInMs));

            if (t->phase == Toast::Phase::entering)
            {
                offset = (1.0f - easeOutCubic (phaseT)) * offscreenOffset();
                animating = animating || phaseT < 1.0f;
            }
            else if (t->phase == Toast::Phase::leaving)
            {
                offset = easeInCubic (phaseT) * offscreenOffset();
                animating = true;
            }

            t->surface->setBounds (x + juce::roundToInt (offset), juce::roundToInt (t->y), width, t->height);
        }

        return animating;
    }

    void raiseAll()
    {
        lastRaiseMs = nowMs();

        if (bannerSurface != nullptr)
            bannerSurface->raiseToTop();

        // oldest first so the newest ends up on top
        for (auto it = toasts.rbegin(); it != toasts.rend(); ++it)
            (*it)->surface->raiseToTop();
    }

    //==========================================================================
    void tick()
    {
        const auto now = nowMs();
        const auto dt = juce::jlimit (0.0, 250.0, now - lastTickMs);
        lastTickMs = now;
        auto removed = false;

        for (auto& t : toasts)
        {
            if (t->phase == Toast::Phase::entering && now - t->phaseStartMs >= kSlideInMs)
                t->phase = Toast::Phase::shown;

            if (t->phase != Toast::Phase::leaving && t->content->note.durationMs > 0 && ! t->content->hovered)
            {
                t->remainingMs -= dt;

                if (t->remainingMs <= 0.0)
                    startLeaving (*t);
            }
        }

        for (auto it = toasts.begin(); it != toasts.end();)
        {
            if ((*it)->phase == Toast::Phase::leaving && now - (*it)->phaseStartMs >= kSlideOutMs)
            {
                it = toasts.erase (it);
                removed = true;
            }
            else
            {
                ++it;
            }
        }

        if (removed)
            layout (true);

        applyPositions();

        // frames get restacked whenever the layout changes; keep the notifications above them
        if (now - lastRaiseMs >= kKeepOnTopMs)
            raiseAll();

        ensureTimer();
    }

    bool isAnimating() const
    {
        const auto now = nowMs();

        for (auto& t : toasts)
            if (t->moveStartMs >= 0.0 || t->phase == Toast::Phase::leaving
                 || (t->phase == Toast::Phase::entering && now - t->phaseStartMs < kSlideInMs))
                return true;

        return false;
    }

    void ensureTimer()
    {
        int hz = 0;

        if (isAnimating())                  hz = 60;
        else if (! toasts.empty())          hz = 10;
        else if (bannerSurface != nullptr)  hz = 4;

        if (hz == 0)
        {
            owner.stopTimer();
            return;
        }

        if (! owner.isTimerRunning() || owner.getTimerInterval() != 1000 / hz)
        {
            if (! owner.isTimerRunning())
                lastTickMs = nowMs();

            owner.startTimer (1000 / hz);
        }
    }

    //==========================================================================
    void setTheme (const Theme& t)
    {
        theme = t;

        for (auto& toast : toasts)
        {
            toast->content->setTheme (theme);
            toast->surface->setCornerRadius (theme.rounding);
        }

        if (bannerContent != nullptr)
            bannerContent->setTheme (theme);

        layout (false);
        applyPositions();
    }

private:
    void componentMovedOrResized (juce::Component&, bool, bool) override
    {
        layout (false);
        applyPositions();
    }

    void componentBroughtToFront (juce::Component&) override
    {
        raiseAll();
    }

    void componentVisibilityChanged (juce::Component&) override
    {
        if (owner.isShowing())
            raiseAll();
    }
};

//==============================================================================
NotificationLayer::NotificationLayer()
    : impl (std::make_unique<Impl> (*this))
{
    // the layer itself is an invisible container: clicks pass through to the desktop, only the toast/banner
    // surfaces (own native windows) take mouse input
    setInterceptsMouseClicks (false, true);
    setOpaque (false);
}

NotificationLayer::~NotificationLayer()
{
    stopTimer();
    impl.reset();
}

void NotificationLayer::setTheme (const Theme& t)
{
    impl->setTheme (t);
}

void NotificationLayer::setDesktopArea (juce::Rectangle<int> area)
{
    if (impl->desktopArea == area)
        return;

    impl->desktopArea = area;
    impl->layout (false);
    impl->applyPositions();
    impl->raiseAll();
}

void NotificationLayer::post (const Notification& n)
{
    JUCE_ASSERT_MESSAGE_THREAD
    impl->post (n);
}

void NotificationLayer::dismiss (const juce::String& text)
{
    JUCE_ASSERT_MESSAGE_THREAD
    const auto wanted = text.trim();

    for (auto& t : impl->toasts)
        if (t->content->note.text == wanted)
            impl->startLeaving (*t);

    impl->ensureTimer();
}

void NotificationLayer::setConfigErrors (const std::vector<cfg::ConfigMessage>& messages)
{
    JUCE_ASSERT_MESSAGE_THREAD
    impl->setConfigErrors (messages);
}

int NotificationLayer::getNumVisibleToasts() const
{
    int n = 0;

    for (auto& t : impl->toasts)
        if (t->phase != Toast::Phase::leaving)
            ++n;

    return n;
}

void NotificationLayer::timerCallback()
{
    impl->tick();
}

} // namespace tr::ui
