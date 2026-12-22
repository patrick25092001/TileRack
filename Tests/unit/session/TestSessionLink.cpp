// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionLinkUtils.h"
#include "link/Hub.h"

// Several sessions in one group: what they know about each other, commands, references, state. The audio between them is
// in TestSessionLinkAudio.cpp.

using namespace tr;
using namespace tr::test;
using namespace tr::test::sessiontest;
using namespace tr::engine;

namespace
{
    std::vector<Spec> specs()
    {
        return {
            { .name = "Alpha", .manufacturer = "Acme", .latency = 64, .acceptsMidi = false },
            { .name = "Beta", .acceptsMidi = false },
            { .name = "Synth", .instrument = true },
            { .name = "Arp", .midiOut = true },
            { .name = "Ducker", .sidechain = true, .acceptsMidi = false },
        };
    }

    juce::StringArray names (const Rack& r)
    {
        juce::StringArray result;

        for (auto& info : r.session->getLinkedRacks())
            result.add (info.name + (info.isSelf ? "*" : ""));

        return result;
    }

    juce::String pluginsOf (const std::optional<RackInfo>& info)
    {
        juce::StringArray result;

        if (info.has_value())
            for (auto& n : info->nodes)
                if (n.ref.isPlugin())
                    result.add (n.name + (n.bypassed ? "-" : ""));

        return result.joinIntoString (" ");
    }

    juce::String lastError (const Rack& r)
    {
        for (auto it = r.rec.notes.rbegin(); it != r.rec.notes.rend(); ++it)
            if (it->kind == Notification::Kind::error)
                return it->text;

        return {};
    }
}

/** Joins and never looks at anything again. */
TEST_COMMAND ("--stuck-rack", "<group> <id>  a linked rack that doesn't answer (used by the session tests)")
{
    const auto id = args.size() == 2 ? link::parseInstanceId (args[1]) : std::nullopt;
    const auto hub = id.has_value() ? link::Hub::join (*id, args[0]) : nullptr;

    if (hub == nullptr)
        return 1;

    RackInfo info;
    info.id = *id;
    info.name = "Stuck";
    hub->publish (info.toXml());
    juce::Thread::sleep (15000);
    return 0;
}

//==============================================================================
TEST_CASE ("session/link: without startLink nothing changes")
{
    Project project (specs());
    auto& r = project.add (false);
    project.load (r, "Alpha");
    CHECK (r.session->dispatch ("wire", "in out"));
    pumpMessages (150);

    CHECK (! r.session->isLinkOn() && ! r.session->isLinked());
    CHECK (r.session->getLinkId() == link::kNoInstance);
    CHECK_EQ (r.rec.linkChanges, 0);
    CHECK (stateXml (r.state())->getChildByName ("LINK") == nullptr);

    // The view of all racks still has this one.
    const auto racks = r.session->getLinkedRacks();
    REQUIRE (racks.size() == 1);
    CHECK (racks[0].isSelf);
    CHECK_EQ (racks[0].name, juce::String ("Rack 1"));
    CHECK_EQ (pluginsOf (racks[0]), juce::String ("Alpha"));

    CHECK (r.ask (0x1234, "bypass all").contains ("not linked"));
    CHECK_EQ (r.ask (link::kNoInstance, "bypass id:1"), juce::String());
    CHECK (r.session->getPlugin (1)->isBypassed());

    r.rec.clear();
    CHECK (r.session->dispatch ("wire", "@Drums/out id:1"));
    CHECK (lastError (r).contains ("no rack 'Drums'"));
}

