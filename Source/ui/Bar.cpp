// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Bar.h"
#include "../cfg/KeyNames.h"

#include <cmath>
#include <limits>
#include <utility>

namespace tr::ui
{

namespace
{

enum class ModuleKind { workspaces, window, chain, routing, layout, latency, cpu, tempo, scan, buttons };

std::optional<ModuleKind> parseModuleKind (const juce::String& name)
{
    auto t = name.trim().toLowerCase();

    // waybar users write "hyprland/workspaces" / "hyprland/window"
    if (t.startsWith ("hyprland/"))
        t = t.fromFirstOccurrenceOf ("/", false, false);

    if (t == "workspaces")                  return ModuleKind::workspaces;
    if (t == "window")                      return ModuleKind::window;
    if (t == "chain")                       return ModuleKind::chain;
    if (t == "routing")                     return ModuleKind::routing;
    if (t == "layout")                      return ModuleKind::layout;
    if (t == "latency")                     return ModuleKind::latency;
    if (t == "cpu")                         return ModuleKind::cpu;
    if (t == "tempo")                       return ModuleKind::tempo;
    if (t == "scan")                        return ModuleKind::scan;
    if (t == "buttons")                     return ModuleKind::buttons;
    return std::nullopt;
}

//==============================================================================
// Pure layout math: metrics derived from the bar height, fitting module variants into the available width and
// placing the three groups (left / centre / right) like waybar.
namespace barlayout
{

struct Metrics
{
    float barH = 32.0f;
    float islandH = 24.0f;      // pill height
    float islandY = 4.0f;       // pill top inside the bar
    float margin = 8.0f;        // bar edge -> first/last island
    float spacing = 6.0f;       // between islands of one group
    float groupGap = 12.0f;     // minimum between groups
    float padX = 10.0f;         // island inner horizontal padding
    float gap = 6.0f;           // between items inside an island
    float fontH = 13.0f;
    float iconSize = 14.0f;
};

Metrics metricsForHeight (int barHeight)
{
    Metrics m;
    m.barH = (float) juce::jmax (16, barHeight);
    const auto inset = juce::jlimit (2.0f, 8.0f, std::round (m.barH * 0.125f));
    m.islandH = m.barH - 2.0f * inset;
    m.islandY = inset;
    m.fontH = juce::jlimit (9.0f, 13.0f, std::round (m.islandH * 0.6f));
    m.padX = juce::jmax (6.0f, std::round (m.islandH * 0.42f));
    m.iconSize = juce::jlimit (10.0f, 14.0f, std::round (m.islandH * 0.58f));
    return m;
}

struct ModuleOptions
{
    int group = 0;                      // 0 left, 1 centre, 2 right
    std::vector<float> widths;          // per variant, widest first; 0 = hidden
    std::vector<float> minWidths;       // per variant; < width when that variant can shrink continuously
};

struct Fit
{
    int variant = 0;
    float width = 0.0f;
};

/** One degradation step: switch module to 'variant' (if it is still on an earlier one), or - when shrink is set -
    shrink it continuously within 'variant' (if it is on exactly that one). */
struct Step
{
    size_t module = 0;
    bool shrink = false;
    int variant = 0;
};

float rowWidth (const std::vector<ModuleOptions>& opts, const std::vector<Fit>& fits, float spacing, float groupGap)
{
    float total = 0.0f;
    int nonEmptyGroups = 0;

    for (int group = 0; group < 3; ++group)
    {
        float w = 0.0f;
        int visible = 0;

        for (size_t i = 0; i < opts.size(); ++i)
        {
            if (opts[i].group != group || fits[i].width <= 0.0f)
                continue;

            w += fits[i].width + (visible > 0 ? spacing : 0.0f);
            ++visible;
        }

        if (visible > 0)
        {
            total += w + (nonEmptyGroups > 0 ? groupGap : 0.0f);
            ++nonEmptyGroups;
        }
    }

    return total;
}

/** Starts with every module at its widest variant and applies the steps in order until the row fits. */
std::vector<Fit> fitRow (const std::vector<ModuleOptions>& opts, const std::vector<Step>& steps, float available,
                         float spacing, float groupGap)
{
    std::vector<Fit> fits (opts.size());

    for (size_t i = 0; i < opts.size(); ++i)
        fits[i].width = opts[i].widths.empty() ? 0.0f : opts[i].widths.front();

    for (const auto& step : steps)
    {
        const auto deficit = rowWidth (opts, fits, spacing, groupGap) - available;

        if (deficit <= 0.0f)
            break;

        if (step.module >= opts.size())
            continue;

        auto& fit = fits[step.module];
        const auto& o = opts[step.module];

        if (step.variant < 0 || (size_t) step.variant >= o.widths.size())
            continue;

        const auto v = (size_t) step.variant;

        if (step.shrink)
        {
            if (fit.variant == step.variant)
                fit.width = juce::jmax (o.minWidths[v], fit.width - deficit);
        }
        else if (fit.variant < step.variant)
        {
            fit.variant = step.variant;
            fit.width = juce::jmin (o.widths[v], juce::jmax (o.minWidths[v], fit.width));
        }
    }

    return fits;
}

/** x position of every module (hidden ones get their group's current x). Left group from the left margin, right
    group flush right, centre group centred on the bar but pushed aside by the other groups. */
std::vector<float> placeRow (const std::vector<ModuleOptions>& opts, const std::vector<float>& widths, float barWidth,
                             float margin, float spacing, float groupGap)
{
    std::vector<float> xs (opts.size(), 0.0f);

    auto groupWidth = [&] (int group)
    {
        float w = 0.0f;
        int visible = 0;

        for (size_t i = 0; i < opts.size(); ++i)
            if (opts[i].group == group && widths[i] > 0.0f)
                w += widths[i] + (visible++ > 0 ? spacing : 0.0f);

        return w;
    };

    auto layGroup = [&] (int group, float x)
    {
        for (size_t i = 0; i < opts.size(); ++i)
        {
            if (opts[i].group != group)
                continue;

            xs[i] = x;

            if (widths[i] > 0.0f)
                x += widths[i] + spacing;
        }
    };

    const auto leftW = groupWidth (0), centreW = groupWidth (1), rightW = groupWidth (2);
    const auto leftEnd = margin + leftW;
    const auto rightStart = barWidth - margin - rightW;

    const auto lo = leftW > 0.0f ? leftEnd + groupGap : margin;
    const auto hi = (rightW > 0.0f ? rightStart - groupGap : barWidth - margin) - centreW;
    const auto ideal = (barWidth - centreW) * 0.5f;

    layGroup (0, margin);
    layGroup (1, std::round (lo > hi ? lo : juce::jlimit (lo, hi, ideal)));
    layGroup (2, rightStart);
    return xs;
}

} // namespace barlayout

//==============================================================================
/** Order in which modules give up detail when the bar gets narrow (most expendable detail first). */
struct DegradeRule
{
    ModuleKind kind;
    bool shrink;
    int variant;
};

constexpr DegradeRule kDegradeOrder[] =
{
    { ModuleKind::window,     false, 1 },   // drop the manufacturer
    { ModuleKind::layout,     false, 1 },   // icon only
    { ModuleKind::routing,    false, 1 },   // icon only
    { ModuleKind::chain,      true,  0 },   // fewer names, "+N"
    { ModuleKind::window,     true,  1 },   // truncate the title
    { ModuleKind::routing,    false, 2 },   // the number of racks without the word
    { ModuleKind::latency,    false, 1 },   // no icon
    { ModuleKind::cpu,        false, 1 },   // "3%"
    { ModuleKind::tempo,      false, 1 },   // "128" + play state
    { ModuleKind::scan,       false, 1 },   // "37/180"
    { ModuleKind::tempo,      false, 2 },   // hidden ...
    { ModuleKind::cpu,        false, 2 },
    { ModuleKind::layout,     false, 2 },
    { ModuleKind::chain,      false, 1 },
    { ModuleKind::window,     false, 2 },
    { ModuleKind::scan,       false, 2 },
    { ModuleKind::routing,    false, 3 },
    { ModuleKind::latency,    false, 2 },
    { ModuleKind::workspaces, false, 1 },   // compact pills (never hidden)
};

constexpr int kNumVariants = 4;
constexpr float kInfinite = 1.0e6f;

//==============================================================================
enum class ItemKind { text, icon, chevron, merge, wire, separator, transport, wsPill, button };

enum WsState { wsEmpty = 0, wsOccupied, wsActive, wsSpecial, wsSpecialVisible };

struct Item
{
    ItemKind kind = ItemKind::text;
    juce::String text;
    Icon icon = Icon::plugin;
    juce::Colour colour;
    bool bold = false, strike = false, alignRight = false;
    int state = 0;                      // wsPill: WsState; transport: 1 = playing
    float width = 0.0f;
    float gapAfter = 0.0f;
    juce::String dispatcher, args, tooltip;
    juce::Rectangle<float> bounds;      // bar coordinates, set by placement

