// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionTestUtils.h"

using namespace tr::test;
using namespace tr::test::sessiontest;

namespace
{
    using Order = std::vector<WindowId>;

    /** Builds a session with three plugins (Beta, Alpha, Gamma -> windows 1, 2, 3) and returns its state. */
    juce::MemoryBlock makeThreePluginState()
    {
        Rig rig;
        const auto b = rig.load ("Beta");
        const auto a = rig.load ("Alpha");
        rig.load ("Gamma");

        rig.fake (a)->customState = "alpha keeps this";
        rig.session->getPlugin (a)->setBypassed (true);
        rig.session->getPlugin (a)->setMix (0.4f);
        rig.session->getPlugin (a)->setGainDb (-2.0f);
        rig.fake (b)->customState = "beta";
        return rig.state();
    }
}

//==============================================================================
TEST_CASE ("session/state: root attributes and structure")
{
    Rig rig;
    rig.load ("Alpha");
    rig.session->setEditorSize ({ 1500, 850 });
    rig.session->dispatch ("routing", "workspaces");

    const auto xml = stateXml (rig.state());
    REQUIRE (xml != nullptr);
    CHECK (xml->hasTagName ("TILERACK"));
    CHECK_EQ (xml->getIntAttribute ("version"), 1);
    CHECK_EQ (xml->getStringAttribute ("variant"), juce::String ("fx"));
    CHECK_EQ (xml->getIntAttribute ("editorW"), 1500);
    CHECK_EQ (xml->getIntAttribute ("editorH"), 850);
    CHECK_EQ (xml->getStringAttribute ("routing"), juce::String ("workspaces"));
    CHECK (xml->getChildByName ("WM") != nullptr);
    REQUIRE (xml->getChildByName ("CHAIN") != nullptr);
    CHECK_EQ (xml->getChildByName ("CHAIN")->getStringAttribute ("order"), juce::String ("1"));

    auto* p = findPluginElement (*xml, 1);
    REQUIRE (p != nullptr);
    CHECK (p->hasAttribute ("bypass"));
    CHECK (p->hasAttribute ("mix"));
    CHECK (p->hasAttribute ("gain"));
    CHECK (p->getChildByName ("PLUGIN") != nullptr);
    REQUIRE (p->getChildByName ("STATE") != nullptr);
    CHECK (p->getChildByName ("STATE")->getAllSubText().isNotEmpty());

    Rig instrumentRig ({ .instrument = true });
    CHECK (instrumentRig.session->isInstrumentVariant());
    const auto ixml = stateXml (instrumentRig.state());
    REQUIRE (ixml != nullptr);
    CHECK_EQ (ixml->getStringAttribute ("variant"), juce::String ("instrument"));
}