TEST_CASE ("session/link: racks see each other's plugins, names, wiring and latencies, and changes of them")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    CHECK (a.session->isLinkOn());
    CHECK (a.id() != b.id());
    project.prepare();
    project.load (a, "Alpha");
    REQUIRE (project.settle());

    CHECK (a.session->isLinked() && b.session->isLinked());
    CHECK (names (a) == juce::StringArray ("Rack 1*", "Rack 2"));
    CHECK (names (b) == juce::StringArray ("Rack 1", "Rack 2*"));
    CHECK_GT (b.rec.linkChanges, 0);

    auto seen = b.sees (a.id());
    CHECK_EQ (pluginsOf (seen), juce::String ("Alpha"));
    CHECK_EQ (seen->findNode (NodeRef::plugin (1))->manufacturer, juce::String ("Acme"));
    CHECK_EQ (seen->findNode (NodeRef::plugin (1))->outLatency, 64);
    CHECK_EQ (seen->totalLatency, 64);
    CHECK_EQ (seen->maxBlockSize, kBlock);
    CHECK_EQ (wiringToText (seen->wiring), juce::String ("in>id:1:audio id:1>out:audio"));
    CHECK (! seen->custom.has_value());

    b.rec.clear();
    b.rec.linkChanges = 0;
    project.load (a, "Beta");
    a.fake (1)->setLatency (100);
    a.session->dispatch ("bypass", "id:2");
    a.session->dispatch ("unwire", "id:2 out");
    a.session->setNodePosition (NodeRef::plugin (2), juce::Point<float> (10.0f, 20.0f));
    REQUIRE (project.settle());
    CHECK_GT (b.rec.linkChanges, 0);
    CHECK_EQ (b.rec.count ("chain"), 0);        // nothing changed in b itself
    seen = b.sees (a.id());
    CHECK_EQ (pluginsOf (seen), juce::String ("Alpha Beta-"));
    CHECK (seen->routing == Routing::wired && seen->custom.has_value());
    CHECK_EQ (seen->findNode (NodeRef::plugin (1))->latency, 100);
    CHECK (seen->findNode (NodeRef::plugin (2))->position == juce::Point<float> (10.0f, 20.0f));

    // Track name and colour, then the user's own name.
    a.session->setTrackProperties (juce::String ("Kick"), juce::Colour (0xffcc2200));
    REQUIRE (project.settle());
    CHECK_EQ (b.sees (a.id())->name, juce::String ("Kick"));
    CHECK (b.sees (a.id())->colour == juce::Colour (0xffcc2200));
    CHECK (! b.sees (a.id())->ownName);
    CHECK (a.session->dispatch ("rackname", "Drum Bus"));
    REQUIRE (project.settle());
    CHECK_EQ (b.sees (a.id())->name, juce::String ("Drum Bus"));
    CHECK (b.sees (a.id())->ownName);
    CHECK_EQ (a.session->getRackName(), juce::String ("Drum Bus"));
    CHECK (a.session->dispatch ("rackname", ""));
    CHECK_EQ (a.session->getRackName(), juce::String ("Kick"));

    // Lanes: given ones first.
    CHECK (b.session->dispatch ("wiring", "lane 0"));
    REQUIRE (project.settle());
    CHECK (names (a) == juce::StringArray ("Rack 2", "Kick*"));
    CHECK (b.session->dispatch ("wiring", "lane auto"));
    REQUIRE (project.settle());
    CHECK (names (a) == juce::StringArray ("Kick*", "Rack 2"));

    const auto gone = b.id();
    project.remove (b);
    CHECK (waitUntil ([&] { return ! a.session->isLinked(); }));
    CHECK (! a.sees (gone).has_value());
}

