// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionTestUtils.h"
#include "LegacyStates.h"

// Wired routing as the session sees it: editing, dispatchers, loading / closing / reopening with a custom wiring, state.

using namespace tr::test;
using namespace tr::test::sessiontest;
using namespace tr::engine;

namespace
{
    /** Effects without MIDI (so only their audio wires matter), a synth, an arpeggiator and a compressor with sidechain. */
    std::vector<Spec> wiringSpecs()
    {
        return {
            { .name = "Alpha", .gain = 0.5f, .acceptsMidi = false },
            { .name = "Beta", .gain = 0.5f, .acceptsMidi = false },
            { .name = "Gamma", .gain = 0.5f, .acceptsMidi = false },
            { .name = "Synth", .instrument = true },
            { .name = "Arp", .midiOut = true },
            { .name = "Ducker", .sidechain = true, .acceptsMidi = false },
        };
    }

    RigOptions wiringOptions (const juce::String& configText = {}, bool instrument = false)
    {
        return { .specs = wiringSpecs(), .configText = configText, .instrument = instrument };
    }

    juce::String idText (WindowId id)   { return "id:" + juce::String ((juce::int64) id); }

    /** "id:1>out in>id:1 in>id:2/midi" (sorted), so that failures are readable. */
    juce::String describe (const Wiring& wiring)
    {
        juce::StringArray lines;

        for (auto& w : wiring.getWires())
            lines.add (toString (w.from) + ">" + toString (w.to)
                         + (w.type == WireType::audio ? juce::String() : "/" + juce::String (toString (w.type))));

        lines.sort (false);
        return lines.joinIntoString (" ");
    }

    juce::String describe (const std::optional<Wiring>& wiring)
    {
        return wiring.has_value() ? describe (*wiring) : juce::String ("(none)");
    }

    /** The same format from "in>1 1>out 2>3/sidechain". */
    juce::String wires (const juce::String& text)
    {
        juce::StringArray lines;

        for (auto& token : juce::StringArray::fromTokens (text, " ", {}))
        {
            const auto node = [] (const juce::String& n) { return n.containsOnly ("0123456789") ? "id:" + n : n; };
            const auto type = token.fromFirstOccurrenceOf ("/", true, false);
            const auto ends = token.upToFirstOccurrenceOf ("/", false, false);

            if (token.isNotEmpty())
                lines.add (node (ends.upToFirstOccurrenceOf (">", false, false)) + ">"
                             + node (ends.fromFirstOccurrenceOf (">", false, false)) + type);
        }

        lines.sort (false);
        return lines.joinIntoString (" ");
    }

    juce::String custom (Rig& rig)      { return describe (rig.engine().getCustomWiring()); }
    juce::String effective (Rig& rig)   { return describe (rig.session->getWiring()); }

    float dcThrough (Rig& rig, float level = 0.5f, int blocks = 20)
    {
        const auto out = runDc (*rig.session, level, blocks);
        return out.getSample (0, out.getNumSamples() - 1);
    }
}

//==============================================================================
TEST_CASE ("session/wiring edit: a classic mode becomes wired with its implied wiring plus the edit")
{
    Rig rig (wiringOptions());
    rig.session->prepare (kRate, kBlock, 2, 0);
    rig.load ("Alpha");
    rig.load ("Beta");

    CHECK_EQ (effective (rig), wires ("in>1 1>2 2>out"));
    CHECK_EQ (custom (rig), juce::String ("(none)"));
    CHECK_NEAR (dcThrough (rig), 0.125, 1.0e-4);

    rig.rec.clear();
    CHECK (rig.session->dispatch ("wire", "id:1 out"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), wires ("in>1 1>2 1>out 2>out"));
    CHECK_EQ (effective (rig), custom (rig));
    CHECK_EQ (rig.rec.count ("chain"), 1);
    CHECK_EQ (rig.rec.count ("layout"), 0);
    CHECK (rig.rec.notes.empty());
    CHECK_NEAR (dcThrough (rig), 0.375, 1.0e-4);    // 0.25 + 0.125

    rig.session->release();
}

