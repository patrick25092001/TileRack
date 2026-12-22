// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "OverlayCommon.h"
#include "../cfg/KeyNames.h"

#include <cmath>

namespace tr::ui::overlay
{

//==============================================================================
juce::String utf8 (const char* text)
{
    return juce::String::fromUTF8 (text);
}

juce::String ellipsisChar()
{
    return utf8 ("\xe2\x80\xa6");
}

float textWidth (const juce::Font& font, const juce::String& text)
{
    return juce::GlyphArrangement::getStringWidth (font, text);
}

juce::String ellipsize (const juce::Font& font, const juce::String& text, float maxWidth)
{
    if (maxWidth <= 0.0f)
        return {};

    if (textWidth (font, text) <= maxWidth)
        return text;

    const auto dots = ellipsisChar();
    int lo = 0, hi = text.length();

    // binary search for the longest prefix that fits together with the ellipsis
    while (lo < hi)
    {
        const auto mid = (lo + hi + 1) / 2;

        if (textWidth (font, text.substring (0, mid).trimEnd() + dots) <= maxWidth)
            lo = mid;
        else
            hi = mid - 1;
    }

    return lo > 0 ? text.substring (0, lo).trimEnd() + dots : dots;
}

float drawHighlighted (juce::Graphics& g, const juce::String& text, const std::vector<int>& positions,
                       const juce::Font& font, juce::Rectangle<float> area, juce::Colour normal, juce::Colour match)
{
    if (text.isEmpty() || area.getWidth() <= 0.0f)
        return 0.0f;

    const auto shown = ellipsize (font, text, area.getWidth());
    const auto truncated = shown != text;
    const auto visibleChars = truncated ? shown.length() - 1 : shown.length();

    std::vector<bool> isMatch ((size_t) shown.length(), false);

    for (auto p : positions)
        if (p >= 0 && p < visibleChars)
            isMatch[(size_t) p] = true;

    auto matchFont = font;

    if (! font.isBold())
        matchFont = font.boldened();

    // Draw runs of equal state one after another; the baseline is shared so mixed weights line up.
    const auto baseline = area.getCentreY() + (font.getAscent() - font.getDescent()) * 0.5f;
    auto x = area.getX();
    int start = 0;

    while (start < shown.length())
    {
        const auto state = isMatch[(size_t) start];
        int end = start + 1;

        while (end < shown.length() && isMatch[(size_t) end] == state)
            ++end;

        const auto run = shown.substring (start, end);
        const auto& f = state ? matchFont : font;

        g.setFont (f);
        g.setColour (state ? match : normal);
        g.drawSingleLineText (run, juce::roundToInt (x), juce::roundToInt (baseline));

        x += textWidth (f, run);
        start = end;
    }

    return x - area.getX();
}

//==============================================================================
float keycapWidth (const Theme& theme, const juce::String& key, float height)
{
    const auto font = theme.font (juce::jmax (9.0f, height * 0.62f));
    return juce::jmax (height, textWidth (font, key) + height * 0.6f);
}

float drawKeycap (juce::Graphics& g, const Theme& theme, const juce::String& key, juce::Point<float> leftCentre,
                  float height, bool highlighted)
{
    const auto font = theme.font (juce::jmax (9.0f, height * 0.62f));
    const auto w = keycapWidth (theme, key, height);
    const juce::Rectangle<float> r (leftCentre.x, leftCentre.y - height * 0.5f, w, height);
    const auto radius = juce::jmin (5.0f, height * 0.3f);

    g.setColour (highlighted ? theme.accent.withAlpha (0.16f) : theme.surfaceHover.withAlpha (0.55f));
    g.fillRoundedRectangle (r, radius);

    // a slightly darker bottom edge gives the cap a hint of depth
    g.setColour (juce::Colours::black.withAlpha (0.25f));
    g.fillRoundedRectangle (r.withTrimmedTop (r.getHeight() - 1.5f).reduced (radius * 0.5f, 0.0f), 0.75f);

    g.setColour (highlighted ? theme.accent.withAlpha (0.6f) : theme.textFaint.withAlpha (0.45f));
    g.drawRoundedRectangle (r.reduced (0.5f), radius, 1.0f);

    g.setFont (font);
    g.setColour (highlighted ? theme.accent : theme.textDim);
    g.drawText (key, r.translated (0.0f, -0.5f), juce::Justification::centred, false);

    return w;
}

float comboWidth (const Theme& theme, const juce::StringArray& parts, float height)
{
    float w = 0.0f;

    for (int i = 0; i < parts.size(); ++i)
        w += keycapWidth (theme, parts[i], height) + (i > 0 ? height * 0.55f : 0.0f);

    return w;
}

float drawCombo (juce::Graphics& g, const Theme& theme, const juce::StringArray& parts, juce::Point<float> leftCentre,
                 float height)
{
    auto x = leftCentre.x;
    const auto plusW = height * 0.55f;

    for (int i = 0; i < parts.size(); ++i)
    {
        if (i > 0)
        {
            g.setColour (theme.textFaint);
            g.setFont (theme.font (juce::jmax (9.0f, height * 0.6f)));
            g.drawText ("+", juce::Rectangle<float> (x, leftCentre.y - height * 0.5f, plusW, height),
                        juce::Justification::centred, false);
            x += plusW;
        }

        x += drawKeycap (g, theme, parts[i], { x, leftCentre.y }, height);
    }

    return x - leftCentre.x;
}

void drawKeyHints (juce::Graphics& g, const Theme& theme, juce::Rectangle<float> area, const std::vector<KeyHint>& hints,
                   bool alignRight)
{
    const auto capH = juce::jmin (18.0f, area.getHeight() - 6.0f);
    const auto labelFont = theme.font (11.5f);
    const auto gapAfterCap = 6.0f, gapBetween = 16.0f;

    std::vector<float> widths;

    for (auto& h : hints)
        widths.push_back (keycapWidth (theme, h.key, capH) + gapAfterCap + textWidth (labelFont, h.label));

    size_t count = hints.size();

    auto total = [&] (size_t n)
    {
        float w = 0.0f;

        for (size_t i = 0; i < n; ++i)
            w += widths[i] + (i > 0 ? gapBetween : 0.0f);

        return w;
    };

    while (count > 0 && total (count) > area.getWidth())
        --count;

    auto x = alignRight ? area.getRight() - total (count) : area.getX();
    const auto cy = area.getCentreY();

    for (size_t i = 0; i < count; ++i)
    {
        x += drawKeycap (g, theme, hints[i].key, { x, cy }, capH) + gapAfterCap;

        g.setFont (labelFont);
        g.setColour (theme.textFaint);
        const auto lw = textWidth (labelFont, hints[i].label);
        g.drawText (hints[i].label, juce::Rectangle<float> (x, area.getY(), lw + 2.0f, area.getHeight()),
                    juce::Justification::centredLeft, false);
        x += lw + gapBetween;
    }
}

void drawEmptyState (juce::Graphics& g, const Theme& theme, juce::Rectangle<float> area, Icon icon,
                     const juce::String& title, const juce::String& subtitle)
{
    const auto iconSize = juce::jmin (44.0f, area.getHeight() * 0.3f);
    const auto titleFont = theme.font (15.0f, true);
    const auto subFont = theme.font (12.5f);
    const auto block = iconSize + 18.0f + 20.0f + (subtitle.isNotEmpty() ? 22.0f : 0.0f);

    auto y = area.getCentreY() - block * 0.5f;

    if (iconSize >= 16.0f)
    {
        drawIcon (g, icon, { area.getCentreX() - iconSize * 0.5f, y, iconSize, iconSize }, theme.textFaint.withAlpha (0.7f),
                  1.8f);
        y += iconSize + 18.0f;
    }

    g.setFont (titleFont);
    g.setColour (theme.textDim);
    g.drawText (ellipsize (titleFont, title, area.getWidth() - 24.0f), juce::Rectangle<float> (area.getX(), y, area.getWidth(), 20.0f),
                juce::Justification::centred, false);
    y += 22.0f;

    if (subtitle.isNotEmpty())
    {
        g.setFont (subFont);
        g.setColour (theme.textFaint);
        g.drawText (ellipsize (subFont, subtitle, area.getWidth() - 24.0f),
                    juce::Rectangle<float> (area.getX(), y, area.getWidth(), 18.0f), juce::Justification::centred, false);
    }
}

//==============================================================================
juce::StringArray comboParts (int mods, int keyCode)
{
    juce::StringArray parts;

    if ((mods & cfg::modSuper) != 0)  parts.add ("SUPER");
    if ((mods & cfg::modCtrl) != 0)   parts.add ("CTRL");
    if ((mods & cfg::modAlt) != 0)    parts.add ("ALT");
    if ((mods & cfg::modShift) != 0)  parts.add ("SHIFT");

    if (keyCode != 0)
        parts.add (cfg::keyCodeToDisplayName (keyCode));

    return parts;
}

juce::String comboText (int mods, int keyCode)
{
    return comboParts (mods, keyCode).joinIntoString (" + ");
}

const cfg::Bind* findBind (const cfg::Config& config, const juce::String& dispatcher, const juce::String& args)
{
    const auto d = dispatcher.trim().toLowerCase();
    const auto a = args.trim();

    for (auto& b : config.binds)
        if (b.type != "bindm" && b.keyCode < cfg::kKeyMouseLeft
             && b.dispatcher == d && b.args.trim().equalsIgnoreCase (a))
            return &b;

    return nullptr;
}

namespace
{
    juce::String directionWord (const juce::String& arg)
    {
        if (auto d = wm::parseDirection (arg))
        {
            switch (*d)
            {
                case wm::Direction::left:  return "left";
                case wm::Direction::right: return "right";
                case wm::Direction::up:    return "up";
                case wm::Direction::down:  return "down";
            }
        }

        return arg;
    }