TEST_CASE ("session/link commands: everything that is allowed on another rack")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    a.session->dispatch ("rackname", "Drum Bus");
    b.session->dispatch ("rackname", "Bass");
    REQUIRE (project.settle());
    b.projectChanges = 0;
    const auto to = b.id();

    CHECK_EQ (a.ask (to, "load Alpha"), juce::String());
    CHECK_EQ (a.ask (to, "load Beta"), juce::String());
    CHECK_EQ (pluginsOf (b.self()), juce::String ("Alpha Beta"));
    CHECK (waitUntil ([&] { return pluginsOf (a.sees (to)) == "Alpha Beta"; }));
    CHECK_EQ (b.rec.countNotes (Notification::Kind::success, "Loaded"), 2);     // as if typed there
    CHECK_EQ (b.projectChanges, 2);
    CHECK_EQ (a.projectChanges, 1);     // its own name

    CHECK_EQ (a.ask (to, "bypass id:1"), juce::String());
    CHECK (b.session->getPlugin (1)->isBypassed());
    CHECK_EQ (a.ask (to, "mix 50 id:1"), juce::String());
    CHECK_NEAR (b.session->getPlugin (1)->getMix(), 0.5, 1.0e-6);
    CHECK_EQ (a.ask (to, "gain -6 id:1"), juce::String());
    CHECK_NEAR (b.session->getPlugin (1)->getGainDb(), -6.0, 1.0e-6);
    CHECK_EQ (a.ask (to, "routing parallel"), juce::String());
    CHECK (b.session->getEngine().getRouting() == Routing::parallel);
    CHECK_EQ (a.ask (to, "wiring reset"), juce::String());
    CHECK_EQ (a.ask (to, "wire in out"), juce::String());
    CHECK_EQ (b.custom(), juce::String ("in>id:1:audio id:1>id:2:audio id:2>out:audio in>out:audio"));
    CHECK_EQ (a.ask (to, "unwire in out"), juce::String());
    CHECK_EQ (a.ask (to, "wiring place id:2 -5 7.5"), juce::String());
    CHECK (b.session->getNodePosition (NodeRef::plugin (2)) == juce::Point<float> (-5.0f, 7.5f));
    CHECK_EQ (a.ask (to, "wiring place id:1 10 20 in -30 40.5"), juce::String());      // several at once
    CHECK (b.session->getNodePosition (NodeRef::plugin (1)) == juce::Point<float> (10.0f, 20.0f));
    CHECK (b.session->getNodePosition (NodeRef::in()) == juce::Point<float> (-30.0f, 40.5f));
    CHECK (a.ask (to, "wiring place id:1 1 2 in 3").isNotEmpty());                      // all or nothing
    CHECK (b.session->getNodePosition (NodeRef::plugin (1)) == juce::Point<float> (10.0f, 20.0f));
    CHECK_EQ (a.ask (to, "wiring arrange"), juce::String());
    CHECK (! b.session->getNodePosition (NodeRef::plugin (2)).has_value());
    CHECK_EQ (a.ask (to, "wiring lane 3"), juce::String());
    CHECK_EQ (b.self().lane, 3);
    CHECK_EQ (a.ask (to, "killactive id:1"), juce::String());
    CHECK_EQ (pluginsOf (b.self()), juce::String ("Beta"));
    CHECK_EQ (a.ask (to, "reopenclosed"), juce::String());
    CHECK_EQ (pluginsOf (b.self()), juce::String ("Alpha- Beta"));
    CHECK_EQ (a.ask (to, "rackname \"Bass 2\""), juce::String());
    CHECK_EQ (b.session->getRackName(), juce::String ("Bass 2"));

    CHECK (a.ask (to, "showplugin id:2").contains ("can't be shown"));      // nobody there who could
    b.rec.handleUi = true;
    CHECK_EQ (a.ask (to, "showplugin id:2 1234"), juce::String());
    CHECK_EQ (b.rec.uiCalls[b.rec.uiCalls.size() - 1], juce::String ("showplugin|id:2 1234"));

    // Errors go to the sender only.
    b.rec.clear();
    CHECK (a.ask (to, "reopenclosed").contains ("no closed plugin"));
    CHECK (a.ask (to, "load Nothing Like That").contains ("No plugin matches"));
    CHECK (a.ask (to, "bypass id:99").contains ("no window id:99"));
    CHECK (a.ask (to, "wire id:2 in").contains ("Nothing can be sent"));
    CHECK (a.ask (to, "wiring nonsense").contains ("expected reset or clear"));
    CHECK_EQ (b.rec.countNotes (Notification::Kind::error), 0);

    // Forbidden ones.
    b.rec.handleUi = true;

    for (auto* line : { "killactive", "closewindow", "exec launcher", "reload", "rescan", "layoutmsg preselect l", "on @Bass bypass",
                        "movefocus l", "notify hi", "chainmove +1 id:2", "togglebar", "" })
        CHECK_MSG (a.ask (to, line).isNotEmpty(), line);

    // Also if the sender doesn't check.
    auto rude = link::Hub::join (link::kNoInstance, project.group);
    REQUIRE (rude != nullptr);
    juce::String answer;
    rude->send (to, "exec launcher", [&] (juce::Result r) { answer = r.getErrorMessage(); });
    CHECK (waitUntil ([&] { return answer.isNotEmpty(); }));
    CHECK (answer.contains ("can't be used"));
    CHECK_EQ (b.rec.uiCalls.size(), 0);
}

