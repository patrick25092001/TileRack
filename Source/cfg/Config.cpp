// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Config.h"
#include "KeyNames.h"
#include "Paths.h"

#include <algorithm>
#include <cmath>
#include <regex>
#include <set>

namespace tr::cfg
{

namespace
{
    //==================================================================================================================
    // Small value parsers

    bool isNumberText (const juce::String& s)
    {
        if (s.isEmpty())
            return false;

        int i = 0, digits = 0;
        const int n = s.length();

        if (s[i] == '+' || s[i] == '-')
            ++i;

        while (i < n && juce::CharacterFunctions::isDigit (s[i]))  { ++i; ++digits; }

        if (i < n && s[i] == '.')
        {
            ++i;
            while (i < n && juce::CharacterFunctions::isDigit (s[i]))  { ++i; ++digits; }
        }

        if (digits == 0)
            return false;

        if (i < n && (s[i] == 'e' || s[i] == 'E'))
        {
            ++i;

            if (i < n && (s[i] == '+' || s[i] == '-'))
                ++i;

            int expDigits = 0;
            while (i < n && juce::CharacterFunctions::isDigit (s[i]))  { ++i; ++expDigits; }

            if (expDigits == 0)
                return false;
        }

        return i == n;
    }

    std::optional<double> parseNumber (const juce::String& text)
    {
        const auto s = text.trim();

        if (! isNumberText (s))
            return std::nullopt;

        const auto v = s.getDoubleValue();
        return std::isfinite (v) ? std::optional<double> (v) : std::nullopt;
    }

    std::optional<int> parseInteger (const juce::String& text)
    {
        auto s = text.trim();

        if (s.startsWithChar ('+'))
            s = s.substring (1);

        const auto digits = s.startsWithChar ('-') ? s.substring (1) : s;

        if (digits.isEmpty() || ! digits.containsOnly ("0123456789") || digits.length() > 9)
            return std::nullopt;

        return s.getIntValue();
    }

    bool isHexText (const juce::String& s, int numDigits)
    {
        return s.length() == numDigits && s.containsOnly ("0123456789abcdefABCDEF");
    }

    juce::String stripQuotes (const juce::String& s)
    {
        const auto t = s.trim();

        if (t.length() >= 2 && ((t.startsWithChar ('"') && t.endsWithChar ('"'))
                                 || (t.startsWithChar ('\'') && t.endsWithChar ('\''))))
            return t.substring (1, t.length() - 1);

        return t;
    }

    juce::String expandHome (const juce::String& path)
    {
        if (path == "~" || path.startsWith ("~/") || path.startsWith ("~\\"))
            return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName()
                     + path.substring (1).replaceCharacter ('/', juce::File::getSeparatorChar());

        return path;
    }

    juce::File resolvePath (const juce::String& pathText, const juce::File& baseDir)
    {
        const auto p = expandHome (stripQuotes (pathText));

        if (juce::File::isAbsolutePath (p))
            return juce::File (p);

        return baseDir.getChildFile (p.replaceCharacter ('/', juce::File::getSeparatorChar()));
    }

    /** Splits on the first (maxFields - 1) commas; the last field keeps the rest (so ARGS may contain commas). */
    juce::StringArray splitFields (const juce::String& text, int maxFields)
    {
        juce::StringArray fields;
        auto rest = text;

        while (fields.size() < maxFields - 1)
        {
            const auto comma = rest.indexOfChar (',');

            if (comma < 0)
                break;

            fields.add (rest.substring (0, comma).trim());
            rest = rest.substring (comma + 1);
        }

        fields.add (rest.trim());
        return fields;
    }

    juce::StringArray splitList (const juce::String& text, const char* separators)
    {
        juce::StringArray items;
        items.addTokens (text, separators, "\"");
        items.trim();
        items.removeEmptyStrings();

        for (auto& item : items)
            item = stripQuotes (item);

        return items;
    }

    juce::String stripComment (const juce::String& line)
    {
        if (! line.containsChar ('#'))
            return line;

        // A line starting with '#' is always a comment (so "#####" banners work); "##" only escapes inside values.
        if (line.trimStart().startsWithChar ('#'))
            return {};

        juce::String out;
        out.preallocateBytes ((size_t) line.getNumBytesAsUTF8());

        for (int i = 0; i < line.length(); ++i)
        {
            const auto c = line[i];

            if (c == '#')
            {
                if (i + 1 < line.length() && line[i + 1] == '#')
                {
                    out << '#';
                    ++i;
                    continue;
                }

                break;
            }

            out << juce::String::charToString (c);
        }

        return out;
    }

    bool isIdentifierChar (juce::juce_wchar c)
    {
        return juce::CharacterFunctions::isLetterOrDigit (c) || c == '_';
    }

    //==================================================================================================================
    // Animations

    const std::set<juce::String>& knownAnimationNames()
    {
        static const std::set<juce::String> names
        {
            "global", "windows", "windowsIn", "windowsOut", "windowsMove", "layers", "layersIn", "layersOut",
            "fade", "fadeIn", "fadeOut", "fadeSwitch", "fadeShadow", "fadeDim", "fadeLayers", "fadeLayersIn",
            "fadeLayersOut", "fadePopups", "fadePopupsIn", "fadePopupsOut", "border", "borderangle", "workspaces",
            "workspacesIn", "workspacesOut", "specialWorkspace", "specialWorkspaceIn", "specialWorkspaceOut",
            "zoomFactor", "monitorAdded"
        };
        return names;
    }

    juce::String animationParent (const juce::String& name)
    {
        if (name == "windowsIn" || name == "windowsOut" || name == "windowsMove")        return "windows";
        if (name == "layersIn" || name == "layersOut")                                   return "layers";
        if (name == "fadeLayersIn" || name == "fadeLayersOut")                           return "fadeLayers";
        if (name == "fadePopupsIn" || name == "fadePopupsOut")                           return "fadePopups";
        if (name == "fadeIn" || name == "fadeOut" || name == "fadeSwitch" || name == "fadeShadow"
             || name == "fadeDim" || name == "fadeLayers" || name == "fadePopups")       return "fade";
        if (name == "specialWorkspaceIn" || name == "specialWorkspaceOut")               return "specialWorkspace";
        if (name == "workspacesIn" || name == "workspacesOut" || name == "specialWorkspace")  return "workspaces";
        return "global";
    }