    juce::String workspaceWord (const juce::String& arg)
    {
        const auto a = arg.trim().toLowerCase();

        if (a == "special" || a.startsWith ("special:"))  return "the scratchpad";
        if (a == "e+1")       return "the next occupied workspace";
        if (a == "e-1")       return "the previous occupied workspace";
        if (a == "+1")        return "the next workspace";
        if (a == "-1")        return "the previous workspace";
        if (a == "previous")  return "the last workspace";
        if (a == "empty")     return "the first empty workspace";
        return "workspace " + arg.trim();
    }
}

RackArgument splitRackArgument (const juce::String& args)
{
    const auto text = args.trim();

    if (! text.startsWithChar ('@'))
        return { {}, text };

    auto quoted = false;
    int end = 1;

    while (end < text.length() && (quoted || ! juce::String (" \t,").containsChar (text[end])))
        if (text[end++] == '"')
            quoted = ! quoted;

    return { text.substring (1, end).removeCharacters ("\"").trim(), text.substring (end).trimCharactersAtStart (" \t,") };
}

juce::String describeDispatcher (const juce::String& dispatcherIn, const juce::String& argsIn)
{
    const auto d = dispatcherIn.trim().toLowerCase();
    const auto args = argsIn.trim();
    const auto a = args.toLowerCase();

    if (d == "exec")
    {
        const auto cmd = a.upToFirstOccurrenceOf (" ", false, false);

        if (cmd == "launcher")
        {
            const auto rack = splitRackArgument (args.fromFirstOccurrenceOf (" ", false, false)).rack;
            return rack.isEmpty() ? juce::String ("open the launcher") : "load a plugin into " + rack;
        }

        if (cmd == "help")                 return a.contains ("about") ? "about TileRack" : "show keybinds";
        if (cmd == "rack")                 return "rack & macros";
        if (cmd == "wiring")               return a.endsWith (" project") ? "wire the racks of all tracks" : "wire the plugins";
        if (cmd == "config")               return "edit the config";
        if (cmd == "scan" || cmd == "rescan") return "rescan plugins";
        return "run " + args;
    }

    if (d == "killactive" || d == "closewindow")  return "close the plugin";
    if (d == "reopenclosed")                      return "reopen the last closed plugin";
    if (d == "togglefloating")                    return "toggle floating";
    if (d == "setfloating")                       return "make floating";
    if (d == "settiled")                          return "make tiled";
    if (d == "fullscreen")                        return a == "1" ? "maximize" : "fullscreen";
    if (d == "pseudo")                            return "toggle pseudotile";
    if (d == "togglesplit")                       return "toggle split direction";
    if (d == "swapsplit")                         return "swap split halves";
    if (d == "centerwindow")                      return "centre floating window";
    if (d == "bringactivetotop")                  return "raise floating window";
    if (d == "togglegroup")                       return "group / ungroup";
    if (d == "moveoutofgroup")                    return "move out of the group";
    if (d == "moveintogroup")                     return "join group " + directionWord (args);
    if (d == "togglespecialworkspace")            return "toggle the scratchpad";
    if (d == "focuscurrentorlast")                return "focus the last window";
    if (d == "cyclenext")                         return a == "prev" ? "cycle windows backwards" : "cycle windows";
    if (d == "focuswindow")                       return "focus " + args;
    if (d == "movefocus")                         return "focus " + directionWord (args);
    if (d == "movewindow")                        return "move window " + directionWord (args);
    if (d == "swapwindow")                        return "swap window " + directionWord (args);
    if (d == "workspace")                         return "go to " + workspaceWord (args);
    if (d == "movetoworkspace")                   return "move to " + workspaceWord (args);
    if (d == "movetoworkspacesilent")             return "send to " + workspaceWord (args);
    if (d == "setlayout")                         return a == "toggle" ? "toggle dwindle / master" : "layout " + args;
    if (d == "layoutmsg")                         return "layout: " + args;
    if (d == "reload")                            return "reload the config";
    if (d == "rescan")                            return "rescan plugins";
    if (d == "load")                              return "load " + args;
    if (d == "loadfloat")                         return "load " + args + " floating";
    if (d == "learn")                             return a == "cancel" ? "cancel macro learn" : "learn a macro";
    if (d == "unmap")                             return "clear macro " + args;
    if (d == "togglebar")                         return "toggle the bar";
    if (d == "closeoverlay")                      return "close the overlay";

    if (d == "changegroupactive")
    {
        if (a == "f")  return "next tab";
        if (a == "b")  return "previous tab";
        return "tab " + args;
    }

    if (d == "bypass")
    {
        if (a == "all")   return "bypass all";
        if (a == "none")  return "un-bypass all";
        return "toggle bypass";
    }

    if (d == "routing")
        return a == "next" ? "next routing mode" : a == "prev" ? "previous routing mode" : "routing " + args;

    if (d == "wire" || d == "unwire")
    {
        juce::StringArray t;
        t.addTokens (args, " ,", {});
        t.removeEmptyStrings();

        if (t.size() < 2)
            return d == "wire" ? "connect two plugins" : "disconnect two plugins";

        const auto type = t.size() > 2 ? " (" + t[2].toLowerCase() + ")" : juce::String();
        return (d == "wire" ? "wire " : "unwire ") + t[0] + " to " + t[1] + type;
    }

    if (d == "wiring")
    {
        if (a == "reset")    return "rewire as a serial chain";
        if (a == "clear")    return "remove all wires";
        if (a == "arrange")  return "arrange the wiring editor";
    }

    if (d == "on")
    {
        const auto t = splitRackArgument (args.startsWithChar ('@') ? args : "@" + args);
        const auto& line = t.rest;

        if (t.rack.isEmpty() || line.isEmpty())
            return "run a dispatcher in another rack";

        return t.rack + ": " + describeDispatcher (line.upToFirstOccurrenceOf (" ", false, false),
                                                   line.fromFirstOccurrenceOf (" ", false, false).trim());
    }

    if (d == "rackname")
        return args.trim().isEmpty() ? juce::String ("name the rack like its track") : "name the rack " + args;

    if (d == "showplugin")
        return "show the editor of " + args.upToFirstOccurrenceOf (" ", false, false);

    if (d == "chainmove" || d == "chainfocus")
    {
        const auto earlier = a.startsWith ("-");
        const auto verb = d == "chainmove" ? "move " : "focus ";
        return juce::String (verb) + (earlier ? "earlier in the chain" : "later in the chain");
    }

    if (d == "resizeactive" || d == "moveactive")
    {
        juce::StringArray t;
        t.addTokens (a, " ", {});
        t.removeEmptyStrings();

        if (d == "resizeactive" && t.size() == 2 && t[0] != "exact")
        {
            const auto dx = t[0].getIntValue(), dy = t[1].getIntValue();

            if (dx < 0 && dy == 0)  return "narrower";
            if (dx > 0 && dy == 0)  return "wider";
            if (dy < 0 && dx == 0)  return "shorter";
            if (dy > 0 && dx == 0)  return "taller";
        }

        return (d == "resizeactive" ? "resize " : "move ") + args;
    }

    if (d == "mix")    return "mix " + args + "%";
    if (d == "gain")   return "gain " + args + " dB";
    if (d == "notify") return "notify";

    return args.isEmpty() ? d : d + " " + args;
}

const std::vector<DispatcherInfo>& getKnownDispatchers()
{
    static const std::vector<DispatcherInfo> list
    {
        // rack / session
        { "load",                   "<plugin name>",                "load a plugin (tiled)" },
        { "loadfloat",              "<plugin name>",                "load a plugin floating" },
        { "killactive",             "",                             "close the focused plugin" },
        { "reopenclosed",           "",                             "reopen the last closed plugin" },
        { "bypass",                 "[all | none]",                 "toggle bypass" },
        { "mix",                    "<0..100>",                     "dry/wet of the focused plugin" },
        { "gain",                   "<dB>",                         "output trim of the focused plugin" },
        { "routing",                "<serial | parallel | workspaces | wired | next | prev>", "how plugins are wired" },
        { "wire",                   "<from> <to> [audio | sidechain | midi]", "connect: in, sc, out, id:N, focused, @rack/id:N" },
        { "unwire",                 "<from> <to> [audio | sidechain | midi | all]", "remove the wires between two" },
        { "wiring",                 "<reset | clear | arrange>",    "serial chain / no wires / tidy up the editor" },
        { "on",                     "<@rack> <dispatcher> [args]",  "run it in another rack of the project" },
        { "rackname",               "[name]",                       "name this rack (nothing: like its track)" },
        { "showplugin",             "<id:N>",                       "show a plugin's editor" },
        { "chainmove",              "<+1 | -1>",                    "move the plugin in the chain" },
        { "chainfocus",             "<+1 | -1>",                    "focus the next plugin in the chain" },
        { "learn",                  "[macro 1..64 | cancel]",       "map a macro to the next touched parameter" },
        { "unmap",                  "<macro 1..64>",                "clear a macro mapping" },
        { "reload",                 "",                             "reload tilerack.conf" },
        { "rescan",                 "",                             "rescan all plugins" },
        { "notify",                 "<text>",                       "show a notification" },
        { "exec",                   "<launcher [@rack] | help [about] | rack | wiring [project] | config | scan>", "open a panel" },
        { "togglebar",              "",                             "show / hide the bar" },

        // window manager
        { "movefocus",              "<l | r | u | d>",              "focus a neighbour" },
        { "movewindow",             "<l | r | u | d>",              "move the window" },
        { "swapwindow",             "<l | r | u | d>",              "swap with a neighbour" },
        { "togglefloating",         "",                             "floating <-> tiled" },
        { "setfloating",            "",                             "make floating" },
        { "settiled",               "",                             "make tiled" },
        { "fullscreen",             "[0 | 1]",                      "fullscreen (0) or maximize (1)" },
        { "pseudo",                 "",                             "toggle pseudotile" },
        { "togglesplit",            "",                             "flip the split direction" },
        { "swapsplit",              "",                             "swap the split's halves" },
        { "resizeactive",           "<dx dy | exact w h>",          "resize the window" },
        { "moveactive",             "<dx dy | exact x y>",          "move a floating window" },
        { "centerwindow",           "",                             "centre a floating window" },
        { "workspace",              "<N | +1 | -1 | e+1 | e-1 | previous | empty>", "switch workspace" },
        { "movetoworkspace",        "<N | special>",                "move the window and follow" },
        { "movetoworkspacesilent",  "<N | special>",                "move the window, stay here" },
        { "togglespecialworkspace", "",                             "show / hide the scratchpad" },
        { "togglegroup",            "",                             "group / ungroup (tabs)" },
        { "changegroupactive",      "<f | b | N>",                  "switch tab" },
        { "moveintogroup",          "<l | r | u | d>",              "join the neighbour's group" },
        { "moveoutofgroup",         "",                             "leave the group" },
        { "cyclenext",              "[prev]",                       "cycle focus" },
        { "focuswindow",            "<id:N | title:regex | class:regex>", "focus a window" },
        { "focuscurrentorlast",     "",                             "focus the previous window" },
        { "bringactivetotop",       "",                             "raise a floating window" },
        { "layoutmsg",              "<message>",                    "layout message (togglesplit, mfact 0.6 ...)" },
        { "setlayout",              "<dwindle | master | toggle>",  "this workspace's layout" },
    };

    return list;
}

//==============================================================================
PanelLookAndFeel::PanelLookAndFeel (const Theme& t)
    : theme (t)
{
    setColour (juce::ScrollBar::thumbColourId, theme.textFaint.withAlpha (0.55f));
    setColour (juce::ScrollBar::trackColourId, juce::Colours::transparentBlack);
    setColour (juce::ScrollBar::backgroundColourId, juce::Colours::transparentBlack);

    setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::shadowColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::textColourId, theme.text);
    setColour (juce::TextEditor::highlightColourId, theme.accent.withAlpha (0.28f));
    setColour (juce::TextEditor::highlightedTextColourId, theme.text);
    setColour (juce::CaretComponent::caretColourId, theme.accent);

