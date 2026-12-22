// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Configurable fake plugins for engine and session tests (docs/SPEC.md 5.3). Pure JUCE (no TileRack sources), so every
// test runner can link this file.
//
//   auto fx = tr::test::makeFake ({ .name = "Delay", .latency = 64, .gain = 0.5f });
//   auto synth = tr::test::makeFake ({ .name = "Synth", .instrument = true });
//
// Behaviour of processBlock (main buses):
//   effect      out[c] = in[min (c, numIns - 1)] delayed by 'latency' samples * gain (+ sidechain mean * scGain)
//   instrument  sine (amplitude 0.25 * gain) at the frequency of the last note-on; a matching note-off or all-notes-off stops it
//   midiOut     incoming note-on/off are transposed +12 and returned in the MIDI buffer (producesMidi() == true)
//   crash       crashOnProcess writes through a null pointer (an access violation for the crash guard)
// Every block is counted and the incoming note-on numbers are recorded (getNotesSeen) for MIDI routing checks.
//
// Thread notes: setLatency/setGain/setCrashOnProcess may be called while another thread processes (atomics). The
// observation getters are safe from any thread.

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <vector>

namespace tr::test
{

class FakePlugin : public juce::AudioPluginInstance
{
public:
    /** What the fake editor went through (message thread). Shared via the spec, so it outlives editor and plugin. */
    struct EditorLog
    {
        int created = 0, destroyed = 0;
        int resizes = 0;                            // resized() calls so far
        int resizesAtDestruction = 0;
        juce::Point<int> sizeAtDestruction;
        float scaleAtDestruction = 1.0f;            // last setScaleFactor value (content scale or transform)
    };

    struct Spec
    {
        juce::String name = "Fake";
        juce::String manufacturer = "TileRack Tests";
        int latency = 0;                 // pure delay in samples, reported with setLatencySamples
        float gain = 1.0f;               // linear output gain
        bool instrument = false;         // sine at the last MIDI note; no input bus; described as an instrument
        bool sidechain = false;          // second input bus "Sidechain" (stereo, disabled by default)
        float scGain = 1.0f;             // output += mean of the sidechain channels * scGain
        bool midiOut = false;            // transposes notes +12 (also accepts MIDI)
        bool acceptsMidi = true;         // false: acceptsMidi() returns false (unless instrument or midiOut)
        bool mono = false;               // main input and output are mono only
        int fixedInputChannels = -1;     // >= 0: the main input supports exactly this many channels (0 = disabled)
        int fixedOutputChannels = -1;    // >= 1: the main output supports exactly this many channels
        int auxOutputBuses = 0;          // extra stereo output buses, enabled by default (should end up disabled)
        bool layoutLocked = false;       // only the default layout is supported
        int numParameters = 0;           // "Param 1".."Param N", ids "param_1".., range 0..1, default 0.5
        bool hasEditor = false;          // a plain editor of editorWidth x editorHeight
        int editorWidth = 400;
        int editorHeight = 300;
        bool editorResizable = false;
        int editorMinWidth = 0;          // resizable editors: snaps back up to this minimum (x content scale)
        int editorMinHeight = 0;
        bool editorScalable = false;     // setScaleFactor is a content scale (resizes, like VST3 content scale
                                         // support) instead of AudioProcessorEditor's default transform
        std::shared_ptr<EditorLog> editorLog;   // optional: filled by the editor
        /** Optional: a size remembered across all editors of this plugin, like FabFilter's registry value. A new
            editor opens at it (when set, i.e. non-zero) and every resized() writes it. */
        std::shared_ptr<juce::Point<int>> rememberedEditorSize;
        bool crashOnProcess = false;
        double tailSeconds = 0.0;
        bool noOutputBus = false;        // no audio output bus at all (MIDI effect / analyser)
    };

    explicit FakePlugin (Spec);
    ~FakePlugin() override;

    const Spec& getSpec() const noexcept { return spec; }

    //== controls ===============================================================================================
    /** Changes the delay and reports it (setLatencySamples -> audioProcessorChanged listeners, synchronously). */
    void setLatency (int samples);
    void setGain (float linearGain) noexcept;
    void setCrashOnProcess (bool) noexcept;

