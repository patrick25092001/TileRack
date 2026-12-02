// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "MacroBank.h"

#include <array>
#include <cmath>
#include <limits>

namespace tr::engine
{

namespace
{
    constexpr float noValue = std::numeric_limits<float>::quiet_NaN();
    constexpr float valueEpsilon = 1.0e-6f;

    juce::String macroId (int index)       { return "macro_" + juce::String (index + 1).paddedLeft ('0', 2); }
    juce::String defaultName (int index)   { return "Macro " + juce::String (index + 1); }

    std::uint64_t pack (wm::WindowId window, int parameterIndex) noexcept
    {
        return (std::uint64_t (window) << 32) | std::uint32_t (parameterIndex);
    }

    wm::WindowId unpackWindow (std::uint64_t packed) noexcept  { return (wm::WindowId) (packed >> 32); }
    int unpackParameter (std::uint64_t packed) noexcept        { return (int) (std::uint32_t) (packed & 0xffffffffu); }

    /** A macro parameter whose name follows its mapping. */
    class MacroParameter final : public juce::AudioParameterFloat
    {
    public:
        explicit MacroParameter (int index)
            : juce::AudioParameterFloat (juce::ParameterID { macroId (index), 1 }, defaultName (index),
                                         juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f),
              displayName (defaultName (index))
        {
        }

        juce::String getName (int maximumStringLength) const override
        {
            juce::String current;
            {
                const juce::SpinLock::ScopedLockType sl (nameLock);
                current = displayName;
            }

            return maximumStringLength > 0 ? current.substring (0, maximumStringLength) : current;
        }

        void setDisplayName (const juce::String& newName)
        {
            const juce::SpinLock::ScopedLockType sl (nameLock);
            displayName = newName;
        }

    private:
        mutable juce::SpinLock nameLock;
        juce::String displayName;
    };
}

//==============================================================================
struct MacroBank::Impl : private juce::AsyncUpdater
{
    /** One per hosted instance: hosted parameter changes and gestures (learn + feedback). */
    struct HostListener final : public juce::AudioProcessorListener
    {
        HostListener (Impl& o, wm::WindowId w, juce::AudioPluginInstance* i)
            : owner (o), window (w), instance (i)
        {
            instance->addListener (this);
        }

        void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float value) override
        {
            if (active.load())
                owner.hostedValueChanged (window, index, value);
        }

        void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override
        {
            if (active.load())
                owner.hostedGestureBegan (window, index);
        }

        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}