TEST_CASE ("session/link commands: on @RACK and wires typed with names")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    a.session->dispatch ("rackname", "Drum Bus");
    b.session->dispatch ("rackname", "Bass");
    project.load (a, "Beta");
    project.load (b, "Ducker");
    REQUIRE (project.settle());

    // By name (any case, quoted) and by id.
    CHECK (b.session->dispatchLine ("on @\"drum bus\" bypass id:1"));
    CHECK (waitUntil ([&] { return a.session->getPlugin (1)->isBypassed(); }));
    CHECK (b.session->dispatchLine ("on " + a.ref ({}).dropLastCharacters (1) + " bypass id:1"));
    CHECK (waitUntil ([&] { return ! a.session->getPlugin (1)->isBypassed(); }));
    CHECK (b.session->dispatchLine ("on @Bass bypass id:1"));       // itself
    CHECK (b.session->getPlugin (1)->isBypassed());
    CHECK (b.session->dispatchLine ("bypass id:1"));

    // The answer to a command that was sent on.
    CHECK_EQ (b.ask (b.id(), "on @\"Drum Bus\" mix 10 id:1"), juce::String());
    CHECK (b.ask (b.id(), "on @\"Drum Bus\" mix 10 id:5").contains ("no window id:5"));
    CHECK (b.ask (b.id(), "on @Nobody bypass").contains ("no rack 'Nobody'"));
    CHECK (b.ask (b.id(), "on @Bass").contains ("expected a rack"));
    CHECK (b.ask (b.id(), "on @Bass on @Bass bypass").contains ("can't be used"));
    b.rec.clear();
    CHECK (b.session->dispatchLine ("on @\"Drum Bus\" bypass id:5"));
    CHECK (waitUntil ([&] { return b.rec.countNotes (Notification::Kind::error, "no window id:5") == 1; }));
    CHECK_EQ (a.rec.countNotes (Notification::Kind::error), 0);

    // A wire from there to here.
    CHECK_EQ (b.ask (b.id(), "wire \"@Drum Bus/id:1\" id:1 sidechain"), juce::String());
    CHECK (b.custom().contains (a.ref ("id:1") + ">id:1:sidechain"));
    CHECK (b.ask (b.id(), "wire @\"Drum Bus\"/id:1 id:1 sidechain").contains ("Already"));
    CHECK (b.ask (b.id(), "wire @\"Drum Bus\"/id:4 id:1").contains ("not in the other rack"));
    CHECK (b.ask (b.id(), "wire @\"Drum Bus\"/id:1 id:1 midi").contains ("no MIDI output"));
    CHECK (b.ask (b.id(), "wire @Nobody/id:1 id:1").contains ("no rack"));
    CHECK (b.ask (b.id(), "wire @Bass/in out").isEmpty());          // the own name: an ordinary wire
    CHECK (b.custom().contains (" in>out:audio"));

    // From here to there: made over there, also between two nodes of the other rack.
    CHECK_EQ (a.ask (a.id(), "wire in @Bass/id:1"), juce::String());
    CHECK (b.custom().contains (a.ref ("in") + ">id:1:audio"));
    CHECK_EQ (a.custom(), juce::String ("(none)"));
    CHECK_EQ (a.ask (a.id(), "unwire @Bass/in @Bass/out"), juce::String());
    CHECK (! b.custom().contains (" in>out:audio"));
    CHECK_EQ (a.ask (a.id(), "unwire in @Bass/id:1 audio"), juce::String());
    CHECK (! b.custom().contains (a.ref ("in")));
    CHECK (a.ask (a.id(), "unwire in @Bass/id:1").contains ("there is no wire"));

    // Two of the same name.
    a.session->dispatch ("rackname", "Bass");
    REQUIRE (project.settle());
    CHECK (b.ask (b.id(), "wire @Bass/out id:1").contains ("several racks"));

    // Neither can another rack be made to pass something on.
    CHECK (a.ask (b.id(), "wire id:1 " + a.ref ("id:1")).contains ("can't be sent on"));
}