    AnimationDef globalDefaultAnimation()
    {
        AnimationDef d;
        d.enabled = true;
        d.speed = 8.0f;
        d.bezier = "default";
        return d;
    }

    //==================================================================================================================
    // Keys Hyprland users commonly have that mean nothing for TileRack: accepted silently (SPEC 4.1 + extras).

    bool isIgnoredKey (const juce::String& key)
    {
        static const char* const ignoredSections[] =
        {
            "monitor", "env", "xwayland", "cursor", "gestures", "ecosystem", "debug", "plugin", "render", "opengl",
            "experimental", "layerrule", "workspace", "permission", "device", "exec-shutdown", "execr", "execr-once",
            "decoration:blur", "input:touchpad", "input:touchdevice", "input:tablet", "group:groupbar:font_size",
            "group:groupbar:font_family", "group:groupbar:gradients", "group:groupbar:render_titles",
            "group:groupbar:scrolling", "group:groupbar:text_color", "group:groupbar:priority",
            "group:groupbar:rounding", "group:groupbar:gradient_rounding", "group:groupbar:indicator_height",
            "group:groupbar:keep_upper_gap", "group:groupbar:gaps_in", "group:groupbar:gaps_out",
            "group:groupbar:stacked", "group:groupbar:col.locked_active", "group:groupbar:col.locked_inactive",
            "group:col.border_active", "group:col.border_inactive", "group:col.border_locked_active",
            "group:col.border_locked_inactive", "group:insert_after_current", "group:focus_removed_window",
            "group:drag_into_group", "group:merge_groups_on_drag",
            "general:allow_tearing", "general:col.nogroup_border", "general:col.nogroup_border_active",
            "general:snap", "general:hover_icon_on_border", "general:no_border_on_floating", "general:no_focus_fallback",
            "input:sensitivity", "input:accel_profile", "input:force_no_accel", "input:left_handed",
            "input:scroll_method", "input:scroll_button", "input:natural_scroll", "input:numlock_by_default",
            "input:repeat_rate", "input:repeat_delay", "input:mouse_refocus", "input:float_switch_override_focus",
            "misc:force_default_wallpaper", "misc:vfr", "misc:vrr", "misc:mouse_move_enables_dpms",
            "misc:key_press_enables_dpms", "misc:focus_on_activate", "misc:middle_click_paste", "misc:font_family",
            "misc:splash_font_family", "misc:animate_manual_resizes", "misc:animate_mouse_windowdragging",
            "misc:enable_swallow", "misc:swallow_regex", "misc:allow_session_lock_restore", "misc:enable_anr_dialog",
            "decoration:dim_special", "decoration:dim_around", "decoration:screen_shader",
            "decoration:border_part_of_window", "decoration:shadow:offset", "decoration:shadow:scale",
            "decoration:shadow:sharp", "decoration:shadow:ignore_window", "decoration:shadow:color_inactive",
            "decoration:shadow_offset", "decoration:shadow_ignore_window", "decoration:shadow_scale",
            "decoration:col.shadow_inactive", "animations:first_launch_animation", "animations:workspace_wraparound",
            "dwindle:smart_resizing", "dwindle:permanent_direction_override", "dwindle:special_scale_factor",
            "dwindle:use_active_for_splits", "dwindle:split_bias", "dwindle:precise_mouse_move",
            "master:allow_small_split", "master:special_scale_factor", "master:smart_resizing",
            "master:drop_at_cursor", "master:inherit_fullscreen", "master:always_keep_position"
        };

        if (key.startsWith ("input:kb_") || key.contains ("opacity"))
            return true;

        for (auto* s : ignoredSections)
        {
            const juce::String prefix (s);

            if (key == prefix || key.startsWith (prefix + ":") || key.startsWith (prefix + "_"))
                return true;
        }

        return false;
    }

    const std::set<juce::String>& supportedRuleEffects()
    {
        static const std::set<juce::String> effects
        {
            "float", "tile", "workspace", "size", "center", "pseudo", "fullscreen", "maximize", "group", "nofocus"
        };
        return effects;
    }

    const std::set<juce::String>& unsupportedRuleMatchers()
    {
        static const std::set<juce::String> props
        {
            "floating", "xwayland", "fullscreen", "pinned", "focus", "workspace", "onworkspace", "tag",
            "fullscreenstate", "content", "xdgtag", "group", "initialworkspace"
        };
        return props;
    }

    const std::set<juce::String>& knownBarModules()
    {
        static const std::set<juce::String> modules
        {
            "workspaces", "window", "chain", "routing", "layout", "latency", "cpu", "tempo", "scan", "buttons"
        };
        return modules;
    }

    //==================================================================================================================
    class Parser
    {
    public:
        explicit Parser (Config& c) : cfg (c)
        {
            baseDir = getConfigFile().getParentDirectory();
            includeStack.add (getConfigFile().getFullPathName());
        }

        void parseText (const juce::String& text, const juce::String& fileLabel, int mainLine, int depth)
        {
            const auto lines = juce::StringArray::fromLines (text);

            struct Section { juce::String name; int line; };
            std::vector<Section> stack;

            for (int i = 0; i < lines.size(); ++i)
            {
                ctx.lineInFile = i + 1;
                ctx.reportLine = depth == 0 ? i + 1 : mainLine;
                ctx.fileLabel = fileLabel;
                ctx.depth = depth;

                auto rest = stripComment (lines[i]).trim();

                while (rest.isNotEmpty())
                {
                    if (rest.startsWithChar ('}'))
                    {
                        if (stack.empty())
                            error ("unexpected '}' (no section is open)");
                        else
                            stack.pop_back();

                        rest = rest.substring (1).trimStart();
                        continue;
                    }

                    const auto eq = rest.indexOfChar ('=');
                    const auto brace = rest.indexOfChar ('{');

                    if (brace >= 0 && (eq < 0 || brace < eq))
                    {
                        const auto name = rest.substring (0, brace).trim();

                        if (name.isEmpty() || name.containsAnyOf (" \t"))
                            error ("invalid section name '" + name + "'");

                        stack.push_back ({ name.toLowerCase(), ctx.reportLine });
                        rest = rest.substring (brace + 1).trimStart();
                        continue;
                    }

                    if (eq < 0)
                    {
                        error ("expected 'key = value', got '" + rest + "'");
                        break;
                    }

                    const auto key = rest.substring (0, eq).trim();
                    auto value = rest.substring (eq + 1).trim();

                    // One-line sections: "shadow { enabled = true }" leaves unbalanced '}' at the end of the value.
                    int closes = 0;

                    while (value.endsWithChar ('}')
                           && countChar (value, '}') > countChar (value, '{'))
                    {
                        value = value.dropLastCharacters (1).trimEnd();
                        ++closes;
                    }

                    juce::String path;

                    for (auto& s : stack)
                        path << s.name << ":";

                    handleAssignment (path, key, value);

                    for (int c = 0; c < closes; ++c)
                    {
                        if (stack.empty())
                            error ("unexpected '}' (no section is open)");
                        else
                            stack.pop_back();
                    }

                    break;
                }
            }

            for (auto& s : stack)
            {
                ctx.reportLine = s.line;
                error ("section '" + s.name + "' is never closed (missing '}')");
            }
        }