TEST_CASE ("session/wiring edit: parallel and workspaces convert from what they sound like")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("routing", "parallel"));
    CHECK (rig.session->dispatch ("unwire", "in id:2"));
    CHECK_EQ (custom (rig), wires ("in>1 1>out 2>out"));

    // The edit replaces the wiring that was stored before.
    CHECK (rig.session->dispatch ("movetoworkspacesilent", "2 id:2"));
    CHECK (rig.session->dispatch ("routing", "workspaces"));
    CHECK_EQ (custom (rig), wires ("in>1 1>out 2>out"));
    CHECK (rig.session->dispatch ("wire", "id:1 id:2"));
    CHECK_EQ (custom (rig), wires ("in>1 1>out in>2 1>2 2>out"));
    CHECK (rig.engine().getRouting() == Routing::wired);
}

TEST_CASE ("session/wiring edit: editWiring that returns false changes nothing")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.rec.clear();

    CHECK (! rig.session->editWiring ([] (Wiring& w) { w.clear(); return false; }));
    CHECK (! rig.session->editWiring ({}));
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK_EQ (custom (rig), juce::String ("(none)"));
    CHECK_EQ (rig.rec.count ("chain"), 0);

    CHECK (rig.session->editWiring ([] (Wiring& w) { w.clear(); return true; }));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), juce::String());
    CHECK_EQ (rig.rec.count ("chain"), 1);

    // Wires to windows that don't exist are not stored.
    CHECK (rig.session->editWiring ([] (Wiring& w)
    {
        const auto all = [] (NodeRef) { return NodeCaps { true, true, true, true, true }; };
        return w.connect ({ NodeRef::in(), NodeRef::plugin (77), WireType::audio }, all)
                && w.connect ({ NodeRef::in(), NodeRef::plugin (1), WireType::audio }, all);
    }));
    CHECK_EQ (custom (rig), wires ("in>1"));
}

TEST_CASE ("session/wiring: serial and back to wired keeps the custom wiring")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("unwire", "id:1 id:2"));
    const auto own = custom (rig);
    CHECK_EQ (own, wires ("in>1 2>out"));

    CHECK (rig.session->dispatch ("routing", "serial"));
    CHECK_EQ (effective (rig), wires ("in>1 1>2 2>out"));
    CHECK_EQ (custom (rig), own);

    CHECK (rig.session->dispatch ("routing", "wired"));
    CHECK_EQ (effective (rig), own);
}

TEST_CASE ("session/wiring snapshots: undo and redo across modes and closed plugins")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");

    const auto serial = rig.session->getWiringSnapshot();
    CHECK (serial.routing == Routing::serial);
    CHECK (! serial.custom.has_value());

    CHECK (rig.session->dispatch ("wire", "in out"));
    const auto first = rig.session->getWiringSnapshot();
    CHECK (rig.session->dispatch ("unwire", "id:1 id:2"));
    const auto second = rig.session->getWiringSnapshot();

    rig.rec.clear();
    rig.session->restoreWiringSnapshot (first);
    CHECK_EQ (custom (rig), wires ("in>1 1>2 2>out in>out"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (rig.rec.count ("chain"), 1);

    rig.session->restoreWiringSnapshot (serial);
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK_EQ (custom (rig), juce::String ("(none)"));

    rig.session->restoreWiringSnapshot (second);
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), wires ("in>1 2>out in>out"));

    rig.session->closeWindow (1);
    rig.session->restoreWiringSnapshot (first);
    CHECK_EQ (custom (rig), wires ("2>out in>out"));
}

