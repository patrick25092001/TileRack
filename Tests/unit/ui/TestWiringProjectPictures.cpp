// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// The "All tracks" view of the wiring editor as pictures in the output folder (nothing is shown on screen).

#include "WiringPanelDriver.h"

using namespace tr::test;
using namespace tr::test::wiringtest;
using tr::CrossWireState;

TEST_CASE ("ui/wiring/project pictures: a song")
{
    Song s;
    auto& drums = s.add ("Drums", kOrange, { "Pro-Q 4", "Saturn 2", "Pro-L 2" });
    auto& bass = s.add ("Bass", kBlue, { "Serum 2", "Pro-Q 4", "Pro-C 3" });
    auto& keys = s.add ("Keys", kPink, { "Arpeggiator", "Phrase Plant", "Trackspacer", "ValhallaRoom" }, true);
    s.open (bass);
    s.picture ("unwired");

    const auto drumEq = s.plugin (drums, 0), bassComp = s.plugin (bass, 2), spacer = s.plugin (keys, 2);
    s.drag (s.port (drumEq, Port::audioOut), s.port (bassComp, Port::sidechainIn));
    s.settle();
    s.drag (s.port (s.at (bass, out), Port::audioOut), s.port (spacer, Port::sidechainIn));
    s.settle();
    s.drag (s.port (s.plugin (keys, 0), Port::midiOut), s.port (s.plugin (bass, 0), Port::midiIn));
    s.settle();
    s.drag (s.port (s.at (keys, out), Port::audioOut), s.port (s.plugin (drums, 1), Port::audioIn), Mods::ctrlModifier);
    s.settle();
    CHECK (s.plays (bass, drumEq, bassComp, WireType::sidechain));
    CHECK (s.plays (keys, NodeRef::remote (bass.id(), out), spacer, WireType::sidechain));

    // Sound, so that the wires come alive.
    s.project.prepare (256);
    s.project.makeInputs (48000);
    std::vector<Rack*> order;
    for (auto& r : s.project.racks)
        order.push_back (&r);

    for (int t = 4096; t <= 48000; t += 4096)
    {
        s.project.play (t, order, 256);
        sessiontest::pumpMessages (30);
    }

    sessiontest::pumpMessages (300);
    s.hover ({ 700.0f, 2.0f });
    s.picture ("song");
    s.picture ("song-150", 1.5f);

    s.hover (s.middle ({ drumEq, bassComp, WireType::sidechain }));
    s.picture ("hover-wire");
    s.hover (s.body (bassComp));
    s.picture ("hover-node", 1.5f);

    // mid-drag: over another lane, on a legal port, on one that closes a loop
    s.press (s.port (drumEq, Port::audioOut));
    s.moveTo (s.port (s.plugin (keys, 3), Port::audioIn) + Point (-60.0f, -45.0f));
    s.picture ("drag");
    s.moveTo (s.port (s.plugin (keys, 3), Port::audioIn) + Point (-6.0f, 4.0f));
    s.picture ("drag-legal", 1.5f);
    s.press (key (juce::KeyPress::escapeKey));
    s.release (s.port (s.plugin (keys, 3), Port::audioIn));
    s.press (s.port (s.plugin (drums, 2), Port::audioOut));
    s.moveTo (s.port (s.plugin (keys, 3), Port::audioIn));
    s.picture ("drag-refused");
    s.press (key (juce::KeyPress::escapeKey));
    s.release ({ 700.0f, 2.0f });

    // moving a node and a track
    s.press (s.body (s.plugin (drums, 1)) + Point (30.0f, 10.0f));
    s.moveTo (s.body (s.plugin (drums, 1)) + Point (60.0f, 130.0f));
    s.picture ("drag-node");
    s.press (key (juce::KeyPress::escapeKey));
    s.release ({ 700.0f, 2.0f });
    s.press (s.title (keys).getCentre());
    s.moveTo (s.title (drums).getCentre() + Point (0.0f, -20.0f));
    s.picture ("drag-lane");
    s.press (key (juce::KeyPress::escapeKey));
    s.release ({ 700.0f, 2.0f });

    // collapsed
    s.click (s.button (drums, LaneButton::toggle));
    s.click (s.button (keys, LaneButton::toggle));
    s.hover ({ 700.0f, 2.0f });
    s.picture ("collapsed");
    s.click (s.button (bass, LaneButton::toggle));
    s.picture ("collapsed-all", 1.5f);
    s.click (s.button (drums, LaneButton::toggle));
    s.click (s.button (bass, LaneButton::toggle));
    s.click (s.button (keys, LaneButton::toggle));

    // small windows
    s.panel->setBounds (0, 0, 736, 430);
    s.press (key ('F'));
    s.picture ("small", 1.5f);
    s.panel->setBounds (0, 0, 662, 357);
    s.press (key ('T'));
    s.picture ("single-smallest", 1.5f);
    s.panel->setBounds (0, 0, 1300, 720);
    s.press (key ('F'));
    s.picture ("single");
}

