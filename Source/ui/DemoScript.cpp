// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "DemoScript.h"
#include "FrameContent.h"
#include "NativeWindowing.h"
#include "Overlays.h"
#include "WiringPanel.h"
#include "../PluginEditor.h"
#include "../cfg/KeyNames.h"
#include "../session/RackSession.h"
#include "../wm/WindowManager.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
#endif

#include <vector>

namespace tr::ui
{

namespace
{
    double nowMs()
    {
        return juce::Time::getMillisecondCounterHiRes();
    }

   #if JUCE_WINDOWS
    bool isExtendedKey (int vk)
    {
        switch (vk)
        {
            case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN:
            case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
            case VK_RCONTROL: case VK_RMENU: case VK_DIVIDE: case VK_NUMLOCK:
                return true;
            default:
                return false;
        }
    }

    void pushKey (std::vector<INPUT>& inputs, int vk, bool up)
    {
        INPUT input {};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = (WORD) vk;
        input.ki.wScan = (WORD) MapVirtualKeyW ((UINT) vk, MAPVK_VK_TO_VSC);
        input.ki.dwFlags = (up ? (DWORD) KEYEVENTF_KEYUP : 0u) | (isExtendedKey (vk) ? (DWORD) KEYEVENTF_EXTENDEDKEY : 0u);
        inputs.push_back (input);
    }

    bool sendKeyCombo (int mods, int vk)
    {
        std::vector<int> modifierKeys;

        if ((mods & cfg::modCtrl) != 0)   modifierKeys.push_back (VK_CONTROL);
        if ((mods & cfg::modAlt) != 0)    modifierKeys.push_back (VK_MENU);
        if ((mods & cfg::modShift) != 0)  modifierKeys.push_back (VK_SHIFT);
        if ((mods & cfg::modSuper) != 0)  modifierKeys.push_back (VK_LWIN);

        std::vector<INPUT> inputs;

        for (auto k : modifierKeys)
            pushKey (inputs, k, false);

        pushKey (inputs, vk, false);
        pushKey (inputs, vk, true);

        for (auto it = modifierKeys.rbegin(); it != modifierKeys.rend(); ++it)
            pushKey (inputs, *it, true);

        return SendInput ((UINT) inputs.size(), inputs.data(), sizeof (INPUT)) == (UINT) inputs.size();
    }

    bool sendText (const juce::String& text)
    {
        std::vector<INPUT> inputs;

        for (auto* p = text.toWideCharPointer(); *p != 0; ++p)
        {
            for (const bool up : { false, true })
            {
                INPUT input {};
                input.type = INPUT_KEYBOARD;
                input.ki.wScan = (WORD) *p;
                input.ki.dwFlags = KEYEVENTF_UNICODE | (up ? (DWORD) KEYEVENTF_KEYUP : 0u);
                inputs.push_back (input);
            }
        }

        if (inputs.empty())
            return true;

        return SendInput ((UINT) inputs.size(), inputs.data(), sizeof (INPUT)) == (UINT) inputs.size();
    }

    void moveMouseTo (juce::Point<int> logicalScreenPosition)
    {
        const auto physical = juce::Desktop::getInstance().getDisplays()
                                 .logicalToPhysical (logicalScreenPosition.toFloat()).roundToInt();
        SetCursorPos (physical.x, physical.y);
    }

    void clickMouse (bool rightButton)
    {
        INPUT inputs[2] {};
        inputs[0].type = INPUT_MOUSE;
        inputs[1].type = INPUT_MOUSE;
        inputs[0].mi.dwFlags = rightButton ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
        inputs[1].mi.dwFlags = rightButton ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;
        SendInput (2, inputs, sizeof (INPUT));
    }

    void mouseButton (bool rightButton, bool down)
    {
        INPUT input {};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = rightButton ? (down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP)
                                       : (down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP);
        SendInput (1, &input, sizeof (INPUT));
    }

    std::vector<int> modifierKeysFor (int mods)
    {
        std::vector<int> keys;

        if ((mods & cfg::modCtrl) != 0)   keys.push_back (VK_CONTROL);
        if ((mods & cfg::modAlt) != 0)    keys.push_back (VK_MENU);
        if ((mods & cfg::modShift) != 0)  keys.push_back (VK_SHIFT);
        if ((mods & cfg::modSuper) != 0)  keys.push_back (VK_LWIN);

        return keys;
    }