//==============================================================================
TEST_CASE ("session/dispatch wire and unwire: types, focused, separators")
{
    Rig rig (wiringOptions());
    rig.session->prepare (kRate, kBlock, 2, 0);
    rig.load ("Alpha");
    rig.load ("Arp");
    rig.load ("Synth");
    rig.load ("Ducker");
    CHECK (rig.session->dispatch ("wiring", "clear"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), juce::String());

    rig.rec.clear();
    CHECK (rig.session->dispatch ("wire", "in id:1"));
    CHECK (rig.session->dispatch ("wire", "id:1, focused, sidechain"));    // Ducker
    CHECK (rig.session->dispatch ("WIRE", "id:1  FOCUSED  AUDIO"));
    CHECK (rig.session->dispatch ("wire", "in id:2 midi"));
    CHECK (rig.session->dispatch ("wire", "id:2 id:3 midi"));
    CHECK (rig.session->dispatch ("wire", "sc focused sidechain"));
    CHECK (rig.session->dispatchLine ("wire focused out"));
    CHECK_MSG (rig.rec.notes.empty(), rig.rec.lastNoteText());
    CHECK_EQ (custom (rig), wires ("in>1 1>4/sidechain 1>4 in>2/midi 2>3/midi sc>4/sidechain 4>out"));

    // One type, then all that are left between two nodes.
    CHECK (rig.session->dispatch ("unwire", "id:1 focused sidechain"));
    CHECK_EQ (custom (rig), wires ("in>1 1>4 in>2/midi 2>3/midi sc>4/sidechain 4>out"));
    CHECK (rig.session->dispatch ("wire", "id:1 focused sidechain"));
    CHECK (rig.session->dispatch ("unwire", "id:1 focused"));
    CHECK_EQ (custom (rig), wires ("in>1 in>2/midi 2>3/midi sc>4/sidechain 4>out"));
    CHECK (rig.session->dispatch ("unwire", "id:2 id:3 all"));
    CHECK_EQ (custom (rig), wires ("in>1 in>2/midi sc>4/sidechain 4>out"));
    CHECK (rig.rec.notes.empty());

    rig.session->release();
}

TEST_CASE ("session/dispatch wire and unwire: every error is a notification and changes nothing")
{
    Rig rig (wiringOptions());

    CHECK (rig.session->dispatch ("wire", "in focused"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "no plugin is focused"), 1);

    rig.session->prepare (kRate, kBlock, 2, 0);
    rig.load ("Alpha");
    rig.load ("Beta");
    rig.load ("Synth");

    const auto fails = [&rig] (const juce::String& dispatcher, const juce::String& args, const juce::String& message)
    {
        rig.rec.clear();
        const auto handled = rig.session->dispatch (dispatcher, args);
        CHECK_MSG (handled, dispatcher + " " + args);
        CHECK_MSG (rig.rec.countNotes (Notification::Kind::error, message) == 1,
                   dispatcher + " " + args + " -> " + rig.rec.lastNoteText());
        CHECK_EQ (rig.rec.count ("chain"), 0);
        CHECK (rig.engine().getRouting() == Routing::serial);
        CHECK_EQ (custom (rig), juce::String ("(none)"));
    };

    fails ("wire", "", "expected FROM TO");
    fails ("wire", "in", "expected FROM TO");
    fails ("wire", "in id:1 audio please", "expected FROM TO");
    fails ("wire", "input id:1", "'input' is not a node");
    fails ("wire", "in Alpha", "'Alpha' is not a node");
    fails ("wire", "in id:99", "no plugin id:99");
    fails ("wire", "id:99 out", "no plugin id:99");
    fails ("wire", "in id:1 video", "'video' is not a wire type");
    fails ("wire", "in id:1 all", "'all' is not a wire type");
    fails ("wire", "in id:1", "Already connected");
    fails ("wire", "id:1 id:1", "itself");
    fails ("wire", "id:2 id:1", "feedback loop");
    fails ("wire", "out id:1", "output");
    fails ("wire", "id:1 in", "input of the rack");
    fails ("wire", "id:1 sc", "input of the rack");
    fails ("wire", "in id:3", "no audio input");
    fails ("wire", "in id:1 sidechain", "no sidechain input");
    fails ("wire", "in id:1 midi", "MIDI");
    fails ("wire", "id:1 id:3 midi", "no MIDI output");
    fails ("unwire", "", "expected FROM TO");
    fails ("unwire", "in id:1 audio all", "expected FROM TO");
    fails ("unwire", "in nobody", "'nobody' is not a node");
    fails ("unwire", "id:99 out", "no plugin id:99");
    fails ("unwire", "in id:1 video", "'video' is not a wire type");
    fails ("unwire", "in id:1 midi", "no midi wire from in to id:1");
    fails ("unwire", "id:1 in", "no wire from id:1 to in");
    fails ("wiring", "", "expected reset or clear");
    fails ("wiring", "undo", "expected reset or clear");

    rig.session->release();
}

