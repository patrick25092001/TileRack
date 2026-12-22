// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Scripted demo / screenshot harness (docs/SPEC.md section 9). When the environment variable TILERACK_DEMO names a
// script file, the editor runs it line by line once it is on screen. Commands:
//
//   # comment                       reset                      (close every window)
//   load <plugin name>              loadfloat <plugin name>    (wait for a running scan if the plugin isn't known yet)
//   dispatch <dispatcher> [args]    wait <ms>                  settle   (until no animation runs, max 3 s)
//   size <w> <h>                    overlay launcher [query] | help | rack | wiring | config | close
//   key <MODS+KEY> [repeat <n>]     type <text>                (real keyboard input via SendInput -> tests the hook;
//                                   "repeat n" holds the key for n key-downs = n - 1 auto-repeats, one per tick)
//   wheel <x> <y> up|down [n] [MODS]  n real wheel notches over x,y (one per tick) with MODS held
//   move <x> <y>                    click <x> <y> [left|right] (editor-local coordinates, real mouse input)
//   dblclick <x> <y>                (left double-click, e.g. a title bar -> maximize)
//   drag <x1> <y1> <x2> <y2> [right] [hold] [MODS]
//                                   press at x1,y1, move to x2,y2 in 14 steps (one per timer tick, so the app sees
//                                   every move), release; MODS (e.g. ALT or CTRL+ALT) are held during the drag.
//                                   "hold" keeps the button (and MODS) down -> take a shot mid-drag, then
//   release [right] [MODS]          releases them.     Splits: drag across a gap; drag & drop: drag a title bar.
//   wiredrag <node>:<port> -> <node>:<port> [hold]    (while the wiring editor is open) real mouse drag from port to
//                                   port. node: in, sc, out or part of a plugin's title; port: in, sidechain, midiin,
//                                   out, midiout. "-> empty" drops the wire in the canvas' top left corner (for the view
//                                   of one rack). <track>/<node> is a node of another track, e.g. Drums/Pro-Q 4:out.
//   wiremove <node> <dx> <dy> [hold]  drags a node by that many px (in the wiring editor)
//   shot <name.png>                 log <text>                 quit
//   shotnow <name.png>              capture immediately (no 350 ms delay, no re-focus): mid-animation frames
//   fitinfo                         log the fit state of every visible frame
//   wminfo                          log the window manager's placements (frame/cell rects, z, flags)
//   focusinfo                       log who has the keyboard (JUCE's focused component, the Win32 focus window,
//                                   MENUMODE when a lone ALT release put the thread into menu mode)
//   focustrace on|off               log every Win32 keyboard focus change while on
//
// Screenshots and demo.log go to TILERACK_DEMO_OUT (or next to the script).

#include <juce_gui_basics/juce_gui_basics.h>
#include <deque>

class TileRackEditor;

namespace tr
{
class RackSession;
}

namespace tr::ui
{

class DemoScript : private juce::Timer
{
public:
    /** nullptr unless TILERACK_DEMO names a readable file. */
    static std::unique_ptr<DemoScript> createFromEnvironment (TileRackEditor&, RackSession&);

    DemoScript (TileRackEditor&, RackSession&, const juce::File& script, const juce::File& outputDirectory);
    ~DemoScript() override;

private:
    void timerCallback() override;

    enum class Step { next, waitAndRetry, finished };
    Step runLine (const juce::String& line);
    juce::String nextCommand() const;       // command word of the next non-comment line after lineIndex
    void log (const juce::String& text);
    bool takeScreenshot (const juce::String& name);
    /** Real mouse input: press at 'from', move to 'to' in steps, release unless 'hold' (points local to the component). */
    void queueDrag (juce::Component&, juce::Point<int> from, juce::Point<int> to, bool right, bool hold, int mods);
    /** Pixel positions of "wiredrag" / "wiremove" (false: logs what is wrong). */
    bool runWiringDrag (const juce::String& command, const juce::String& args);

    TileRackEditor& editor;
    RackSession& session;
    juce::StringArray lines;
    juce::File outDir;
    juce::File logFile;
    int lineIndex = 0;
    double waitUntilMs = 0.0;
    double retryDeadlineMs = 0.0;
    bool settling = false;
    double settleDeadlineMs = 0.0;
    juce::String pendingShot;
    bool quitRequested = false;
    std::deque<std::function<void()>> inputSteps;   // multi-step real input (drag), one step per tick

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DemoScript)
};

} // namespace tr::ui