    setColour (juce::CodeEditorComponent::backgroundColourId, theme.surfaceAlt);
    setColour (juce::CodeEditorComponent::highlightColourId, theme.accent.withAlpha (0.22f));
    setColour (juce::CodeEditorComponent::defaultTextColourId, theme.text);
    setColour (juce::CodeEditorComponent::lineNumberBackgroundId, theme.surfaceAlt);
    setColour (juce::CodeEditorComponent::lineNumberTextId, theme.textFaint);

    setColour (juce::PopupMenu::backgroundColourId, theme.surface);
    setColour (juce::PopupMenu::textColourId, theme.text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, theme.surfaceHover);
    setColour (juce::PopupMenu::highlightedTextColourId, theme.text);

    setColour (juce::TooltipWindow::backgroundColourId, theme.surface);
    setColour (juce::TooltipWindow::textColourId, theme.text);
    setColour (juce::TooltipWindow::outlineColourId, theme.surfaceHover);
}

void PanelLookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar& bar, int x, int y, int width, int height,
                                      bool isScrollbarVertical, int thumbStartPosition, int thumbSize,
                                      bool isMouseOver, bool isMouseDown)
{
    juce::ignoreUnused (bar);

    if (thumbSize <= 0)
        return;

    juce::Rectangle<float> thumb;
    const auto thickness = (isMouseOver || isMouseDown) ? 6.0f : 4.0f;

    if (isScrollbarVertical)
        thumb = { (float) x + (float) width - thickness - 2.0f, (float) thumbStartPosition + 2.0f, thickness,
                  (float) thumbSize - 4.0f };
    else
        thumb = { (float) thumbStartPosition + 2.0f, (float) y + (float) height - thickness - 2.0f,
                  (float) thumbSize - 4.0f, thickness };

    g.setColour (isMouseDown ? theme.textDim : (isMouseOver ? theme.textFaint : theme.textFaint.withAlpha (0.55f)));
    g.fillRoundedRectangle (thumb, thickness * 0.5f);
}