TEST_CASE ("session/dispatch wire: the instrument variant has no audio or sidechain input")
{
    Rig rig (wiringOptions ({}, true));
    rig.session->prepare (kRate, kBlock, 0, 0);
    rig.load ("Ducker");
    rig.rec.clear();
    CHECK (rig.session->dispatch ("wire", "in id:1"));
    CHECK (rig.session->dispatch ("wire", "sc id:1 sidechain"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error, "no audio output"), 2);
    rig.session->release();
}

TEST_CASE ("session/dispatch wiring reset and clear, exec wiring")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");

    CHECK (rig.session->dispatch ("wiring", "clear"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), juce::String());

    CHECK (rig.session->dispatch ("routing", "parallel"));
    rig.rec.clear();
    CHECK (rig.session->dispatch ("wiring", "Reset"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), wires ("in>1 1>2 2>out"));
    CHECK_EQ (rig.rec.count ("chain"), 1);

    rig.rec.handleUi = true;
    CHECK (rig.session->dispatch ("exec", "wiring"));
    CHECK_EQ (rig.rec.uiCalls.joinIntoString (","), juce::String ("exec|wiring"));
}

//==============================================================================
TEST_CASE ("session/wiring load: a new plugin is spliced in after the one it follows")
{
    Rig rig (wiringOptions());
    rig.session->prepare (kRate, kBlock, 2, 0);
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("wire", "id:1 out"));
    REQUIRE (custom (rig) == wires ("in>1 1>2 1>out 2>out"));

    // Follows the focused plugin.
    rig.wm().focusWindow (1);
    rig.load ("Gamma");
    CHECK_EQ (custom (rig), wires ("in>1 1>3 3>2 3>out 2>out"));
    CHECK_EQ (rig.rec.lastNoteText(), juce::String ("Loaded Gamma"));
    CHECK_NEAR (dcThrough (rig), 0.5 * (0.25 + 0.125), 1.0e-4);

    // An explicit position in the chain: after Beta, the last one.
    rig.load ("Alpha", { .chainIndex = 3 });
    CHECK_EQ (custom (rig), wires ("in>1 1>3 3>2 3>out 2>4 4>out"));

    // First in the chain: it follows nothing, so it goes before the output.
    rig.load ("Beta", { .chainIndex = 0 });
    CHECK_EQ (custom (rig), wires ("in>1 1>3 3>2 3>5 2>4 4>5 5>out"));

    rig.session->release();
}

TEST_CASE ("session/wiring load: instruments, MIDI and the host's sidechain")
{
    Rig rig (wiringOptions());
    rig.session->prepare (kRate, kBlock, 2, 2);
    CHECK (rig.session->dispatch ("routing", "wired"));
    CHECK_EQ (custom (rig), wires ("in>out"));

    rig.load ("Synth");
    CHECK_EQ (custom (rig), wires ("in>out 1>out in>1/midi"));

    rig.load ("Ducker");
    CHECK_EQ (custom (rig), wires ("in>out 1>2 2>out in>1/midi sc>2/sidechain"));

    rig.load ("Arp", { .chainIndex = 0 });
    rig.wm().focusWindow (3);
    rig.load ("Synth");
    CHECK (rig.engine().getCustomWiring()->contains ({ NodeRef::plugin (3), NodeRef::plugin (4), WireType::midi }));
    CHECK (! rig.engine().getCustomWiring()->contains ({ NodeRef::in(), NodeRef::plugin (4), WireType::midi }));
    CHECK (rig.engine().getCustomWiring()->contains ({ NodeRef::plugin (4), NodeRef::out(), WireType::audio }));

    rig.session->release();
}

