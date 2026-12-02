// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "DropPreview.h"

namespace tr::ui
{

namespace
{
    /** Arrow from 'from' to 'to' with an open head. */
    void addArrow (juce::Path& p, juce::Point<float> from, juce::Point<float> to, float head)
    {
        p.startNewSubPath (from);
        p.lineTo (to);

        const auto angle = std::atan2 (to.y - from.y, to.x - from.x);
        const auto spread = juce::MathConstants<float>::pi * 0.78f;

        p.startNewSubPath (to.translated (head * std::cos (angle + spread), head * std::sin (angle + spread)));
        p.lineTo (to);
        p.lineTo (to.translated (head * std::cos (angle - spread), head * std::sin (angle - spread)));
    }
}

DropPreview::DropPreview()
{
    setInterceptsMouseClicks (false, false);
    setWantsKeyboardFocus (false);
    setOpaque (true);
}

void DropPreview::setTheme (const Theme& t)
{
    theme = t;
    repaint();
}

void DropPreview::setZone (wm::DropZone z)
{
    if (zone != z)
    {
        zone = z;
        repaint();
    }
}

juce::String DropPreview::labelFor (wm::DropZone z)
{
    switch (z)
    {
        case wm::DropZone::center:  return "swap";
        case wm::DropZone::left:    return "insert left";
        case wm::DropZone::right:   return "insert right";
        case wm::DropZone::top:     return "insert above";
        case wm::DropZone::bottom:  return "insert below";
        case wm::DropZone::none:    break;
    }

    return {};
}

void DropPreview::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    const auto fill = theme.background.interpolatedWith (theme.accent, 0.35f).withAlpha (1.0f);

    g.fillAll (fill);

    // The surface's window region rounds the corners; the border follows the same radius.
    const auto radius = juce::jmax (0.0f, theme.rounding - 1.0f);
    g.setColour (theme.accent.withAlpha (1.0f));
    g.drawRoundedRectangle (bounds.reduced (1.0f), radius, 2.0f);

    if (bounds.getWidth() < 48.0f || bounds.getHeight() < 48.0f)
        return;

    const auto label = labelFor (zone);
    const auto iconSize = juce::jlimit (20.0f, 44.0f, juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.22f);
    const auto showText = bounds.getHeight() >= iconSize + 40.0f && bounds.getWidth() >= 110.0f;
    const auto contentH = iconSize + (showText ? 30.0f : 0.0f);

    auto area = bounds.withSizeKeepingCentre (bounds.getWidth(), contentH);
    const auto icon = area.removeFromTop (iconSize).withSizeKeepingCentre (iconSize, iconSize);

    juce::Path arrow;
    const auto c = icon.getCentre();
    const auto h = iconSize * 0.5f;
    const auto head = iconSize * 0.26f;

    switch (zone)
    {
        case wm::DropZone::left:    addArrow (arrow, { c.x + h, c.y }, { c.x - h, c.y }, head); break;
        case wm::DropZone::right:   addArrow (arrow, { c.x - h, c.y }, { c.x + h, c.y }, head); break;
        case wm::DropZone::top:     addArrow (arrow, { c.x, c.y + h }, { c.x, c.y - h }, head); break;
        case wm::DropZone::bottom:  addArrow (arrow, { c.x, c.y - h }, { c.x, c.y + h }, head); break;
        case wm::DropZone::center:
        case wm::DropZone::none:
            addArrow (arrow, { c.x - h, c.y - h * 0.35f }, { c.x + h, c.y - h * 0.35f }, head * 0.8f);
            addArrow (arrow, { c.x + h, c.y + h * 0.35f }, { c.x - h, c.y + h * 0.35f }, head * 0.8f);
            break;
    }

    g.setColour (theme.text);
    g.strokePath (arrow, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    if (showText && label.isNotEmpty())
    {
        area.removeFromTop (8.0f);
        g.setFont (theme.font (14.0f, true));
        g.drawText (label, area, juce::Justification::centredTop, true);
    }
}

} // namespace tr::ui
