// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Internal helpers shared by the overlay panels (launcher, help, rack, config): the panel base class with the themed
// look-and-feel and gradient frame, a search field that sees navigation keys before the TextEditor does, text and
// keycap drawing, and human-readable descriptions of dispatchers and binds. Not part of the public UI API.

#include "Overlays.h"

#include <vector>

namespace tr::ui::overlay
{

//==============================================================================
/** UTF-8 literal helper ("\xe2\x80\xa6" etc.) that doesn't depend on the compiler's source charset. */
juce::String utf8 (const char* text);
juce::String ellipsisChar();

float textWidth (const juce::Font&, const juce::String&);

/** Shortens text with a trailing ellipsis so it fits maxWidth (returns text unchanged if it fits). */
juce::String ellipsize (const juce::Font&, const juce::String& text, float maxWidth);

/** Draws text left-aligned and vertically centred in area, with the characters at 'positions' (code-point indices)
    in matchColour (and bold if the font isn't). Truncates with an ellipsis. Returns the width actually drawn. */
float drawHighlighted (juce::Graphics&, const juce::String& text, const std::vector<int>& positions,
                       const juce::Font&, juce::Rectangle<float> area, juce::Colour normal, juce::Colour match);

/** A keyboard key drawn as a small rounded "keycap". Returns its width. */
float keycapWidth (const Theme&, const juce::String& key, float height);
float drawKeycap (juce::Graphics&, const Theme&, const juce::String& key, juce::Point<float> leftCentre, float height,
                  bool highlighted = false);

/** A whole combo ("ALT", "SHIFT", "Q") as keycaps joined by thin '+' signs. Returns the width. */
float comboWidth (const Theme&, const juce::StringArray& parts, float height);
float drawCombo (juce::Graphics&, const Theme&, const juce::StringArray& parts, juce::Point<float> leftCentre,
                 float height);

/** Footer hints: [key] label pairs, left to right; pairs that don't fit are dropped from the end. */
struct KeyHint
{
    juce::String key, label;
};
void drawKeyHints (juce::Graphics&, const Theme&, juce::Rectangle<float> area, const std::vector<KeyHint>&,
                   bool alignRight = false);

/** A centred "empty state": a large faint icon, a title line and an optional dim second line. */
void drawEmptyState (juce::Graphics&, const Theme&, juce::Rectangle<float> area, Icon, const juce::String& title,
                     const juce::String& subtitle);

//==============================================================================
/** Display parts of a bind's combo: modifiers first (SUPER, CTRL, ALT, SHIFT), then the key. */
juce::StringArray comboParts (int mods, int keyCode);
juce::String comboText (int mods, int keyCode);       // "ALT + SHIFT + Q"

/** The first keyboard bind (bind/binde) that runs exactly this dispatcher + args (args compared trimmed,
    case-insensitively). */
const cfg::Bind* findBind (const cfg::Config&, const juce::String& dispatcher, const juce::String& args = {});

/** Short human description of a dispatcher line ("focus left", "open the launcher", "workspace 3"). */
juce::String describeDispatcher (const juce::String& dispatcher, const juce::String& args);

/** "@Drums rest" or "@"Drum Bus" rest", as in 'on' and 'exec launcher': the rack without @ and quotes, empty if the
    text doesn't start with one, and what follows it. */
struct RackArgument
{
    juce::String rack, rest;
};
RackArgument splitRackArgument (const juce::String& args);

/** Known dispatchers for the launcher's command mode. */
struct DispatcherInfo
{
    const char* name;
    const char* argsHint;       // "" = no arguments
    const char* description;
};
const std::vector<DispatcherInfo>& getKnownDispatchers();

//==============================================================================
/** Themed look-and-feel for panel contents (scrollbars, text editors, code editor, popup menus). */
class PanelLookAndFeel : public juce::LookAndFeel_V4
{
public:
    explicit PanelLookAndFeel (const Theme&);

    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int x, int y, int width, int height, bool isScrollbarVertical,
                        int thumbStartPosition, int thumbSize, bool isMouseOver, bool isMouseDown) override;
    int getDefaultScrollbarWidth() override     { return 10; }

    void fillTextEditorBackground (juce::Graphics&, int, int, juce::TextEditor&) override {}
    void drawTextEditorOutline (juce::Graphics&, int, int, juce::TextEditor&) override {}

    juce::Font getPopupMenuFont() override;

private:
    Theme theme;
};

//==============================================================================
/** Base of every overlay panel: owns the theme + look-and-feel, paints the background and the 2 px active-gradient
    frame inside its bounds, and routes dispatchers (falls back to the session when nobody set 'dispatch'). */
class PanelBase : public OverlayPanel
{
public:
    PanelBase (RackSession&, const Theme&);
    ~PanelBase() override;

    const Theme& getTheme() const noexcept      { return theme; }

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;

    /** Claims every key-down that reaches the panel (see the .cpp: otherwise the panel's child-window peer re-posts
        it to the editor window, which turns it into a second key press for the same focused component). */
    bool keyStateChanged (bool isKeyDown) override;

protected:
    /** Inner content area (inside the frame, with padding). */
    juce::Rectangle<int> getContentArea (int padding = 0) const;

    /** Runs a dispatcher through 'dispatch' (or the session). */
    void run (const juce::String& dispatcher, const juce::String& args);
    /** Closes the panel first (so a dispatcher that opens another overlay isn't undone), then runs it. Members must
        not be touched afterwards by the caller. */
    void runAndClose (const juce::String& dispatcher, const juce::String& args);
    void closePanel();

    /** Bounds of size (w, h) clamped into area (keeps gapsOut from the edges) with its centre at the given fraction
        of the area's height. */
    juce::Rectangle<int> placeInArea (juce::Rectangle<int> area, int w, int h, float centreYFraction) const;

    /** Draws a small section title ("RECENT") in the faint colour with letter spacing. */
    void drawSectionTitle (juce::Graphics&, const juce::String&, juce::Rectangle<float>) const;

    RackSession& session;
    Theme theme;
    float frameThickness = 2.0f;

private:
    PanelLookAndFeel lookAndFeel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PanelBase)
};

//==============================================================================
/** Borderless single-line text field whose key handler sees every key first (navigation keys never reach the
    TextEditor unless onKey returns false). */
class SearchField : public juce::TextEditor
{
public:
    SearchField (const Theme&, float fontHeight, const juce::String& placeholder);

    bool keyPressed (const juce::KeyPress&) override;
    void paint (juce::Graphics&) override;
    void focusGained (FocusChangeType) override;
    void focusLost (FocusChangeType) override;

    std::function<bool (const juce::KeyPress&)> onKey;

private:
    juce::String placeholderText;
    juce::Colour placeholderColour;
};

//==============================================================================
/** Small flat text button drawn in the overlay style (used in headers / empty states). */
class FlatButton : public juce::Button
{
public:
    FlatButton (const Theme&, const juce::String& text, std::optional<Icon> icon = std::nullopt,
                bool primary = false);

    void setPrimary (bool) noexcept;
    void setLabel (const juce::String&);
    int getIdealWidth() const;

    void paintButton (juce::Graphics&, bool isMouseOver, bool isButtonDown) override;

private:
    Theme theme;
    std::optional<Icon> icon;
    bool primary = false;
};

} // namespace tr::ui::overlay