TEST_CASE ("session/wiring load: the first plugin of an empty wired rack")
{
    Rig rig (wiringOptions ("rack:routing = wired\n"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), wires ("in>out"));
    rig.session->prepare (kRate, kBlock, 2, 0);
    CHECK_NEAR (dcThrough (rig), 0.5, 1.0e-4);

    rig.load ("Alpha");
    CHECK_EQ (custom (rig), wires ("in>1 1>out"));
    CHECK_NEAR (dcThrough (rig), 0.25, 1.0e-4);
    rig.session->release();
}

TEST_CASE ("session/wiring load: auto_wire = false leaves it unwired and says so")
{
    Rig rig (wiringOptions ("rack:auto_wire = false\n"));
    rig.load ("Alpha");
    CHECK_EQ (rig.rec.lastNoteText(), juce::String ("Loaded Alpha"));      // serial: nothing to say
    CHECK (rig.session->dispatch ("routing", "wired"));

    rig.load ("Beta");
    CHECK_EQ (custom (rig), wires ("in>1 1>out"));
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::success, "Loaded Beta, not wired"), 1);

    // It plays in serial mode, so there is nothing to warn about there.
    CHECK (rig.session->dispatch ("routing", "serial"));
    rig.load ("Gamma");
    CHECK_EQ (rig.rec.lastNoteText(), juce::String ("Loaded Gamma"));
    CHECK_EQ (custom (rig), wires ("in>1 1>out"));

    // Reopening restores wires, whatever the option says; a plugin without wires comes back without.
    rig.session->closeWindow (1);
    CHECK_EQ (custom (rig), wires ("in>out"));
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (custom (rig), wires ("in>4 4>out"));
    rig.session->closeWindow (2);
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (custom (rig), wires ("in>4 4>out"));
}

TEST_CASE ("session/wiring: loading and closing in a classic mode keeps the custom wiring complete")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("wire", "in id:2"));
    CHECK (rig.session->dispatch ("routing", "serial"));

    rig.load ("Gamma");
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK_EQ (custom (rig), wires ("in>1 in>2 1>2 2>3 3>out"));

    rig.session->closeWindow (2);
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK_EQ (custom (rig), wires ("in>1 in>3 1>3 3>out"));
    CHECK_EQ (effective (rig), wires ("in>1 1>3 3>out"));
}

//==============================================================================
TEST_CASE ("session/wiring close: the gap is healed, reopenclosed restores the wires and removes the bridges")
{
    Rig rig (wiringOptions());
    rig.session->prepare (kRate, kBlock, 2, 0);
    rig.load ("Alpha");
    rig.load ("Beta");
    rig.load ("Ducker");
    CHECK (rig.session->dispatch ("wire", "id:2 id:3 sidechain"));
    CHECK (rig.session->dispatch ("wire", "id:1 id:3"));
    REQUIRE (custom (rig) == wires ("in>1 1>2 2>3 2>3/sidechain 1>3 3>out"));
    rig.session->setNodePosition (NodeRef::plugin (2), juce::Point<float> (120.0f, -40.5f));

    rig.rec.clear();
    rig.session->closeWindow (2);
    CHECK_EQ (rig.rec.count ("chain"), 1);
    CHECK_EQ (custom (rig), wires ("in>1 1>3 1>3/sidechain 3>out"));
    CHECK (! rig.session->getNodePosition (NodeRef::plugin (2)).has_value());

    // The bridge 1>3/sidechain goes, 1>3 was there before and stays.
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    REQUIRE (rig.session->getPlugin (4) != nullptr);
    CHECK_EQ (custom (rig), wires ("in>1 1>4 4>3 4>3/sidechain 1>3 3>out"));
    REQUIRE (rig.session->getNodePosition (NodeRef::plugin (4)).has_value());
    CHECK (*rig.session->getNodePosition (NodeRef::plugin (4)) == juce::Point<float> (120.0f, -40.5f));

    rig.session->release();
}