        void finish()
        {
            for (auto& [name, p] : pendingCurves)
            {
                auto it = cfg.animations.find (name);

                if (it == cfg.animations.end() || ! it->second.enabled)
                    continue;

                if (cfg.beziers.find (it->second.bezier) == cfg.beziers.end())
                {
                    cfg.messages.push_back ({ p.line, p.prefix + "animation '" + name + "': unknown bezier '"
                                                         + it->second.bezier + "' (define it with 'bezier = NAME, X0, Y0, X1, Y1')",
                                              true });
                    cfg.animations.erase (it);
                }
            }

            cfg.inactiveDim = dimInactive ? dimStrength : 0.0f;

            if (disableLogo || disableSplash)
                cfg.showSplash = false;

            std::stable_sort (cfg.messages.begin(), cfg.messages.end(), [] (const ConfigMessage& a, const ConfigMessage& b)
            {
                const auto la = a.line > 0 ? a.line : std::numeric_limits<int>::max();
                const auto lb = b.line > 0 ? b.line : std::numeric_limits<int>::max();
                return la < lb;
            });
        }

    private:
        struct Context
        {
            int lineInFile = 0;
            int reportLine = 0;
            juce::String fileLabel;
            int depth = 0;
        };

        struct PendingCurve
        {
            int line;
            juce::String prefix;
        };

        Config& cfg;
        juce::File baseDir;
        juce::StringArray includeStack;
        Context ctx;
        std::map<juce::String, PendingCurve> pendingCurves;   // by animation name (the last line wins)

        bool dimInactive = false;
        float dimStrength = 0.5f;
        bool disableLogo = false, disableSplash = false;

        static int countChar (const juce::String& s, juce::juce_wchar c)
        {
            int n = 0;

            for (auto p = s.getCharPointer(); ! p.isEmpty(); ++p)
                if (*p == c)
                    ++n;

            return n;
        }

        juce::String prefix() const
        {
            return ctx.depth == 0 ? juce::String() : ctx.fileLabel + " line " + juce::String (ctx.lineInFile) + ": ";
        }

        void error (const juce::String& text)    { cfg.messages.push_back ({ ctx.reportLine, prefix() + text, true }); }
        void warning (const juce::String& text)  { cfg.messages.push_back ({ ctx.reportLine, prefix() + text, false }); }

        //==============================================================================================================
        bool substitute (const juce::String& value, juce::String& out)
        {
            if (! value.containsChar ('$'))
            {
                out = value;
                return true;
            }

            std::vector<juce::String> names;

            for (auto& [name, v] : cfg.variables)
                names.push_back (name);

            std::sort (names.begin(), names.end(), [] (const juce::String& a, const juce::String& b)
            {
                return a.length() > b.length();
            });

            out.clear();
            int i = 0;
            const int n = value.length();

            while (i < n)
            {
                const auto c = value[i];

                if (c != '$')
                {
                    out << juce::String::charToString (c);
                    ++i;
                    continue;
                }

                bool replaced = false;

                for (auto& name : names)
                {
                    if (value.substring (i, i + name.length()) == name)
                    {
                        out << cfg.variables[name];
                        i += name.length();
                        replaced = true;
                        break;
                    }
                }

                if (replaced)
                    continue;

                // "$" not followed by an identifier is literal (e.g. a regex end anchor).
                if (i + 1 < n && isIdentifierChar (value[i + 1]))
                {
                    int end = i + 1;

                    while (end < n && isIdentifierChar (value[end]))
                        ++end;

                    error ("undefined variable '" + value.substring (i, end) + "'");
                    return false;
                }

                out << "$";
                ++i;
            }

            return true;
        }