    /** Opaque text stored in getStateInformation / restored by setStateInformation (with gain and parameters). */
    juce::String customState;

    //== observation ============================================================================================
    int getProcessCount() const noexcept        { return processCount.load(); }
    int getMaxBlockSizeSeen() const noexcept    { return maxBlockSeen.load(); }
    int getPrepareCount() const noexcept        { return prepareCount.load(); }
    int getStateRequestCount() const noexcept   { return stateRequestCount.load(); }   // getStateInformation calls
    bool isNonRealtimeSeen() const noexcept     { return nonRealtimeSeen.load(); }
    bool wasNonRealtimeAtPrepare() const noexcept { return nonRealtimeAtPrepare.load(); }   // isNonRealtime() in the last prepareToPlay
    /** The play head's timeInSamples and ppqPosition at every processBlock (-1 when the play head had none). */
    std::vector<std::pair<juce::int64, double>> getBlockPositionsSeen() const;
    juce::AudioPlayHead* getPlayHeadSeen() const noexcept { return playHeadSeen.load(); }
    double getPreparedSampleRate() const noexcept { return preparedSampleRate.load(); }
    std::vector<int> getNotesSeen() const;       // note-on numbers received, in order
    void clearNotesSeen();

    //== juce::AudioPluginInstance ==============================================================================
    void fillInPluginDescription (juce::PluginDescription&) const override;
    const juce::String getName() const override  { return spec.name; }
    void prepareToPlay (double sampleRate, int maximumExpectedSamplesPerBlock) override;
    void releaseResources() override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioPluginInstance::processBlock;
    double getTailLengthSeconds() const override  { return spec.tailSeconds; }
    bool acceptsMidi() const override             { return spec.acceptsMidi || spec.instrument || spec.midiOut; }
    bool producesMidi() const override            { return spec.midiOut; }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override               { return spec.hasEditor; }
    int getNumPrograms() override                 { return 1; }
    int getCurrentProgram() override              { return 0; }
    void setCurrentProgram (int) override         {}
    const juce::String getProgramName (int) override { return "Default"; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

protected:
    bool isBusesLayoutSupported (const BusesLayout&) const override;

private:
    static BusesProperties makeBuses (const Spec&);

    Spec spec;
    BusesLayout defaultLayout;

    std::atomic<int> latency { 0 };
    std::atomic<float> gain { 1.0f };
    std::atomic<bool> crash { false };

    juce::AudioBuffer<float> delayLine, temp;
    int delayWritePos = 0;
    juce::MidiBuffer midiTemp;

    double sampleRate = 44100.0;
    double phase = 0.0;
    int currentNote = -1;

    std::atomic<int> processCount { 0 }, maxBlockSeen { 0 }, prepareCount { 0 }, stateRequestCount { 0 };
    std::atomic<bool> nonRealtimeSeen { false }, nonRealtimeAtPrepare { false };
    std::atomic<juce::AudioPlayHead*> playHeadSeen { nullptr };
    std::atomic<double> preparedSampleRate { 0.0 };

    mutable juce::SpinLock notesLock;
    std::vector<int> notesSeen;
    std::vector<std::pair<juce::int64, double>> positionsSeen;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FakePlugin)
};

/** Creates a fake plugin from a spec. */
std::unique_ptr<FakePlugin> makeFake (FakePlugin::Spec spec = {});

/** The PluginDescription a fake with this spec reports (name, manufacturer, isInstrument, channel counts,
    fileOrIdentifier "fake:<name>", pluginFormatName "Fake"). */
juce::PluginDescription describeFake (const FakePlugin::Spec&);

/** Test helpers: fill a buffer with deterministic white noise / a sine; measure. */
void fillNoise (juce::AudioBuffer<float>&, juce::Random&, float amplitude = 0.5f);
void fillSine (juce::AudioBuffer<float>&, double frequencyHz, double sampleRate, double& phase, float amplitude = 0.5f);
bool allFinite (const juce::AudioBuffer<float>&);

} // namespace tr::test