TEST_CASE ("session/state round trip: plugin state, bypass/mix/gain, routing, layout, macros, editor size")
{
    juce::MemoryBlock saved;
    juce::ValueTree savedWm;
    WindowId a = 0, b = 0, c = 0, d = 0;

    {
        Rig rig ({ .withMacros = true });
        a = rig.load ("Alpha");
        b = rig.load ("Beta");

        RackSession::LoadOptions floating;
        floating.floating = true;
        c = rig.load ("Gamma", floating);

        rig.fake (a)->customState = "alpha-state";
        rig.fake (a)->getParameters()[2]->setValue (0.125f);
        rig.fake (b)->customState = "beta-state";

        rig.session->getPlugin (a)->setBypassed (true);
        rig.session->getPlugin (b)->setMix (0.3f);
        rig.session->getPlugin (b)->setGainDb (-4.5f);

        // Group a with b, then a tiled window next to the group with a resized split.
        rig.wm().focusWindow (b);
        CHECK (rig.session->dispatch ("togglegroup", ""));
        rig.wm().focusWindow (a);
        CHECK (rig.session->dispatch ("moveintogroup", "r"));
        REQUIRE (rig.wm().getWindow (a)->group != tr::wm::kNoGroup);
        CHECK_EQ (rig.wm().getWindow (a)->group, rig.wm().getWindow (b)->group);

        d = rig.load ("Delta");
        CHECK (rig.session->dispatch ("resizeactive", "60 0"));
        CHECK (rig.session->dispatch ("routing", "parallel"));
        CHECK (rig.session->dispatch ("chainorder", juce::String ((int) b) + "," + juce::String ((int) d) + ","
                                                      + juce::String ((int) c) + "," + juce::String ((int) a)));

        REQUIRE (rig.bank->map (0, a, 2));
        REQUIRE (rig.bank->map (5, b, 1));
        rig.session->setEditorSize ({ 1400, 800 });

        saved = rig.state();
        savedWm = rig.wm().toValueTree();
    }

    Rig rig ({ .withMacros = true });
    CHECK (! rig.session->wasStateRestored());
    rig.setState (saved);

    CHECK (rig.session->wasStateRestored());
    CHECK (rig.rec.notes.empty());
    CHECK (rig.wm().toValueTree().isEquivalentTo (savedWm));
    CHECK (rig.engine().getChainOrder() == Order ({ b, d, c, a }));
    CHECK (rig.engine().getRouting() == tr::engine::Routing::parallel);
    CHECK_EQ (rig.session->getEditorSize(), tr::wm::Point (1400, 800));

    REQUIRE (rig.fake (a) != nullptr);
    REQUIRE (rig.fake (b) != nullptr);
    CHECK_EQ (rig.fake (a)->customState, juce::String ("alpha-state"));
    CHECK_NEAR (rig.fake (a)->getParameters()[2]->getValue(), 0.125, 1.0e-6);
    CHECK_EQ (rig.fake (b)->customState, juce::String ("beta-state"));
    CHECK (rig.session->getPlugin (a)->isBypassed());
    CHECK (! rig.session->getPlugin (b)->isBypassed());
    CHECK_NEAR (rig.session->getPlugin (b)->getMix(), 0.3, 1.0e-6);
    CHECK_NEAR (rig.session->getPlugin (b)->getGainDb(), -4.5, 1.0e-6);
    CHECK (rig.wm().getWindow (c)->floating);
    CHECK_EQ (rig.wm().getWindow (a)->group, rig.wm().getWindow (b)->group);

    CHECK_EQ (rig.bank->getMapping (0).window, a);
    CHECK_EQ (rig.bank->getMapping (0).parameterIndex, 2);
    CHECK_EQ (rig.bank->getMapping (5).window, b);
    CHECK_EQ (rig.bank->getMapping (5).parameterIndex, 1);

    // Listeners: windowAdded for every window before the single layoutChanged, then chainChanged.
    CHECK_EQ (rig.rec.layoutBeforeAdded, 0);
    CHECK_EQ (rig.rec.count ("layout"), 1);
    CHECK_EQ (rig.rec.count ("chain"), 1);
    CHECK_EQ (rig.rec.events.indexOf ("layout"), 4);
    CHECK_EQ (rig.rec.events.indexOf ("chain"), 5);

    // Saving again gives the same document.
    const auto first = stateXml (saved);
    const auto second = stateXml (rig.state());
    REQUIRE (first != nullptr);
    REQUIRE (second != nullptr);
    CHECK_MSG (first->isEquivalentTo (second.get(), false), "\n" + first->toString() + "\n---\n" + second->toString());
}

TEST_CASE ("session/setState replaces existing windows (windowAboutToClose first)")
{
    const auto saved = makeThreePluginState();

    Rig rig;
    rig.load ("Delta");
    rig.load ("Delta");
    rig.rec.clear();

    rig.setState (saved);

    CHECK_EQ (rig.rec.closedAfterPluginDied, 0);
    CHECK_EQ (rig.rec.indexOf ("close:1"), 0);
    CHECK_EQ (rig.rec.indexOf ("close:2"), 1);
    CHECK_EQ (rig.rec.layoutBeforeAdded, 0);
    CHECK_EQ (rig.wm().getNumWindows(), 3);
    CHECK_EQ (rig.session->getWindowTitle (1), juce::String ("Beta"));
    CHECK_EQ (rig.session->getWindowTitle (2), juce::String ("Alpha"));
    CHECK_EQ (rig.session->getWindowTitle (3), juce::String ("Gamma"));
    CHECK_EQ (rig.fake (2)->customState, juce::String ("alpha keeps this"));
}

