// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "InputHook.h"
#include "NativeWindowing.h"
#include "../cfg/Config.h"

#if JUCE_WINDOWS
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <windowsx.h>
#endif

#include <algorithm>
#include <vector>

namespace tr::ui
{

#if JUCE_WINDOWS

namespace
{
    bool isKeyDownNow (int vk) noexcept
    {
        return (GetKeyState (vk) & 0x8000) != 0;
    }

    bool isModifierKey (WPARAM vk) noexcept
    {
        switch (vk)
        {
            case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
            case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
            case VK_MENU: case VK_LMENU: case VK_RMENU:
            case VK_LWIN: case VK_RWIN:
            case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
                return true;
            default:
                return false;
        }
    }

    bool isAltKey (WPARAM vk) noexcept
    {
        return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
    }

    /** Message-synchronous modifier state (GetKeyState reflects the input state as of the message being
        processed, which is what a bind should see). */
    int modifiersFromKeyState() noexcept
    {
        int mods = 0;
        if (isKeyDownNow (VK_SHIFT))                                mods |= cfg::modShift;
        if (isKeyDownNow (VK_CONTROL))                              mods |= cfg::modCtrl;
        if (isKeyDownNow (VK_MENU))                                 mods |= cfg::modAlt;
        if (isKeyDownNow (VK_LWIN) || isKeyDownNow (VK_RWIN))      mods |= cfg::modSuper;
        return mods;
    }

    /** Physical screen point -> JUCE logical screen point, i.e. the space of Desktop::getMousePosition(). On
        Windows each Display::scale already includes the global scale factor, and JUCE's own conversion
        (ScalingHelpers::convertPhysicalScreenPointToLogical followed by unscaledScreenPosToScaled) cancels the
        global factor out again, so Displays::physicalToLogical alone is the right mapping. */
    juce::Point<int> physicalToLogical (POINT p)
    {
        return juce::Desktop::getInstance().getDisplays()
                   .physicalToLogical (juce::Point<float> ((float) p.x, (float) p.y)).roundToInt();
    }

    /** Screen position of a mouse message in physical pixels. Client coordinates in lParam are in the target
        window's DPI context; the conversion runs in that context and LogicalToPhysicalPointForPerMonitorDPI then
        undoes any DPI virtualisation of a non per-monitor-aware window (identity for per-monitor-aware ones). */
    POINT physicalScreenPosOf (const MSG& msg, bool lParamIsScreen)
    {
        using GetWindowCtxFn = DPI_AWARENESS_CONTEXT (WINAPI*) (HWND);
        using SetThreadCtxFn = DPI_AWARENESS_CONTEXT (WINAPI*) (DPI_AWARENESS_CONTEXT);
        using GetAwarenessFn = DPI_AWARENESS (WINAPI*) (DPI_AWARENESS_CONTEXT);
        using LogicalToPhysicalFn = BOOL (WINAPI*) (HWND, LPPOINT);

        static const auto user32 = GetModuleHandleW (L"user32.dll");

        const auto load = [] (const char* name) -> void*
        {
            return user32 != nullptr ? reinterpret_cast<void*> (GetProcAddress (user32, name)) : nullptr;
        };

        static const auto getWindowCtx      = reinterpret_cast<GetWindowCtxFn>      (load ("GetWindowDpiAwarenessContext"));
        static const auto setThreadCtx      = reinterpret_cast<SetThreadCtxFn>      (load ("SetThreadDpiAwarenessContext"));
        static const auto getAwareness      = reinterpret_cast<GetAwarenessFn>      (load ("GetAwarenessFromDpiAwarenessContext"));
        static const auto logicalToPhysical = reinterpret_cast<LogicalToPhysicalFn> (load ("LogicalToPhysicalPointForPerMonitorDPI"));

        POINT p { GET_X_LPARAM (msg.lParam), GET_Y_LPARAM (msg.lParam) };

        DPI_AWARENESS_CONTEXT windowCtx = nullptr, previous = nullptr;

        if (getWindowCtx != nullptr && setThreadCtx != nullptr)
            if ((windowCtx = getWindowCtx (msg.hwnd)) != nullptr)
                previous = setThreadCtx (windowCtx);

        if (! lParamIsScreen)
            ClientToScreen (msg.hwnd, &p);

        if (previous != nullptr)
            setThreadCtx (previous);

        const auto windowIsPerMonitorAware = windowCtx != nullptr && getAwareness != nullptr
                                             && getAwareness (windowCtx) == DPI_AWARENESS_PER_MONITOR_AWARE;

        if (! windowIsPerMonitorAware && windowCtx != nullptr && logicalToPhysical != nullptr)
            logicalToPhysical (msg.hwnd, &p);

        return p;
    }