    bool isClickable() const noexcept   { return dispatcher.isNotEmpty(); }
    bool isInteractive() const noexcept { return isClickable() || tooltip.isNotEmpty(); }
};

struct Island
{
    ModuleKind kind = ModuleKind::window;
    std::vector<Item> items;
    float padX = 10.0f;
    juce::String dispatcher, args, tooltip;     // whole-island action
    float progress = -1.0f;                     // scan progress line (0..1), < 0 = none
    juce::Rectangle<float> bounds;

    float width() const
    {
        if (items.empty())
            return 0.0f;

        auto w = padX * 2.0f;

        for (size_t i = 0; i < items.size(); ++i)
            w += items[i].width + (i + 1 < items.size() ? items[i].gapAfter : 0.0f);

        return std::ceil (w);
    }

    bool isClickable() const noexcept   { return dispatcher.isNotEmpty(); }
    bool isInteractive() const noexcept { return isClickable() || tooltip.isNotEmpty(); }
};

struct Target
{
    int island = -1;
    int item = -1;                      // -1 = the whole island

    bool isValid() const noexcept                  { return island >= 0; }
    bool operator== (const Target&) const = default;
};

/** Values polled by the timer (cheap to compare). */
struct LiveValues
{
    int cpuPercent = 0;
    int latencySamples = 0;
    double sampleRate = 0.0;
    bool transportValid = false, playing = false;
    int bpmTenths = 0;
    int timeSigNum = 4, timeSigDen = 4;
    bool scanning = false;
    int scanDone = 0, scanTotal = 0, scanFailed = 0;
    juce::String scanCurrent;

    bool operator== (const LiveValues&) const = default;
};

float textWidth (const juce::Font& font, const juce::String& text)
{
    return std::ceil (juce::GlyphArrangement::getStringWidth (font, text));
}

/** text if it fits in maxWidth, else the longest prefix (>= minChars) + an ellipsis that fits. */
juce::String fitText (const juce::Font& font, const juce::String& text, float maxWidth, int minChars)
{
    if (textWidth (font, text) <= maxWidth || text.length() <= minChars)
        return text;

    const juce::String ellipsis = juce::String::charToString ((juce::juce_wchar) 0x2026);
    int lo = juce::jmax (1, minChars), hi = text.length() - 1, best = lo;

    while (lo <= hi)
    {
        const auto mid = (lo + hi) / 2;

        if (textWidth (font, text.substring (0, mid).trimEnd() + ellipsis) <= maxWidth)
        {
            best = mid;
            lo = mid + 1;
        }
        else
        {
            hi = mid - 1;
        }
    }

    return text.substring (0, best).trimEnd() + ellipsis;
}

juce::String limitChars (const juce::String& text, int maxChars)
{
    if (text.length() <= maxChars)
        return text;

    return text.substring (0, maxChars - 1).trimEnd() + juce::String::charToString ((juce::juce_wchar) 0x2026);
}

juce::String formatLatencyMs (double ms)
{
    if (ms <= 0.0)
        return "0.0 ms";   // same shape as the other values, so the right-aligned slot doesn't look half empty

    if (ms < 100.0)
        return juce::String (ms, 1) + " ms";

    return juce::String (juce::roundToInt (ms)) + " ms";
}

juce::String workspaceName (wm::WorkspaceId ws)
{
    return ws == wm::kSpecialWorkspace ? juce::String ("special") : juce::String (ws);
}

//==============================================================================
/** Manually driven tooltip (the bar is one component with many hot spots, so the normal TooltipClient lookup does
    not work). Desktop window, so it shows above the hosted plugin windows. */
class BarTooltip : public juce::TooltipWindow
{
public:
    BarTooltip() : juce::TooltipWindow (nullptr, 600)
    {
        setOpaque (false);
        setLookAndFeel (&lnf);
    }

    ~BarTooltip() override
    {
        hideTip();
        setLookAndFeel (nullptr);
    }

    juce::String getTipFor (juce::Component&) override   { return {}; }   // never automatic

    void setTheme (const Theme& t)                      { lnf.theme = t; }

    /** keepWithin: screen rect whose horizontal extent the tip stays inside (the bar), so tips of the outermost
        modules don't hang off the plugin window. */
    void show (juce::Point<int> anchorScreenPos, bool above, const juce::String& text, juce::Rectangle<int> keepWithin)
    {
        lnf.above = above;
        lnf.keepWithin = keepWithin;
        displayTip (anchorScreenPos, text);
    }

private:
    struct LookAndFeel : public juce::LookAndFeel_V4
    {
        Theme theme;
        bool above = false;
        juce::Rectangle<int> keepWithin;

        juce::Font tipFont() const   { return theme.font (12.0f); }

        juce::Rectangle<int> getTooltipBounds (const juce::String& tipText, juce::Point<int> pos,
                                               juce::Rectangle<int> parentArea) override
        {
            const auto lines = juce::StringArray::fromLines (tipText);
            const auto font = tipFont();
            float w = 0.0f;

            for (auto& line : lines)
                w = juce::jmax (w, textWidth (font, line));

            const auto width = juce::jmin (juce::roundToInt (w) + 20, juce::jmax (40, parentArea.getWidth() - 8));
            const auto height = lines.size() * 16 + 10;
            juce::Rectangle<int> r (pos.x - width / 2, above ? pos.y - height : pos.y, width, height);

            if (keepWithin.getWidth() > width + 8)
            {
                const auto lane = keepWithin.reduced (4, 0);
                r.setX (juce::jlimit (lane.getX(), lane.getRight() - width, r.getX()));
            }

            return r.constrainedWithin (parentArea.reduced (4));
        }

        void drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height) override
        {
            const auto r = juce::Rectangle<float> ((float) width, (float) height);
            g.setColour (theme.surface);
            g.fillRoundedRectangle (r.reduced (0.5f), 6.0f);
            g.setColour (theme.surfaceHover);
            g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);

            const auto lines = juce::StringArray::fromLines (text);
            g.setFont (tipFont());

            for (int i = 0; i < lines.size(); ++i)
            {
                g.setColour (i == 0 ? theme.text : theme.textDim);
                g.drawText (lines[i], juce::Rectangle<float> (10.0f, 5.0f + (float) i * 16.0f, r.getWidth() - 20.0f, 16.0f),
                            juce::Justification::centredLeft, true);
            }
        }
    };

    LookAndFeel lnf;
};

} // namespace

//==============================================================================
struct Bar::Impl
{
    Impl (Bar& b, RackSession& s) : owner (b), session (s) {}

    Bar& owner;
    RackSession& session;