        Impl& owner;
        const wm::WindowId window;
        juce::AudioPluginInstance* const instance;
        std::atomic<bool> active { true };
    };

    Impl (MacroBank& b, juce::AudioProcessor& o) : bank (b), owner (o)
    {
        for (int i = 0; i < numMacros; ++i)
        {
            auto param = std::make_unique<MacroParameter> (i);
            params[(size_t) i] = param.get();
            owner.addParameter (param.release());
            packed[(size_t) i] = 0;
            lastPushed[(size_t) i] = 0.0f;
            pendingFeedback[(size_t) i] = noValue;
        }
    }

    ~Impl() override
    {
        cancelPendingUpdate();

        // Instances may already be gone (see setEngine), so never touch them here; just silence the listeners.
        for (auto& l : listeners)
            l->active = false;

        for (auto& l : zombies)
            l->active = false;
    }

    static bool isValid (int macro) noexcept  { return macro >= 0 && macro < numMacros; }

    //== mapping (message thread) ==============================================
    int findMacroFor (wm::WindowId window, int parameterIndex) const noexcept
    {
        if (window == wm::kNoWindow || parameterIndex < 0)
            return -1;

        const auto key = pack (window, parameterIndex);

        for (int i = 0; i < numMacros; ++i)
            if (packed[(size_t) i].load (std::memory_order_relaxed) == key)
                return i;

        return -1;
    }

    juce::String pluginNameFor (int macro) const
    {
        const auto& m = mappings[(size_t) macro];

        if (auto* e = engine.load())
            if (auto* p = e->getPlugin (m.window))
                return p->getName();

        return pluginNames[(size_t) macro];
    }

    void updateName (int macro)
    {
        const auto& m = mappings[(size_t) macro];

        if (m.window == wm::kNoWindow)
            params[(size_t) macro]->setDisplayName (defaultName (macro));
        else
            params[(size_t) macro]->setDisplayName ("M" + juce::String (macro + 1) + " " + pluginNameFor (macro) + ": "
                                                    + m.parameterName);
    }

    void notifyHost()
    {
        owner.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withParameterInfoChanged (true));
    }

    void clearMapping (int macro)
    {
        packed[(size_t) macro] = 0;
        mappings[(size_t) macro] = {};
        pluginNames[(size_t) macro] = {};
        pendingFeedback[(size_t) macro] = noValue;
        updateName (macro);
    }

    void setMapping (int macro, const Mapping& m, const juce::String& pluginName)
    {
        mappings[(size_t) macro] = m;
        pluginNames[(size_t) macro] = pluginName;
        packed[(size_t) macro] = m.window != wm::kNoWindow && m.parameterIndex >= 0 ? pack (m.window, m.parameterIndex) : 0;
        updateName (macro);
    }

    bool map (int macro, wm::WindowId window, int parameterIndex)
    {
        if (! isValid (macro))
            return false;

        auto* e = engine.load();
        auto* plugin = e != nullptr ? e->getPlugin (window) : nullptr;

        if (plugin == nullptr)
            return false;

        auto& hostedParams = plugin->getInstance().getParameters();

        if (parameterIndex < 0 || parameterIndex >= hostedParams.size())
            return false;

        auto* hosted = hostedParams[parameterIndex];
        juce::Array<int> changed;

        for (int i = 0; i < numMacros; ++i)
        {
            if (i != macro && mappings[(size_t) i].window == window && mappings[(size_t) i].parameterIndex == parameterIndex)
            {
                clearMapping (i);
                changed.add (i);
            }
        }

        // Take the hosted value first so the audio thread never pushes the macro's old value.
        packed[(size_t) macro] = 0;
        const auto value = hosted->getValue();
        lastPushed[(size_t) macro] = value;
        params[(size_t) macro]->setValueNotifyingHost (value);

        setMapping (macro, { window, parameterIndex, hosted->getName (128) }, plugin->getName());
        attach (window, plugin->getInstance());
        changed.add (macro);

        notifyHost();

        for (auto m : changed)
            if (bank.onMappingChanged != nullptr)
                bank.onMappingChanged (m);

        return true;
    }

    void unmap (int macro)
    {
        if (! isValid (macro) || mappings[(size_t) macro].window == wm::kNoWindow)
            return;

        clearMapping (macro);
        notifyHost();

        if (bank.onMappingChanged != nullptr)
            bank.onMappingChanged (macro);
    }

    void unmapWindow (wm::WindowId window)
    {
        if (window == wm::kNoWindow)
            return;

        juce::Array<int> changed;

        for (int i = 0; i < numMacros; ++i)
        {
            if (mappings[(size_t) i].window == window)
            {
                clearMapping (i);
                changed.add (i);
            }
        }

        detachUnverified (window);

        if (changed.isEmpty())
            return;

        notifyHost();

        for (auto m : changed)
            if (bank.onMappingChanged != nullptr)
                bank.onMappingChanged (m);
    }

    //== listeners (message thread) ============================================
    bool isLive (const HostListener& l) const
    {
        auto* e = engine.load();
        auto* p = e != nullptr ? e->getPlugin (l.window) : nullptr;
        return p != nullptr && &p->getInstance() == l.instance;
    }

    void attach (wm::WindowId window, juce::AudioPluginInstance& instance)
    {
        for (auto& l : listeners)
            if (l->window == window && l->instance == &instance)
                return;

        listeners.push_back (std::make_unique<HostListener> (*this, window, &instance));
    }

    /** Drops listeners whose instance is no longer in the engine. Their instance may already be destroyed, so they are
        deactivated and kept (never touched again) instead of being removed from it. */
    void detachUnverified (wm::WindowId onlyWindow = wm::kNoWindow)
    {
        for (auto it = listeners.begin(); it != listeners.end();)
        {
            auto& l = *it;

            if ((onlyWindow == wm::kNoWindow || l->window == onlyWindow) && ! isLive (*l))
            {
                l->active = false;
                zombies.push_back (std::move (l));
                it = listeners.erase (it);
            }
            else
            {
                ++it;
            }
        }
    }

    void detachAll()
    {
        for (auto& l : listeners)
        {
            if (isLive (*l))
            {
                l->instance->removeListener (l.get());
                l->active = false;
            }
            else
            {
                l->active = false;
                zombies.push_back (std::move (l));
            }
        }

        listeners.clear();
    }

    void pluginsChanged()
    {
        detachUnverified();

        if (auto* e = engine.load())
            for (auto id : e->getPluginIds())
                if (auto* p = e->getPlugin (id))
                    attach (id, p->getInstance());

        for (int i = 0; i < numMacros; ++i)
            if (mappings[(size_t) i].window != wm::kNoWindow)
                updateName (i);
    }

    void setEngine (RackEngine* newEngine)
    {
        if (newEngine == engine.load())
            return;

        detachAll();
        engine = newEngine;
        pluginsChanged();
        notifyHost();
    }

    //== hosted -> macro =======================================================
    void hostedValueChanged (wm::WindowId window, int index, float value)
    {
        if (! juce::MessageManager::existsAndIsCurrentThread())
        {
            // Not the message thread (e.g. a plugin's audio callback): feed back asynchronously, never learn.
            if (const auto m = findMacroFor (window, index); m >= 0)
            {
                pendingFeedback[(size_t) m] = value;
                triggerAsyncUpdate();
            }

            return;
        }

        if (learning)
        {
            completeLearn (window, index);
            return;
        }

        if (const auto m = findMacroFor (window, index); m >= 0)
            applyFeedback (m, value);
    }

    void hostedGestureBegan (wm::WindowId window, int index)
    {
        if (learning && juce::MessageManager::existsAndIsCurrentThread())
            completeLearn (window, index);
    }

    void applyFeedback (int macro, float value)
    {
        // Macro first, lastPushed second. The audio thread's pushLocked can run between the two statements: in this
        // order it sees the new macro value and at worst pushes 'value' (which the hosted parameter already holds).
        // The other way round it would see the OLD macro value next to the new lastPushed and push the old value
        // back into the plugin for one block.
        if (std::abs (params[(size_t) macro]->get() - value) > valueEpsilon)
            params[(size_t) macro]->setValueNotifyingHost (value);

        lastPushed[(size_t) macro] = value;
    }

    void handleAsyncUpdate() override
    {
        for (int i = 0; i < numMacros; ++i)
        {
            const auto v = pendingFeedback[(size_t) i].exchange (noValue);

            if (! std::isnan (v) && packed[(size_t) i].load() != 0)
                applyFeedback (i, v);
        }
    }

    //== learn =================================================================
    int firstFreeMacro() const
    {
        for (int i = 0; i < numMacros; ++i)
            if (mappings[(size_t) i].window == wm::kNoWindow)
                return i;

        return -1;
    }

    void completeLearn (wm::WindowId window, int index)
    {
        auto target = learnTarget.load();

        if (target < 0)
            target = findMacroFor (window, index);

        if (target < 0)
            target = firstFreeMacro();

        if (target < 0)
        {
            learning = false;
            return;
        }

        learning = false;

        if (! map (target, window, index))
            learning = true;   // not a parameter we can map: keep listening
    }

    //== audio thread ==========================================================
    void pushLocked (RackEngine& e) noexcept
    {
        for (int i = 0; i < numMacros; ++i)
        {
            const auto key = packed[(size_t) i].load (std::memory_order_acquire);

            if (key == 0)
                continue;

            const auto v = params[(size_t) i]->get();

            if (std::abs (v - lastPushed[(size_t) i].load (std::memory_order_relaxed)) <= valueEpsilon)
                continue;

            if (auto* plugin = e.findLivePlugin (unpackWindow (key)))
            {
                auto& hostedParams = plugin->getInstance().getParameters();
                const auto index = unpackParameter (key);

                if (index >= 0 && index < hostedParams.size())
                {
                    hostedParams.getUnchecked (index)->setValue (v);
                    lastPushed[(size_t) i] = v;
                }
            }
        }
    }

    void push() noexcept
    {
        if (auto* e = engine.load())
            e->callWithPlanLocked ([] (void* context, RackEngine& locked) { static_cast<Impl*> (context)->pushLocked (locked); },
                                   this);
    }

    //== state =================================================================
    juce::ValueTree toValueTree() const
    {
        juce::ValueTree tree ("MACROS");
        juce::StringArray values;

        for (int i = 0; i < numMacros; ++i)
            values.add (juce::String (params[(size_t) i]->get(), 6));

        tree.setProperty ("values", values.joinIntoString (" "), nullptr);

        for (int i = 0; i < numMacros; ++i)
        {
            const auto& m = mappings[(size_t) i];

            if (m.window == wm::kNoWindow)
                continue;

            juce::ValueTree child ("MAP");
            child.setProperty ("macro", i + 1, nullptr);
            child.setProperty ("window", (juce::int64) m.window, nullptr);
            child.setProperty ("param", m.parameterIndex, nullptr);
            child.setProperty ("name", m.parameterName, nullptr);
            child.setProperty ("plugin", pluginNameFor (i), nullptr);
            tree.appendChild (child, nullptr);
        }

        return tree;
    }

    void fromValueTree (const juce::ValueTree& tree)
    {
        std::array<Mapping, numMacros> before = mappings;
        learning = false;

        for (int i = 0; i < numMacros; ++i)
            clearMapping (i);

        if (tree.isValid())
        {
            juce::StringArray values;
            values.addTokens (tree.getProperty ("values").toString(), " ", {});

            for (int i = 0; i < juce::jmin (numMacros, values.size()); ++i)
            {
                const auto raw = values[i].getFloatValue();
                const auto v = juce::jlimit (0.0f, 1.0f, std::isfinite (raw) ? raw : 0.0f);   // "nan" parses to NaN

                if (std::abs (params[(size_t) i]->get() - v) > valueEpsilon)
                    params[(size_t) i]->setValueNotifyingHost (v);

                lastPushed[(size_t) i] = v;
            }

            for (const auto& child : tree)
            {
                if (! child.hasType ("MAP"))
                    continue;

                const auto macro = (int) child.getProperty ("macro", 0) - 1;
                const auto window = (wm::WindowId) (juce::int64) child.getProperty ("window", 0);
                const auto param = (int) child.getProperty ("param", -1);

                if (! isValid (macro) || window == wm::kNoWindow || param < 0)
                    continue;

                for (int i = 0; i < numMacros; ++i)   // one macro per hosted parameter
                    if (mappings[(size_t) i].window == window && mappings[(size_t) i].parameterIndex == param)
                        clearMapping (i);

                lastPushed[(size_t) macro] = params[(size_t) macro]->get();
                setMapping (macro, { window, param, child.getProperty ("name").toString() },
                            child.getProperty ("plugin").toString());
            }
        }

        pluginsChanged();
        notifyHost();

        for (int i = 0; i < numMacros; ++i)
            if (! (before[(size_t) i] == mappings[(size_t) i]) && bank.onMappingChanged != nullptr)
                bank.onMappingChanged (i);
    }

    //==========================================================================
    MacroBank& bank;
    juce::AudioProcessor& owner;
    std::atomic<RackEngine*> engine { nullptr };

    std::array<MacroParameter*, numMacros> params {};
    std::array<Mapping, numMacros> mappings {};                      // message thread
    std::array<juce::String, numMacros> pluginNames {};              // cached for missing plugins
    std::array<std::atomic<std::uint64_t>, numMacros> packed;       // (window << 32 | index), 0 = unmapped
    std::array<std::atomic<float>, numMacros> lastPushed;
    std::array<std::atomic<float>, numMacros> pendingFeedback;

    std::atomic<bool> learning { false };
    std::atomic<int> learnTarget { -1 };

    std::vector<std::unique_ptr<HostListener>> listeners, zombies;
};