TEST_CASE ("session/wiring reopen: several closed plugins find each other again")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    rig.load ("Gamma");
    CHECK (rig.session->dispatch ("routing", "wired"));

    rig.session->closeWindow (1);
    rig.session->closeWindow (2);
    CHECK_EQ (custom (rig), wires ("in>3 3>out"));

    CHECK (rig.session->dispatch ("reopenclosed", ""));     // Beta = 4
    CHECK_EQ (custom (rig), wires ("in>4 4>3 3>out"));
    CHECK (rig.session->dispatch ("reopenclosed", ""));     // Alpha = 5, wired to the new Beta
    CHECK_EQ (custom (rig), wires ("in>5 5>4 4>3 3>out"));
}

TEST_CASE ("session/wiring reopen: other ends that are gone, and no wiring when it was closed")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("routing", "wired"));
    rig.load ("Gamma");
    CHECK (rig.session->dispatch ("unwire", "in id:1"));
    CHECK (rig.session->dispatch ("unwire", "id:2 id:3"));
    REQUIRE (custom (rig) == wires ("1>2 3>out"));

    // Only the wires it had come back, not the ones a loaded plugin would get.
    rig.session->closeWindow (1);
    CHECK_EQ (custom (rig), wires ("3>out"));
    CHECK (rig.session->editWiring ([] (Wiring& w) { w.clear(); return true; }));
    CHECK (rig.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (custom (rig), wires ("4>2"));

    // Nothing is known about its wires: spliced in like a loaded plugin (it follows none, so before the output).
    Rig other (wiringOptions());
    other.load ("Alpha");
    other.load ("Beta");
    other.session->closeWindow (1);
    CHECK (other.session->dispatch ("routing", "wired"));
    CHECK (other.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (custom (other), wires ("in>2 2>3 3>out"));

    // The only other end is gone: spliced in too.
    Rig third (wiringOptions());
    third.load ("Alpha");
    third.load ("Beta");
    CHECK (third.session->dispatch ("wiring", "clear"));
    CHECK (third.session->dispatch ("wire", "id:1 id:2"));
    CHECK (third.session->dispatch ("wire", "in out"));
    third.session->closeWindow (1);
    third.session->closeWindow (2);
    third.factory.remove ("Beta");
    third.rec.clear();
    CHECK (third.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (third.rec.countNotes (Notification::Kind::error, "Beta"), 1);
    CHECK (third.session->dispatch ("reopenclosed", ""));
    CHECK_EQ (custom (third), wires ("in>3 3>out"));
}

TEST_CASE ("session/wiring: closeAllWindows forgets the custom wiring")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("unwire", "id:1 id:2"));
    rig.session->closeAllWindows();
    CHECK_EQ (custom (rig), juce::String ("(none)"));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (effective (rig), wires ("in>out"));

    // The next plugin starts a new one.
    rig.load ("Gamma");
    CHECK_EQ (custom (rig), wires ("in>3 3>out"));

    // An empty rack may have a custom wiring too.
    rig.session->closeWindow (3);
    CHECK_EQ (custom (rig), wires ("in>out"));
    rig.session->closeAllWindows();
    CHECK_EQ (custom (rig), juce::String ("(none)"));
}

//==============================================================================
TEST_CASE ("session/wiring positions: set, clamp, clear")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    using P = juce::Point<float>;
    auto& s = *rig.session;

    CHECK (! s.getNodePosition (NodeRef::in()).has_value());
    s.setNodePosition (NodeRef::in(), P (1.5f, 2.5f));
    s.setNodePosition (NodeRef::plugin (1), P (3.0f, 4.0f));
    CHECK (s.getNodePosition (NodeRef::in()) == std::optional (P (1.5f, 2.5f)));

    s.setNodePosition (NodeRef::in(), std::nullopt);
    CHECK (! s.getNodePosition (NodeRef::in()).has_value());
    s.setNodePosition (NodeRef::out(), P (std::numeric_limits<float>::quiet_NaN(), 0.0f));
    CHECK (! s.getNodePosition (NodeRef::out()).has_value());
    s.setNodePosition (NodeRef::out(), P (1.0e20f, 0.0f));
    CHECK (s.getNodePosition (NodeRef::out())->x <= 1.0e6f);

    s.clearNodePositions();
    CHECK (! s.getNodePosition (NodeRef::plugin (1)).has_value());
    CHECK (stateXml (rig.state())->getChildByName ("WIRENODES") == nullptr);
}