TEST_CASE ("session/link commands: unknown, vanished and silent racks")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    REQUIRE (project.settle());
    CHECK (a.ask (0x1234, "bypass all").contains ("not in the project"));

    // Gone after the command was sent.
    auto done = false;
    juce::String error;
    a.session->dispatchTo (b.id(), "bypass all", [&] (juce::Result r) { done = true; error = r.getErrorMessage(); });
    CHECK (! done);
    project.remove (b);
    CHECK (waitUntil ([&] { return done; }));
    CHECK (error.contains ("not in the project"));

    // Somebody in another process whose message thread is stuck.
    const InstanceId stuck = 0x57ac;
    juce::ChildProcess process;
    REQUIRE (process.start (juce::StringArray { juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName(),
                                                "--stuck-rack", project.group, link::toString (stuck) }, 0));
    CHECK (waitUntil ([&] { return a.sees (stuck).has_value(); }));
    CHECK (a.ask (stuck, "bypass all").contains ("doesn't answer"));
    process.kill();
    CHECK (waitUntil ([&] { return ! a.sees (stuck).has_value(); }));

    // Switching the link off answers what is still open.
    auto& c = project.add();
    REQUIRE (waitUntil ([&] { return a.sees (c.id()).has_value(); }));
    done = false;
    a.session->dispatchTo (c.id(), "bypass all", [&] (juce::Result r) { done = r.failed(); });
    a.session->stopLink();
    CHECK (done);
    CHECK (! a.session->isLinkOn());
    CHECK (waitUntil ([&] { return ! c.session->isLinked() || c.session->getLinkedRacks().size() == 1; }));
}

TEST_CASE ("session/link wiring: set, restore, round trip through another rack")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Beta");
    project.load (b, "Ducker");
    project.load (b, "Beta");
    REQUIRE (project.settle());

    const auto before = a.sees (b.id())->getRestoreCommand();
    CHECK_EQ (before, juce::String ("wiring restore serial"));
    CHECK_EQ (a.ask (b.id(), "wire " + a.ref ("id:1") + " id:1 sidechain"), juce::String());
    REQUIRE (project.settle());
    const auto wired = a.sees (b.id())->getRestoreCommand();
    const auto text = b.custom();
    CHECK (text.contains (a.ref ("id:1") + ">id:1:sidechain"));

    CHECK_EQ (a.ask (b.id(), before), juce::String());              // undo
    CHECK (b.session->getEngine().getRouting() == Routing::serial);
    CHECK_EQ (b.custom(), juce::String ("(none)"));
    CHECK_EQ (a.ask (b.id(), wired), juce::String());               // redo
    CHECK (b.session->getEngine().getRouting() == Routing::wired);
    CHECK_EQ (b.custom(), text);

    CHECK_EQ (a.ask (b.id(), "wiring clear"), juce::String());
    CHECK_EQ (b.custom(), juce::String ("none"));
    CHECK_EQ (a.ask (b.id(), "wiring set " + text), juce::String());
    CHECK_EQ (b.custom(), text);
    CHECK_EQ (a.ask (b.id(), "wiring set none"), juce::String());
    CHECK_EQ (b.custom(), juce::String ("none"));

    // Wires of plugins that are gone are left out; what can't be read changes nothing.
    CHECK_EQ (a.ask (b.id(), "wiring set in>id:2 id:2>out id:2>id:9"), juce::String());
    CHECK_EQ (b.custom(), juce::String ("in>id:2:audio id:2>out:audio"));
    CHECK (a.ask (b.id(), "wiring set in>id:2 rubbish").contains ("rubbish"));
    CHECK (a.ask (b.id(), "wiring set").contains ("expected wires"));
    CHECK (a.ask (b.id(), "wiring restore sideways").contains ("routing mode"));
    CHECK_EQ (b.custom(), juce::String ("in>id:2:audio id:2>out:audio"));
}

TEST_CASE ("session/link feedback: refused wherever the wire is made")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    auto& c = project.add();

    for (auto* r : { &a, &b, &c })
    {
        project.load (*r, "Beta");
        project.load (*r, "Beta");
        r->session->dispatch ("routing", "parallel");
    }

    REQUIRE (project.settle());
    CHECK_EQ (b.ask (b.id(), "wire " + a.ref ("id:1") + " id:1"), juce::String());
    REQUIRE (project.settle());
    CHECK_EQ (c.ask (c.id(), "wire " + b.ref ("out") + " id:1"), juce::String());
    REQUIRE (project.settle());

    CHECK (a.ask (a.id(), "wire " + c.ref ("id:1") + " id:1").contains ("feedback loop"));
    CHECK (c.ask (a.id(), "wire " + c.ref ("id:1") + " id:1").contains ("feedback loop"));
    CHECK (a.ask (a.id(), "wiring set in>id:1 " + c.ref ("out") + ">id:1").contains ("feedback loop"));
    CHECK_EQ (a.custom(), juce::String ("(none)"));

    // Fine by itself, but then a wire within a would close it.
    CHECK_EQ (a.ask (a.id(), "wire " + c.ref ("id:1") + " id:2"), juce::String());
    REQUIRE (project.settle());
    CHECK (a.ask (a.id(), "wire id:2 id:1").contains ("feedback loop"));
    a.rec.clear();
    CHECK (! a.session->editWiring ([&] (Wiring& w)
    {
        return w.connect ({ NodeRef::plugin (2), NodeRef::plugin (1), WireType::audio }, [&] (NodeRef n) { return a.session->getEngine().getNodeCaps (n); });
    }));
    CHECK_EQ (a.rec.countNotes (Notification::Kind::error, "feedback loop"), 1);
    CHECK (! a.custom().contains ("id:2>id:1"));
    CHECK (a.wireState() == CrossWireState::waiting);
}