//==============================================================================
MacroBank::MacroBank (juce::AudioProcessor& owner) : impl (std::make_unique<Impl> (*this, owner)) {}
MacroBank::~MacroBank() = default;

void MacroBank::setEngine (RackEngine* engine)  { impl->setEngine (engine); }

MacroBank::Mapping MacroBank::getMapping (int macro) const
{
    return Impl::isValid (macro) ? impl->mappings[(size_t) macro] : Mapping {};
}

bool MacroBank::map (int macro, wm::WindowId window, int parameterIndex)  { return impl->map (macro, window, parameterIndex); }
void MacroBank::unmap (int macro)                                         { impl->unmap (macro); }
void MacroBank::unmapWindow (wm::WindowId window)                         { impl->unmapWindow (window); }

int MacroBank::findMacroFor (wm::WindowId window, int parameterIndex) const
{
    return impl->findMacroFor (window, parameterIndex);
}

void MacroBank::startLearn (int macro)
{
    impl->learnTarget = Impl::isValid (macro) ? macro : -1;
    impl->learning = true;
}

void MacroBank::cancelLearn()                       { impl->learning = false; }
bool MacroBank::isLearning() const noexcept         { return impl->learning.load(); }
int MacroBank::getLearnTarget() const noexcept      { return impl->learnTarget.load(); }
void MacroBank::pluginsChanged()                    { impl->pluginsChanged(); }
void MacroBank::pushToHostedParameters() noexcept   { impl->push(); }
juce::ValueTree MacroBank::toValueTree() const      { return impl->toValueTree(); }
void MacroBank::fromValueTree (const juce::ValueTree& tree)  { impl->fromValueTree (tree); }

juce::AudioProcessorParameter* MacroBank::getParameter (int macro) const
{
    return Impl::isValid (macro) ? impl->params[(size_t) macro] : nullptr;
}

} // namespace tr::engine
