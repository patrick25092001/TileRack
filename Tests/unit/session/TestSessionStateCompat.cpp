// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "SessionTestUtils.h"
#include "LegacyStates.h"

// Projects saved by earlier builds must keep loading (state format version, RackSession::Impl::migrateState).

using namespace tr::test;
using namespace tr::test::sessiontest;

namespace
{
    juce::String withRootAttribute (const juce::String& name, const juce::String& value)
    {
        auto xml = juce::parseXML (juce::String (legacy::kSessionV1));
        jassert (xml != nullptr);

        if (value.isEmpty())
            xml->removeAttribute (name);
        else
            xml->setAttribute (name, value);

        return xml->toString();
    }

    void checkLegacyRackRestored (Rig& rig)
    {
        REQUIRE (rig.session->getPlugin (1) != nullptr);
        REQUIRE (rig.session->getPlugin (2) != nullptr);
        CHECK (rig.wm().getWindow (1) != nullptr);
        CHECK (rig.wm().getWindow (2) != nullptr);
        CHECK_EQ (rig.session->getEditorSize(), tr::wm::Point (1500, 850));
        CHECK (rig.engine().getRouting() == tr::engine::Routing::serial);
        CHECK (rig.engine().getChainOrder() == std::vector<WindowId> ({ 1, 2 }));

        REQUIRE (rig.fake (1) != nullptr);
        REQUIRE (rig.fake (2) != nullptr);
        CHECK_EQ (rig.fake (1)->customState, juce::String ("alpha-0.1.0"));
        CHECK_EQ (rig.fake (2)->customState, juce::String ("beta-0.1.0"));

        auto* beta = rig.session->getPlugin (2);
        CHECK (beta->isBypassed());
        CHECK_NEAR (beta->getMix(), 0.5, 1.0e-4);
        CHECK_NEAR (beta->getGainDb(), -3.0, 1.0e-4);
        CHECK (! rig.session->getPlugin (1)->isBypassed());
    }
}

//==============================================================================
TEST_CASE ("session/state compat: a project saved by 0.1.0 (format 1) loads unchanged")
{
    Rig rig ({ .withMacros = true });
    rig.setState (legacy::sessionV1Binary());

    CHECK (rig.session->wasStateRestored());
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 0);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::warning), 0);
    checkLegacyRackRestored (rig);

    const auto mapping = rig.bank->getMapping (0);
    CHECK_EQ (mapping.window, (WindowId) 1);
    CHECK_EQ (mapping.parameterIndex, 1);

    // Saved again, it carries the current format version.
    const auto resaved = stateXml (rig.state());
    REQUIRE (resaved != nullptr);
    CHECK_EQ (resaved->getIntAttribute ("version"), 1);
    CHECK (findPluginElement (*resaved, 1) != nullptr);
    CHECK (findPluginElement (*resaved, 2) != nullptr);
}

TEST_CASE ("session/state compat: a state without a version attribute is read as format 1")
{
    Rig rig ({ .withMacros = true });
    rig.setState (legacy::sessionV1Binary (withRootAttribute ("version", {})));

    CHECK (rig.session->wasStateRestored());
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::warning), 0);
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::error), 0);
    checkLegacyRackRestored (rig);
}

TEST_CASE ("session/state compat: a newer format loads best effort and says so")
{
    Rig rig ({ .withMacros = true });
    rig.setState (legacy::sessionV1Binary (withRootAttribute ("version", "99")));

    CHECK (rig.session->wasStateRestored());
    CHECK_EQ (rig.rec.countNotes (Notification::Kind::warning, "newer TileRack"), 1);
    checkLegacyRackRestored (rig);
}
