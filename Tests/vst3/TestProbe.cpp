// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// A VST3 effect for the integration tests (Tests/unit/integration), never shipped. Everything that reaches it can be
// told apart sample by sample at its output:
//
//   output = input + sidechain / 2 + (velocity of every held note)

#include <juce_audio_processors/juce_audio_processors.h>

namespace
{
    class TestProbe final : public juce::AudioProcessor
    {
    public:
        TestProbe()
            : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                               .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                                               .withInput ("Sidechain", juce::AudioChannelSet::stereo(), true))
        {
        }

        const juce::String getName() const override                 { return "TileRack Test Probe"; }
        bool acceptsMidi() const override                           { return true; }
        bool producesMidi() const override                          { return false; }
        double getTailLengthSeconds() const override                { return 0.0; }
        int getNumPrograms() override                               { return 1; }
        int getCurrentProgram() override                            { return 0; }
        void setCurrentProgram (int) override                       {}
        const juce::String getProgramName (int) override            { return {}; }
        void changeProgramName (int, const juce::String&) override  {}
        bool hasEditor() const override                             { return false; }
        juce::AudioProcessorEditor* createEditor() override         { return nullptr; }
        void getStateInformation (juce::MemoryBlock&) override      {}
        void setStateInformation (const void*, int) override        {}
        void releaseResources() override                            {}

        void prepareToPlay (double, int) override
        {
            notes.fill (0.0f);
            level = 0.0f;
        }

        bool isBusesLayoutSupported (const BusesLayout& layouts) const override
        {
            const auto stereo = juce::AudioChannelSet::stereo();
            const auto sidechain = layouts.getChannelSet (true, 1);
            return layouts.getMainInputChannelSet() == stereo && layouts.getMainOutputChannelSet() == stereo
                && (sidechain.isDisabled() || sidechain == stereo);
        }

        void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override
        {
            auto main = getBusBuffer (buffer, true, 0);
            const auto sidechain = getBusBuffer (buffer, true, 1);

            for (int ch = 0; ch < juce::jmin (2, sidechain.getNumChannels()); ++ch)
                main.addFrom (ch, 0, sidechain, ch, 0, buffer.getNumSamples(), 0.5f);

            int position = 0;

            const auto addLevel = [&] (int until)
            {
                if (level > 0.0f)
                    for (int ch = 0; ch < 2; ++ch)
                        juce::FloatVectorOperations::add (main.getWritePointer (ch, position), level, until - position);

                position = until;
            };

            for (const auto e : midi)
            {
                const auto m = e.getMessage();

                if (! m.isNoteOnOrOff())
                    continue;

                addLevel (juce::jlimit (position, buffer.getNumSamples(), e.samplePosition));
                notes[(size_t) m.getNoteNumber()] = m.isNoteOn() ? m.getFloatVelocity() : 0.0f;
                level = 0.0f;

                for (auto velocity : notes)
                    level += velocity;
            }

            addLevel (buffer.getNumSamples());
            midi.clear();
        }

    private:
        std::array<float, 128> notes {};
        float level = 0.0f;
    };
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TestProbe();
}