        //==============================================================================================================
        void handleAssignment (const juce::String& path, const juce::String& rawKey, const juce::String& rawValue)
        {
            if (rawKey.startsWithChar ('$'))
            {
                const auto name = rawKey.substring (1);

                if (name.isEmpty() || ! name.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"))
                {
                    error ("invalid variable name '" + rawKey + "'");
                    return;
                }

                juce::String value;

                if (substitute (rawValue, value))
                    cfg.variables[rawKey] = value;

                return;
            }

            if (rawKey.isEmpty())
            {
                error ("missing key before '='");
                return;
            }

            const auto key = (path + rawKey).toLowerCase();
            const auto leaf = key.fromLastOccurrenceOf (":", false, false);

            if (isIgnoredKey (key))
                return;

            juce::String value;

            if (! substitute (rawValue, value))
                return;

            if (isBindKeyword (leaf))         { handleBind (leaf, value); return; }
            if (leaf == "unbind")             { handleUnbind (value); return; }
            if (leaf == "windowrule" || leaf == "windowrulev2")  { handleWindowRule (value); return; }
            if (leaf == "exec-once" || leaf == "exec")           { handleExec (value); return; }
            if (leaf == "bezier")             { handleBezier (value); return; }
            if (leaf == "animation")          { handleAnimation (value); return; }
            if (leaf == "source")             { handleSource (value); return; }

            handleOption (key, value);
        }

        static bool isBindKeyword (const juce::String& leaf)
        {
            return leaf.startsWith ("bind") && leaf.substring (4).containsOnly ("lrenmtisdpcgou");
        }

        //==============================================================================================================
        // Typed setters: report an error and leave the field unchanged on malformed values.

        bool setBool (const juce::String& key, const juce::String& value, bool& field)
        {
            if (auto b = parseBool (value))
            {
                field = *b;
                return true;
            }

            error (key + ": expected a boolean (true/false, yes/no, on/off, 1/0), got '" + value + "'");
            return false;
        }

        bool setInt (const juce::String& key, const juce::String& value, int& field, int minV, int maxV)
        {
            // Hyprland allows CSS-style "5 10 5 10" for gaps; TileRack uses the first value.
            juce::StringArray tokens;
            tokens.addTokens (value, " \t", {});
            tokens.removeEmptyStrings();

            std::optional<int> v;

            if (! tokens.isEmpty())
            {
                v = parseInteger (tokens[0]);

                if (! v)
                    if (auto d = parseNumber (tokens[0]); d && std::abs (*d - std::round (*d)) < 1.0e-9)
                        v = (int) std::round (*d);

                for (int i = 1; i < tokens.size() && v; ++i)
                    if (! parseNumber (tokens[i]))
                        v.reset();
            }

            if (! v)
            {
                error (key + ": expected a whole number, got '" + value + "'");
                return false;
            }

            if (*v < minV || *v > maxV)
            {
                error (key + ": " + juce::String (*v) + " is out of range (" + juce::String (minV) + ".." + juce::String (maxV) + ")");
                return false;
            }

            field = *v;
            return true;
        }

        bool setFloat (const juce::String& key, const juce::String& value, float& field, float minV, float maxV)
        {
            const auto v = parseNumber (value);

            if (! v)
            {
                error (key + ": expected a number, got '" + value + "'");
                return false;
            }

            if (*v < minV || *v > maxV)
            {
                error (key + ": " + value.trim() + " is out of range (" + juce::String (minV) + ".." + juce::String (maxV) + ")");
                return false;
            }

            field = (float) *v;
            return true;
        }

        bool setColour (const juce::String& key, const juce::String& value, juce::Colour& field)
        {
            if (auto c = parseColour (value))
            {
                field = *c;
                return true;
            }

            // a gradient where a colour is expected: use its first colour
            if (auto g = parseGradient (value))
            {
                field = g->first();
                return true;
            }

            error (key + ": invalid colour '" + value + "' (use rgba(RRGGBBAA), rgb(RRGGBB) or 0xAARRGGBB)");
            return false;
        }

        bool setGradient (const juce::String& key, const juce::String& value, Gradient& field)
        {
            if (auto g = parseGradient (value))
            {
                field = *g;
                return true;
            }

            error (key + ": invalid colour/gradient '" + value + "' (1-10 colours, optional angle like 45deg)");
            return false;
        }

        bool setChoice (const juce::String& key, const juce::String& value, juce::String& field,
                        std::initializer_list<const char*> choices)
        {
            const auto v = value.trim().toLowerCase();
            juce::StringArray names;

            for (auto* c : choices)
            {
                if (v == c)
                {
                    field = v;
                    return true;
                }

                names.add (c);
            }

            error (key + ": '" + value + "' is not one of " + names.joinIntoString (", "));
            return false;
        }

        void setModules (const juce::String& key, const juce::String& value, juce::StringArray& field)
        {
            juce::StringArray result;

            for (auto& m : splitList (value, ","))
            {
                const auto name = m.toLowerCase();

                if (knownBarModules().count (name) > 0)
                    result.addIfNotAlreadyThere (name);
                else
                    warning (key + ": unknown bar module '" + m + "' (ignored)");
            }

            field = result;
        }

        //==============================================================================================================
        void handleOption (const juce::String& key, const juce::String& value)
        {
            auto& c = cfg;

            //== general
            if (key == "general:gaps_in")                       { setInt (key, value, c.gapsIn, 0, 500); return; }
            if (key == "general:gaps_out")                      { setInt (key, value, c.gapsOut, 0, 500); return; }
            if (key == "general:border_size")                   { setInt (key, value, c.borderSize, 0, 50); return; }
            if (key == "general:col.active_border")             { setGradient (key, value, c.activeBorder); return; }
            if (key == "general:col.inactive_border")           { setGradient (key, value, c.inactiveBorder); return; }
            if (key == "general:layout")                        { setChoice (key, value, c.layout, { "dwindle", "master" }); return; }
            if (key == "general:resize_on_border")              { setBool (key, value, c.resizeOnBorder); return; }
            if (key == "general:extend_border_grab_area")       { setInt (key, value, c.extendBorderGrabArea, 0, 200); return; }

            if (key == "general:no_gaps_when_only" || key == "dwindle:no_gaps_when_only" || key == "master:no_gaps_when_only")
            {
                if (auto b = parseBool (value))
                    c.noGapsWhenOnly = *b;
                else if (auto i = parseInteger (value); i && *i >= 0 && *i <= 2)
                    c.noGapsWhenOnly = *i != 0;   // Hyprland's 0/1/2
                else
                    error (key + ": expected a boolean, got '" + value + "'");
                return;
            }

            //== decoration
            if (key == "decoration:rounding")                   { setFloat (key, value, c.rounding, 0.0f, 200.0f); return; }
            if (key == "decoration:dim_inactive")               { setBool (key, value, dimInactive); return; }
            if (key == "decoration:dim_strength")               { setFloat (key, value, dimStrength, 0.0f, 1.0f); return; }
            if (key == "decoration:shadow:enabled" || key == "decoration:drop_shadow")
                                                                { setBool (key, value, c.shadowEnabled); return; }
            if (key == "decoration:shadow:range" || key == "decoration:shadow_range")
                                                                { setInt (key, value, c.shadowRange, 0, 500); return; }
            if (key == "decoration:shadow:render_power" || key == "decoration:shadow_render_power")
                                                                { setInt (key, value, c.shadowRenderPower, 1, 4); return; }
            if (key == "decoration:shadow:color" || key == "decoration:col.shadow")
                                                                { setColour (key, value, c.shadowColour); return; }

            //== animations
            if (key == "animations:enabled")                    { setBool (key, value, c.animationsEnabled); return; }

            //== dwindle
            if (key == "dwindle:pseudotile")                    { setBool (key, value, c.pseudotile); return; }
            if (key == "dwindle:preserve_split")                { setBool (key, value, c.preserveSplit); return; }
            if (key == "dwindle:smart_split")                   { setBool (key, value, c.smartSplit); return; }
            if (key == "dwindle:force_split")                   { setInt (key, value, c.forceSplit, 0, 2); return; }
            if (key == "dwindle:default_split_ratio")           { setFloat (key, value, c.defaultSplitRatio, 0.1f, 1.9f); return; }
            if (key == "dwindle:split_width_multiplier")        { setFloat (key, value, c.splitWidthMultiplier, 0.1f, 10.0f); return; }

            //== master
            if (key == "master:mfact")                          { setFloat (key, value, c.mfact, 0.0f, 1.0f); return; }
            if (key == "master:new_status")                     { setChoice (key, value, c.newStatus, { "master", "slave", "inherit" }); return; }
            if (key == "master:new_on_top")                     { setBool (key, value, c.newOnTop); return; }
            if (key == "master:orientation")                    { setChoice (key, value, c.orientation, { "left", "right", "top", "bottom", "center" }); return; }

            if (key == "master:new_is_master")   // legacy Hyprland option
            {
                bool b = false;

                if (setBool (key, value, b))
                    c.newStatus = b ? "master" : "slave";
                return;
            }

            //== input
            if (key == "input:follow_mouse")
            {
                int v = c.followMouse;

                if (setInt (key, value, v, 0, 3))
                    c.followMouse = v == 0 ? 0 : 1;
                return;
            }

            if (key == "input:mouse_binds_over_plugins")        { setBool (key, value, c.mouseBindsOverPlugins); return; }

            //== binds
            if (key == "binds:scroll_event_delay")              { setInt (key, value, c.scrollEventDelayMs, 0, 2000); return; }

            //== misc
            if (key == "misc:background_color")                 { setColour (key, value, c.backgroundColour); return; }
            if (key == "misc:wallpaper")                        { c.wallpaper = expandHome (stripQuotes (value)); return; }
            if (key == "misc:disable_hyprland_logo")            { setBool (key, value, disableLogo); return; }
            if (key == "misc:disable_splash_rendering")         { setBool (key, value, disableSplash); return; }

            //== group
            if (key == "group:auto_group")                      { setBool (key, value, c.autoGroup); return; }
            if (key == "group:groupbar:enabled")               { setBool (key, value, c.groupbarEnabled); return; }
            if (key == "group:groupbar:height")                 { setInt (key, value, c.groupbarHeight, 8, 100); return; }
            if (key == "group:groupbar:col.active")             { setGradient (key, value, c.groupActive); return; }
            if (key == "group:groupbar:col.inactive")           { setGradient (key, value, c.groupInactive); return; }

            //== rack
            if (key == "rack:routing")                          { setChoice (key, value, c.routing, { "serial", "parallel", "workspaces", "wired" }); return; }
            if (key == "rack:titlebars")                        { setBool (key, value, c.titlebars); return; }
            if (key == "rack:titlebar_height")                  { setInt (key, value, c.titlebarHeight, 12, 100); return; }
            if (key == "rack:fit")                              { setChoice (key, value, c.fit, { "auto", "resize", "center", "scale" }); return; }
            if (key == "rack:auto_pseudo")                      { setBool (key, value, c.autoPseudo); return; }
            if (key == "rack:insert_after_focused")             { setBool (key, value, c.insertAfterFocused); return; }
            if (key == "rack:auto_wire")                        { setBool (key, value, c.autoWire); return; }
            if (key == "rack:link")                             { setBool (key, value, c.linkEnabled); return; }
            if (key == "rack:link_latency")                     { setInt (key, value, c.linkLatency, 0, 65536); return; }
            if (key == "rack:scan_timeout")                     { setInt (key, value, c.scanTimeoutSeconds, 1, 3600); return; }
            if (key == "rack:crash_guard")                      { setBool (key, value, c.crashGuard); return; }
            if (key == "rack:workspaces")                       { setInt (key, value, c.workspaces, 1, wm::kMaxWorkspaces); return; }
            if (key == "rack:font")                             { c.uiFont = stripQuotes (value); return; }

            if (key == "rack:scan_paths")
            {
                c.scanPaths.clear();

                for (auto& p : splitList (value, ";,"))
                    c.scanPaths.add (expandHome (p));
                return;
            }

            //== bar
            if (key == "bar:enabled")                           { setBool (key, value, c.barEnabled); return; }
            if (key == "bar:position")                          { setChoice (key, value, c.barPosition, { "top", "bottom" }); return; }
            if (key == "bar:height")                            { setInt (key, value, c.barHeight, 16, 100); return; }
            if (key == "bar:modules_left")                      { setModules (key, value, c.modulesLeft); return; }
            if (key == "bar:modules_center")                    { setModules (key, value, c.modulesCenter); return; }
            if (key == "bar:modules_right")                     { setModules (key, value, c.modulesRight); return; }

            warning ("unknown option '" + key + "' (ignored)");
        }

        //==============================================================================================================
        void handleBind (const juce::String& keyword, const juce::String& value)
        {
            const auto flags = keyword.substring (4);
            const bool hasDescription = flags.containsChar ('d');
            const auto fields = splitFields (value, hasDescription ? 5 : 4);
            const int dispatcherIndex = hasDescription ? 3 : 2;

            if (fields.size() <= dispatcherIndex)
            {
                error (keyword + ": expected 'MODS, KEY, DISPATCHER[, ARGS]', got '" + value + "'");
                return;
            }

            Bind b;
            b.type = flags.containsChar ('m') ? "bindm" : (flags.containsChar ('e') ? "binde" : "bind");
            b.line = ctx.reportLine;

            bool modsOk = true;
            b.mods = parseModifiers (fields[0], modsOk);

            if (! modsOk)
            {
                error (keyword + ": unknown modifier in '" + fields[0] + "' (use SHIFT, CTRL, ALT, SUPER)");
                return;
            }

            b.keyName = fields[1];
            b.keyCode = parseKeyName (b.keyName);

            if (b.keyCode == 0)
            {
                error (keyword + ": unknown key '" + b.keyName + "'");
                return;
            }

            b.dispatcher = fields[dispatcherIndex].toLowerCase();

            if (b.dispatcher.isEmpty())
            {
                error (keyword + ": missing dispatcher");
                return;
            }

            b.args = fields.size() > dispatcherIndex + 1 ? fields[dispatcherIndex + 1] : juce::String();

            if (b.type == "bindm" && ! (b.keyCode == kKeyMouseLeft || b.keyCode == kKeyMouseRight || b.keyCode == kKeyMouseMiddle))
            {
                error (keyword + ": needs a mouse button (mouse:272, mouse:273 or mouse:274), got '" + b.keyName + "'");
                return;
            }

            cfg.binds.push_back (b);
        }

        void handleUnbind (const juce::String& value)
        {
            const auto fields = splitFields (value, 2);

            if (fields.size() < 2)
            {
                error ("unbind: expected 'MODS, KEY', got '" + value + "'");
                return;
            }

            bool modsOk = true;
            const auto mods = parseModifiers (fields[0], modsOk);
            const auto keyCode = parseKeyName (fields[1]);

            if (! modsOk)
            {
                error ("unbind: unknown modifier in '" + fields[0] + "'");
                return;
            }

            if (keyCode == 0)
            {
                error ("unbind: unknown key '" + fields[1] + "'");
                return;
            }

            auto& binds = cfg.binds;
            binds.erase (std::remove_if (binds.begin(), binds.end(), [&] (const Bind& b)
                                         {
                                             return b.mods == mods && b.keyCode == keyCode;
                                         }),
                         binds.end());
        }

        //==============================================================================================================
        static juce::String matcherPrefix (const juce::String& param)
        {
            const auto t = param.trimStart();
            const auto colon = t.indexOfChar (':');

            if (colon <= 0)
                return {};

            const auto name = t.substring (0, colon).toLowerCase();

            if (! name.containsOnly ("abcdefghijklmnopqrstuvwxyz"))
                return {};

            if (name == "class" || name == "title" || name == "initialclass" || name == "initialtitle"
                 || unsupportedRuleMatchers().count (name) > 0)
                return name;

            return {};
        }

        void handleWindowRule (const juce::String& value)
        {
            const auto comma = value.indexOfChar (',');
            const auto ruleText = (comma < 0 ? value : value.substring (0, comma)).trim();
            const auto paramsText = comma < 0 ? juce::String() : value.substring (comma + 1);

            if (ruleText.isEmpty())
            {
                error ("windowrule: missing rule");
                return;
            }

            wm::WindowRule rule;
            rule.effect = ruleText.upToFirstOccurrenceOf (" ", false, false).trim().toLowerCase();
            rule.args = ruleText.fromFirstOccurrenceOf (" ", false, false).trim();

            if (rule.effect.contains ("opacity"))
                return;

            if (supportedRuleEffects().count (rule.effect) == 0)
            {
                warning ("windowrule: '" + rule.effect + "' is not supported by TileRack (ignored)");
                return;
            }

            // Split matchers on commas, but keep commas that belong to a regex (the next piece has no "prop:" prefix).
            juce::StringArray params;

            if (paramsText.trim().isNotEmpty())
            {
                for (auto& piece : juce::StringArray::fromTokens (paramsText, ",", {}))
                {
                    if (! params.isEmpty() && matcherPrefix (piece).isEmpty())
                        params.getReference (params.size() - 1) << "," << piece;
                    else
                        params.add (piece);
                }
            }

            params.trim();
            params.removeEmptyStrings();

            if (params.isEmpty())
            {
                error ("windowrule: '" + rule.effect + "' needs a matcher (class:REGEX or title:REGEX)");
                return;
            }

            for (auto& p : params)
            {
                const auto prefix = matcherPrefix (p);
                const auto regex = prefix.isEmpty() ? p : p.fromFirstOccurrenceOf (":", false, false).trim();

                if (prefix == "title" || prefix == "initialtitle")
                    rule.titleRegex = regex;
                else if (prefix.isEmpty() || prefix == "class" || prefix == "initialclass")
                    rule.classRegex = regex;
                else
                {
                    warning ("windowrule: matcher '" + prefix + ":' is not supported by TileRack (rule ignored)");
                    return;
                }

                try
                {
                    std::regex compiled (regex.toStdString(), std::regex::ECMAScript);
                    juce::ignoreUnused (compiled);
                }
                catch (const std::regex_error& e)
                {
                    error ("windowrule: invalid regex '" + regex + "' (" + juce::String (e.what()) + ")");
                    return;
                }
            }

            if (rule.effect == "workspace")
            {
                juce::StringArray tokens;
                tokens.addTokens (rule.args, " \t", {});
                tokens.removeEmptyStrings();

                bool ok = tokens.size() == 1 || (tokens.size() == 2 && tokens[1].equalsIgnoreCase ("silent"));
                juce::String target;

                if (ok)
                {
                    if (tokens[0].equalsIgnoreCase ("special") || tokens[0].startsWithIgnoreCase ("special:"))
                        target = "special";
                    else if (auto n = parseInteger (tokens[0]); n && *n >= 1 && *n <= wm::kMaxWorkspaces)
                        target = juce::String (*n);
                    else
                        ok = false;
                }

                if (! ok)
                {
                    error ("windowrule: expected 'workspace N [silent]' (N = 1.." + juce::String (wm::kMaxWorkspaces)
                           + " or special), got '" + ruleText + "'");
                    return;
                }

                rule.args = target + (tokens.size() == 2 ? " silent" : "");
            }
            else if (rule.effect == "size")
            {
                juce::StringArray tokens;
                tokens.addTokens (rule.args, " \t", {});
                tokens.removeEmptyStrings();

                const auto w = tokens.size() == 2 ? parseInteger (tokens[0]) : std::nullopt;
                const auto h = tokens.size() == 2 ? parseInteger (tokens[1]) : std::nullopt;

                if (! w || ! h || *w <= 0 || *h <= 0)
                {
                    error ("windowrule: expected 'size W H' in pixels, got '" + ruleText + "'");
                    return;
                }

                rule.args = juce::String (*w) + " " + juce::String (*h);
            }

            cfg.windowRules.push_back (rule);
        }

        //==============================================================================================================
        void handleExec (const juce::String& value)
        {
            const auto line = value.trim();

            if (line.isEmpty())
            {
                error ("exec-once: missing command (e.g. 'exec-once = load FabFilter Pro-Q 4')");
                return;
            }

            cfg.execOnce.add (line);
        }

        void handleBezier (const juce::String& value)
        {
            const auto fields = splitFields (value, 6);

            if (fields.size() != 5 || fields[0].isEmpty())
            {
                error ("bezier: expected 'NAME, X0, Y0, X1, Y1', got '" + value + "'");
                return;
            }

            float v[4] {};

            for (int i = 0; i < 4; ++i)
            {
                const auto n = parseNumber (fields[i + 1]);

                if (! n)
                {
                    error ("bezier '" + fields[0] + "': '" + fields[i + 1] + "' is not a number");
                    return;
                }

                v[i] = (float) *n;
            }

            cfg.beziers[fields[0]] = { v[0], v[1], v[2], v[3] };
        }

        void handleAnimation (const juce::String& value)
        {
            const auto fields = splitFields (value, 5);
            const auto name = fields[0];

            if (name.isEmpty() || fields.size() < 2)
            {
                error ("animation: expected 'NAME, ONOFF, SPEED, CURVE[, STYLE]', got '" + value + "'");
                return;
            }

            if (knownAnimationNames().count (name) == 0)
            {
                warning ("animation: unknown animation '" + name + "' (ignored)");
                return;
            }

            const auto onOff = parseBool (fields[1]);

            if (! onOff)
            {
                error ("animation '" + name + "': expected 0 or 1, got '" + fields[1] + "'");
                return;
            }

            AnimationDef def;
            def.enabled = *onOff;

            if (! def.enabled)
            {
                if (fields.size() >= 3)
                    if (auto s = parseNumber (fields[2]); s && *s > 0.0)
                        def.speed = (float) *s;

                if (fields.size() >= 4 && fields[3].isNotEmpty())
                    def.bezier = fields[3];

                if (fields.size() >= 5)
                    def.style = fields[4];

                cfg.animations[name] = def;
                return;
            }

            if (fields.size() < 4)
            {
                error ("animation '" + name + "': expected 'NAME, 1, SPEED, CURVE[, STYLE]', got '" + value + "'");
                return;
            }

            const auto speed = parseNumber (fields[2]);

            if (! speed || *speed <= 0.0)
            {
                error ("animation '" + name + "': speed must be a positive number (deciseconds), got '" + fields[2] + "'");
                return;
            }

            if (fields[3].isEmpty())
            {
                error ("animation '" + name + "': missing curve");
                return;
            }

            def.speed = (float) *speed;
            def.bezier = fields[3];
            def.style = fields.size() >= 5 ? fields[4] : juce::String();

            cfg.animations[name] = def;

            // Curves may be defined after the animation line; verify once everything is parsed.
            pendingCurves[name] = { ctx.reportLine, prefix() };
        }

        //==============================================================================================================
        void handleSource (const juce::String& value)
        {
            const auto pathText = stripQuotes (value);

            if (pathText.isEmpty())
            {
                error ("source: missing file path");
                return;
            }

            if (ctx.depth + 1 > 4)
            {
                error ("source: nesting is too deep (max 4 levels) at '" + pathText + "'");
                return;
            }

            juce::Array<juce::File> files;
            const auto resolved = resolvePath (pathText, baseDir);

            if (resolved.getFileName().containsAnyOf ("*?"))
            {
                cfg.watchedSources.addIfNotAlreadyThere (resolved.getFullPathName());   // new matches reload too
                resolved.getParentDirectory().findChildFiles (files, juce::File::findFiles, false, resolved.getFileName());
                std::sort (files.begin(), files.end());

                if (files.isEmpty())
                {
                    warning ("source: no files match '" + pathText + "'");
                    return;
                }
            }
            else
            {
                if (includeStack.contains (resolved.getFullPathName(), true))
                {
                    error ("source: include cycle: '" + resolved.getFileName() + "' is already being read");
                    return;
                }

                if (! resolved.existsAsFile())
                {
                    cfg.watchedSources.addIfNotAlreadyThere (resolved.getFullPathName());   // creating it reloads
                    error ("source: file not found: " + resolved.getFullPathName());
                    return;
                }

                files.add (resolved);
            }

            const auto saved = ctx;

            for (auto& f : files)
            {
                const auto fullPath = f.getFullPathName();

                if (includeStack.contains (fullPath, true))
                {
                    error ("source: include cycle: '" + f.getFileName() + "' is already being read");
                    continue;
                }

                juce::String text;

                {
                    juce::FileInputStream in (f);

                    if (! in.openedOk())
                    {
                        cfg.watchedSources.addIfNotAlreadyThere (fullPath);
                        error ("source: can't read " + fullPath);
                        continue;
                    }

                    text = in.readEntireStreamAsString();
                }

                cfg.sourcedFiles.addIfNotAlreadyThere (fullPath);
                includeStack.add (fullPath);
                parseText (text, f.getFileName(), saved.reportLine, saved.depth + 1);
                includeStack.removeString (fullPath, true);
                ctx = saved;
            }
        }
    };
}

//======================================================================================================================
std::optional<bool> parseBool (const juce::String& text)
{
    const auto t = text.trim().toLowerCase();

    if (t == "true" || t == "yes" || t == "on" || t == "1")
        return true;

    if (t == "false" || t == "no" || t == "off" || t == "0")
        return false;

    return std::nullopt;
}

std::optional<juce::Colour> parseColour (const juce::String& text)
{
    const auto t = text.trim();
    const auto lower = t.toLowerCase();

    if (lower.startsWith ("0x"))
    {
        const auto hex = t.substring (2);

        if (isHexText (hex, 8))
            return juce::Colour ((juce::uint32) hex.getHexValue64());

        if (isHexText (hex, 6))
            return juce::Colour ((juce::uint32) (0xff000000u | (juce::uint32) hex.getHexValue64()));

        return std::nullopt;
    }

    const bool isRgba = lower.startsWith ("rgba(");
    const bool isRgb = ! isRgba && lower.startsWith ("rgb(");

    if (! (isRgba || isRgb) || ! t.endsWithChar (')'))
        return std::nullopt;

    const auto inner = t.substring (isRgba ? 5 : 4, t.length() - 1).trim();

    if (! inner.containsChar (','))
    {
        if (isHexText (inner, 8) && isRgba)
        {
            const auto v = (juce::uint32) inner.getHexValue64();   // RRGGBBAA
            return juce::Colour ((juce::uint8) (v >> 24), (juce::uint8) (v >> 16), (juce::uint8) (v >> 8), (juce::uint8) v);
        }

        if (isHexText (inner, 6))
            return juce::Colour ((juce::uint32) (0xff000000u | (juce::uint32) inner.getHexValue64()));

        return std::nullopt;
    }

    juce::StringArray parts;
    parts.addTokens (inner, ",", {});
    parts.trim();

    if (parts.size() != (isRgba ? 4 : 3))
        return std::nullopt;

    juce::uint8 rgb[3] {};

    for (int i = 0; i < 3; ++i)
    {
        const auto v = parseInteger (parts[i]);

        if (! v || *v < 0 || *v > 255)
            return std::nullopt;

        rgb[i] = (juce::uint8) *v;
    }

    float alpha = 1.0f;

    if (isRgba)
    {
        const auto a = parseNumber (parts[3]);

        if (! a || *a < 0.0 || *a > 1.0)
            return std::nullopt;

        alpha = (float) *a;
    }

    return juce::Colour (rgb[0], rgb[1], rgb[2], alpha);
}

std::optional<Gradient> parseGradient (const juce::String& text)
{
    // Tokens are separated by whitespace, except inside "rgb(...)"/"rgba(...)" (which may contain ", ").
    juce::StringArray tokens;
    juce::String current;
    int depth = 0;

    for (auto p = text.getCharPointer(); ! p.isEmpty(); ++p)
    {
        const auto c = *p;

        if (c == '(')
            ++depth;
        else if (c == ')')
            depth = juce::jmax (0, depth - 1);

        if (depth == 0 && juce::CharacterFunctions::isWhitespace (c))
        {
            if (current.isNotEmpty())
                tokens.add (current);

            current.clear();
            continue;
        }

        current << juce::String::charToString (c);
    }

    if (current.isNotEmpty())
        tokens.add (current);

    if (depth != 0 || tokens.isEmpty())
        return std::nullopt;

    Gradient g;
    g.colours.clear();
    g.angleDegrees = 0.0f;

    for (int i = 0; i < tokens.size(); ++i)
    {
        const auto& token = tokens[i];

        if (i == tokens.size() - 1 && i > 0 && token.endsWithIgnoreCase ("deg"))
        {
            const auto angle = parseNumber (token.dropLastCharacters (3));

            if (! angle)
                return std::nullopt;

            g.angleDegrees = (float) *angle;
            continue;
        }

        const auto c = parseColour (token);

        if (! c)
            return std::nullopt;

        g.colours.push_back (*c);
    }

    if (g.colours.empty() || g.colours.size() > 10)
        return std::nullopt;

    return g;
}

//======================================================================================================================
juce::ColourGradient Gradient::toColourGradient (juce::Rectangle<float> area, float extraRotationDegrees) const
{
    const auto radians = juce::degreesToRadians (angleDegrees + extraRotationDegrees);
    const auto dx = std::cos (radians);
    const auto dy = std::sin (radians);

    // Project the rectangle onto the direction so the first/last colours sit exactly on opposite corners/edges.
    auto halfLength = 0.5f * (std::abs (area.getWidth() * dx) + std::abs (area.getHeight() * dy));
    halfLength = juce::jmax (halfLength, 0.5f);

    const auto centre = area.getCentre();
    const juce::Point<float> start (centre.x - dx * halfLength, centre.y - dy * halfLength);
    const juce::Point<float> end (centre.x + dx * halfLength, centre.y + dy * halfLength);

    const auto c0 = colours.empty() ? juce::Colours::grey : colours.front();
    const auto c1 = colours.empty() ? juce::Colours::grey : colours.back();

    juce::ColourGradient gradient (c0, start, c1, end, false);

    for (size_t i = 1; i + 1 < colours.size(); ++i)
        gradient.addColour ((double) i / (double) (colours.size() - 1), colours[i]);

    return gradient;
}

//======================================================================================================================
AnimationDef Config::getAnimation (const juce::String& name) const
{
    AnimationDef result;

    if (auto it = animations.find (name); it != animations.end())
    {
        if (it->second.enabled)
        {
            result = it->second;
        }
        else
        {
            result = name == "global" ? globalDefaultAnimation() : getAnimation (animationParent (name));
            result.enabled = false;
        }
    }
    else
    {
        result = name == "global" ? globalDefaultAnimation() : getAnimation (animationParent (name));
    }

    if (! animationsEnabled)
        result.enabled = false;

    return result;
}

BezierDef Config::getBezier (const juce::String& name) const
{
    if (auto it = beziers.find (name); it != beziers.end())
        return it->second;

    if (auto it = beziers.find ("default"); it != beziers.end())
        return it->second;

    return { 0.0f, 0.75f, 0.15f, 1.0f };
}

bool Config::hasErrors() const
{
    return std::any_of (messages.begin(), messages.end(), [] (const ConfigMessage& m) { return m.isError; });
}

Config Config::parse (const juce::String& text)
{
    Config c;
    Parser parser (c);
    parser.parseText (text, {}, 0, 0);
    parser.finish();
    return c;
}

Config Config::defaults()
{
    return parse (defaultConfigText());
}

wm::WmSettings Config::toWmSettings() const
{
    wm::WmSettings s;

    s.gapsIn = gapsIn;
    s.gapsOut = gapsOut;
    s.borderSize = borderSize;
    s.layout = wm::parseLayoutKind (layout).value_or (wm::LayoutKind::dwindle);
    s.workspaceCount = juce::jlimit (1, wm::kMaxWorkspaces, workspaces);
    s.noGapsWhenOnly = noGapsWhenOnly;

    s.pseudotile = pseudotile;
    s.preserveSplit = preserveSplit;
    s.forceSplit = forceSplit;
    s.defaultSplitRatio = defaultSplitRatio;
    s.splitWidthMultiplier = splitWidthMultiplier;
    s.smartSplit = smartSplit;
    s.autoGroup = autoGroup;

    s.mfact = juce::jlimit (0.05f, 0.95f, mfact);
    s.newStatus = newStatus;
    s.newOnTop = newOnTop;
    s.orientation = orientation;

    s.rules = windowRules;
    return s;
}

} // namespace tr::cfg