TEST_CASE ("session/wiring state: round trip in wired and in a classic mode, with node positions")
{
    for (auto* mode : { "wired", "parallel" })
    {
        juce::MemoryBlock saved;
        juce::String own;

        {
            Rig rig (wiringOptions());
            rig.session->prepare (kRate, kBlock, 2, 0);
            rig.load ("Alpha");
            rig.load ("Beta");
            rig.load ("Ducker");
            CHECK (rig.session->dispatch ("wire", "id:1 id:3 sidechain"));
            CHECK (rig.session->dispatch ("wire", "sc id:3 sidechain"));
            CHECK (rig.session->dispatch ("routing", mode));
            rig.session->setNodePosition (NodeRef::in(), juce::Point<float> (-200.0f, 10.25f));
            rig.session->setNodePosition (NodeRef::plugin (3), juce::Point<float> (300.0f, 77.0f));
            own = custom (rig);
            CHECK_EQ (own, wires ("in>1 1>2 2>3 1>3/sidechain sc>3/sidechain 3>out"));
            saved = rig.state();
            rig.session->release();
        }

        CHECK_EQ (stateXml (saved)->getStringAttribute ("routing"), juce::String (mode));

        for (const bool prepareFirst : { false, true })     // hosts do either
        {
            Rig rig (wiringOptions());

            if (prepareFirst)
                rig.session->prepare (kRate, kBlock, 2, 0);

            rig.rec.clear();
            rig.setState (saved);

            if (! prepareFirst)
                rig.session->prepare (kRate, kBlock, 2, 0);

            CHECK_EQ (juce::String (toString (rig.engine().getRouting())), juce::String (mode));
            CHECK_EQ (custom (rig), own);
            CHECK (rig.session->getNodePosition (NodeRef::in()) == std::optional (juce::Point<float> (-200.0f, 10.25f)));
            CHECK (rig.session->getNodePosition (NodeRef::plugin (3)) == std::optional (juce::Point<float> (300.0f, 77.0f)));
            CHECK (! rig.session->getNodePosition (NodeRef::out()).has_value());
            CHECK (rig.rec.notes.empty());
            CHECK (stateXml (rig.state())->isEquivalentTo (stateXml (saved).get(), false));
            rig.session->release();
        }
    }
}

TEST_CASE ("session/wiring state: a missing plugin keeps its wires and passes audio")
{
    juce::MemoryBlock saved;

    {
        Rig rig (wiringOptions());
        rig.load ("Alpha");
        rig.load ("Beta");
        CHECK (rig.session->dispatch ("routing", "wired"));
        rig.session->setNodePosition (NodeRef::plugin (2), juce::Point<float> (5.0f, 6.0f));
        saved = rig.state();
    }

    const auto own = wires ("in>1 1>2 2>out");

    {
        Rig rig ({ .specs = { { .name = "Alpha", .gain = 0.5f, .acceptsMidi = false } } });
        rig.session->prepare (kRate, kBlock, 2, 0);
        rig.setState (saved);
        REQUIRE (rig.session->isMissing (2));
        CHECK_EQ (custom (rig), own);
        CHECK_NEAR (dcThrough (rig), 0.25, 1.0e-4);
        CHECK (rig.session->getNodePosition (NodeRef::plugin (2)).has_value());
        saved = rig.state();

        // Closing the placeholder heals the wiring like closing a plugin.
        rig.session->closeWindow (2);
        CHECK_EQ (custom (rig), wires ("in>1 1>out"));
        rig.session->release();
    }

    Rig rig (wiringOptions());
    rig.setState (saved);
    CHECK (! rig.session->isMissing (2));
    CHECK_EQ (custom (rig), own);
}