    bool modifierKeys (int mods, bool down)
    {
        std::vector<INPUT> inputs;
        auto keys = modifierKeysFor (mods);

        if (! down)
            std::reverse (keys.begin(), keys.end());

        for (auto k : keys)
            pushKey (inputs, k, ! down);

        return inputs.empty() || SendInput ((UINT) inputs.size(), inputs.data(), sizeof (INPUT)) == (UINT) inputs.size();
    }

    /** One key transition (a key-down sent while the key is already down is an auto-repeat: bit 30 set). */
    bool sendKey (int vk, bool up)
    {
        std::vector<INPUT> inputs;
        pushKey (inputs, vk, up);
        return SendInput (1, inputs.data(), sizeof (INPUT)) == 1;
    }

    bool sendWheel (int delta)
    {
        INPUT input {};
        input.type = INPUT_MOUSE;
        input.mi.dwFlags = MOUSEEVENTF_WHEEL;
        input.mi.mouseData = (DWORD) delta;
        return SendInput (1, &input, sizeof (INPUT)) == 1;
    }

    // focustrace: the script that logs focus changes, and the WinEvent hook
    DemoScript* tracer = nullptr;
    HWINEVENTHOOK focusHook = nullptr;

    void stopFocusTrace()
    {
        if (focusHook != nullptr)
            UnhookWinEvent (focusHook);

        focusHook = nullptr;
        tracer = nullptr;
    }
   #endif

    /** "ALT+RETURN", "ALT SHIFT+1", "CTRL+ALT+left" -> (mods, key code). */
    bool parseCombo (const juce::String& text, int& mods, int& keyCode)
    {
        auto tokens = juce::StringArray::fromTokens (text.replaceCharacter ('+', ' '), " ", {});
        tokens.removeEmptyStrings();

        if (tokens.isEmpty())
            return false;

        keyCode = cfg::parseKeyName (tokens[tokens.size() - 1]);
        tokens.remove (tokens.size() - 1);

        bool ok = true;
        mods = cfg::parseModifiers (tokens.joinIntoString (" "), ok);
        return ok && keyCode != 0;
    }