TEST_CASE ("ui/wiring/project pictures: states of the wires")
{
    Song s;
    auto& drums = s.add ("Drums", kOrange, { "Pro-Q 4" });
    auto& bass = s.add ("Bass", {}, { "Pro-C 3", "Saturn 2" });
    auto& vox = s.add ("", {}, { "Trackspacer" });
    s.open (bass);
    s.project.settle();
    const auto ref = [] (Rack& r, const char* n) { return r.ref (n); };

    // Nothing is played yet: no signal. The other two were made at the same time and form a loop.
    CHECK (bass.session->dispatchLine ("wire " + ref (drums, "id:1") + " id:1 sidechain"));
    CHECK (bass.session->dispatchLine ("wire " + ref (vox, "id:1") + " id:2"));
    CHECK (vox.session->dispatchLine ("wire " + ref (bass, "id:2") + " id:1 sidechain"));
    CHECK (s.settle());
    s.picture ("states");
    s.press (key ('T'));
    s.picture ("single-states");
    s.press (key ('T'));

    // The host renders the bass far ahead of the drums: too late.
    s.project.prepare (256);
    s.project.makeInputs (80000);

    const auto isLate = [&]
    {
        const auto info = bass.self();
        return std::any_of (info.incoming.begin(), info.incoming.end(), [] (auto& c) { return c.state == CrossWireState::late; });
    };

    const auto play = [&] (std::vector<Rack*> racks, int from, int numBlocks)
    {
        s.project.head.position = from * 256;
        s.project.play ((from + numBlocks) * 256, racks, 256);
    };

    play ({ &bass }, 0, 5);

    for (int block = 0; block < 280 && ! isLate(); block += 5)
    {
        play ({ &bass }, block + 5, 5);
        play ({ &drums, &vox }, block, 5);
        sessiontest::pumpMessages (30);
    }

    CHECK (isLate());
    s.panel->setSize (1501, 860);       // (it looks at the racks again)
    s.probe->setAllTracks (false);
    s.probe->setAllTracks (true);
    s.picture ("late");
    const Wire late { s.at (drums, NodeRef::plugin (1)), NodeRef::plugin (1), WireType::sidechain };
    s.hover (s.middle (late));
    s.picture ("late-hover");
    s.project.remove (drums);
    s.settle();
    s.picture ("rack-gone");
}

TEST_CASE ("ui/wiring/project pictures: many tracks, one track, none linked")
{
    {
        Song s;
        const char* names[] { "Kick", "Snare", "Hats", "Drum Bus", "Bass", "Sub", "Lead Vocals With A Very Long Name", "Backings", "Guitar L", "Guitar R", "Synth Pad", "Master" };
        const juce::Colour colours[] { kOrange, kOrange, kOrange, kYellow, kBlue, juce::Colours::black, kPink, kPink, kGreen, kGreen, {}, juce::Colours::white };
        std::vector<Rack*> racks;

        for (int i = 0; i < 12; ++i)
            racks.push_back (&s.add (names[i], colours[i], { "Pro-Q 4", "Pro-C 3", i % 3 == 0 ? "Pro-L 2" : "Saturn 2" }));

        s.open (*racks[4]);

        for (auto [from, to] : { std::pair (0, 3), { 1, 3 }, { 2, 3 }, { 0, 4 }, { 0, 5 }, { 4, 10 }, { 6, 7 }, { 3, 11 } })
            CHECK_EQ (racks[4]->ask (racks[(size_t) to]->id(), "wire " + racks[(size_t) from]->ref ("out") + (from == 0 && to > 3 ? " id:2 sidechain" : " id:1")), juce::String());

        s.settle();
        s.picture ("twelve");
        s.press (key ('F'));
        s.picture ("twelve-fit");
        s.panel->setBounds (0, 0, 736, 430);
        s.picture ("twelve-small", 1.5f);
    }

    {
        Song s;
        auto& only = s.add ("Drums", kOrange, { "Pro-Q 4", "Pro-C 3" });
        s.open (only, 1100, 640);
        s.picture ("alone");
        s.panel->setBounds (0, 0, 662, 357);
        s.picture ("alone-smallest", 1.5f);
    }

    {
        Song s ("rack {\n link = false\n}\n");
        auto& only = s.add ("", {}, {});
        s.open (only, 1100, 640);
        s.picture ("link-off");
    }
}
