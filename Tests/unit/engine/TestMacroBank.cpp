// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "EngineTestUtils.h"

#include <thread>

using namespace tr::test;
using namespace tr::test::enginetest;
using tr::engine::MacroBank;

namespace
{
    /** An owner processor + engine with two fakes (window 1 "Pro-Q 4" with 4 parameters, window 2 "Comp" with 2). */
    struct MacroRig
    {
        MacroRig()
        {
            engine.addPlugin (1, hostFake ({ .name = "Pro-Q 4", .numParameters = 4 }, &eq));
            engine.addPlugin (2, hostFake ({ .name = "Comp", .numParameters = 2 }, &comp));
            engine.prepare (kRate, 256, 2, 0);
            bank.setEngine (&engine);
            bank.pluginsChanged();
            bank.onMappingChanged = [this] (int m) { changed.add (m); };
        }

        ~MacroRig()
        {
            bank.setEngine (nullptr);
        }

        juce::AudioProcessorParameter& hosted (FakePlugin* fake, int index) { return *fake->getParameters()[index]; }
        float macroValue (int m) const { return bank.getParameter (m)->getValue(); }

        std::unique_ptr<FakePlugin> owner = makeFake ({ .name = "TileRack" });
        RackEngine engine;
        MacroBank bank { *owner };
        FakePlugin* eq = nullptr;
        FakePlugin* comp = nullptr;
        juce::Array<int> changed;
    };
}

//==============================================================================
TEST_CASE ("macros/64 parameters with ids, default names and range")
{
    auto owner = makeFake ({ .name = "Owner" });
    MacroBank bank (*owner);

    REQUIRE (owner->getParameters().size() == MacroBank::numMacros);

    for (int i = 0; i < MacroBank::numMacros; ++i)
    {
        auto* p = bank.getParameter (i);
        REQUIRE (p != nullptr);
        CHECK (p == owner->getParameters()[i]);
        CHECK_EQ (p->getName (100), "Macro " + juce::String (i + 1));
        CHECK_NEAR (p->getValue(), 0.0, 1.0e-9);
        CHECK_NEAR (p->getDefaultValue(), 0.0, 1.0e-9);
    }

    auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*> (bank.getParameter (0));
    REQUIRE (withId != nullptr);
    CHECK_EQ (withId->getParameterID(), juce::String ("macro_01"));
    CHECK_EQ (dynamic_cast<juce::AudioProcessorParameterWithID*> (bank.getParameter (63))->getParameterID(),
              juce::String ("macro_64"));
    CHECK (bank.getParameter (64) == nullptr);
    CHECK (bank.getParameter (-1) == nullptr);
    CHECK_EQ (bank.getMapping (5).window, tr::wm::kNoWindow);
    CHECK (! bank.isLearning());
}

TEST_CASE ("macros/map, names, findMacroFor, unmap")
{
    MacroRig rig;
    rig.hosted (rig.eq, 1).setValue (0.3f);

    REQUIRE (rig.bank.map (2, 1, 1));
    const auto m = rig.bank.getMapping (2);
    CHECK_EQ (m.window, (tr::wm::WindowId) 1);
    CHECK_EQ (m.parameterIndex, 1);
    CHECK_EQ (m.parameterName, juce::String ("Param 2"));
    CHECK_EQ (rig.bank.findMacroFor (1, 1), 2);
    CHECK_EQ (rig.bank.findMacroFor (1, 0), -1);
    CHECK_EQ (rig.bank.findMacroFor (2, 1), -1);
    CHECK_NEAR (rig.macroValue (2), 0.3, 1.0e-6);   // takes the hosted value
    CHECK_EQ (rig.bank.getParameter (2)->getName (100), juce::String ("M3 Pro-Q 4: Param 2"));
    CHECK_EQ (rig.bank.getParameter (2)->getName (8), juce::String ("M3 Pro-Q"));
    CHECK (rig.changed.contains (2));

    rig.changed.clear();
    rig.bank.unmap (2);
    CHECK_EQ (rig.bank.getMapping (2).window, tr::wm::kNoWindow);
    CHECK_EQ (rig.bank.findMacroFor (1, 1), -1);
    CHECK_EQ (rig.bank.getParameter (2)->getName (100), juce::String ("Macro 3"));
    CHECK (rig.changed.contains (2));

    rig.changed.clear();
    rig.bank.unmap (2);   // already unmapped: no notification
    CHECK (rig.changed.isEmpty());
}