juce::Font PanelLookAndFeel::getPopupMenuFont()
{
    return theme.font (13.0f);
}

//==============================================================================
PanelBase::PanelBase (RackSession& s, const Theme& t)
    : session (s), theme (t), lookAndFeel (t)
{
    setLookAndFeel (&lookAndFeel);
    setOpaque (true);
    frameThickness = (float) juce::jlimit (1, 3, juce::jmax (1, theme.borderSize));
}

PanelBase::~PanelBase()
{
    setLookAndFeel (nullptr);
}

void PanelBase::paint (juce::Graphics& g)
{
    // The native window behind this component has no alpha: composite the translucent overlay colour onto the
    // wallpaper's base colour ourselves.
    g.fillAll (theme.background);
    g.fillAll (theme.overlay);
}

bool PanelBase::keyStateChanged (bool isKeyDown)
{
    // The panel lives in its own child-window peer (EmbeddedSurface). On Windows a JUCE peer whose key-down isn't
    // "used" (keyStateChanged returned false all the way up; the actual key press comes later with WM_CHAR) re-posts
    // the WM_KEYDOWN to its parent window - the editor. The message loop translates that copy into a second WM_CHAR,
    // and the editor's peer delivers it to the globally focused component, i.e. back into this panel: every typed
    // character appeared twice in the config editor (CodeEditorComponent doesn't claim key states like TextEditor
    // does), Space in the rack toggled bypass twice, Ctrl+F in the launcher toggled the favourite twice.
    // While a panel has the keyboard it owns every key; binds were already handled by the input hook.
    if (! isKeyDown)
        return false;

   #if JUCE_WINDOWS
    if (juce::KeyPress (juce::KeyPress::F4Key, juce::ModifierKeys::altModifier, 0).isCurrentlyDown())
        return false;   // let ALT+F4 through (TextEditor does the same)
   #endif

    return true;
}

