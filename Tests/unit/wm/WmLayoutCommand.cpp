// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Developer command: TRTest_wm --layout "new;new;new;movewindow l" [--size 1600x900] [--bar 32] [--master]
// Runs the ';'-separated lines against a fresh WindowManager and prints an ASCII map of the visible placements.
// Lines: "new [title]", "float [title]", "close [id]", "focus <id>", "drop <id> <x> <y>", or any dispatcher + args.

#include "WmTestUtils.h"

#include <iostream>

using namespace tr::wm;
using namespace tr::wm::test;

namespace
{
    juce::String renderMap (const WindowManager& wm, int cols, int rows)
    {
        const auto mon = wm.getMonitorArea();

        if (mon.isEmpty())
            return "(empty monitor)\n";

        std::vector<juce::String> grid ((size_t) rows, juce::String::repeatedString (".", cols));

        auto put = [&] (int x, int y, juce::juce_wchar ch)
        {
            if (x < 0 || y < 0 || x >= cols || y >= rows)
                return;

            auto& line = grid[(size_t) y];
            line = line.substring (0, x) + juce::String::charToString (ch) + line.substring (x + 1);
        };

        auto toCol = [&] (int px) { return (int) std::floor ((px - mon.getX()) * (double) cols / mon.getWidth()); };
        auto toRow = [&] (int py) { return (int) std::floor ((py - mon.getY()) * (double) rows / mon.getHeight()); };

        const auto desk = wm.getDesktopArea();

        for (int x = 0; x < cols; ++x)
            for (int y = 0; y < toRow (desk.getY()); ++y)
                put (x, y, '=');

        for (auto& p : wm.computePlacements())
        {
            if (! p.visible)
                continue;

            const auto x0 = toCol (p.frame.getX()), x1 = juce::jmax (x0, toCol (p.frame.getRight()) - 1);
            const auto y0 = toRow (p.frame.getY()), y1 = juce::jmax (y0, toRow (p.frame.getBottom()) - 1);
            const auto edge = p.focused ? '#' : (p.floating ? '~' : '+');

            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x)
                    put (x, y, (y == y0 || y == y1) ? (p.focused ? '#' : '-') : ((x == x0 || x == x1) ? (p.focused ? '#' : '|') : ' '));

            put (x0, y0, edge);
            put (x1, y0, edge);
            put (x0, y1, edge);
            put (x1, y1, edge);

            const auto label = juce::String (p.id) + (p.floating ? "f" : "") + (p.pseudo ? "p" : "")
                             + (p.fullscreen != FullscreenMode::none ? "F" + juce::String ((int) p.fullscreen) : "")
                             + (p.groupMembers.size() > 1 ? "g" + juce::String ((int) p.groupMembers.size()) : "");
            const auto lx = (x0 + x1) / 2 - label.length() / 2, ly = (y0 + y1) / 2;

            for (int i = 0; i < label.length(); ++i)
                put (lx + i, ly, label[i]);
        }

        juce::String out;

        for (auto& line : grid)
            out << line << "\n";

        return out;
    }
}

TEST_COMMAND ("--layout", "\"new;new;movewindow l;...\" [--size WxH] [--bar N] [--master]  run dispatchers, print an ASCII map")
{
    juce::String script;
    Point size { 1600, 900 };
    int bar = 32;
    auto settings = defaultSettings();

    for (int i = 0; i < args.size(); ++i)
    {
        const auto a = args[i];

        if (a == "--size" && i + 1 < args.size())
        {
            const auto v = args[++i];
            size = { v.upToFirstOccurrenceOf ("x", false, true).getIntValue(), v.fromFirstOccurrenceOf ("x", false, true).getIntValue() };
        }
        else if (a == "--bar" && i + 1 < args.size())    bar = args[++i].getIntValue();
        else if (a == "--master")                          settings.layout = LayoutKind::master;
        else                                               script << (script.isEmpty() ? "" : ";") << a;
    }

    WindowManager wm;
    wm.setSettings (settings);
    wm.setMonitor ({ 0, 0, size.x, size.y }, juce::BorderSize<int> (bar, 0, 0, 0));

    for (auto line : juce::StringArray::fromTokens (script, ";", "\""))
    {
        line = line.trim();

        if (line.isEmpty())
            continue;

        const auto cmd = line.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
        const auto rest = line.fromFirstOccurrenceOf (" ", false, false).trim();

        if (cmd == "new" || cmd == "float")
        {
            WindowSpec spec;
            spec.title = rest.isNotEmpty() ? rest : "Plugin";
            spec.floating = cmd == "float" ? std::optional<bool> (true) : std::nullopt;
            const auto id = wm.createWindow (spec);
            std::cout << "> " << line << "  -> window " << id << "\n";
        }
        else if (cmd == "close")
        {
            const auto id = rest.isNotEmpty() ? (WindowId) rest.getLargeIntValue() : wm.getFocusedWindow();
            std::cout << "> " << line << (wm.closeWindow (id) ? "" : "  (no such window)") << "\n";
        }
        else if (cmd == "focus")
        {
            wm.focusWindow ((WindowId) rest.getLargeIntValue());
            std::cout << "> " << line << "\n";
        }
        else if (cmd == "drop")
        {
            auto t = juce::StringArray::fromTokens (rest, " ", {});
            const auto id = (WindowId) t[0].getLargeIntValue();
            const auto target = wm.computeDropTarget (id, { t[1].getIntValue(), t[2].getIntValue() });
            std::cout << "> " << line << (wm.dropWindow (id, target) ? "" : "  (no drop)") << "\n";
        }
        else
        {
            const auto r = wm.dispatch (cmd, rest);
            std::cout << "> " << line << (r.handled ? "" : "  (unknown dispatcher)")
                      << (r.error.isNotEmpty() ? ("  error: " + r.error).toStdString() : std::string())
                      << (r.changed ? "" : "  (no change)") << "\n";
        }
    }

    std::cout << "\nworkspace " << wm.getActiveWorkspace() << (wm.isSpecialVisible() ? " + special" : "")
              << ", layout " << toString (wm.getLayout (wm.getActiveWorkspace()))
              << ", focused " << wm.getFocusedWindow() << "\n\n"
              << renderMap (wm, 100, 30) << "\n"
              << describePlacements (wm) << std::endl;

    return 0;
}

TEST_CASE ("wm/layout command/renders a map")
{
    Fixture f;
    f.add();
    f.add();
    f.addFloating ({ 300, 200 });
    const auto map = renderMap (f.wm, 100, 30);
    CHECK_EQ (juce::StringArray::fromLines (map.trimEnd()).size(), 30);
    CHECK (map.contains ("1"));
    CHECK (map.contains ("2"));
    CHECK (map.contains ("3f"));
    CHECK (map.contains ("#"));
}