    Theme theme;
    barlayout::Metrics m;
    juce::Font font { juce::FontOptions (13.0f) }, boldFont { juce::FontOptions (13.0f, juce::Font::bold) };

    juce::StringArray modules[3];
    std::vector<cfg::Bind> binds;

    std::vector<Island> islands;
    LiveValues live;
    std::vector<juce::int64> structure;

    /** The racks of the project in the wiring editor's order; empty while this one is alone. */
    struct RackLine
    {
        juce::String name;
        int numPlugins = 0;
        bool isSelf = false;

        bool operator== (const RackLine&) const = default;
    };

    std::vector<RackLine> racks;
    bool racksStale = true;

    Target hover, pressed;
    double hoverStartMs = 0.0;
    bool tipShown = false;
    float wheelAccum = 0.0f;
    double lastWheelStepMs = 0.0;
    int tick = 0;

    std::unique_ptr<BarTooltip> tooltip;

    //==========================================================================
    wm::WindowManager& wmgr()           { return session.getWindowManager(); }
    engine::RackEngine& engine()        { return session.getEngine(); }

    Item makeText (const juce::String& s, juce::Colour c, bool bold = false, float gapAfter = 0.0f)
    {
        Item it;
        it.kind = ItemKind::text;
        it.text = s;
        it.colour = c;
        it.bold = bold;
        it.width = textWidth (bold ? boldFont : font, s);
        it.gapAfter = gapAfter;
        return it;
    }

    /** Numeric text right-aligned in a fixed slot (so live values don't make the whole group jitter). */
    Item makeValue (const juce::String& s, const juce::String& widest, juce::Colour c, float gapAfter = 0.0f)
    {
        auto it = makeText (s, c, false, gapAfter);
        it.width = juce::jmax (it.width, textWidth (font, widest));
        it.alignRight = true;
        return it;
    }

    Item makeIcon (Icon icon, juce::Colour c, float gapAfter)
    {
        Item it;
        it.kind = ItemKind::icon;
        it.icon = icon;
        it.colour = c;
        it.width = m.iconSize;
        it.gapAfter = gapAfter;
        return it;
    }

    Item makeGlyph (ItemKind kind, float width)
    {
        Item it;
        it.kind = kind;
        it.width = width;
        it.colour = theme.textFaint;
        return it;
    }

    juce::String bindHint (const juce::String& dispatcher, const juce::String& args) const
    {
        for (auto& b : binds)
        {
            if (b.dispatcher == dispatcher && b.args.trim().equalsIgnoreCase (args) && b.type != "bindm")
            {
                const auto mods = cfg::modifiersToDisplayString (b.mods);
                const auto key = cfg::keyCodeToDisplayName (b.keyCode);
                return mods.isEmpty() ? key : mods + " + " + key;
            }
        }

        return {};
    }

    juce::String withHint (const juce::String& text, const juce::String& dispatcher, const juce::String& args) const
    {
        const auto hint = bindHint (dispatcher, args);
        return hint.isEmpty() ? text : text + "  (" + hint + ")";
    }

    juce::String titleOf (wm::WindowId id)
    {
        auto t = session.getWindowTitle (id);

        if (t.isEmpty())
            if (auto* w = wmgr().getWindow (id))
                t = w->title;

        return t.isEmpty() ? juce::String ("window " + juce::String (id)) : t;
    }

    //==========================================================================
    Island buildWorkspaces (int variant)
    {
        Island is;
        auto& wmRef = wmgr();
        const auto occupied = wmRef.getOccupiedWorkspaces();
        const auto active = wmRef.getActiveWorkspace();
        const auto specialVisible = wmRef.isSpecialVisible();
        const auto count = juce::jlimit (1, wm::kMaxWorkspaces, wmRef.getSettings().workspaceCount);

        auto isOccupied = [&] (wm::WorkspaceId ws) { return std::find (occupied.begin(), occupied.end(), ws) != occupied.end(); };

        int highest = 0;

        for (auto ws : occupied)
            highest = juce::jmax (highest, ws);

        const auto shown = juce::jmin (count, juce::jmax (5, highest, active));
        const auto pillH = m.islandH - 6.0f;
        const auto compact = variant >= 1;
        is.padX = 3.0f;

        auto tooltipFor = [&] (wm::WorkspaceId ws)
        {
            const auto ids = wmRef.getWindowsOnWorkspace (ws);
            auto name = ws == wm::kSpecialWorkspace ? juce::String ("Special workspace") : "Workspace " + juce::String (ws);

            if (ids.empty())
                return name + " - empty";

            juce::StringArray titles;

            for (auto id : ids)
                titles.add (titleOf (id));

            return name + "\n" + titles.joinIntoString (", ");
        };

        auto addPill = [&] (const juce::String& label, int state, const juce::String& dispatcher,
                            const juce::String& args, const juce::String& tip, float gapAfter)
        {
            Item it;
            it.kind = ItemKind::wsPill;
            it.text = label;
            it.state = state;
            it.width = juce::jmax (compact ? pillH : pillH + 4.0f, textWidth (boldFont, label) + (compact ? 8.0f : 10.0f));
            it.gapAfter = gapAfter;
            it.dispatcher = dispatcher;
            it.args = args;
            it.tooltip = tip;
            is.items.push_back (it);
        };

        for (int ws = 1; ws <= shown; ++ws)
        {
            const auto state = ws == active ? wsActive : (isOccupied (ws) ? wsOccupied : wsEmpty);
            addPill (juce::String (ws), state, "workspace", juce::String (ws), tooltipFor (ws), compact ? 1.0f : 2.0f);
        }

        if (isOccupied (wm::kSpecialWorkspace) || specialVisible)
        {
            if (! is.items.empty())
                is.items.back().gapAfter = compact ? 4.0f : 6.0f;

            addPill ("S", specialVisible ? wsSpecialVisible : wsSpecial, "togglespecialworkspace", {},
                     tooltipFor (wm::kSpecialWorkspace), 0.0f);
        }

        return is;
    }