TEST_CASE ("macros/mapping replaces existing mappings of the macro and of the parameter")
{
    MacroRig rig;

    REQUIRE (rig.bank.map (0, 1, 0));
    REQUIRE (rig.bank.map (1, 1, 0));   // same hosted parameter -> macro 0 loses it
    CHECK_EQ (rig.bank.getMapping (0).window, tr::wm::kNoWindow);
    CHECK_EQ (rig.bank.findMacroFor (1, 0), 1);

    REQUIRE (rig.bank.map (1, 2, 1));   // macro 1 moves to another parameter
    CHECK_EQ (rig.bank.findMacroFor (1, 0), -1);
    CHECK_EQ (rig.bank.findMacroFor (2, 1), 1);
    CHECK_EQ (rig.bank.getParameter (1)->getName (100), juce::String ("M2 Comp: Param 2"));
}

TEST_CASE ("macros/invalid mappings are rejected")
{
    MacroRig rig;
    CHECK (! rig.bank.map (0, 77, 0));    // unknown window
    CHECK (! rig.bank.map (0, 1, 4));     // parameter index out of range
    CHECK (! rig.bank.map (0, 1, -1));
    CHECK (! rig.bank.map (64, 1, 0));    // macro out of range
    CHECK (! rig.bank.map (-1, 1, 0));
    CHECK_EQ (rig.bank.getMapping (0).window, tr::wm::kNoWindow);

    auto owner = makeFake ({ .name = "NoEngine" });
    MacroBank lonely (*owner);
    CHECK (! lonely.map (0, 1, 0));
    lonely.pushToHostedParameters();       // no engine: nothing to do, no crash
}

TEST_CASE ("macros/pushToHostedParameters moves the hosted value only when the macro changed")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (4, 1, 2));

    rig.bank.getParameter (4)->setValueNotifyingHost (0.8f);
    rig.bank.pushToHostedParameters();
    CHECK_NEAR (rig.hosted (rig.eq, 2).getValue(), 0.8, 1.0e-6);

    // unchanged macro: the hosted parameter keeps a value set elsewhere
    rig.hosted (rig.eq, 2).setValue (0.1f);
    rig.bank.pushToHostedParameters();
    CHECK_NEAR (rig.hosted (rig.eq, 2).getValue(), 0.1, 1.0e-6);

    rig.bank.getParameter (4)->setValueNotifyingHost (0.25f);
    rig.bank.pushToHostedParameters();
    CHECK_NEAR (rig.hosted (rig.eq, 2).getValue(), 0.25, 1.0e-6);

    // unmapped macros push nothing
    rig.bank.getParameter (5)->setValueNotifyingHost (0.9f);
    rig.bank.pushToHostedParameters();
    CHECK_NEAR (rig.hosted (rig.eq, 3).getValue(), 0.5, 1.0e-6);
}

TEST_CASE ("macros/push skips a plugin that left the engine")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (0, 2, 0));

    auto removed = rig.engine.removePlugin (2);
    rig.bank.getParameter (0)->setValueNotifyingHost (0.7f);
    rig.bank.pushToHostedParameters();   // must not touch the removed plugin
    CHECK_NEAR (removed->getInstance().getParameters()[0]->getValue(), 0.5, 1.0e-6);

    removed.reset();
    rig.bank.unmapWindow (2);
    rig.bank.pluginsChanged();
    CHECK_EQ (rig.bank.getMapping (0).window, tr::wm::kNoWindow);
}

TEST_CASE ("macros/hosted value change updates the macro without echo")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (7, 2, 1));

    rig.hosted (rig.comp, 1).setValueNotifyingHost (0.65f);   // the plugin's own UI moved the knob
    CHECK_NEAR (rig.macroValue (7), 0.65, 1.0e-6);

    rig.hosted (rig.comp, 1).setValue (0.2f);
    rig.bank.pushToHostedParameters();   // the macro did not change since the feedback: nothing pushed
    CHECK_NEAR (rig.hosted (rig.comp, 1).getValue(), 0.2, 1.0e-6);

    // unmapped hosted parameters don't move any macro
    rig.hosted (rig.comp, 0).setValueNotifyingHost (0.9f);
    for (int i = 0; i < MacroBank::numMacros; ++i)
        if (i != 7)
            CHECK_NEAR (rig.macroValue (i), 0.0, 1.0e-9);
}