TEST_CASE ("session/missing plugin placeholder keeps its description and state")
{
    const auto saved = makeThreePluginState();
    const auto savedXml = stateXml (saved);
    REQUIRE (savedXml != nullptr);

    juce::MemoryBlock resaved;

    {
        Rig rig ({ .specs = { { .name = "Beta", .manufacturer = "Acme" }, { .name = "Gamma", .manufacturer = "Other Audio" } } });
        rig.setState (saved);

        CHECK_EQ (rig.wm().getNumWindows(), 3);
        CHECK (rig.session->isMissing (2));
        CHECK (! rig.session->isMissing (1));
        CHECK (rig.session->getPlugin (2) == nullptr);
        CHECK (rig.wm().getWindow (2) != nullptr);
        CHECK_EQ (rig.session->getWindowTitle (2), juce::String ("Alpha"));
        CHECK_EQ (rig.session->getMissingDescription (2), juce::String ("Acme Alpha (not installed)"));
        CHECK_EQ (rig.session->getMissingDescription (1), juce::String());
        CHECK (rig.engine().getChainOrder() == Order ({ 1, 3 }));
        CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "Alpha"), 1);
        CHECK_EQ (rig.rec.count ("added:2"), 1);

        // The other plugins work normally; the missing one survives reordering of the rest.
        CHECK (rig.session->dispatch ("bypass", "id:1"));
        CHECK (rig.session->dispatch ("bypass", "id:1"));

        resaved = rig.state();
        const auto xml = stateXml (resaved);
        REQUIRE (xml != nullptr);

        auto* original = findPluginElement (*savedXml, 2);
        auto* written = findPluginElement (*xml, 2);
        REQUIRE (original != nullptr);
        REQUIRE (written != nullptr);
        CHECK_MSG (written->isEquivalentTo (original, false), written->toString() + "\n---\n" + original->toString());
        CHECK_EQ (xml->getChildByName ("CHAIN")->getStringAttribute ("order"), juce::String ("1,2,3"));
    }

    // Installed again: everything comes back.
    Rig rig;
    rig.setState (resaved);
    CHECK (! rig.session->isMissing (2));
    REQUIRE (rig.fake (2) != nullptr);
    CHECK_EQ (rig.fake (2)->customState, juce::String ("alpha keeps this"));
    CHECK (rig.session->getPlugin (2)->isBypassed());
    CHECK_NEAR (rig.session->getPlugin (2)->getMix(), 0.4, 1.0e-6);
    CHECK_NEAR (rig.session->getPlugin (2)->getGainDb(), -2.0, 1.0e-6);
    CHECK (rig.engine().getChainOrder() == Order ({ 1, 2, 3 }));
    CHECK (rig.rec.notes.empty());
}

TEST_CASE ("session/missing placeholders: chain position, focus and close")
{
    const auto saved = makeThreePluginState();
    Rig rig ({ .specs = { { .name = "Beta", .manufacturer = "Acme" }, { .name = "Gamma", .manufacturer = "Other Audio" } } });
    rig.setState (saved);
    REQUIRE (rig.session->isMissing (2));

    // chainfocus walks over the placeholder too.
    rig.wm().focusWindow (1);
    CHECK (rig.session->dispatch ("chainfocus", "+1"));
    CHECK_EQ (rig.wm().getFocusedWindow(), (WindowId) 2);

    // Moving the live plugins keeps the placeholder at its position.
    CHECK (rig.session->dispatch ("chainorder", "3,2,1"));
    CHECK (rig.engine().getChainOrder() == Order ({ 3, 1 }));
    CHECK_EQ (stateXml (rig.state())->getChildByName ("CHAIN")->getStringAttribute ("order"), juce::String ("3,2,1"));

    rig.rec.clear();
    CHECK (rig.session->dispatch ("killactive", ""));
    CHECK_EQ (rig.rec.count ("close:2"), 1);
    CHECK (! rig.session->isMissing (2));
    CHECK (rig.wm().getWindow (2) == nullptr);
    CHECK (findPluginElement (*stateXml (rig.state()), 2) == nullptr);
}

TEST_CASE ("session/windows without a PLUGIN entry are closed on restore")
{
    auto xml = stateXml (makeThreePluginState());
    REQUIRE (xml != nullptr);

    auto* plugins = xml->getChildByName ("PLUGINS");
    REQUIRE (plugins != nullptr);
    plugins->removeChildElement (const_cast<juce::XmlElement*> (findPluginElement (*xml, 3)), true);

    Rig rig;
    rig.setState (xmlToState (*xml));

    CHECK_EQ (rig.wm().getNumWindows(), 2);
    CHECK (rig.wm().getWindow (3) == nullptr);
    CHECK (rig.engine().getChainOrder() == Order ({ 1, 2 }));
    CHECK_EQ (rig.rec.count ("added:3"), 0);
    CHECK_EQ (rig.rec.layoutBeforeAdded, 0);
}