void PanelBase::paintOverChildren (juce::Graphics& g)
{
    const auto t = frameThickness;
    const auto frame = getLocalBounds().toFloat().reduced (t);
    const auto radius = juce::jmax (0.0f, theme.rounding - t);

    drawGradientBorder (g, frame, radius, t, theme.activeBorder);
}

juce::Rectangle<int> PanelBase::getContentArea (int padding) const
{
    return getLocalBounds().reduced (juce::roundToInt (frameThickness) + padding);
}

void PanelBase::run (const juce::String& dispatcher, const juce::String& args)
{
    if (dispatch)
        dispatch (dispatcher, args);
    else
        session.dispatch (dispatcher, args);
}

void PanelBase::runAndClose (const juce::String& dispatcher, const juce::String& args)
{
    // Copies first: closing may delete this panel.
    auto fn = dispatch;
    auto* s = &session;
    const auto d = dispatcher, a = args;

    closePanel();

    if (fn)
        fn (d, a);
    else
        s->dispatch (d, a);
}

void PanelBase::closePanel()
{
    if (requestClose)
    {
        auto fn = requestClose;
        fn();
    }
}

juce::Rectangle<int> PanelBase::placeInArea (juce::Rectangle<int> area, int w, int h, float centreYFraction) const
{
    const auto margin = juce::jlimit (8, 40, theme.gapsOut);
    const auto inner = area.reduced (juce::jmin (margin, area.getWidth() / 8), juce::jmin (margin, area.getHeight() / 8));

    w = juce::jmin (w, inner.getWidth());
    h = juce::jmin (h, inner.getHeight());

    auto x = inner.getCentreX() - w / 2;
    auto y = area.getY() + juce::roundToInt ((float) area.getHeight() * centreYFraction) - h / 2;
    y = juce::jlimit (inner.getY(), juce::jmax (inner.getY(), inner.getBottom() - h), y);

    return { x, y, juce::jmax (0, w), juce::jmax (0, h) };
}