TEST_CASE ("session/link feedback: everyone silences the same wire of a loop that came about anyway")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Alpha");
    project.load (b, "Alpha");
    project.prepare();
    REQUIRE (project.settle());

    // Both at once, before either can know of the other's.
    CHECK (a.session->dispatchLine ("wire " + b.ref ("id:1") + " id:1"));
    CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " id:1"));
    REQUIRE (project.settle());

    auto& victim = a.id() > b.id() ? a : b;
    auto& other = a.id() > b.id() ? b : a;
    CHECK (victim.wireState() == CrossWireState::loop);
    CHECK (other.wireState() == CrossWireState::waiting);       // (nothing is processed)
    CHECK (other.sees (victim.id())->incoming[0].state == CrossWireState::loop);
    CHECK_EQ (victim.latency(), 64);                            // the silenced wire doesn't count
    CHECK_EQ (other.latency(), 64 + kBlock + 64);

    // Until the loop is gone.
    CHECK (other.session->dispatchLine ("unwire " + victim.ref ("id:1") + " id:1"));
    REQUIRE (project.settle());
    CHECK (victim.wireState() == CrossWireState::waiting);
    CHECK_EQ (victim.latency(), 64 + kBlock + 64);
}

TEST_CASE ("session/link references: source plugin closed and reopened, sender leaves and returns")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Alpha");
    project.load (b, "Ducker");
    project.prepare();
    REQUIRE (project.settle());
    CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " id:1 sidechain"));
    REQUIRE (project.settle());
    CHECK (b.wireState() == CrossWireState::waiting);
    CHECK_EQ (b.latency(), 64 + kBlock);
    CHECK (b.session->hasIncomingCrossWires());

    a.session->closeWindow (1);
    REQUIRE (project.settle());
    CHECK (b.wireState() == CrossWireState::missing);
    CHECK_EQ (b.latency(), 64 + kBlock);        // no jump for something that may come back

    const auto changes = b.projectChanges;
    a.session->dispatch ("reopenclosed", {});
    REQUIRE (project.settle());
    CHECK (b.custom().contains (a.ref ("id:2") + ">id:1:sidechain"));
    CHECK (b.wireState() == CrossWireState::waiting);
    CHECK_GT (b.projectChanges, changes);

    // And again, also while the receiver isn't there to see it.
    a.session->closeWindow (2);
    a.session->dispatch ("reopenclosed", {});
    a.session->closeWindow (3);
    a.session->dispatch ("reopenclosed", {});
    REQUIRE (project.settle());
    CHECK (b.custom().contains (a.ref ("id:4") + ">id:1:sidechain"));

    const auto saved = a.state();
    const auto id = a.id();
    const auto wires = b.custom();
    project.remove (a);
    CHECK (waitUntil ([&] { return b.wireState() == CrossWireState::missing; }));
    CHECK_EQ (b.custom(), wires);

    auto& back = project.add (saved);
    CHECK (back.id() == id);
    project.prepare();
    REQUIRE (project.settle());
    CHECK (b.wireState() == CrossWireState::waiting);
    CHECK_EQ (b.custom(), wires);

    // A wire whose rack is gone for good can still be removed.
    project.remove (back);
    CHECK (waitUntil ([&] { return ! b.session->isLinked(); }));
    CHECK_EQ (b.ask (b.id(), "unwire @" + link::toString (id) + "/id:4 id:1"), juce::String());
    CHECK (! b.session->hasIncomingCrossWires());
}