    int buttonForMessage (UINT message) noexcept
    {
        switch (message)
        {
            case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_LBUTTONUP:  return cfg::kKeyMouseLeft;
            case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: case WM_RBUTTONUP:  return cfg::kKeyMouseRight;
            case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK: case WM_MBUTTONUP:  return cfg::kKeyMouseMiddle;
            default: return 0;
        }
    }

    int buttonBit (int button) noexcept
    {
        if (button == cfg::kKeyMouseLeft)    return 1;
        if (button == cfg::kKeyMouseRight)   return 2;
        if (button == cfg::kKeyMouseMiddle)  return 4;
        return 0;
    }
}

//==============================================================================
namespace
{

struct HookClient
{
    HookClient (juce::Component& r, InputHook::Handler& h) : root (r), handler (h) {}

    void* getRootHandle() const
    {
        if (auto* peer = root.getPeer())
            return peer->getNativeHandle();

        return nullptr;
    }

    bool contains (HWND target) const
    {
        return target != nullptr && native::isSameOrDescendant (getRootHandle(), target);
    }

    juce::Component& root;
    InputHook::Handler& handler;
};

//==============================================================================
/** The single message-thread hook shared by every InputHook in this module (all TileRack editors of this DLL). */
class HookRegistry
{
public:
    static HookRegistry& get()
    {
        static HookRegistry instance;
        return instance;
    }

    void add (HookClient* impl)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        roots.push_back (impl);

        if (hook == nullptr)
        {
            hook = SetWindowsHookExW (WH_GETMESSAGE, &HookRegistry::hookProc, nullptr, GetCurrentThreadId());
            jassert (hook != nullptr);
        }
    }

    void remove (HookClient* impl)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        roots.erase (std::remove (roots.begin(), roots.end(), impl), roots.end());

        if (roots.empty() && hook != nullptr)
        {
            UnhookWindowsHookEx (hook);
            hook = nullptr;
            suppressAltUp = false;
            swallowedButtons = 0;
            swallowedKey = 0;
            passedKey = {};
        }
    }

    /** SetWindowsHookEx puts every new hook at the head of the thread's chain, so a hook a hosted plugin installs
        after ours (every JUCE plugin editor has one) sees keys first: a plugin with a focused text field eats
        ALT+2 / ALT+Q before any bind sees them, and a plugin hook calling into ours can be unloaded while our
        handler runs. Re-installing ours puts it back in front. Never from inside a hook callback. */
    void moveToFront()
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (hook == nullptr || hookDepth > 0)
            return;

        // The new hook goes in first: no message is processed in between, so nothing is seen twice or missed.
        if (auto fresh = SetWindowsHookExW (WH_GETMESSAGE, &HookRegistry::hookProc, nullptr, GetCurrentThreadId()))
        {
            UnhookWindowsHookEx (hook);
            hook = fresh;
        }
    }