TEST_CASE ("session/setState from a background thread is deferred to the message thread")
{
    const auto saved = makeThreePluginState();

    Rig rig;
    juce::MemoryBlock fromThread;

    std::thread t ([&]
    {
        rig.session->setState (saved.getData(), (int) saved.getSize());
        rig.session->getState (fromThread);
    });
    t.join();

    CHECK (rig.session->wasStateRestored());
    CHECK (fromThread == saved);                   // the pending copy, nothing lost
    CHECK_EQ (rig.wm().getNumWindows(), 0);        // not applied yet
    CHECK (rig.state() == saved);

    rig.session->runExecOnceIfNeeded();            // a pending restore is not a fresh session
    CHECK_EQ (rig.wm().getNumWindows(), 0);

    pumpMessages (200);

    CHECK_EQ (rig.wm().getNumWindows(), 3);
    CHECK_EQ (rig.fake (2)->customState, juce::String ("alpha keeps this"));
    CHECK_EQ (rig.rec.layoutBeforeAdded, 0);

    // Fresh state again (built from the live session, equivalent to what was restored).
    const auto rebuilt = stateXml (rig.state());
    REQUIRE (rebuilt != nullptr);
    CHECK (rebuilt->isEquivalentTo (stateXml (saved).get(), false));
}

TEST_CASE ("session/two background setState calls: the last one wins")
{
    const auto three = makeThreePluginState();
    juce::MemoryBlock one;

    {
        Rig rig;
        rig.load ("Delta");
        one = rig.state();
    }

    Rig rig;
    std::thread t ([&]
    {
        rig.session->setState (three.getData(), (int) three.getSize());
        rig.session->setState (one.getData(), (int) one.getSize());
    });
    t.join();

    CHECK (rig.state() == one);
    pumpMessages (200);
    CHECK_EQ (rig.wm().getNumWindows(), 1);
    CHECK_EQ (rig.session->getWindowTitle (1), juce::String ("Delta"));
}

TEST_CASE ("session/getState from a background thread is built on the message thread")
{
    Rig rig;
    rig.load ("Alpha");
    rig.load ("Beta");
    const auto expected = rig.state();

    juce::MemoryBlock fromThread;
    std::atomic<bool> done { false };

    std::thread t ([&]
    {
        rig.session->getState (fromThread);
        done = true;
    });

    for (int i = 0; i < 100 && ! done; ++i)
        pumpMessages (20);

    t.join();
    CHECK (done.load());
    CHECK (fromThread == expected);
}

TEST_CASE ("session/getState from a background thread: a blocked message thread gets the current snapshot")
{
    Rig rig;
    const auto a = rig.load ("Alpha");
    rig.load ("Beta");
    rig.fake (a)->customState = "tweaked";
    pumpMessages (400);                                      // the session's timer rebuilds its snapshot

    CHECK_EQ (rig.fake (a)->getStateRequestCount(), 1);      // nothing cached yet: the plugin was asked

    rig.session->dispatch ("bypass", "id:" + juce::String ((juce::int64) a));
    rig.session->setEditorSize ({ 1500, 850 });
    pumpMessages (1300);                                     // rebuilt again (at most once a second)

    CHECK_EQ (rig.fake (a)->getStateRequestCount(), 1);      // ...from the cached plugin state, without asking again

    // The host saves on its own thread while the message thread (this one) is blocked: the request times out.
    juce::MemoryBlock fromThread;
    std::thread t ([&] { rig.session->getState (fromThread); });
    t.join();

    const auto xml = stateXml (fromThread);
    REQUIRE (xml != nullptr);
    CHECK_EQ (xml->getIntAttribute ("editorW"), 1500);

    auto* p = findPluginElement (*xml, a);
    REQUIRE (p != nullptr);
    CHECK (p->getBoolAttribute ("bypass"));
    CHECK (findPluginElement (*xml, a + 1) != nullptr);
    CHECK (fromThread == rig.state());                       // nothing changed since: the same as a fresh state

    pumpMessages (50);                                       // the timed-out request is answered into the void
}