TEST_CASE ("session/wiring state: states without wiring start without, whatever the rack was before")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("wire", "in out"));
    rig.session->setNodePosition (NodeRef::in(), juce::Point<float> (1.0f, 1.0f));

    rig.setState (legacy::sessionV1Binary());
    CHECK (rig.engine().getRouting() == Routing::serial);
    CHECK_EQ (custom (rig), juce::String ("(none)"));
    CHECK (! rig.session->getNodePosition (NodeRef::in()).has_value());
    CHECK (stateXml (rig.state())->getChildByName ("WIRING") == nullptr);

    // wired without a <WIRING>: like serial, also if the previous rack was parallel
    CHECK (rig.session->dispatch ("routing", "parallel"));
    auto xml = juce::parseXML (juce::String (legacy::kSessionV1));
    xml->setAttribute ("routing", "wired");
    rig.setState (xmlToState (*xml));
    CHECK (rig.engine().getRouting() == Routing::wired);
    CHECK_EQ (custom (rig), wires ("in>1 1>2 2>out"));
}

TEST_CASE ("session/wiring state: what was closed before a restore doesn't get wires of the new project")
{
    Rig rig (wiringOptions());
    rig.load ("Alpha");
    rig.load ("Beta");
    CHECK (rig.session->dispatch ("routing", "wired"));
    const auto saved = rig.state();
    CHECK (rig.session->dispatch ("unwire", "in id:1"));
    rig.session->closeWindow (1);       // its only wire went to Beta (2)

    rig.setState (saved);
    CHECK (rig.session->dispatch ("wiring", "clear"));
    CHECK (rig.session->dispatch ("reopenclosed", ""));     // chain position 0: only fed to the output
    CHECK_EQ (custom (rig), wires ("3>out"));
}

TEST_CASE ("session/wiring state: damaged wiring is cleaned up")
{
    auto xml = juce::parseXML (juce::String (legacy::kSessionV1));
    xml->setAttribute ("routing", "wired");
    auto* w = xml->createNewChildElement ("WIRING");
    const auto add = [w] (const char* from, const char* to, const char* type)
    {
        auto* e = w->createNewChildElement ("WIRE");
        e->setAttribute ("from", from);
        e->setAttribute ("to", to);
        e->setAttribute ("type", type);
    };

    add ("in", "id:1", "audio");
    add ("in", "id:1", "audio");            // twice
    add ("id:1", "id:2", "audio");
    add ("id:2", "id:1", "audio");          // loop
    add ("id:2", "out", "audio");
    add ("id:77", "out", "audio");          // no such window
    add ("out", "id:1", "audio");
    add ("somewhere", "out", "audio");
    add ("in", "out", "smell");
    w->createNewChildElement ("STRANGE")->addTextElement ("text");

    auto* nodes = xml->createNewChildElement ("WIRENODES");
    const auto place = [nodes] (const char* ref, const char* x, const char* y)
    {
        auto* e = nodes->createNewChildElement ("NODE");
        e->setAttribute ("ref", ref);
        e->setAttribute ("x", x);
        if (y != nullptr) e->setAttribute ("y", y);
    };

    place ("id:1", "10", "20");
    place ("id:2", "10", nullptr);
    place ("id:77", "1", "1");
    place ("nowhere", "1", "1");
    place ("out", "1e300", "1");

    Rig rig (wiringOptions());
    rig.setState (xmlToState (*xml));
    CHECK_EQ (custom (rig), wires ("in>1 1>2 2>out"));
    CHECK (rig.session->getNodePosition (NodeRef::plugin (1)) == std::optional (juce::Point<float> (10.0f, 20.0f)));
    CHECK (! rig.session->getNodePosition (NodeRef::plugin (2)).has_value());
    CHECK (! rig.session->getNodePosition (NodeRef::plugin (77)).has_value());
    CHECK (rig.session->getWindowManager().getNumWindows() == 2);
}