private:
    HookRegistry() = default;

    ~HookRegistry()
    {
        // Normally every InputHook has gone by now; never leave a hook pointing into an unloaded DLL.
        if (hook != nullptr)
            UnhookWindowsHookEx (hook);
    }

    /** The registered root that contains the message's target window (most recently registered first). */
    HookClient* findRootFor (HWND target) const
    {
        for (auto it = roots.rbegin(); it != roots.rend(); ++it)
            if ((*it)->contains (target))
                return *it;

        return nullptr;
    }

    /** Returns true if the message should be swallowed. */
    bool handle (MSG& msg)
    {
        switch (msg.message)
        {
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN:
            {
                const auto vk = msg.wParam;

                if (isModifierKey (vk))
                {
                    // A fresh ALT press starts a new combo; auto-repeat of a held ALT keeps the pending suppression.
                    if (isAltKey (vk) && (msg.lParam & (1 << 30)) == 0)
                        suppressAltUp = false;

                    return false;
                }

                // JUCE peers (and many plugin views) re-post keys they don't use to their parent window. Such a
                // copy of a key we already offered and let through is passed on without offering it again.
                const auto isForwardedCopy = passedKey.hwnd != nullptr && msg.hwnd != passedKey.hwnd
                                             && msg.message == passedKey.message && msg.wParam == passedKey.wParam
                                             && msg.lParam == passedKey.lParam
                                             && IsChild (msg.hwnd, passedKey.hwnd) != FALSE;
                passedKey = {};

                if (isForwardedCopy)
                {
                    passedKey = { msg.hwnd, msg.message, msg.wParam, msg.lParam };
                    return false;
                }

                const auto isRepeat = (msg.lParam & (1 << 30)) != 0;
                const auto isRepeatOfSwallowed = isRepeat && swallowedKey == (int) vk;
                auto* impl = findRootFor (msg.hwnd);

                if (impl == nullptr)
                    return isRepeatOfSwallowed;

                const auto mods = modifiersFromKeyState();
                const auto handled = impl->handler.hookKeyDown ((int) vk, mods, isRepeat);
                // Auto-repeats of a swallowed press are swallowed too (a plain 'bind' ignores repeats, but letting
                // them through would hand the window a half key stroke, and ALT+key repeats would beep / open the
                // host's menu mnemonics).
                if (! handled && ! isRepeatOfSwallowed)
                {
                    if (! isRepeat)
                        swallowedKey = 0;

                    passedKey = { msg.hwnd, msg.message, msg.wParam, msg.lParam };
                    return false;
                }

                swallowedKey = (int) vk;

                if ((mods & cfg::modAlt) != 0)
                    suppressAltUp = true;

                return true;
            }

            case WM_KEYUP:
            case WM_SYSKEYUP:
            {
                // After a swallowed ALT+key combo, DefWindowProc would see a lone ALT release and enter menu mode
                // (the host's menu bar takes the keyboard). Eat that release.
                if (suppressAltUp && isAltKey (msg.wParam))
                {
                    suppressAltUp = false;
                    return true;
                }

                // The window never saw the press of a swallowed key, so it doesn't get the release either.
                if (swallowedKey != 0 && swallowedKey == (int) msg.wParam)
                {
                    swallowedKey = 0;
                    return true;
                }

                return false;
            }

            case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
            case WM_MBUTTONDOWN: case WM_MBUTTONDBLCLK:
            {
                const auto button = buttonForMessage (msg.message);

                // A fresh press means the release of an earlier swallowed press never came through this thread
                // (released over another process's window: nobody had the capture). Forget it, or the release of
                // this press - wherever it goes - would be eaten and leave a knob / fader / clip drag grabbed.
                swallowedButtons &= ~buttonBit (button);

                auto* impl = findRootFor (msg.hwnd);

                if (impl == nullptr)
                    return false;

                const auto pos = physicalToLogical (physicalScreenPosOf (msg, false));
                const auto mods = modifiersFromKeyState();

                if (! impl->handler.hookMouseDown (button, mods, pos))
                    return false;

                // The window never saw the press, so don't let it see the release either.
                swallowedButtons |= buttonBit (button);

                if ((mods & cfg::modAlt) != 0)
                    suppressAltUp = true;

                return true;
            }

            case WM_LBUTTONUP:
            case WM_RBUTTONUP:
            case WM_MBUTTONUP:
            {
                const auto bit = buttonBit (buttonForMessage (msg.message));

                if ((swallowedButtons & bit) != 0)
                {
                    swallowedButtons &= ~bit;
                    return true;
                }

                return false;
            }

            case WM_MOUSEWHEEL:
            {
                auto* impl = findRootFor (msg.hwnd);

                if (impl == nullptr)
                    return false;

                const auto delta = GET_WHEEL_DELTA_WPARAM (msg.wParam);

                if (delta == 0)
                    return false;

                const auto code = delta > 0 ? cfg::kKeyWheelUp : cfg::kKeyWheelDown;
                const auto pos = physicalToLogical (physicalScreenPosOf (msg, true));
                const auto mods = modifiersFromKeyState();

                if (! impl->handler.hookMouseWheel (code, mods, pos, (int) delta))
                    return false;

                if ((mods & cfg::modAlt) != 0)
                    suppressAltUp = true;

                return true;
            }

            default:
                return false;
        }
    }

    static LRESULT CALLBACK hookProc (int code, WPARAM wParam, LPARAM lParam)
    {
        // Only messages actually being removed from the queue: PM_NOREMOVE peeks would otherwise be seen twice.
        if (code == HC_ACTION && wParam == PM_REMOVE && lParam != 0)
        {
            auto& self = get();
            auto& msg = *reinterpret_cast<MSG*> (lParam);
            const juce::ScopedValueSetter<int> depth (self.hookDepth, self.hookDepth + 1);

            if (self.handle (msg))
            {
                msg.message = WM_NULL;
                msg.wParam = 0;
                msg.lParam = 0;
            }
        }

        // The first argument of CallNextHookEx is ignored on NT; passing nullptr stays valid even if a handler
        // removed the hook (e.g. a bind closed the editor) while we were inside it.
        return CallNextHookEx (nullptr, code, wParam, lParam);
    }

    struct PassedKey
    {
        HWND hwnd = nullptr;
        UINT message = 0;
        WPARAM wParam = 0;
        LPARAM lParam = 0;
    };

    std::vector<HookClient*> roots;
    HHOOK hook = nullptr;
    int hookDepth = 0;              // > 0 while hookProc runs (moveToFront must not unhook then)
    PassedKey passedKey;            // the last key-down offered and let through (see isForwardedCopy)
    bool suppressAltUp = false;
    int swallowedButtons = 0;
    int swallowedKey = 0;
};

} // namespace