TEST_CASE ("macros/hosted changes from another thread are applied on the message thread")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (3, 1, 3));

    std::thread other ([&rig] { rig.hosted (rig.eq, 3).setValueNotifyingHost (0.42f); });
    other.join();

    CHECK_NEAR (rig.macroValue (3), 0.5, 1.0e-6);   // the map took 0.5; not applied yet
    pumpMessages();
    CHECK_NEAR (rig.macroValue (3), 0.42, 1.0e-6);
}

TEST_CASE ("macros/learn via gesture")
{
    MacroRig rig;
    rig.bank.startLearn (5);
    CHECK (rig.bank.isLearning());
    CHECK_EQ (rig.bank.getLearnTarget(), 5);

    rig.hosted (rig.comp, 0).beginChangeGesture();
    rig.hosted (rig.comp, 0).endChangeGesture();

    CHECK (! rig.bank.isLearning());
    CHECK_EQ (rig.bank.findMacroFor (2, 0), 5);
    CHECK (rig.changed.contains (5));
    CHECK_EQ (rig.bank.getParameter (5)->getName (100), juce::String ("M6 Comp: Param 1"));
}

TEST_CASE ("macros/learn via value change picks the first free macro")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (0, 1, 0));

    rig.bank.startLearn();
    CHECK_EQ (rig.bank.getLearnTarget(), -1);
    rig.hosted (rig.eq, 2).setValueNotifyingHost (0.77f);

    CHECK (! rig.bank.isLearning());
    CHECK_EQ (rig.bank.findMacroFor (1, 2), 1);
    CHECK_NEAR (rig.macroValue (1), 0.77, 1.0e-6);

    // learning an already mapped parameter keeps its macro
    rig.bank.startLearn();
    rig.hosted (rig.eq, 0).setValueNotifyingHost (0.1f);
    CHECK_EQ (rig.bank.findMacroFor (1, 0), 0);
    CHECK_EQ (rig.bank.getMapping (2).window, tr::wm::kNoWindow);
}

TEST_CASE ("macros/learn ignores other threads and can be cancelled")
{
    MacroRig rig;
    rig.bank.startLearn (9);

    std::thread other ([&rig] { rig.hosted (rig.eq, 1).setValueNotifyingHost (0.6f); });
    other.join();
    pumpMessages();

    CHECK (rig.bank.isLearning());
    CHECK_EQ (rig.bank.findMacroFor (1, 1), -1);

    rig.bank.cancelLearn();
    CHECK (! rig.bank.isLearning());
    rig.hosted (rig.eq, 1).beginChangeGesture();
    rig.hosted (rig.eq, 1).endChangeGesture();
    CHECK_EQ (rig.bank.findMacroFor (1, 1), -1);
}

TEST_CASE ("macros/unmapWindow clears every mapping of a closed window")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (0, 1, 0));
    REQUIRE (rig.bank.map (1, 1, 1));
    REQUIRE (rig.bank.map (2, 2, 0));
    rig.changed.clear();

    // the session's close order: the plugin leaves the engine and dies, then the window is unmapped
    auto removed = rig.engine.removePlugin (1);
    removed.reset();
    rig.bank.unmapWindow (1);
    rig.bank.pluginsChanged();

    CHECK_EQ (rig.bank.getMapping (0).window, tr::wm::kNoWindow);
    CHECK_EQ (rig.bank.getMapping (1).window, tr::wm::kNoWindow);
    CHECK_EQ (rig.bank.getMapping (2).window, (tr::wm::WindowId) 2);
    CHECK (rig.changed.contains (0));
    CHECK (rig.changed.contains (1));
    CHECK (! rig.changed.contains (2));
    CHECK_EQ (rig.bank.getParameter (0)->getName (100), juce::String ("Macro 1"));

    // feedback from the remaining plugin still works
    rig.hosted (rig.comp, 0).setValueNotifyingHost (0.33f);
    CHECK_NEAR (rig.macroValue (2), 0.33, 1.0e-6);
}

