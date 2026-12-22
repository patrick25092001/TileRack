// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// The hyprland.conf-style configuration (docs/SPEC.md section 4). Config::parse never throws: problems become
// ConfigMessages (shown in the red error banner, like Hyprland) and the affected lines keep their defaults.

#include "../wm/WmSettings.h"

#include <map>
#include <vector>

namespace tr::cfg
{

/** Hyprland colour gradient: "rgba(33ccffee) rgba(00ff99ee) 45deg". 1..10 colours, optional angle. */
struct Gradient
{
    std::vector<juce::Colour> colours { juce::Colour (0xff595959) };
    float angleDegrees = 0.0f;

    juce::Colour first() const   { return colours.empty() ? juce::Colours::grey : colours.front(); }

    /** Linear gradient across 'area' at angleDegrees + extraRotation (0 deg = left -> right, 90 = top -> bottom). */
    juce::ColourGradient toColourGradient (juce::Rectangle<float> area, float extraRotationDegrees = 0.0f) const;

    bool operator== (const Gradient&) const = default;
};

struct BezierDef
{
    float x0 = 0.0f, y0 = 0.0f, x1 = 1.0f, y1 = 1.0f;
};

/** "animation = NAME, ONOFF, SPEED, CURVE[, STYLE]". speed is in deciseconds (1 = 100 ms). */
struct AnimationDef
{
    bool enabled = true;
    float speed = 5.0f;
    juce::String bezier = "default";
    juce::String style;                 // e.g. "popin 87%", "slide", "slidevert", "fade", "loop"

    double durationMs() const          { return (double) speed * 100.0; }
};

/** Modifier mask used by binds and the input hook. */
enum Mod : int
{
    modShift = 1,
    modCtrl  = 2,
    modAlt   = 4,
    modSuper = 8
};

/** Pseudo key codes for mouse binds ("mouse:272" etc.); keyboard keys use Windows virtual-key codes. */
constexpr int kKeyMouseLeft   = 0x10110;  // mouse:272
constexpr int kKeyMouseRight  = 0x10111;  // mouse:273
constexpr int kKeyMouseMiddle = 0x10112;  // mouse:274
constexpr int kKeyWheelDown   = 0x10200;  // mouse_down (wheel towards the user)
constexpr int kKeyWheelUp     = 0x10201;  // mouse_up

struct Bind
{
    juce::String type = "bind";         // bind | binde (repeats while held) | bindm (mouse drag)
    int mods = 0;                       // Mod mask
    juce::String keyName;               // as written after variable substitution
    int keyCode = 0;                    // VK code or kKeyMouse*/kKeyWheel*
    juce::String dispatcher;            // lower case
    juce::String args;                  // trimmed, verbatim
    int line = 0;
};

struct ConfigMessage
{
    int line = 0;                       // 1-based, 0 = not tied to a line
    juce::String text;
    bool isError = true;                // false = warning (unknown key etc.)
};

//==============================================================================
struct Config
{
    //== general
    int gapsIn = 5;
    int gapsOut = 20;
    int borderSize = 2;
    Gradient activeBorder { { juce::Colour (0xee33ccff), juce::Colour (0xee00ff99) }, 45.0f };
    Gradient inactiveBorder { { juce::Colour (0xaa595959) }, 0.0f };
    juce::String layout = "dwindle";
    bool resizeOnBorder = true;
    int extendBorderGrabArea = 15;
    bool noGapsWhenOnly = false;

    //== decoration
    float rounding = 10.0f;
    bool shadowEnabled = true;
    int shadowRange = 20;
    int shadowRenderPower = 3;
    juce::Colour shadowColour { 0xee1a1a1a };
    float inactiveDim = 0.0f;           // dim_inactive strength 0..1 (only the border/title bar can be dimmed)

    //== animations ("global" is the root; children inherit unset fields, see getAnimation)
    bool animationsEnabled = true;
    std::map<juce::String, BezierDef> beziers            // always contains "default" and "linear"
        { { "default", { 0.0f, 0.75f, 0.15f, 1.0f } }, { "linear", { 0.0f, 0.0f, 1.0f, 1.0f } } };
    std::map<juce::String, AnimationDef> animations;     // only what the file set explicitly
    /** Resolved definition with Hyprland's inheritance: windowsIn/windowsOut/windowsMove -> windows -> global,
        fadeIn/fadeOut -> fade -> global, border/borderangle -> global, workspaces/specialWorkspace -> global. */
    AnimationDef getAnimation (const juce::String& name) const;
    BezierDef getBezier (const juce::String& name) const;   // unknown -> "default"