void PanelBase::drawSectionTitle (juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area) const
{
    auto font = theme.font (10.5f, true);
    font.setExtraKerningFactor (0.12f);
    g.setFont (font);
    g.setColour (theme.textFaint);
    g.drawText (text.toUpperCase(), area, juce::Justification::centredLeft, true);
}

//==============================================================================
SearchField::SearchField (const Theme& theme, float fontHeight, const juce::String& placeholder)
{
    setMultiLine (false);
    setReturnKeyStartsNewLine (false);
    setTabKeyUsedAsCharacter (false);
    setEscapeAndReturnKeysConsumed (false);
    setScrollbarsShown (false);
    setCaretVisible (true);
    setPopupMenuEnabled (true);
    setSelectAllWhenFocused (false);
    setIndents (0, 0);
    setBorder ({});
    setJustification (juce::Justification::centredLeft);

    setColour (juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::TextEditor::textColourId, theme.text);
    setColour (juce::TextEditor::highlightColourId, theme.accent.withAlpha (0.28f));
    setColour (juce::TextEditor::highlightedTextColourId, theme.text);
    setColour (juce::CaretComponent::caretColourId, theme.accent);

    setFont (theme.font (fontHeight));
    setTextToShowWhenEmpty (placeholder, theme.textFaint);
    placeholderText = placeholder;
    placeholderColour = theme.textFaint;
}

