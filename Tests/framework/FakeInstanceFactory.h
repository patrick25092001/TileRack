// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// RackSession::InstanceFactory for session tests: maps PluginDescription names to FakePlugin specs (docs/SPEC.md 5.3).
// Header for the session tests; the implementation lives in Tests/unit/session/FakeInstanceFactory.cpp (only the
// runners that compile session code pick it up).
//
//   tr::test::FakeInstanceFactory factory;
//   const auto desc = factory.add ({ .name = "Pro-Q 4", .manufacturer = "FabFilter", .latency = 64 });
//   tr::RackSession session (false, &factory);
//   session.loadPlugin (desc);

#include "FakePlugins.h"
#include "session/RackSession.h"

#include <functional>
#include <map>

namespace tr::test
{

class FakeInstanceFactory : public tr::RackSession::InstanceFactory
{
public:
    /** Registers (or replaces) a spec under spec.name and returns the description that loads it. */
    juce::PluginDescription add (const FakePlugin::Spec&);

    /** Forgets a name, so loading it fails like an uninstalled plugin. */
    void remove (const juce::String& name);
    bool contains (const juce::String& name) const;

    /** The registered description for a name (an empty description if unknown). */
    juce::PluginDescription describe (const juce::String& name) const;
    juce::Array<juce::PluginDescription> getAllDescriptions() const;

    /** Looks the spec up by description.name (falls back to a "fake:<name>" fileOrIdentifier). Unknown names return
        nullptr with an error. */
    std::unique_ptr<juce::AudioPluginInstance> create (const juce::PluginDescription&, double sampleRate, int blockSize,
                                                       juce::String& error) override;

    int getNumCreated() const noexcept            { return numCreated; }
    /** The most recently created fake. Raw pointer: the session owns it and may have destroyed it since. */
    FakePlugin* getLastCreated() const noexcept   { return lastCreated; }

    /** Called with every new fake before it is returned (e.g. to set customState or parameters). */
    std::function<void (FakePlugin&)> onCreate;

private:
    std::map<juce::String, FakePlugin::Spec> specs;
    int numCreated = 0;
    FakePlugin* lastCreated = nullptr;
};

} // namespace tr::test