TEST_CASE ("session/link state: a whole project in any order, also while the old one is still there")
{
    for (const auto overlap : { false, true })
    {
        for (const auto receiverFirst : { false, true })
        {
            TEST_INFO (juce::String (overlap ? "old instances alive" : "old instances gone") + (receiverFirst ? ", receiver first" : ", sender first"));
            Project project (specs());
            auto& a = project.add();
            auto& b = project.add();
            project.load (a, "Alpha");
            project.load (b, "Ducker");
            a.session->dispatch ("rackname", "Drums");
            b.session->dispatch ("wiring", "lane 0");
            REQUIRE (project.settle());
            CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " id:1 sidechain"));
            REQUIRE (project.settle());

            const auto stateA = a.state(), stateB = b.state();
            const auto idA = a.id(), idB = b.id();
            const auto wires = b.custom();

            if (! overlap)
            {
                project.remove (a);
                project.remove (b);
            }

            Rack *newA = nullptr, *newB = nullptr;

            if (receiverFirst)
                newB = &project.add (stateB);

            newA = &project.add (stateA);

            if (! receiverFirst)
                newB = &project.add (stateB);

            if (overlap)
            {
                CHECK (newA->id() != idA && newB->id() != idB);
                REQUIRE (project.settle());
                CHECK_EQ (newB->custom(), wires);       // still the old one
                project.remove (a);
                project.remove (b);
            }
            else
            {
                CHECK (newA->id() == idA && newB->id() == idB);
            }

            REQUIRE (project.settle());
            CHECK_EQ (newA->session->getRackName(), juce::String ("Drums"));
            CHECK_EQ (newB->self().lane, 0);
            CHECK (newB->custom().contains (newA->ref ("id:1") + ">id:1:sidechain"));
            CHECK (newB->wireState() == CrossWireState::waiting);

            // Saved like this it is consistent again.
            const auto againA = newA->state(), againB = newB->state();
            const auto id = newA->id();
            project.remove (*newA);
            project.remove (*newB);
            auto& lastB = project.add (againB);
            auto& lastA = project.add (againA);
            REQUIRE (project.settle());
            CHECK (lastA.id() == id);
            CHECK (lastB.wireState() == CrossWireState::waiting);
        }
    }
}

TEST_CASE ("session/link state: duplicated tracks, presets, states of other builds")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Alpha");
    project.load (b, "Beta");
    REQUIRE (project.settle());
    CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " id:1"));
    REQUIRE (project.settle());
    const auto idA = a.id(), idB = b.id();

    // A copy of the receiver listens to the same rack; a copy of the sender takes nothing away from the original.
    auto& b2 = project.add (b.state());
    auto& a2 = project.add (a.state());
    REQUIRE (project.settle());
    CHECK (a.id() == idA && b.id() == idB && b2.id() != idB && a2.id() != idA);
    CHECK_EQ (b2.custom(), b.custom());
    CHECK (b.custom().contains (a.ref ("id:1")));
    CHECK (b2.wireState() == CrossWireState::waiting);

    // The host restores the same state again (undo): the copy stays who it is.
    const auto copyId = a2.id();
    const auto stateA = a.state();
    a2.session->setState (stateA.getData(), (int) stateA.getSize());
    CHECK (a2.id() == copyId);

    // The original goes: the only copy takes over. It comes back: it is the source again.
    project.remove (a);
    CHECK (waitUntil ([&] { return b.custom().contains (a2.ref ("id:1")); }));
    auto& returned = project.add (stateA);
    CHECK (returned.id() == idA);
    CHECK (waitUntil ([&] { return b.custom().contains (returned.ref ("id:1")) && b2.custom().contains (returned.ref ("id:1")); }));

    // A preset of b in a rack that is in use: it keeps its id, and what listens to it goes on.
    const auto preset = b.state();
    a2.session->setState (preset.getData(), (int) preset.getSize());
    CHECK (a2.id() == copyId);
    CHECK (b.id() == idB);
    REQUIRE (project.settle());
    CHECK_EQ (pluginsOf (b.sees (copyId)), juce::String ("Beta"));

    // A state without an id.
    auto xml = stateXml (preset);
    xml->deleteAllChildElementsWithTagName ("LINK");
    const auto old = xmlToState (*xml);
    b.session->setState (old.getData(), (int) old.getSize());
    CHECK (b.id() == idB);
    CHECK (stateXml (b.state())->getChildByName ("LINK") != nullptr);

    // Garbage in the element.
    for (auto* value : { "", "xyz", "0000000000000000", "12345" })
    {
        xml->deleteAllChildElementsWithTagName ("LINK");
        auto* e = xml->createNewChildElement ("LINK");
        e->setAttribute ("id", value);
        e->setAttribute ("lane", "-77");
        const auto bad = xmlToState (*xml);
        b.session->setState (bad.getData(), (int) bad.getSize());
        CHECK (b.id() == idB);
        CHECK_EQ (b.self().lane, -1);
    }
}