struct InputHook::Impl : public HookClient,
                         private juce::Timer
{
    using HookClient::HookClient;

    ~Impl() override
    {
        stopTimer();
    }

    void requestFront()
    {
        passes = 0;
        startTimer (kFirstPassMs);
    }

    void timerCallback() override
    {
        HookRegistry::get().moveToFront();

        if (++passes >= 2)
            stopTimer();
        else
            startTimer (kSecondPassMs);
    }

    // A plugin's view (and with it its hook) is often only attached once its frame is first shown, a few layout
    // ticks after the window was added; the second pass catches the slow ones.
    static constexpr int kFirstPassMs = 250, kSecondPassMs = 1250;
    int passes = 0;
};

//==============================================================================
InputHook::InputHook (juce::Component& root, Handler& handler)
    : impl (std::make_unique<Impl> (root, handler))
{
    HookRegistry::get().add (impl.get());
}

InputHook::~InputHook()
{
    HookRegistry::get().remove (impl.get());
}

void InputHook::bringToFront()
{
    impl->requestFront();
}

int InputHook::getCurrentModifiers()
{
    return modifiersFromKeyState();
}

bool InputHook::isMouseButtonDown (int button)
{
    // GetAsyncKeyState reports PHYSICAL buttons; binds talk about logical ones (swapped for left-handed users).
    const auto swapped = GetSystemMetrics (SM_SWAPBUTTON) != 0;
    int vk = 0;

    if (button == cfg::kKeyMouseLeft)         vk = swapped ? VK_RBUTTON : VK_LBUTTON;
    else if (button == cfg::kKeyMouseRight)   vk = swapped ? VK_LBUTTON : VK_RBUTTON;
    else if (button == cfg::kKeyMouseMiddle)  vk = VK_MBUTTON;
    else                                      return false;

    return (GetAsyncKeyState (vk) & 0x8000) != 0;
}

juce::Point<int> InputHook::getMouseScreenPosition()
{
    return juce::Desktop::getMousePosition();
}

#else

//==============================================================================
struct InputHook::Impl {};

InputHook::InputHook (juce::Component&, Handler&) : impl (std::make_unique<Impl>()) {}
InputHook::~InputHook() = default;
void InputHook::bringToFront() {}

int InputHook::getCurrentModifiers()
{
    const auto m = juce::ModifierKeys::getCurrentModifiersRealtime();
    int mods = 0;
    if (m.isShiftDown())    mods |= cfg::modShift;
    if (m.isCtrlDown())     mods |= cfg::modCtrl;
    if (m.isAltDown())      mods |= cfg::modAlt;
    if (m.isCommandDown())  mods |= cfg::modSuper;
    return mods;
}

bool InputHook::isMouseButtonDown (int button)
{
    const auto m = juce::ModifierKeys::getCurrentModifiersRealtime();

    if (button == cfg::kKeyMouseLeft)    return m.isLeftButtonDown();
    if (button == cfg::kKeyMouseRight)   return m.isRightButtonDown();
    if (button == cfg::kKeyMouseMiddle)  return m.isMiddleButtonDown();
    return false;
}

juce::Point<int> InputHook::getMouseScreenPosition()
{
    return juce::Desktop::getMousePosition();
}

#endif

} // namespace tr::ui