bool SearchField::keyPressed (const juce::KeyPress& key)
{
    if (onKey && onKey (key))
        return true;

    return juce::TextEditor::keyPressed (key);
}

void SearchField::paint (juce::Graphics& g)
{
    juce::TextEditor::paint (g);

    // JUCE only shows textToShowWhenEmpty while the editor is NOT focused, but these fields are focused the moment
    // their panel opens (wofi keeps its placeholder until you type). Drawn here, below the caret (a child component).
    if (placeholderText.isNotEmpty() && getTotalNumChars() == 0 && hasKeyboardFocus (false))
    {
        g.setColour (placeholderColour);
        g.setFont (getFont());
        g.drawText (placeholderText, getLocalBounds().withTrimmedLeft (getLeftIndent()).withTrimmedTop (getTopIndent()),
                    getJustificationType(), true);
    }
}

void SearchField::focusGained (FocusChangeType cause)
{
    juce::TextEditor::focusGained (cause);
    repaint();

    if (auto* p = getParentComponent())
        p->repaint();   // panels draw focus state around the field (launcher search icon, help filter outline)
}

void SearchField::focusLost (FocusChangeType cause)
{
    juce::TextEditor::focusLost (cause);
    repaint();

    if (auto* p = getParentComponent())
        p->repaint();
}

