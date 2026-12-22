// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// TileRack's AudioProcessor (docs/SPEC.md section 9). Both plugin variants compile this file; TILERACK_INSTRUMENT
// (0/1) selects the bus layout. Do not use JucePlugin_* macros here (the test runner compiles this file too).

#include "session/RackSession.h"
#include "engine/MacroBank.h"
#include "BuildInfo.h"

#ifndef TILERACK_INSTRUMENT
 #define TILERACK_INSTRUMENT 0
#endif

namespace tr::ui
{
class PopoutWindows;
}

namespace tr
{
constexpr const char* kProductName = TILERACK_INSTRUMENT ? "TileRack Instrument" : "TileRack";
constexpr const char* kVersionString = TILERACK_VERSION_STRING;     // from project() in CMakeLists.txt
}

class TileRackProcessor : public juce::AudioProcessor
{
public:
    explicit TileRackProcessor (tr::RackSession::InstanceFactory* factoryForTests = nullptr);
    ~TileRackProcessor() override;

    //== juce::AudioProcessor ===================================================================================
    const juce::String getName() const override;
    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int) override;
    const juce::String getProgramName (int) override;
    void changeProgramName (int, const juce::String&) override;

    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    /** Host bypass: the input delayed by the reported latency (the rack keeps running, 10 ms crossfade). */
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlockBypassed;

    bool hasEditor() const override;
    juce::AudioProcessorEditor* createEditor() override;

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    /** The track's name and colour stand for this rack in the other racks of the project. */
    void updateTrackProperties (const TrackProperties&) override;

    //== TileRack ===============================================================================================
    tr::RackSession& getSession() noexcept;
    tr::engine::MacroBank& getMacroBank() noexcept;
    /** Hosted plugins in windows of their own, while the editor is closed. */
    tr::ui::PopoutWindows& getPopouts() noexcept;
    static constexpr bool isInstrumentVariant = TILERACK_INSTRUMENT != 0;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TileRackProcessor)
};