TEST_CASE ("session/link state: a rack without a link keeps id and wires")
{
    Project project (specs());
    juce::MemoryBlock saved;
    juce::String wires;
    InstanceId id = 0;

    {
        auto& a = project.add();
        auto& b = project.add();
        project.load (b, "Beta");
        REQUIRE (project.settle());
        CHECK (b.session->dispatchLine ("wire " + a.ref ("in") + " id:1"));
        saved = b.state();
        wires = b.custom();
        id = b.id();
        project.remove (a);
        project.remove (b);
    }

    auto& r = project.add (false);
    r.session->setState (saved.getData(), (int) saved.getSize());
    CHECK (r.id() == id);
    CHECK_EQ (r.custom(), wires);
    CHECK (r.wireState() == CrossWireState::off);
    r.session->startLink (project.group);
    CHECK (r.id() == id);
    CHECK (r.wireState() == CrossWireState::missing);
}

TEST_CASE ("session/link: rack:link and rack:link_latency can be changed while it runs")
{
    Project project (specs());
    auto& a = project.add();
    auto& b = project.add();
    project.load (a, "Alpha");
    project.load (b, "Ducker");
    project.prepare();
    REQUIRE (project.settle());
    CHECK (b.session->dispatchLine ("wire " + a.ref ("id:1") + " id:1 sidechain"));
    REQUIRE (project.settle());
    CHECK_EQ (b.latency(), 64 + kBlock);
    const auto idA = a.id(), idB = b.id();
    const auto wires = b.custom();

    project.config->save ("rack:link_latency = 1000");
    CHECK_EQ (b.latency(), 64 + kBlock);
    CHECK (waitUntil ([&] { return b.latency() == 64 + 1000; }));

    project.config->save ("rack:link = false");
    CHECK (! a.session->isLinkOn() && ! b.session->isLinked());
    CHECK_EQ (b.latency(), 0);
    CHECK (b.wireState() == CrossWireState::off);
    CHECK_EQ (b.custom(), wires);
    CHECK (b.ask (idA, "bypass all").contains ("not linked"));

    project.config->save ("");
    REQUIRE (project.settle());
    CHECK (a.id() == idA && b.id() == idB);
    CHECK (b.wireState() == CrossWireState::waiting);
    CHECK_EQ (b.latency(), 64 + kBlock);
}

TEST_CASE ("session/link: the host hears about edits, not about restored states")
{
    Project project (specs());
    auto& a = project.add();
    project.load (a, "Beta");
    pumpMessages (50);
    a.projectChanges = 0;

    const auto edits = [&] (const juce::String& line)
    {
        a.projectChanges = 0;
        CHECK (a.session->dispatchLine (line));
        CHECK_EQ (a.projectChanges, 0);     // not in the middle of it
        pumpMessages (20);
        return a.projectChanges;
    };

    CHECK_EQ (edits ("wire in out"), 1);
    CHECK_EQ (edits ("wiring place id:1 1 2"), 1);
    CHECK_EQ (edits ("wiring lane 2"), 1);
    CHECK_EQ (edits ("rackname X"), 1);
    CHECK_EQ (edits ("routing serial"), 1);
    CHECK_EQ (edits ("routing serial"), 0);
    CHECK_EQ (edits ("wire in out in"), 0);

    const auto state = a.state();
    a.projectChanges = 0;
    a.session->setState (state.getData(), (int) state.getSize());
    a.session->setTrackProperties (juce::String ("Track"), std::nullopt);
    pumpMessages (100);
    CHECK_EQ (a.projectChanges, 0);
}