TEST_CASE ("session/setState on the message thread: a host thread asking meanwhile gets the incoming state")
{
    const auto saved = makeThreePluginState();

    Rig rig;
    rig.load ("Delta");
    pumpMessages (400);                                      // the snapshot now describes the Delta rack

    juce::MemoryBlock during;
    int created = 0;

    rig.factory.onCreate = [&] (FakePlugin&)
    {
        if (created++ == 0)
        {
            // The message thread is busy loading plugins; without the incoming state this would time out and return
            // the previous rack.
            std::thread t ([&] { rig.session->getState (during); });
            t.join();
        }
    };

    const auto start = juce::Time::getMillisecondCounter();
    rig.setState (saved);
    rig.factory.onCreate = nullptr;

    CHECK (juce::Time::getMillisecondCounter() - start < 1500);   // answered at once, not after the timeout
    CHECK (during == saved);
    CHECK_EQ (rig.wm().getNumWindows(), 3);

    const auto rebuilt = stateXml (rig.state());
    REQUIRE (rebuilt != nullptr);
    CHECK (rebuilt->isEquivalentTo (stateXml (saved).get(), false));

    // Unreadable data leaves the rack unchanged and is never handed out as the state.
    const char junk[] = "this is not a TileRack state";
    rig.session->setState (junk, (int) sizeof (junk));
    CHECK (rig.state() == saved);
}

TEST_CASE ("session/state: absurd editor sizes are clamped")
{
    Rig source;
    source.load ("Alpha");
    auto xml = stateXml (source.state());
    REQUIRE (xml != nullptr);
    xml->setAttribute ("editorW", 200000);
    xml->setAttribute ("editorH", 200000);

    Rig rig;
    rig.setState (xmlToState (*xml));
    CHECK_EQ (rig.wm().getNumWindows(), 1);
    CHECK (rig.session->getEditorSize().x <= 7680);
    CHECK (rig.session->getEditorSize().y <= 4320);

    rig.session->setEditorSize ({ -5, 1 << 30 });
    CHECK_EQ (rig.session->getEditorSize().x, 0);
    CHECK (rig.session->getEditorSize().y <= 4320);
}

TEST_CASE ("session/garbage state input never crashes")
{
    Rig rig ({ .withMacros = true });
    rig.load ("Alpha");
    rig.load ("Beta");
    const auto valid = rig.state();
    const auto validText = stateXml (valid)->toString();

    // Undecodable input: the rack stays as it is, with an error notification.
    rig.rec.clear();
    const char junk[] = "this is not a TileRack state";
    rig.session->setState (junk, (int) sizeof (junk));
    CHECK_EQ (rig.wm().getNumWindows(), 2);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 1);

    rig.session->setState (nullptr, 0);
    rig.session->setState (nullptr, 100);
    rig.session->setState (junk, -5);
    CHECK_EQ (rig.wm().getNumWindows(), 2);

    // A binary header that promises more than it holds.
    const unsigned char header[] = { 0x56, 0x43, 0x32, 0x21, 0xff, 0xff, 0xff, 0x7f, '<', 'T' };
    rig.session->setState (header, (int) sizeof (header));
    CHECK_EQ (rig.wm().getNumWindows(), 2);

    // Wrong root tag.
    rig.setState (xmlToState (juce::XmlElement ("SOMETHINGELSE")));
    CHECK_EQ (rig.wm().getNumWindows(), 2);

    // A TILERACK document full of nonsense.
    const juce::String nonsense =
        "<TILERACK version=\"99\" variant=\"banana\" editorW=\"-50\" editorH=\"x\" routing=\"sideways\">"
        "<WM version=\"x\"><WINDOW id=\"abc\"/><junk/></WM>"
        "<CHAIN order=\"a,b,-1,99999999999,,,2\"/>"
        "<PLUGINS><PLUGIN window=\"abc\"/><PLUGIN window=\"1\"/><PLUGIN window=\"2\"><STATE>!!!not base64</STATE></PLUGIN>"
        "<PLUGIN window=\"2\" bypass=\"maybe\" mix=\"NaN\" gain=\"1e300\"><PLUGIN name=\"Alpha\"/></PLUGIN>"
        "<PLUGIN window=\"-7\"/></PLUGINS>"
        "<MACROS><MAP macro=\"999\" window=\"-1\"/><junk/></MACROS>"
        "</TILERACK>";
    rig.setState (xmlToState (*juce::parseXML (nonsense)));
    CHECK (rig.session->getEditorSize().x >= 0);
    CHECK (rig.engine().getRouting() == tr::engine::Routing::serial);

    // Random bytes.
    juce::Random random (1234);

    for (int i = 0; i < 200; ++i)
    {
        juce::MemoryBlock mb ((size_t) random.nextInt ({ 1, 600 }));

        for (size_t n = 0; n < mb.getSize(); ++n)
            mb[n] = (char) random.nextInt (256);

        if (i % 3 == 0 && mb.getSize() >= 8)   // a valid magic number in front of random bytes
        {
            mb[0] = 0x56; mb[1] = 0x43; mb[2] = 0x32; mb[3] = 0x21;
        }

        rig.setState (mb);
    }

    // Mutated valid documents (every one that still parses is applied).
    int applied = 0;

    for (int i = 0; i < 150; ++i)
    {
        auto text = validText;

        for (int m = 0; m < 4; ++m)
        {
            const auto pos = random.nextInt (juce::jmax (1, text.length()));
            const auto kind = random.nextInt (3);
            const juce::String chars ("0123456789-<>\"=/ abcxyz");

            if (kind == 0)
                text = text.substring (0, pos) + text.substring (pos + 1 + random.nextInt (8));
            else if (kind == 1)
                text = text.substring (0, pos) + chars[random.nextInt (chars.length())] + text.substring (pos + 1);
            else
                text = text.substring (0, pos) + chars[random.nextInt (chars.length())] + text.substring (pos);
        }

        if (auto xml = juce::parseXML (text))
        {
            rig.setState (xmlToState (*xml));
            rig.state();   // whatever was restored can be saved again
            ++applied;
        }
    }

    TEST_INFO ("mutated documents applied: " + juce::String (applied));

    // Still fully functional.
    rig.setState (valid);
    CHECK_EQ (rig.wm().getNumWindows(), 2);
    CHECK (rig.session->dispatch ("load", "Gamma"));
    CHECK_EQ (rig.wm().getNumWindows(), 3);
    CHECK (stateXml (rig.state()) != nullptr);
}