    bool hasExactPlugin (catalog::PluginCatalog& catalog, const juce::String& name)
    {
        for (const auto& d : catalog.getPlugins())
            if (d.name.equalsIgnoreCase (name) || (d.manufacturerName + " " + d.name).equalsIgnoreCase (name))
                return true;

        return false;
    }
}

//==============================================================================
std::unique_ptr<DemoScript> DemoScript::createFromEnvironment (TileRackEditor& editor, RackSession& session)
{
    const auto scriptPath = juce::SystemStats::getEnvironmentVariable ("TILERACK_DEMO", {});

    if (scriptPath.isEmpty() || ! juce::File::isAbsolutePath (scriptPath))
        return {};

    const juce::File script (scriptPath);

    if (! script.existsAsFile())
        return {};

    const auto outPath = juce::SystemStats::getEnvironmentVariable ("TILERACK_DEMO_OUT", {});
    const auto outDir = (outPath.isNotEmpty() && juce::File::isAbsolutePath (outPath)) ? juce::File (outPath)
                                                                                        : script.getParentDirectory();

    return std::make_unique<DemoScript> (editor, session, script, outDir);
}

DemoScript::DemoScript (TileRackEditor& e, RackSession& s, const juce::File& script, const juce::File& outputDirectory)
    : editor (e), session (s), outDir (outputDirectory)
{
    outDir.createDirectory();
    logFile = outDir.getChildFile ("demo.log");
    logFile.deleteFile();

    lines = juce::StringArray::fromLines (script.loadFileAsString());
    log ("demo script " + script.getFullPathName() + " (" + juce::String (lines.size()) + " lines)");

    // Fit decisions of the plugin frames go to demo.log too (diagnosing editors that don't fit their tiles).
    FrameContent::fitTrace = [this] (const juce::String& text) { log ("  fit: " + text); };

    // Give the window time to appear and the hosted editors to settle before the first command.
    waitUntilMs = nowMs() + 1500.0;
    startTimer (10);    // fine-grained, so "wait" + "shotnow" can catch mid-animation frames
}

DemoScript::~DemoScript()
{
   #if JUCE_WINDOWS
    if (tracer == this)
        stopFocusTrace();
   #endif

    FrameContent::fitTrace = nullptr;
    stopTimer();
}

void DemoScript::log (const juce::String& text)
{
    static const auto start = nowMs();
    logFile.appendText ("[" + juce::String ((nowMs() - start) / 1000.0, 2) + " s] " + text + "\n", false, false, "\n");
}

bool DemoScript::takeScreenshot (const juce::String& name)
{
    const auto image = native::captureWindowOnScreen (editor);

    if (! image.isValid())
    {
        log ("ERROR screenshot failed: " + name);
        return false;
    }

    auto file = outDir.getChildFile (name.endsWithIgnoreCase (".png") ? name : name + ".png");
    file.deleteFile();

    juce::FileOutputStream stream (file);
    juce::PNGImageFormat png;

    if (stream.openedOk() && png.writeImageToStream (image, stream))
    {
        log ("shot " + file.getFileName() + " (" + juce::String (image.getWidth()) + "x" + juce::String (image.getHeight()) + ")");
        return true;
    }

    log ("ERROR could not write " + file.getFullPathName());
    return false;
}

void DemoScript::timerCallback()
{
    const auto now = nowMs();

    if (now < waitUntilMs)
        return;

    // Multi-step real input (drag): one step per tick so the app processes every event in between.
    if (! inputSteps.empty())
    {
        auto step = std::move (inputSteps.front());
        inputSteps.pop_front();
        step();
        waitUntilMs = nowMs() + (inputSteps.empty() ? 250.0 : 15.0);
        return;
    }

    if (lineIndex == 0 && ! quitRequested)
    {
        if (auto* top = editor.getTopLevelComponent())
            top->setAlwaysOnTop (true);

        native::bringToForeground (editor);
    }

    if (settling)
    {
        if (editor.getDesktop().isAnimating() && now < settleDeadlineMs)
            return;

        settling = false;
        waitUntilMs = now + 150.0;
        return;
    }

    if (pendingShot.isNotEmpty())
    {
        takeScreenshot (pendingShot);
        pendingShot = {};
    }

    for (int guard = 0; guard < 64 && lineIndex < lines.size(); ++guard)
    {
        const auto step = runLine (lines[lineIndex]);

        if (step == Step::waitAndRetry)
            return;

        ++lineIndex;

        if (step == Step::finished)
        {
            stopTimer();
            return;
        }

        if (waitUntilMs > nowMs() || settling || pendingShot.isNotEmpty())
            return;
    }

    if (lineIndex >= lines.size())
    {
        log ("script finished");
        stopTimer();
    }
}

juce::String DemoScript::nextCommand() const
{
    for (int i = lineIndex + 1; i < lines.size(); ++i)
    {
        const auto line = lines[i].trim();

        if (line.isNotEmpty() && ! line.startsWithChar ('#'))
            return line.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
    }

    return {};
}

void DemoScript::queueDrag (juce::Component& component, juce::Point<int> from, juce::Point<int> to, bool right, bool hold, int mods)
{
   #if JUCE_WINDOWS
    constexpr int steps = 14;

    const auto moveTo = [safe = juce::Component::SafePointer<juce::Component> (&component)] (juce::Point<int> p)
    {
        if (safe != nullptr)
            moveMouseTo (safe->localPointToGlobal (p));
    };

    inputSteps.push_back ([moveTo, from, mods] { modifierKeys (mods, true); moveTo (from); });
    inputSteps.push_back ([right] { mouseButton (right, true); });

    for (int i = 1; i <= steps; ++i)
        inputSteps.push_back ([moveTo, p = from + (to - from) * i / steps] { moveTo (p); });

    inputSteps.push_back ([moveTo, to] { moveTo (to); });

    if (! hold)
    {
        inputSteps.push_back ([right] { mouseButton (right, false); });
        inputSteps.push_back ([mods] { modifierKeys (mods, false); });
    }
   #else
    juce::ignoreUnused (component, from, to, right, hold, mods);
   #endif
}

bool DemoScript::runWiringDrag (const juce::String& command, const juce::String& args)
{
    using namespace wiring;

    const auto fail = [&] (const juce::String& why)
    {
        log ("ERROR " + command + " " + args + ": " + why);
        return false;
    };

    auto* panel = dynamic_cast<WiringPanelProbe*> (editor.getOverlayHost().getPanel());

    if (panel == nullptr)
        return fail ("the wiring editor isn't open");

    const auto findNode = [&] (const juce::String& name) -> std::optional<NodeRef>
    {
        if (const auto ref = engine::parseNodeRef (name))
            return ref;

        // "Drums/Pro-Q 4", "Drums/out": a node of another track
        if (const auto track = name.upToFirstOccurrenceOf ("/", false, false); track != name)
            for (auto& rack : session.getLinkedRacks())
                if (! rack.isSelf && rack.name.equalsIgnoreCase (track.trim()))
                {
                    const auto rest = name.fromFirstOccurrenceOf ("/", false, false).trim();

                    if (const auto ref = engine::parseNodeRef (rest); ref.has_value() && ! ref->isRemote())
                        return NodeRef::remote (rack.id, *ref);

                    for (auto& n : rack.nodes)
                        if (n.name.containsIgnoreCase (rest))
                            return NodeRef::remote (rack.id, n.ref);
                }

        for (auto id : session.getWindowManager().getWindowIds())
            if (session.getWindowTitle (id).containsIgnoreCase (name))
                return NodeRef::plugin (id);

        return std::nullopt;
    };

    const auto hold = args.endsWithIgnoreCase (" hold");
    const auto text = hold ? args.dropLastCharacters (5).trim() : args.trim();

    if (command == "wiremove")
    {
        const auto parts = juce::StringArray::fromTokens (text, " ", {});

        if (parts.size() < 3)
            return fail ("expected <node> <dx> <dy>");

        const auto node = findNode (parts.joinIntoString (" ", 0, parts.size() - 2));
        const auto bounds = node.has_value() ? panel->getNodeBounds (*node) : std::nullopt;

        if (! bounds.has_value())
            return fail ("no such node");

        // Right of the middle: neither a port nor the bypass button.
        const auto from = bounds->getRelativePoint (0.6f, 0.6f).roundToInt();
        queueDrag (panel->getCanvas(), from, from + juce::Point<int> (parts[parts.size() - 2].getIntValue(), parts[parts.size() - 1].getIntValue()),
                   false, hold, 0);
        return true;
    }

    const auto findPort = [&] (const juce::String& where) -> std::optional<juce::Point<int>>
    {
        if (where == "empty")
            return juce::Point<int> (30, 30);

        const auto node = findNode (where.upToLastOccurrenceOf (":", false, false).trim());
        const auto name = where.fromLastOccurrenceOf (":", false, false).trim().toLowerCase();
        const auto port = name == "in" ? Port::audioIn : name == "sidechain" ? Port::sidechainIn : name == "midiin" ? Port::midiIn
                        : name == "midiout" ? Port::midiOut : Port::audioOut;
        const auto centre = node.has_value() ? panel->getPortCentre ({ *node, port }) : std::nullopt;
        return centre.has_value() ? std::optional (centre->roundToInt()) : std::nullopt;
    };

    const auto from = findPort (text.upToFirstOccurrenceOf ("->", false, false).trim());
    const auto to = findPort (text.fromFirstOccurrenceOf ("->", false, false).trim());

    if (! from.has_value() || ! to.has_value())
        return fail ("no such port");

    queueDrag (panel->getCanvas(), *from, *to, false, hold, 0);
    return true;
}

DemoScript::Step DemoScript::runLine (const juce::String& rawLine)
{
    const auto line = rawLine.trim();

    if (line.isEmpty() || line.startsWithChar ('#'))
        return Step::next;

    const auto command = line.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
    const auto rest = line.fromFirstOccurrenceOf (" ", false, false).trim();
    const auto now = nowMs();

    if (command == "reset")
    {
        session.closeAllWindows();
        log ("reset");
        waitUntilMs = now + 300.0;
        return Step::next;
    }

    if (command == "load" || command == "loadfloat")
    {
        auto& catalog = session.getCatalog();
        const auto status = catalog.getScanStatus();

        if (! hasExactPlugin (catalog, rest))
        {
            if (retryDeadlineMs == 0.0)
            {
                retryDeadlineMs = now + 240000.0;

                if (! status.scanning && ! catalog.hasEverScanned())
                    catalog.startScan();

                log ("waiting for the catalog to know '" + rest + "'");
            }

            const bool mayStillAppear = status.scanning || ! catalog.hasEverScanned();

            if (mayStillAppear && now < retryDeadlineMs)
            {
                waitUntilMs = now + 500.0;
                return Step::waitAndRetry;
            }
        }

        retryDeadlineMs = 0.0;
        const auto ok = session.dispatch (command, rest);
        log (command + " " + rest + (ok ? "" : "  -> not handled"));

        // As for dispatch: a following "wait" / "shotnow" catches the popin itself.
        const auto next = nextCommand();
        waitUntilMs = nowMs() + ((next == "wait" || next == "shotnow") ? 0.0 : 400.0);
        return Step::next;
    }

    if (command == "dispatch")
    {
        const auto dispatcher = rest.upToFirstOccurrenceOf (" ", false, false);
        const auto args = rest.fromFirstOccurrenceOf (" ", false, false).trim();
        const auto ok = editor.runDispatcher (dispatcher, args);
        log ("dispatch " + rest + (ok ? "" : "  -> not handled"));

        // A following "wait" / "shotnow" times a mid-animation frame itself: no implicit pause in between.
        const auto next = nextCommand();
        waitUntilMs = (next == "wait" || next == "shotnow") ? now : now + 120.0;
        return Step::next;
    }

    if (command == "wait")
    {
        waitUntilMs = now + juce::jlimit (0.0, 600000.0, rest.getDoubleValue());
        return Step::next;
    }

    if (command == "settle")
    {
        settling = true;
        settleDeadlineMs = now + 3000.0;
        waitUntilMs = now + 50.0;
        return Step::next;
    }

    if (command == "size")
    {
        const auto parts = juce::StringArray::fromTokens (rest, " x,", {});
        const auto w = parts[0].getIntValue(), h = parts[1].getIntValue();

        if (w > 0 && h > 0)
        {
            editor.setSize (w, h);
            log ("size " + juce::String (w) + "x" + juce::String (h));
        }
        else
        {
            log ("ERROR bad size: " + rest);
        }

        waitUntilMs = now + 600.0;
        return Step::next;
    }

    if (command == "overlay")
    {
        const auto name = rest.upToFirstOccurrenceOf (" ", false, false).toLowerCase();
        const auto argument = rest.fromFirstOccurrenceOf (" ", false, false).trim();

        if (name == "close")
            editor.closeOverlay();
        else
            editor.openOverlay (name, argument);

        log ("overlay " + rest);
        waitUntilMs = now + 400.0;
        return Step::next;
    }

    if (command == "drag")
    {
       #if JUCE_WINDOWS
        // drag x1 y1 x2 y2 [right] [MODS]  - press at (x1, y1), move there in steps, release (real input).
        auto parts = juce::StringArray::fromTokens (rest, " ,", {});
        parts.removeEmptyStrings();

        if (parts.size() < 4)
        {
            log ("ERROR bad drag: " + rest);
            return Step::next;
        }

        const juce::Point<int> from (parts[0].getIntValue(), parts[1].getIntValue());
        const juce::Point<int> to (parts[2].getIntValue(), parts[3].getIntValue());
        auto right = false, hold = false;
        auto mods = 0;

        for (int i = 4; i < parts.size(); ++i)
        {
            if (parts[i].equalsIgnoreCase ("right"))
            {
                right = true;
            }
            else if (parts[i].equalsIgnoreCase ("hold"))
            {
                hold = true;
            }
            else
            {
                auto ok = true;
                mods |= cfg::parseModifiers (parts[i].replaceCharacter ('+', ' '), ok);
            }
        }

        queueDrag (editor, from, to, right, hold, mods);
        log ("drag " + rest);
       #else
        log ("ignored on this platform: " + line);
       #endif

        waitUntilMs = now + 50.0;
        return Step::next;
    }

    if (command == "wiredrag" || command == "wiremove")
    {
        if (runWiringDrag (command, rest))
            log (line);

        waitUntilMs = now + 50.0;
        return Step::next;
    }

    if (command == "wheel")
    {
       #if JUCE_WINDOWS
        // wheel x y up|down [notches] [MODS]  - real wheel notches over (x, y), modifiers held, one notch per tick.
        auto parts = juce::StringArray::fromTokens (rest, " ,", {});
        parts.removeEmptyStrings();

        if (parts.size() < 3)
        {
            log ("ERROR bad wheel: " + rest);
            return Step::next;
        }

        const juce::Point<int> at (parts[0].getIntValue(), parts[1].getIntValue());
        const auto delta = parts[2].equalsIgnoreCase ("down") ? -WHEEL_DELTA : WHEEL_DELTA;
        auto notches = 1, mods = 0;

        for (int i = 3; i < parts.size(); ++i)
        {
            if (parts[i].containsOnly ("0123456789"))
            {
                notches = juce::jlimit (1, 50, parts[i].getIntValue());
            }
            else
            {
                auto ok = true;
                mods |= cfg::parseModifiers (parts[i].replaceCharacter ('+', ' '), ok);
            }
        }

        auto* ed = &editor;
        inputSteps.push_back ([this, ed, at, mods]
        {
            moveMouseTo (ed->localPointToGlobal (at));
            if (! modifierKeys (mods, true)) log ("ERROR SendInput failed (modifiers down)");
        });

        for (int i = 0; i < notches; ++i)
            inputSteps.push_back ([this, delta] { if (! sendWheel (delta)) log ("ERROR SendInput failed (wheel)"); });

        inputSteps.push_back ([this, mods] { if (! modifierKeys (mods, false)) log ("ERROR SendInput failed (modifiers up)"); });
        log ("wheel " + rest);
       #else
        log ("ignored on this platform: " + line);
       #endif

        waitUntilMs = now + 20.0;
        return Step::next;
    }

    if (command == "release")
    {
       #if JUCE_WINDOWS
        // release [right] [MODS]  - ends a "drag ... hold".
        auto parts = juce::StringArray::fromTokens (rest, " ,", {});
        parts.removeEmptyStrings();
        auto right = false;
        auto mods = 0;

        for (const auto& p : parts)
        {
            auto ok = true;

            if (p.equalsIgnoreCase ("right"))
                right = true;
            else
                mods |= cfg::parseModifiers (p.replaceCharacter ('+', ' '), ok);
        }

        mouseButton (right, false);
        modifierKeys (mods, false);
        log ("release " + rest);
       #endif
        waitUntilMs = now + 250.0;
        return Step::next;
    }

    if (command == "dblclick")
    {
       #if JUCE_WINDOWS
        const auto parts = juce::StringArray::fromTokens (rest, " ,", {});
        const juce::Point<int> p (parts[0].getIntValue(), parts[1].getIntValue());
        moveMouseTo (editor.localPointToGlobal (p));
        clickMouse (false);
        clickMouse (false);
        log ("dblclick " + rest);
       #endif
        waitUntilMs = now + 250.0;
        return Step::next;
    }

    if (command == "shotnow")
    {
        log ("capture " + rest);    // the capture time (the "shot" line is logged after encoding)
        takeScreenshot (rest.isNotEmpty() ? rest : ("shot-" + juce::String (lineIndex)));
        return Step::next;
    }

    if (command == "key" || command == "type" || command == "move" || command == "click")
    {
       #if JUCE_WINDOWS
        if (command == "key")
        {
            int mods = 0, keyCode = 0;

            // key <combo> repeat <n>: hold the key for n key-downs (n - 1 auto-repeats), one per tick
            auto combo = rest;
            auto repeats = 1;

            if (rest.containsIgnoreCase (" repeat "))
            {
                combo = rest.upToFirstOccurrenceOf (" repeat ", false, true).trim();
                repeats = juce::jlimit (1, 100, rest.fromFirstOccurrenceOf (" repeat ", false, true).getIntValue());
            }

            if (parseCombo (combo, mods, keyCode) && keyCode < 0x10000 && repeats > 1)
            {
                inputSteps.push_back ([this, mods] { if (! modifierKeys (mods, true)) log ("ERROR SendInput failed (modifiers down)"); });

                for (int i = 0; i < repeats; ++i)
                    inputSteps.push_back ([this, keyCode] { if (! sendKey (keyCode, false)) log ("ERROR SendInput failed (key down)"); });

                inputSteps.push_back ([this, keyCode] { if (! sendKey (keyCode, true)) log ("ERROR SendInput failed (key up)"); });
                inputSteps.push_back ([this, mods] { if (! modifierKeys (mods, false)) log ("ERROR SendInput failed (modifiers up)"); });
                log ("key " + rest);
                waitUntilMs = now + 20.0;
                return Step::next;
            }

            if (parseCombo (combo, mods, keyCode) && keyCode < 0x10000)
            {
                if (mods == 0)
                {
                    log ("key " + rest + (sendKeyCombo (0, keyCode) ? "" : "  -> SendInput failed"));
                }
                else
                {
                    // Like a person: hold the modifiers, press the key, let go. Injecting everything in one batch
                    // releases the modifiers before the app handles the key, and JUCE reads them with
                    // GetAsyncKeyState, so Ctrl+Z would reach the focused component as a plain "Z".
                    inputSteps.push_back ([this, mods] { if (! modifierKeys (mods, true)) log ("ERROR SendInput failed (modifiers down)"); });
                    inputSteps.push_back ([this, keyCode] { if (! sendKeyCombo (0, keyCode)) log ("ERROR SendInput failed (key)"); });
                    inputSteps.push_back ([this, mods] { if (! modifierKeys (mods, false)) log ("ERROR SendInput failed (modifiers up)"); });
                    log ("key " + rest);
                    waitUntilMs = now + 20.0;       // the steps run one per tick; 250 ms pause after the last
                    return Step::next;
                }
            }
            else
            {
                log ("ERROR bad key combo: " + rest);
            }
        }
        else if (command == "type")
        {
            log ("type " + rest + (sendText (rest) ? "" : "  -> SendInput failed"));
        }
        else
        {
            const auto parts = juce::StringArray::fromTokens (rest, " ,", {});
            const auto local = juce::Point<int> (parts[0].getIntValue(), parts[1].getIntValue());
            moveMouseTo (editor.localPointToGlobal (local));

            if (command == "click")
                clickMouse (parts[2].equalsIgnoreCase ("right"));

            log (command + " " + rest);
        }
       #else
        log ("ignored on this platform: " + line);
       #endif

        waitUntilMs = now + 250.0;
        return Step::next;
    }

    if (command == "shot")
    {
        native::bringToForeground (editor);
        pendingShot = rest.isNotEmpty() ? rest : ("shot-" + juce::String (lineIndex));
        waitUntilMs = now + 350.0;
        return Step::next;
    }

    if (command == "log")
    {
        log (rest);
        return Step::next;
    }

    if (command == "fitinfo")
    {
        // The frame contents live in their own desktop windows (EmbeddedSurface).
        auto& desktop = juce::Desktop::getInstance();

        for (int i = 0; i < desktop.getNumComponents(); ++i)
            if (auto* content = dynamic_cast<FrameContent*> (desktop.getComponent (i)))
                if (content->isShowing())
                    log ("fit " + content->describeFit());

        return Step::next;
    }

   #if JUCE_WINDOWS
    if (command == "focustrace")
    {
        // focustrace on|off: logs every Win32 keyboard focus change of this thread (EVENT_OBJECT_FOCUS), in order.
        stopFocusTrace();

        if (rest.equalsIgnoreCase ("on"))
        {
            tracer = this;
            focusHook = SetWinEventHook (EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS, nullptr,
                                         [] (HWINEVENTHOOK, DWORD, HWND h, LONG idObject, LONG, DWORD, DWORD)
                                         {
                                             if (tracer == nullptr || idObject != OBJID_CLIENT)
                                                 return;

                                             wchar_t cls[128] {};
                                             GetClassNameW (h, cls, 127);
                                             juce::String name;

                                             for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
                                                 if (auto* p = juce::ComponentPeer::getPeer (i); p != nullptr && p->getNativeHandle() == (void*) h)
                                                     name = juce::String (typeid (p->getComponent()).name()).fromLastOccurrenceOf ("::", false, false);

                                             tracer->log ("  focus -> " + juce::String (cls) + (name.isNotEmpty() ? " (" + name + ")" : juce::String()));
                                         },
                                         GetCurrentProcessId(), GetCurrentThreadId(), WINEVENT_OUTOFCONTEXT);
        }

        log ("focustrace " + rest);
        return Step::next;
    }
   #endif

    if (command == "focusinfo")
    {
        // Who gets the keyboard: JUCE's focused component and the Win32 focus window (diagnosing panels that stop
        // reacting to keys).
        auto* focused = juce::Component::getCurrentlyFocusedComponent();
        juce::String text = "focusinfo juce=";

        if (focused != nullptr)
        {
            text << juce::String (typeid (*focused).name()).fromLastOccurrenceOf ("::", false, false);

            if (auto* top = focused->getTopLevelComponent(); top != nullptr && top != focused)
                text << " in " << juce::String (typeid (*top).name()).fromLastOccurrenceOf ("::", false, false);
        }
        else
        {
            text << "none";
        }

       #if JUCE_WINDOWS
        const auto describe = [] (HWND h) -> juce::String
        {
            if (h == nullptr)
                return "none";

            wchar_t cls[128] {};
            GetClassNameW (h, cls, 127);
            auto* peer = [h]() -> juce::ComponentPeer*
            {
                for (int i = 0; i < juce::ComponentPeer::getNumPeers(); ++i)
                    if (auto* p = juce::ComponentPeer::getPeer (i); p != nullptr && p->getNativeHandle() == (void*) h)
                        return p;

                return nullptr;
            }();

            return juce::String (cls) + (peer != nullptr ? " (" + juce::String (typeid (peer->getComponent()).name())
                                                                      .fromLastOccurrenceOf ("::", false, false) + ")"
                                                         : juce::String());
        };

        text << " win32=" << describe (GetFocus()) << " active=" << describe (GetActiveWindow());

        // A lone ALT release reaching DefWindowProc puts the thread into (system) menu mode: the next key goes to the
        // menu instead of the focused window.
        GUITHREADINFO info {};
        info.cbSize = sizeof (info);

        if (GetGUIThreadInfo (GetCurrentThreadId(), &info))
            text << ((info.flags & (GUI_INMENUMODE | GUI_SYSTEMMENUMODE | GUI_POPUPMENUMODE)) != 0 ? " MENUMODE" : " nomenu");
       #endif

        log (text);
        return Step::next;
    }

    if (command == "wminfo")
    {
        // Logs every placement of the window manager (verifying gaps, borders, z-order and visibility numerically).
        auto& wmRef = session.getWindowManager();
        const auto rectText = [] (wm::Rect r) { return r.toString().replace (" ", ","); };
        log ("wminfo ws=" + juce::String (wmRef.getActiveWorkspace()) + (wmRef.isSpecialVisible() ? " special" : "")
             + " focused=" + juce::String ((int) wmRef.getFocusedWindow()));

        for (const auto& p : wmRef.computePlacements())
        {
            const auto* w = wmRef.getWindow (p.id);
            log ("  id=" + juce::String ((int) p.id) + " " + (w != nullptr ? w->title.quoted() : juce::String ("?"))
                 + (p.visible ? " visible" : " hidden") + " ws=" + juce::String (p.workspace)
                 + " frame=" + rectText (p.frame) + " cell=" + rectText (p.cell) + " z=" + juce::String (p.zOrder)
                 + (p.focused ? " focused" : "") + (p.floating ? " floating" : "") + (p.pseudo ? " pseudo" : "")
                 + (p.fullscreen != wm::FullscreenMode::none ? " fs=" + juce::String ((int) p.fullscreen) : juce::String())
                 + (p.drawBorder ? "" : " noborder")
                 + (p.groupMembers.empty() ? juce::String() : " group=" + juce::String ((int) p.groupMembers.size())
                                                              + "/" + juce::String (p.groupActive)));
        }

        return Step::next;
    }

    if (command == "quit")
    {
        log ("quit");
        quitRequested = true;

        if (auto* top = editor.getTopLevelComponent())
            top->setAlwaysOnTop (false);

        if (juce::JUCEApplicationBase::getInstance() != nullptr)
            juce::JUCEApplicationBase::quit();

        return Step::finished;
    }

    log ("unknown command: " + line);
    return Step::next;
}

} // namespace tr::ui