//==============================================================================
FlatButton::FlatButton (const Theme& t, const juce::String& text, std::optional<Icon> i, bool isPrimary)
    : juce::Button (text), theme (t), icon (i), primary (isPrimary)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setWantsKeyboardFocus (false);
}

void FlatButton::setPrimary (bool p) noexcept
{
    if (primary != p)
    {
        primary = p;
        repaint();
    }
}

void FlatButton::setLabel (const juce::String& newLabel)
{
    if (getButtonText() != newLabel)
    {
        setButtonText (newLabel);
        repaint();
    }
}

int FlatButton::getIdealWidth() const
{
    const auto font = theme.font (12.5f, primary);
    auto w = textWidth (font, getButtonText()) + 24.0f;

    if (icon.has_value())
        w += 20.0f;

    if (getButtonText().isEmpty())
        w = 28.0f;

    return juce::roundToInt (w);
}

void FlatButton::paintButton (juce::Graphics& g, bool isMouseOver, bool isButtonDown)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const auto radius = juce::jmin (6.0f, r.getHeight() * 0.5f);
    const auto enabled = isEnabled();

    juce::Colour fill, outline, ink;

    if (primary)
    {
        fill = theme.accent.withAlpha (isButtonDown ? 0.32f : (isMouseOver ? 0.24f : 0.16f));
        outline = theme.accent.withAlpha (0.65f);
        ink = theme.accent;
    }
    else
    {
        fill = isButtonDown ? theme.surfaceHover.brighter (0.15f) : (isMouseOver ? theme.surfaceHover : theme.surface);
        outline = theme.surfaceHover.brighter (0.1f);
        ink = isMouseOver ? theme.text : theme.textDim;
    }

    if (! enabled)
    {
        fill = fill.withMultipliedAlpha (0.4f);
        outline = outline.withMultipliedAlpha (0.4f);
        ink = theme.textFaint;
    }

    g.setColour (fill);
    g.fillRoundedRectangle (r, radius);
    g.setColour (outline);
    g.drawRoundedRectangle (r, radius, 1.0f);

    auto content = r.reduced (10.0f, 0.0f);
    const auto font = theme.font (12.5f, primary);
    const auto label = getButtonText();

    auto contentW = (icon.has_value() ? 14.0f : 0.0f) + (icon.has_value() && label.isNotEmpty() ? 6.0f : 0.0f)
                      + (label.isNotEmpty() ? textWidth (font, label) : 0.0f);
    auto x = juce::jmax (content.getX(), content.getCentreX() - contentW * 0.5f);

    if (icon.has_value())
    {
        drawIcon (g, *icon, { x, r.getCentreY() - 7.0f, 14.0f, 14.0f }, ink, 1.6f);
        x += 20.0f;
    }

    if (label.isNotEmpty())
    {
        g.setFont (font);
        g.setColour (ink);
        g.drawText (label, juce::Rectangle<float> (x, r.getY(), content.getRight() - x + 4.0f, r.getHeight()),
                    juce::Justification::centredLeft, true);
    }
}

} // namespace tr::ui::overlay