TEST_CASE ("session/macros of a restored state wait for the bank")
{
    juce::MemoryBlock saved;

    {
        Rig rig ({ .withMacros = true });
        const auto a = rig.load ("Alpha");
        REQUIRE (rig.bank->map (7, a, 3));
        saved = rig.state();
    }

    Rig rig;   // no bank yet (the processor attaches it later)
    rig.setState (saved);

    const auto resaved = stateXml (rig.state());
    REQUIRE (resaved != nullptr);
    CHECK (resaved->getChildByName ("MACROS") != nullptr);

    auto owner = makeFake ({ .name = "Late Owner" });
    tr::engine::MacroBank bank (*owner);
    rig.session->setMacroBank (&bank);
    CHECK_EQ (bank.getMapping (7).window, (WindowId) 1);
    CHECK_EQ (bank.getMapping (7).parameterIndex, 3);
    rig.session->setMacroBank (nullptr);
    CHECK (rig.session->getMacroBank() == nullptr);
}

TEST_CASE ("session/foreign mixed-content XML in kept elements can still be saved")
{
    auto xml = stateXml (makeThreePluginState());
    REQUIRE (xml != nullptr);

    auto* alpha = const_cast<juce::XmlElement*> (findPluginElement (*xml, 2));
    REQUIRE (alpha != nullptr);
    alpha->insertChildElement (juce::XmlElement::createTextElement ("stray text"), 0);
    auto* macros = xml->createNewChildElement ("MACROS");
    macros->addTextElement ("more stray text");
    macros->createNewChildElement ("MAP")->setAttribute ("macro", 1);

    Rig rig ({ .specs = { { .name = "Beta", .manufacturer = "Acme" }, { .name = "Gamma", .manufacturer = "Other Audio" } } });
    rig.setState (xmlToState (*xml));
    REQUIRE (rig.session->isMissing (2));

    const auto saved = stateXml (rig.state());
    REQUIRE (saved != nullptr);
    auto* written = findPluginElement (*saved, 2);
    REQUIRE (written != nullptr);
    CHECK (written->getChildByName ("PLUGIN") != nullptr);
    CHECK (written->getChildByName ("STATE") != nullptr);
    CHECK (saved->getChildByName ("MACROS") != nullptr);
}
