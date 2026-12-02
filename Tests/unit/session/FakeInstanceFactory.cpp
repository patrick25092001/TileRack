// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// Implementation of Tests/framework/FakeInstanceFactory.h (written by the engine task). It lives here because only the
// runners that compile session code (TRTest_session, TileRackTests) include Tests/unit/session.

#include "framework/FakeInstanceFactory.h"

namespace tr::test
{

juce::PluginDescription FakeInstanceFactory::add (const FakePlugin::Spec& spec)
{
    specs[spec.name] = spec;
    return describeFake (spec);
}

void FakeInstanceFactory::remove (const juce::String& name)
{
    specs.erase (name);
}

bool FakeInstanceFactory::contains (const juce::String& name) const
{
    return specs.count (name) > 0;
}

juce::PluginDescription FakeInstanceFactory::describe (const juce::String& name) const
{
    const auto it = specs.find (name);
    return it != specs.end() ? describeFake (it->second) : juce::PluginDescription {};
}

juce::Array<juce::PluginDescription> FakeInstanceFactory::getAllDescriptions() const
{
    juce::Array<juce::PluginDescription> result;

    for (auto& [name, spec] : specs)
        result.add (describeFake (spec));

    return result;
}

std::unique_ptr<juce::AudioPluginInstance> FakeInstanceFactory::create (const juce::PluginDescription& description,
                                                                        double sampleRate, int blockSize,
                                                                        juce::String& error)
{
    auto it = specs.find (description.name);

    if (it == specs.end() && description.fileOrIdentifier.startsWith ("fake:"))
        it = specs.find (description.fileOrIdentifier.fromFirstOccurrenceOf ("fake:", false, false));

    if (it == specs.end())
    {
        error = "Unknown fake plugin '" + description.name + "'";
        return nullptr;
    }

    auto fake = makeFake (it->second);
    fake->setRateAndBufferSizeDetails (sampleRate > 0.0 ? sampleRate : 48000.0, blockSize > 0 ? blockSize : 512);

    ++numCreated;
    lastCreated = fake.get();

    if (onCreate != nullptr)
        onCreate (*fake);

    error.clear();
    return fake;
}

} // namespace tr::test