    //== dwindle
    bool pseudotile = true;
    bool preserveSplit = false;
    bool smartSplit = false;
    int forceSplit = 0;
    float defaultSplitRatio = 1.0f;
    float splitWidthMultiplier = 1.0f;

    //== master
    float mfact = 0.55f;
    juce::String newStatus = "slave";
    bool newOnTop = false;
    juce::String orientation = "left";

    //== input
    int followMouse = 1;                // 0 = click to focus, 1 = focus follows mouse
    bool mouseBindsOverPlugins = false; // false: mouse binds only act on TileRack's own areas (title bar, border, gaps),
                                        // so ALT+click / ALT+drag / ALT+wheel inside a plugin editor reach the plugin
    int scrollEventDelayMs = 300;       // binds:scroll_event_delay: at most one wheel bind per this many ms

    //== misc
    juce::Colour backgroundColour { 0xff11111b };
    juce::String wallpaper;             // image file; empty = built-in procedural wallpaper
    bool showSplash = true;             // logo + hint on an empty workspace

    //== group (groupbar = tabs of grouped windows)
    bool autoGroup = true;              // a new plugin joins the focused window's group as a tab
    bool groupbarEnabled = true;
    int groupbarHeight = 22;
    Gradient groupActive { { juce::Colour (0xff33ccff) }, 0.0f };
    Gradient groupInactive { { juce::Colour (0xff45475a) }, 0.0f };

    //== rack (TileRack specific)
    juce::String routing = "serial";    // serial | parallel | workspaces | wired (default for new sessions)
    bool titlebars = true;
    int titlebarHeight = 26;
    juce::String fit = "auto";          // auto | resize | center | scale
    bool autoPseudo = true;             // non-resizable editors start pseudotiled
    bool insertAfterFocused = true;     // new plugins go after the focused plugin in the chain
    bool autoWire = true;               // new plugins are spliced into the custom wiring (false: they arrive unwired)
    juce::StringArray scanPaths;        // extra VST3 folders (default folder always scanned)
    int scanTimeoutSeconds = 60;
    bool crashGuard = true;
    int workspaces = 9;
    juce::String uiFont = "Cascadia Mono";
    bool linkEnabled = true;            // rack:link: the TileRack instances of a project know each other
    int linkLatency = 0;                // rack:link_latency: least delay of wires between racks in samples, 0 = automatic

    //== bar (waybar-like)
    bool barEnabled = true;
    juce::String barPosition = "top";   // top | bottom
    int barHeight = 32;
    juce::StringArray modulesLeft   { "workspaces", "window" };
    juce::StringArray modulesCenter { "chain" };
    juce::StringArray modulesRight  { "routing", "latency", "cpu", "tempo", "buttons" };

    //== binds / rules / exec-once / variables
    std::vector<Bind> binds;
    std::vector<wm::WindowRule> windowRules;
    juce::StringArray execOnce;         // "dispatcher args" lines, e.g. "load FabFilter Pro-Q 4"
    std::map<juce::String, juce::String> variables;   // "$mainMod" -> "ALT" (keys include the '$')
    juce::StringArray sourcedFiles;     // full paths of files included with "source = ..." (ConfigManager watches them)
    juce::StringArray watchedSources;   // "source = ..." targets hot reload must also watch: a file that doesn't exist
                                        // (or can't be read) yet, and every glob pattern (full path with * / ?), so a
                                        // newly created file or a new match reloads the config

    //== diagnostics
    std::vector<ConfigMessage> messages;
    bool hasErrors() const;

    //==========================================================================================================
    /** Parses text on top of the built-in defaults above. Binds/rules/exec-once start empty (they come from the file). */
    static Config parse (const juce::String& text);

    /** The commented default tilerack.conf written on first run (all default binds live here). */
    static juce::String defaultConfigText();

    /** parse (defaultConfigText()). */
    static Config defaults();

    wm::WmSettings toWmSettings() const;
};

/** "rgba(33ccffee)", "rgb(33ccff)", "0xee33ccff", "rgba(51, 204, 255, 0.93)", "rgb(51,204,255)". */
std::optional<juce::Colour> parseColour (const juce::String&);

/** One or more colours followed by an optional "NNdeg". */
std::optional<Gradient> parseGradient (const juce::String&);

/** Hyprland booleans: true/false, yes/no, on/off, 1/0. */
std::optional<bool> parseBool (const juce::String&);

} // namespace tr::cfg