TEST_CASE ("macros/listeners attach to plugins added later")
{
    MacroRig rig;
    FakePlugin* late = nullptr;
    rig.engine.addPlugin (3, hostFake ({ .name = "Late", .numParameters = 2 }, &late));
    rig.bank.pluginsChanged();

    rig.bank.startLearn (10);
    late->getParameters()[1]->setValueNotifyingHost (0.4f);
    CHECK_EQ (rig.bank.findMacroFor (3, 1), 10);
    CHECK_EQ (rig.bank.getParameter (10)->getName (100), juce::String ("M11 Late: Param 2"));
}

TEST_CASE ("macros/state round trip")
{
    juce::ValueTree saved;
    {
        MacroRig rig;
        REQUIRE (rig.bank.map (0, 1, 2));
        REQUIRE (rig.bank.map (63, 2, 1));
        rig.bank.getParameter (0)->setValueNotifyingHost (0.25f);
        rig.bank.getParameter (40)->setValueNotifyingHost (0.75f);
        saved = rig.bank.toValueTree();
    }

    REQUIRE (saved.isValid());

    MacroRig restored;
    restored.bank.fromValueTree (saved);

    CHECK_EQ (restored.bank.getMapping (0).window, (tr::wm::WindowId) 1);
    CHECK_EQ (restored.bank.getMapping (0).parameterIndex, 2);
    CHECK_EQ (restored.bank.getMapping (0).parameterName, juce::String ("Param 3"));
    CHECK_EQ (restored.bank.getMapping (63).window, (tr::wm::WindowId) 2);
    CHECK_EQ (restored.bank.findMacroFor (2, 1), 63);
    CHECK_NEAR (restored.macroValue (0), 0.25, 1.0e-5);
    CHECK_NEAR (restored.macroValue (40), 0.75, 1.0e-5);
    CHECK_EQ (restored.bank.getParameter (63)->getName (100), juce::String ("M64 Comp: Param 2"));
    CHECK (restored.changed.contains (0));
    CHECK (restored.changed.contains (63));

    // restored mappings are live: feedback and push work
    restored.hosted (restored.comp, 1).setValueNotifyingHost (0.9f);
    CHECK_NEAR (restored.macroValue (63), 0.9, 1.0e-6);
    restored.bank.getParameter (0)->setValueNotifyingHost (0.6f);
    restored.bank.pushToHostedParameters();
    CHECK_NEAR (restored.hosted (restored.eq, 2).getValue(), 0.6, 1.0e-6);

    // a mapping to a window that isn't loaded (missing plugin) survives a round trip with its cached names
    juce::ValueTree tree ("MACROS");
    juce::ValueTree child ("MAP");
    child.setProperty ("macro", 5, nullptr);
    child.setProperty ("window", 42, nullptr);
    child.setProperty ("param", 7, nullptr);
    child.setProperty ("name", "Gain", nullptr);
    child.setProperty ("plugin", "Missing Synth", nullptr);
    tree.appendChild (child, nullptr);
    restored.bank.fromValueTree (tree);

    CHECK_EQ (restored.bank.getMapping (0).window, tr::wm::kNoWindow);
    CHECK_EQ (restored.bank.getMapping (4).window, (tr::wm::WindowId) 42);
    CHECK_EQ (restored.bank.getParameter (4)->getName (100), juce::String ("M5 Missing Synth: Gain"));
    const auto again = restored.bank.toValueTree();
    CHECK_EQ (again.getChildWithProperty ("macro", 5).getProperty ("plugin").toString(), juce::String ("Missing Synth"));

    // garbage never crashes
    restored.bank.fromValueTree (juce::ValueTree ("NONSENSE"));
    restored.bank.fromValueTree ({});
    CHECK_EQ (restored.bank.getMapping (4).window, tr::wm::kNoWindow);
}

TEST_CASE ("macros/setEngine (nullptr) detaches from hosted plugins")
{
    MacroRig rig;
    REQUIRE (rig.bank.map (0, 1, 0));
    rig.bank.setEngine (nullptr);

    rig.hosted (rig.eq, 0).setValueNotifyingHost (0.95f);
    CHECK_LT (rig.macroValue (0), 0.9f);
    CHECK_EQ (rig.bank.findMacroFor (1, 0), 0);   // mappings stay (the session may set the engine again)

    rig.bank.setEngine (&rig.engine);
    rig.hosted (rig.eq, 0).setValueNotifyingHost (0.15f);
    CHECK_NEAR (rig.macroValue (0), 0.15, 1.0e-6);
}