    Island buildWindow (int variant, float budget)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 2)
            return is;

        auto& wmRef = wmgr();
        const auto id = wmRef.getFocusedWindow();
        const auto* window = id != wm::kNoWindow ? wmRef.getWindow (id) : nullptr;

        if (window == nullptr)
        {
            is.items.push_back (makeIcon (Icon::workspaces, theme.textFaint, m.gap));
            is.items.push_back (makeText ("desktop", theme.textDim));
            is.tooltip = "No plugin focused";
            return is;
        }

        auto* plugin = session.getPlugin (id);
        const auto missing = session.isMissing (id);
        const auto crashed = plugin != nullptr && plugin->hasCrashed();
        const auto bypassed = plugin != nullptr && plugin->isBypassed();

        auto icon = plugin != nullptr && plugin->isInstrument() ? Icon::instrument : Icon::plugin;
        auto iconColour = theme.accent;

        if (missing || crashed)     { icon = Icon::warning; iconColour = theme.error; }
        else if (bypassed)          { iconColour = theme.bypassed; }

        const auto title = titleOf (id);
        const auto maker = window->klass;

        is.items.push_back (makeIcon (icon, iconColour, m.gap));

        if (variant == 0)
        {
            is.items.push_back (makeText (limitChars (title, 32), theme.text, true, maker.isNotEmpty() ? m.gap : 0.0f));

            if (maker.isNotEmpty())
                is.items.push_back (makeText (limitChars (maker, 24), theme.textDim));
        }
        else
        {
            const auto titleBudget = budget - is.padX * 2.0f - m.iconSize - m.gap;
            is.items.push_back (makeText (fitText (boldFont, limitChars (title, 32), titleBudget, 5), theme.text, true));
        }

        juce::StringArray tip;
        tip.add (maker.isNotEmpty() ? title + "  -  " + maker : title);

        juce::StringArray details;
        details.add ("workspace " + workspaceName (window->workspace));

        const auto chainIndex = engine().getChainIndex (id);

        if (chainIndex >= 0)
            details.add ("chain " + juce::String (chainIndex + 1) + "/" + juce::String ((int) engine().getChainOrder().size()));

        if (window->floating)       details.add ("floating");
        if (window->pseudo)         details.add ("pseudotiled");
        if (missing)                details.add ("not installed");
        if (crashed)                details.add ("crashed - disabled");
        else if (bypassed)          details.add ("bypassed");

        tip.add (details.joinIntoString ("  |  "));
        is.tooltip = tip.joinIntoString ("\n");
        return is;
    }

    Item chainNameItem (wm::WindowId id, wm::WindowId focused)
    {
        auto* plugin = engine().getPlugin (id);
        const auto bypassed = plugin != nullptr && plugin->isBypassed();
        const auto crashed = plugin != nullptr && plugin->hasCrashed();
        const auto isFocused = id == focused;

        auto colour = theme.text;

        if (crashed)            colour = theme.error;
        else if (bypassed)      colour = theme.textFaint;
        else if (isFocused)     colour = theme.accent;

        auto it = makeText (limitChars (titleOf (id), 20), colour, isFocused);
        it.strike = bypassed || crashed;
        it.dispatcher = "focuswindow";
        it.args = "id:" + juce::String (id);

        juce::StringArray details;

        if (auto* w = wmgr().getWindow (id))
        {
            if (w->klass.isNotEmpty())
                details.add (w->klass);

            details.add ("workspace " + workspaceName (w->workspace));
        }

        if (plugin != nullptr)
        {
            const auto sr = engine().getSampleRate();
            const auto lat = plugin->getLatencySamples();

            if (lat > 0)
                details.add (sr > 0.0 ? formatLatencyMs (lat * 1000.0 / sr) : juce::String (lat) + " smp");

            if (plugin->getMix() < 0.999f)
                details.add ("mix " + juce::String (juce::roundToInt (plugin->getMix() * 100.0f)) + "%");

            if (std::abs (plugin->getGainDb()) > 0.05f)
                details.add ("gain " + juce::String (plugin->getGainDb(), 1) + " dB");
        }

        if (crashed)            details.add ("crashed - disabled");
        else if (bypassed)      details.add ("bypassed");

        it.tooltip = titleOf (id) + "\n" + details.joinIntoString ("  |  ");
        return it;
    }

    Item overflowItem (int hiddenCount, const juce::StringArray& hiddenNames)
    {
        auto it = makeText ("+" + juce::String (hiddenCount), theme.textDim, true);
        it.dispatcher = "exec";
        it.args = "rack";
        it.tooltip = juce::String (hiddenCount) + " more\n" + hiddenNames.joinIntoString (", ");
        return it;
    }

    Island buildChain (int variant, float budget)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 1)
            return is;

        auto& eng = engine();
        const auto ids = eng.getChainOrder();
        const auto routing = eng.getRouting();
        const auto focused = wmgr().getFocusedWindow();
        const auto inLabel = session.isInstrumentVariant() ? "MIDI" : "IN";
        // the double arrow is ~9 px wide: in a 14 px slot its heads almost touched the next name
        auto glyphW = [] (ItemKind k) { return k == ItemKind::merge || k == ItemKind::wire ? 20.0f : 14.0f; };

        auto inItem = makeText (inLabel, theme.textFaint, true);
        auto outItem = makeText ("OUT", theme.textFaint, true);
        is.tooltip = "Signal chain (" + juce::String (toString (routing)) + ")";

        auto assemble = [&] (const std::vector<Item>& middle, ItemKind endSep, ItemKind innerSep)
        {
            Island r = is;
            r.items.push_back (inItem);
            r.items.push_back (makeGlyph (endSep, glyphW (endSep)));

            for (size_t i = 0; i < middle.size(); ++i)
            {
                r.items.push_back (middle[i]);
                const auto sep = i + 1 < middle.size() ? innerSep : endSep;
                r.items.push_back (makeGlyph (sep, glyphW (sep)));
            }

            r.items.push_back (outItem);
            return r;
        };

        if (routing == engine::Routing::wired)
        {
            // a graph has no order to show: a count, and the whole island opens the editor
            is.dispatcher = "exec";
            is.args = "wiring";
            is.tooltip = withHint ("Your own wiring", "exec", "wiring");

            const auto wiring = session.getWiring();
            juce::StringArray unwired;

            for (auto id : ids)
                if (! wiring.contains (engine::NodeRef::plugin (id)))
                    unwired.add (titleOf (id));

            if (! unwired.isEmpty())
                is.tooltip << "\nnot wired: " << limitChars (unwired.joinIntoString (", "), 60);

            is.tooltip << "\nclick: wiring editor";

            if (ids.empty())
                return assemble ({}, ItemKind::wire, ItemKind::wire);

            const auto total = (int) ids.size();
            const auto count = unwired.isEmpty() ? juce::String (total)
                                                 : juce::String (total - unwired.size()) + "/" + juce::String (total);
            return assemble ({ makeText (count + " wired", theme.text) }, ItemKind::wire, ItemKind::wire);
        }

        if (ids.empty())
            return assemble ({}, ItemKind::chevron, ItemKind::chevron);

        // a prefix of 'all' + "+N" that fits the budget (at least the "+N" form)
        auto prefixFit = [&] (const std::vector<Item>& all, ItemKind endSep, ItemKind innerSep)
        {
            const auto n = all.size();

            for (size_t k = n + 1; k-- > 0;)
            {
                std::vector<Item> middle (all.begin(), all.begin() + (std::ptrdiff_t) k);

                if (k < n)
                {
                    juce::StringArray hidden;

                    for (size_t i = k; i < n; ++i)
                        hidden.add (all[i].text);

                    middle.push_back (overflowItem ((int) (n - k), hidden));
                }

                auto candidate = assemble (middle, endSep, innerSep);

                if (candidate.width() <= budget || k == 0)
                    return candidate;
            }

            return assemble ({}, endSep, innerSep);
        };

        if (routing == engine::Routing::serial)
        {
            std::vector<Item> names;

            for (auto id : ids)
                names.push_back (chainNameItem (id, focused));

            return prefixFit (names, ItemKind::chevron, ItemKind::chevron);
        }

        if (routing == engine::Routing::parallel)
        {
            std::vector<Item> names;

            for (auto id : ids)
                names.push_back (chainNameItem (id, focused));

            auto full = assemble (names, ItemKind::merge, ItemKind::separator);

            if (full.width() <= budget)
                return full;

            auto count = makeText (juce::String ((int) ids.size()) + " parallel", theme.text);
            count.dispatcher = "exec";
            count.args = "rack";

            juce::StringArray all;

            for (auto& n : names)
                all.add (n.text);

            count.tooltip = "Parallel chain\n" + all.joinIntoString (", ");
            return assemble ({ count }, ItemKind::merge, ItemKind::separator);
        }

        // workspaces: one serial chain per workspace, summed
        std::map<wm::WorkspaceId, juce::StringArray> groups;

        for (auto id : ids)
        {
            const auto* w = wmgr().getWindow (id);
            groups[w != nullptr ? w->workspace : 1].add (titleOf (id));
        }

        const auto active = wmgr().isSpecialVisible() ? wm::kSpecialWorkspace : wmgr().getActiveWorkspace();
        std::vector<Item> items;

        for (auto& [ws, titles] : groups)
        {
            const auto label = (ws == wm::kSpecialWorkspace ? juce::String ("S") : "ws" + juce::String (ws))
                                 + ": " + juce::String (titles.size());
            auto it = makeText (label, ws == active ? theme.accent : theme.text, ws == active);
            it.dispatcher = ws == wm::kSpecialWorkspace ? "togglespecialworkspace" : "workspace";
            it.args = ws == wm::kSpecialWorkspace ? juce::String() : juce::String (ws);
            it.tooltip = (ws == wm::kSpecialWorkspace ? juce::String ("Special workspace") : "Workspace " + juce::String (ws))
                           + " chain\n" + titles.joinIntoString (juce::String (" ") + juce::String::charToString ((juce::juce_wchar) 0x203a) + " ");
            items.push_back (it);
        }

        return prefixFit (items, ItemKind::merge, ItemKind::separator);
    }

    Island buildRouting (int variant)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 3)
            return is;

        const auto routing = engine().getRouting();
        const auto icon = routing == engine::Routing::serial ? Icon::serial
                        : routing == engine::Routing::parallel ? Icon::parallel
                        : routing == engine::Routing::wired ? Icon::wired : Icon::workspaces;

        is.items.push_back (makeIcon (icon, theme.accent, variant == 0 ? m.gap : 0.0f));

        if (variant == 0)
            is.items.push_back (makeText (toString (routing), theme.text));

        is.dispatcher = "routing";
        is.args = "next";
        is.tooltip = "Routing: " + juce::String (toString (routing)) + "\nclick: serial > parallel > workspaces > wired";

        if (variant >= 1)
            is.padX = (m.islandH - m.iconSize) * 0.5f + 2.0f;

        if (! racks.empty())
        {
            is.items.back().gapAfter = 3.0f;
            is.items.push_back (makeGlyph (ItemKind::separator, 9.0f));
            is.items.back().gapAfter = 3.0f;
            is.items.push_back (racksItem (variant < 2));
            is.padX = juce::jmax (is.padX, 8.0f);
        }

        return is;
    }

    /** The other TileRack instances of the project: click = all of them in the wiring editor. */
    Item racksItem (bool withWord)
    {
        const auto count = juce::String (racks.size());
        auto it = makeText (withWord ? count + " racks" : count, theme.text);
        it.dispatcher = "exec";
        it.args = "wiring project";

        juce::StringArray lines { withHint (count + " racks in this project", "exec", "wiring project") };
        constexpr size_t maxLines = 12;

        for (size_t i = 0; i < racks.size() && i < maxLines; ++i)
        {
            const auto& r = racks[i];
            lines.add (limitChars (r.name, 32) + (r.isSelf ? " (this rack)" : "") + "  |  "
                         + (r.numPlugins == 0 ? juce::String ("empty")
                                              : juce::String (r.numPlugins) + (r.numPlugins == 1 ? " plugin" : " plugins")));
        }

        if (racks.size() > maxLines)
            lines.add ("+" + juce::String (racks.size() - maxLines) + " more");

        lines.add ("click: wire all of them");
        it.tooltip = lines.joinIntoString ("\n");
        return it;
    }

    Island buildLayout (int variant)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 2)
            return is;

        auto& wmRef = wmgr();
        const auto ws = wmRef.isSpecialVisible() ? wm::kSpecialWorkspace : wmRef.getActiveWorkspace();
        const auto kind = wmRef.getLayout (ws);

        is.items.push_back (makeIcon (kind == wm::LayoutKind::dwindle ? Icon::layoutDwindle : Icon::layoutMaster,
                                      theme.accent, variant == 0 ? m.gap : 0.0f));

        if (variant == 0)
            is.items.push_back (makeText (wm::toString (kind), theme.text));

        is.dispatcher = "setlayout";
        is.args = "toggle";
        is.tooltip = withHint ("Layout: " + juce::String (wm::toString (kind)), "setlayout", "toggle")
                       + "\nclick: toggle dwindle / master";

        if (variant == 1)
            is.padX = (m.islandH - m.iconSize) * 0.5f + 2.0f;

        return is;
    }

    Island buildLatency (int variant)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 2)
            return is;

        const auto samples = live.latencySamples;
        const auto sr = live.sampleRate;
        const auto text = sr > 0.0 ? formatLatencyMs (samples * 1000.0 / sr) : juce::String (samples) + " smp";

        if (variant == 0)
            is.items.push_back (makeIcon (Icon::latency, theme.textDim, m.gap));

        is.items.push_back (makeValue (text, "88.8 ms", samples > 0 ? theme.text : theme.textDim));
        is.dispatcher = "exec";
        is.args = "rack";
        is.tooltip = "Total latency: " + juce::String (samples) + " samples"
                       + (sr > 0.0 ? " @ " + juce::String (juce::roundToInt (sr)) + " Hz" : juce::String())
                       + "\nreported to the host and compensated";
        return is;
    }

    Island buildCpu (int variant)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 2)
            return is;

        const auto pct = live.cpuPercent;
        const auto colour = pct >= 90 ? theme.error : pct >= 70 ? theme.warning : theme.text;

        if (variant == 0)
            is.items.push_back (makeText ("cpu", theme.textDim, false, m.gap * 0.66f));

        is.items.push_back (makeValue (juce::String (pct) + "%", "88%", colour));
        is.dispatcher = "exec";
        is.args = "rack";
        is.tooltip = "Rack DSP load: " + juce::String (pct) + "% of the real-time budget";
        return is;
    }

    Island buildTempo (int variant)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 2 || ! live.transportValid)
            return is;

        const auto bpm = live.bpmTenths / 10.0;

        if (variant == 0)
        {
            is.items.push_back (makeIcon (Icon::tempo, theme.textDim, m.gap * 0.66f));
            is.items.push_back (makeValue (juce::String (bpm, 1), "888.8", theme.text, m.gap));
        }
        else
        {
            is.items.push_back (makeValue (juce::String (juce::roundToInt (bpm)), "888", theme.text, m.gap));
        }

        auto t = makeGlyph (ItemKind::transport, 9.0f);
        t.state = live.playing ? 1 : 0;
        is.items.push_back (t);

        is.tooltip = juce::String (bpm, 2) + " BPM  |  " + juce::String (live.timeSigNum) + "/"
                       + juce::String (live.timeSigDen) + "  |  " + (live.playing ? "playing" : "stopped");
        return is;
    }

    Island buildScan (int variant)
    {
        Island is;
        is.padX = m.padX;

        if (variant >= 2 || ! live.scanning)
            return is;

        if (variant == 0)
            is.items.push_back (makeText ("scan", theme.textDim, false, m.gap * 0.66f));

        const auto progress = juce::String (live.scanDone) + "/" + juce::String (live.scanTotal);
        is.items.push_back (makeText (progress, theme.text));
        is.progress = live.scanTotal > 0 ? juce::jlimit (0.0f, 1.0f, (float) live.scanDone / (float) live.scanTotal) : 0.0f;

        is.tooltip = "Scanning plugins " + progress;

        if (live.scanCurrent.isNotEmpty())
            is.tooltip << "\n" << live.scanCurrent;

        if (live.scanFailed > 0)
            is.tooltip << "\n" << live.scanFailed << " failed";

        return is;
    }

    Island buildButtons()
    {
        Island is;
        is.padX = 2.0f;

        auto add = [&] (Icon icon, const juce::String& arg, const juce::String& tip)
        {
            Item it;
            it.kind = ItemKind::button;
            it.icon = icon;
            it.colour = theme.textDim;
            it.width = m.islandH - 2.0f;
            it.dispatcher = "exec";
            it.args = arg;
            it.tooltip = withHint (tip, "exec", arg);
            is.items.push_back (it);
        };

        add (Icon::plus, "launcher", "Load a plugin");
        add (Icon::rack, "rack", "Rack: chain, routing, macros");
        add (Icon::gear, "config", "Edit tilerack.conf");
        add (Icon::help, "help", "Keybinds");
        return is;
    }

    Island buildModule (ModuleKind kind, int variant, float budget)
    {
        Island is;

        switch (kind)
        {
            case ModuleKind::workspaces:    is = buildWorkspaces (variant); break;
            case ModuleKind::window:        is = buildWindow (variant, budget); break;
            case ModuleKind::chain:         is = buildChain (variant, budget); break;
            case ModuleKind::routing:       is = buildRouting (variant); break;
            case ModuleKind::layout:        is = buildLayout (variant); break;
            case ModuleKind::latency:       is = buildLatency (variant); break;
            case ModuleKind::cpu:           is = buildCpu (variant); break;
            case ModuleKind::tempo:         is = buildTempo (variant); break;
            case ModuleKind::scan:          is = buildScan (variant); break;
            case ModuleKind::buttons:       is = variant == 0 ? buildButtons() : Island(); break;
        }

        is.kind = kind;
        return is;
    }

    static bool canShrink (ModuleKind kind, int variant)
    {
        return (kind == ModuleKind::chain && variant == 0) || (kind == ModuleKind::window && variant == 1);
    }

    //==========================================================================
    void rebuild()
    {
        m = barlayout::metricsForHeight (owner.getHeight() > 0 ? owner.getHeight() : theme.barHeight);
        font = theme.font (m.fontH);
        boldFont = theme.font (m.fontH, true);

        std::vector<ModuleKind> kinds;
        std::vector<barlayout::ModuleOptions> opts;

        for (int group = 0; group < 3; ++group)
        {
            for (auto& name : modules[group])
            {
                if (auto kind = parseModuleKind (name))
                {
                    barlayout::ModuleOptions o;
                    o.group = group;

                    for (int v = 0; v < kNumVariants; ++v)
                    {
                        const auto full = buildModule (*kind, v, kInfinite).width();
                        o.widths.push_back (full);
                        o.minWidths.push_back (canShrink (*kind, v) ? juce::jmin (full, buildModule (*kind, v, 0.0f).width()) : full);
                    }

                    // later variants never get wider than earlier ones
                    for (size_t v = 1; v < o.widths.size(); ++v)
                    {
                        o.widths[v] = juce::jmin (o.widths[v], o.widths[v - 1]);
                        o.minWidths[v] = juce::jmin (o.minWidths[v], o.widths[v]);
                    }

                    kinds.push_back (*kind);
                    opts.push_back (std::move (o));
                }
            }
        }

        std::vector<barlayout::Step> steps;

        for (auto& rule : kDegradeOrder)
            for (size_t i = 0; i < kinds.size(); ++i)
                if (kinds[i] == rule.kind)
                    steps.push_back ({ i, rule.shrink, rule.variant });

        const auto barW = (float) owner.getWidth();
        const auto fits = barlayout::fitRow (opts, steps, barW - 2.0f * m.margin, m.spacing, m.groupGap);

        islands.clear();
        std::vector<float> widths;

        for (size_t i = 0; i < kinds.size(); ++i)
        {
            auto is = fits[i].width > 0.0f ? buildModule (kinds[i], fits[i].variant, fits[i].width) : Island();
            is.kind = kinds[i];
            widths.push_back (is.width());
            islands.push_back (std::move (is));
        }

        const auto xs = barlayout::placeRow (opts, widths, barW, m.margin, m.spacing, m.groupGap);

        for (size_t i = 0; i < islands.size(); ++i)
        {
            auto& is = islands[i];
            is.bounds = { xs[i], m.islandY, widths[i], m.islandH };

            auto x = is.bounds.getX() + is.padX;

            for (auto& it : is.items)
            {
                it.bounds = { x, is.bounds.getY(), it.width, is.bounds.getHeight() };
                x += it.width + it.gapAfter;
            }
        }

        // keep hover/press only if they still point at something
        auto validate = [this] (Target& t)
        {
            if (t.island >= (int) islands.size() || (t.item >= 0 && t.item >= (int) islands[(size_t) t.island].items.size()))
                t = {};
        };

        validate (hover);
        validate (pressed);
        owner.repaint();
    }

    //==========================================================================
    std::vector<juce::int64> sampleStructure()
    {
        std::vector<juce::int64> s;
        auto& eng = engine();
        s.push_back ((juce::int64) wmgr().getRevision());
        s.push_back ((juce::int64) eng.getRouting());
        s.push_back ((juce::int64) wmgr().getFocusedWindow());

        for (auto id : eng.getChainOrder())
        {
            s.push_back ((juce::int64) id);

            if (auto* p = eng.getPlugin (id))
            {
                s.push_back ((p->isBypassed() ? 1 : 0) | (p->hasCrashed() ? 2 : 0));
                s.push_back (juce::roundToInt (p->getMix() * 100.0f) * 10000 + juce::roundToInt (p->getGainDb() * 10.0f));
                s.push_back (p->getLatencySamples());
            }
        }

        return s;
    }

    LiveValues sampleLive (bool includeCpu)
    {
        LiveValues v = live;
        auto& eng = engine();

        if (includeCpu)
            v.cpuPercent = juce::jlimit (0, 999, juce::roundToInt (eng.getLoad() * 100.0f));

        v.latencySamples = session.getLatencySamples();
        v.sampleRate = eng.getSampleRate();

        const auto t = session.getTransport();
        v.transportValid = t.valid && t.bpm > 0.0;
        v.playing = t.playing;
        v.bpmTenths = juce::roundToInt (t.bpm * 10.0);
        v.timeSigNum = t.timeSigNumerator;
        v.timeSigDen = t.timeSigDenominator;

        const auto scan = session.getCatalog().getScanStatus();
        v.scanning = scan.scanning;
        v.scanDone = scan.done;
        v.scanTotal = scan.total;
        v.scanFailed = scan.failed;
        v.scanCurrent = scan.current;
        return v;
    }

    /** True if there is something new to show. */
    bool readRacks()
    {
        if (! std::exchange (racksStale, false))
            return false;

        std::vector<RackLine> now;

        if (session.isLinked())
            for (auto& r : session.getLinkedRacks())
                now.push_back ({ r.name, r.getNumPlugins(), r.isSelf });

        // the others are known a moment before their contents are
        if (now.size() < 2)
            now.clear();

        return std::exchange (racks, now) != now;
    }

    void pollLive (bool includeCpu)
    {
        const auto s = sampleStructure();
        const auto v = sampleLive (includeCpu);
        const auto newRacks = readRacks();

        if (newRacks || s != structure || ! (v == live))
        {
            structure = s;
            live = v;
            rebuild();
        }
    }

    //==========================================================================
    Target hitTest (juce::Point<float> p) const
    {
        if (p.y < 0.0f || p.y > (float) owner.getHeight())
            return {};

        for (size_t i = 0; i < islands.size(); ++i)
        {
            const auto& is = islands[i];

            if (is.items.empty())
                continue;

            // full bar height counts (Fitts), and half the spacing on each side
            const auto half = m.spacing * 0.5f;

            if (p.x < is.bounds.getX() - half || p.x >= is.bounds.getRight() + half)
                continue;

            for (size_t k = 0; k < is.items.size(); ++k)
            {
                const auto& it = is.items[k];

                if (! it.isInteractive())
                    continue;

                const auto prevGap = k > 0 ? is.items[k - 1].gapAfter : is.padX;
                const auto left = it.bounds.getX() - prevGap * 0.5f;
                const auto right = it.bounds.getRight() + (k + 1 < is.items.size() ? it.gapAfter : is.padX) * 0.5f;

                if (p.x >= left && p.x < right)
                    return { (int) i, (int) k };
            }

            if (is.isInteractive())
                return { (int) i, -1 };

            return {};
        }

        return {};
    }

    /** The visible island under p (including half the spacing on each side), or -1. */
    int islandAt (juce::Point<float> p) const
    {
        const auto half = m.spacing * 0.5f;

        for (size_t i = 0; i < islands.size(); ++i)
        {
            const auto& is = islands[i];

            if (! is.items.empty() && p.x >= is.bounds.getX() - half && p.x < is.bounds.getRight() + half)
                return (int) i;
        }

        return -1;
    }

    const Item* itemFor (const Target& t) const
    {
        if (! t.isValid() || t.item < 0)
            return nullptr;

        return &islands[(size_t) t.island].items[(size_t) t.item];
    }

    bool isClickable (const Target& t) const
    {
        if (! t.isValid())
            return false;

        if (auto* it = itemFor (t))
            return it->isClickable();

        return islands[(size_t) t.island].isClickable();
    }

    juce::String tooltipFor (const Target& t) const
    {
        if (! t.isValid())
            return {};

        if (auto* it = itemFor (t))
            return it->tooltip;

        return islands[(size_t) t.island].tooltip;
    }

    juce::Rectangle<float> targetBounds (const Target& t) const
    {
        if (auto* it = itemFor (t))
            return it->bounds;

        return t.isValid() ? islands[(size_t) t.island].bounds : juce::Rectangle<float>();
    }

    void dispatch (const Target& t)
    {
        juce::String d, a;

        if (auto* it = itemFor (t))
        {
            d = it->dispatcher;
            a = it->args;
        }
        else if (t.isValid())
        {
            d = islands[(size_t) t.island].dispatcher;
            a = islands[(size_t) t.island].args;
        }

        if (d.isEmpty())
            return;

        run (d, a);
    }

    void run (const juce::String& d, const juce::String& a)
    {
        if (owner.onDispatch != nullptr)
            owner.onDispatch (d, a);
        else
            session.dispatch (d, a);
    }

    void setHover (Target t)
    {
        if (t == hover)
            return;

        hover = t;
        hoverStartMs = juce::Time::getMillisecondCounterHiRes();
        hideTip();
        owner.setMouseCursor (isClickable (t) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        owner.repaint();
    }

    void hideTip()
    {
        if (tipShown && tooltip != nullptr)
            tooltip->hideTip();

        tipShown = false;
    }

    void updateTooltip()
    {
        if (! hover.isValid() || tipShown || pressed.isValid() || ! owner.isShowing())
            return;

        if (juce::Time::getMillisecondCounterHiRes() - hoverStartMs < 650.0)
            return;

        if (juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
            return;

        const auto text = tooltipFor (hover);

        if (text.isEmpty())
            return;

        if (tooltip == nullptr)
            tooltip = std::make_unique<BarTooltip>();

        tooltip->setTheme (theme);

        const auto r = targetBounds (hover);
        const auto above = ! theme.barAtTop;
        const auto anchor = juce::Point<float> (r.getCentreX(), above ? -4.0f : (float) owner.getHeight() + 4.0f);
        tooltip->show (owner.localPointToGlobal (anchor).roundToInt(), above, text, owner.getScreenBounds());
        tipShown = true;
    }

    //==========================================================================
    void paintChevron (juce::Graphics& g, juce::Point<float> c, juce::Colour colour) const
    {
        const auto h = juce::jmax (5.0f, m.fontH * 0.5f);
        juce::Path p;
        p.startNewSubPath (c.x - h * 0.25f, c.y - h * 0.5f);
        p.lineTo (c.x + h * 0.25f, c.y);
        p.lineTo (c.x - h * 0.25f, c.y + h * 0.5f);
        g.setColour (colour);
        g.strokePath (p, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    /** Two stacked arrows (the "⇉" of split / merge into parallel paths). */
    void paintMerge (juce::Graphics& g, juce::Point<float> c, juce::Colour colour) const
    {
        juce::Path p;
        const auto len = 8.0f, head = 2.4f;

        for (auto dy : { -2.6f, 2.6f })
        {
            const auto y = c.y + dy;
            p.startNewSubPath (c.x - len * 0.5f, y);
            p.lineTo (c.x + len * 0.5f, y);
            p.startNewSubPath (c.x + len * 0.5f - head, y - head);
            p.lineTo (c.x + len * 0.5f, y);
            p.lineTo (c.x + len * 0.5f - head, y + head);
        }

        g.setColour (colour);
        g.strokePath (p, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    /** A dashed arrow (the "⇢" of the wired mode). */
    void paintWire (juce::Graphics& g, juce::Point<float> c, juce::Colour colour) const
    {
        const auto len = 12.0f, head = 2.8f;
        const auto x0 = c.x - len * 0.5f, x1 = c.x + len * 0.5f;
        juce::Path p;

        for (auto x : { x0, x0 + 4.2f, x0 + 8.4f })
        {
            p.startNewSubPath (x, c.y);
            p.lineTo (juce::jmin (x1, x + 2.2f), c.y);
        }

        p.startNewSubPath (x1 - head, c.y - head);
        p.lineTo (x1, c.y);
        p.lineTo (x1 - head, c.y + head);
        g.setColour (colour);
        g.strokePath (p, juce::PathStrokeType (1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void paintTransport (juce::Graphics& g, juce::Point<float> c, bool playing) const
    {
        if (playing)
        {
            juce::Path p;
            p.addTriangle (c.x - 3.0f, c.y - 4.0f, c.x + 4.0f, c.y, c.x - 3.0f, c.y + 4.0f);
            g.setColour (theme.success);
            g.fillPath (p, juce::AffineTransform());
        }
        else
        {
            g.setColour (theme.textFaint);
            g.fillRoundedRectangle (juce::Rectangle<float> (6.0f, 6.0f).withCentre (c), 1.2f);
        }
    }

    void paintText (juce::Graphics& g, const Item& it, juce::Rectangle<float> r) const
    {
        const auto& f = it.bold ? boldFont : font;
        g.setFont (f);
        g.setColour (it.colour);
        g.drawText (it.text, r, it.alignRight ? juce::Justification::centredRight : juce::Justification::centredLeft, false);

        if (it.strike)
        {
            const auto w = textWidth (f, it.text);
            const auto x0 = it.alignRight ? r.getRight() - w : r.getX();
            const auto baseline = r.getCentreY() + (f.getAscent() - f.getDescent()) * 0.5f;
            const auto y = std::round (baseline - f.getAscent() * 0.34f) + 0.5f;
            g.setColour (it.colour.withMultipliedAlpha (0.9f));
            g.drawLine (x0 - 1.0f, y, x0 + w + 1.0f, y, 1.2f);
        }
    }

    void paintWsPill (juce::Graphics& g, const Item& it, bool hovered, bool down) const
    {
        const auto pillH = m.islandH - 6.0f;
        const auto r = it.bounds.withSizeKeepingCentre (it.width, pillH);
        const auto radius = pillH * 0.5f;
        auto textColour = theme.textFaint;
        auto bold = false;
        auto textArea = r;

        if (it.state == wsActive)
        {
            g.setGradientFill (theme.activeBorder.toColourGradient (r));
            g.fillRoundedRectangle (r, radius);

            if (hovered)
            {
                g.setColour (juce::Colours::white.withAlpha (down ? 0.18f : 0.10f));
                g.fillRoundedRectangle (r, radius);
            }

            textColour = theme.background;
            bold = true;
        }
        else
        {
            if (hovered)
                fillPill (g, r, down ? theme.surfaceHover.brighter (0.15f) : theme.surfaceHover);

            if (it.state == wsSpecialVisible)
            {
                g.setColour (theme.accent);
                g.drawRoundedRectangle (r.reduced (0.6f), radius - 0.6f, 1.2f);
                textColour = theme.accent;
                bold = true;
            }
            else if (it.state == wsOccupied || it.state == wsSpecial)
            {
                // number raised, dot near the pill's bottom edge: a clear ~4 px gap at the default 18 px pill
                // (with 1.5 px / bottom - 3.5 the dot touched the digit and read like "2.")
                textColour = theme.text;
                textArea = r.translated (0.0f, -pillH * 0.11f);
                const auto dot = juce::jmax (2.4f, pillH * 0.145f);
                g.setColour (theme.textDim);
                g.fillEllipse (juce::Rectangle<float> (dot, dot).withCentre ({ r.getCentreX(), r.getBottom() - pillH * 0.165f }));
            }
            else if (hovered)
            {
                textColour = theme.textDim;
            }
        }

        g.setFont (bold ? boldFont : font);
        g.setColour (textColour);
        g.drawText (it.text, textArea, juce::Justification::centred, false);
    }

    void paint (juce::Graphics& g) const
    {
        const auto bounds = owner.getLocalBounds().toFloat();

        g.setColour (theme.barBackground);
        g.fillRect (bounds);

        // hairline on the edge facing the desktop
        g.setColour (juce::Colours::white.withAlpha (0.045f));
        g.fillRect (theme.barAtTop ? bounds.withTop (bounds.getBottom() - 1.0f) : bounds.withHeight (1.0f));

        for (size_t i = 0; i < islands.size(); ++i)
        {
            const auto& is = islands[i];

            if (is.items.empty())
                continue;

            const auto islandTarget = Target { (int) i, -1 };
            const auto islandHovered = hover == islandTarget && is.isInteractive() && is.isClickable();
            const auto islandDown = islandHovered && pressed == islandTarget;

            fillPill (g, is.bounds, islandDown ? theme.surfaceHover.brighter (0.15f)
                                               : islandHovered ? theme.surfaceHover : theme.moduleBackground);

            if (is.progress >= 0.0f)
            {
                const auto inset = is.bounds.getHeight() * 0.5f;
                auto line = juce::Rectangle<float> (is.bounds.getX() + inset, is.bounds.getBottom() - 3.0f,
                                                    (is.bounds.getWidth() - 2.0f * inset), 1.5f);
                g.setColour (theme.textFaint.withAlpha (0.35f));
                g.fillRoundedRectangle (line, 0.75f);
                g.setColour (theme.accent);
                g.fillRoundedRectangle (line.withWidth (line.getWidth() * is.progress), 0.75f);
            }

            for (size_t k = 0; k < is.items.size(); ++k)
            {
                const auto& it = is.items[k];
                const auto target = Target { (int) i, (int) k };
                const auto hovered = hover == target && it.isClickable();
                const auto down = hovered && pressed == target;
                const auto c = it.bounds.getCentre();

                switch (it.kind)
                {
                    case ItemKind::text:
                    {
                        if (hovered)
                        {
                            const auto hl = it.bounds.withSizeKeepingCentre (it.width + 10.0f, m.islandH - 6.0f);
                            fillPill (g, hl, down ? theme.surfaceHover.brighter (0.15f) : theme.surfaceHover);
                        }

                        paintText (g, it, it.bounds);
                        break;
                    }

                    case ItemKind::icon:
                        drawIcon (g, it.icon, juce::Rectangle<float> (m.iconSize, m.iconSize).withCentre (c), it.colour);
                        break;

                    case ItemKind::chevron:
                        paintChevron (g, c, it.colour);
                        break;

                    case ItemKind::merge:
                        paintMerge (g, c, it.colour);
                        break;

                    case ItemKind::wire:
                        paintWire (g, c, it.colour);
                        break;

                    case ItemKind::separator:
                        g.setColour (it.colour.withAlpha (0.7f));
                        g.fillRect (juce::Rectangle<float> (1.0f, m.fontH * 0.8f).withCentre (c));
                        break;

                    case ItemKind::transport:
                        paintTransport (g, c, it.state != 0);
                        break;

                    case ItemKind::wsPill:
                        paintWsPill (g, it, hover == target, down);
                        break;

                    case ItemKind::button:
                    {
                        const auto d = m.islandH - 4.0f;
                        const auto circle = juce::Rectangle<float> (d, d).withCentre (c);

                        if (hovered)
                        {
                            g.setColour (down ? theme.surfaceHover.brighter (0.15f) : theme.surfaceHover);
                            g.fillEllipse (circle);
                        }

                        drawIcon (g, it.icon, juce::Rectangle<float> (m.iconSize, m.iconSize).withCentre (c),
                                  hovered ? theme.text : it.colour);
                        break;
                    }
                }
            }
        }
    }
};

//==============================================================================
Bar::Bar (RackSession& s)
    : impl (std::make_unique<Impl> (*this, s))
{
    setOpaque (false);
    setRepaintsOnMouseActivity (false);
    impl->theme = Theme::fromConfig (s.getConfig());
    setTheme (impl->theme, s.getConfig());
    s.getCatalog().addChangeListener (this);
    startTimerHz (10);
}

Bar::~Bar()
{
    stopTimer();
    impl->session.getCatalog().removeChangeListener (this);
    impl->hideTip();
}

void Bar::setTheme (const Theme& t, const cfg::Config& config)
{
    impl->theme = t;
    impl->modules[0] = config.modulesLeft;
    impl->modules[1] = config.modulesCenter;
    impl->modules[2] = config.modulesRight;
    impl->binds = config.binds;
    impl->hideTip();
    impl->readRacks();
    impl->structure = impl->sampleStructure();
    impl->live = impl->sampleLive (true);
    impl->rebuild();
}

void Bar::racksChanged()
{
    impl->racksStale = true;
}

void Bar::refresh()
{
    impl->readRacks();
    impl->structure = impl->sampleStructure();
    impl->live = impl->sampleLive (false);
    impl->rebuild();
}

void Bar::paint (juce::Graphics& g)
{
    impl->paint (g);
}

void Bar::resized()
{
    impl->hideTip();
    impl->rebuild();
}

void Bar::mouseMove (const juce::MouseEvent& e)
{
    impl->setHover (impl->hitTest (e.position));
}

void Bar::mouseExit (const juce::MouseEvent&)
{
    impl->pressed = {};
    impl->setHover ({});
}

void Bar::mouseDown (const juce::MouseEvent& e)
{
    impl->hideTip();

    if (! e.mods.isLeftButtonDown())
        return;

    impl->setHover (impl->hitTest (e.position));
    impl->pressed = impl->isClickable (impl->hover) ? impl->hover : Target();
    repaint();
}

void Bar::mouseUp (const juce::MouseEvent& e)
{
    const auto pressedTarget = impl->pressed;
    impl->pressed = {};
    repaint();

    if (pressedTarget.isValid() && impl->hitTest (e.position) == pressedTarget)
    {
        impl->hoverStartMs = juce::Time::getMillisecondCounterHiRes();   // no tooltip right after a click
        impl->dispatch (pressedTarget);
    }
}

void Bar::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    impl->hideTip();

    // only over the workspaces island (like waybar), never from inertial (momentum) scrolling
    const auto island = impl->islandAt (e.position);

    if (wheel.isInertial || island < 0 || impl->islands[(size_t) island].kind != ModuleKind::workspaces)
    {
        impl->wheelAccum = 0.0f;
        return;
    }

    // Hyprland: mouse_down (wheel towards the user) = e+1. Accumulate so smooth/trackpad scrolling doesn't race,
    // and rate-limit so one fast flick doesn't skip across every workspace.
    impl->wheelAccum += wheel.deltaY;

    const auto now = juce::Time::getMillisecondCounterHiRes();

    if (std::abs (impl->wheelAccum) < 0.1f || now - impl->lastWheelStepMs < 90.0)
        return;

    const auto towardsUser = impl->wheelAccum < 0.0f;
    impl->wheelAccum = 0.0f;
    impl->lastWheelStepMs = now;
    impl->run ("workspace", towardsUser ? "e+1" : "e-1");
}

void Bar::timerCallback()
{
    // cpu at 2 Hz (calmer, like waybar's interval), everything else at 10 Hz
    impl->pollLive (++impl->tick % 5 == 0);
    impl->updateTooltip();
}

void Bar::changeListenerCallback (juce::ChangeBroadcaster*)
{
    impl->pollLive (false);
}

} // namespace tr::ui
