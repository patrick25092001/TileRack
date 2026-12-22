// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "FakePlugins.h"

#include <cmath>

namespace tr::test
{

namespace
{
    constexpr int delayCapacity = 1 << 16;
    constexpr int maxDelayChannels = 8;

    // Read through an atomic so the compiler can't prove (and optimise away) the null write.
    std::atomic<int*> nullTarget { nullptr };

    int defaultInputChannels (const FakePlugin::Spec& s)
    {
        if (s.instrument)                return 0;
        if (s.fixedInputChannels >= 0)   return s.fixedInputChannels;
        return s.mono ? 1 : 2;
    }

    int defaultOutputChannels (const FakePlugin::Spec& s)
    {
        if (s.fixedOutputChannels >= 1)  return s.fixedOutputChannels;
        return s.mono ? 1 : 2;
    }

    juce::AudioChannelSet setFor (int channels)
    {
        return channels <= 0 ? juce::AudioChannelSet::disabled() : juce::AudioChannelSet::canonicalChannelSet (channels);
    }

    class FakeEditor final : public juce::AudioProcessorEditor
    {
    public:
        explicit FakeEditor (FakePlugin& p)
            : juce::AudioProcessorEditor (p), plugin (p), spec (p.getSpec()), log (spec.editorLog)
        {
            setResizable (spec.editorResizable, false);

            auto initial = juce::Point<int> (spec.editorWidth, spec.editorHeight);

            if (const auto& remembered = spec.rememberedEditorSize; remembered != nullptr && remembered->x > 0 && remembered->y > 0)
                initial = *remembered;

            setSize (initial.x, initial.y);

            if (log != nullptr)
                ++log->created;
        }

        ~FakeEditor() override
        {
            plugin.editorBeingDeleted (this);       // like JUCE's VST3 editors

            if (log != nullptr)
            {
                ++log->destroyed;
                log->resizesAtDestruction = log->resizes;
                log->sizeAtDestruction = { getWidth(), getHeight() };
                log->scaleAtDestruction = scale;
            }
        }

        void setScaleFactor (float newScale) override
        {
            if (! spec.editorScalable)
            {
                scale = newScale;
                juce::AudioProcessorEditor::setScaleFactor (newScale);   // a transform
                return;
            }

            // Content scale: the same logical layout, drawn bigger/smaller (the window size follows).
            const auto old = scale > 0.0f ? scale : 1.0f;
            scale = newScale;
            setSize (juce::roundToInt (getWidth() * newScale / old), juce::roundToInt (getHeight() * newScale / old));
        }

        void resized() override
        {
            if (log != nullptr)
                ++log->resizes;

            // A resizable plugin snapping back to its minimum (from inside the host's resize, like VST3 plugins do).
            if (spec.editorResizable && (spec.editorMinWidth > 0 || spec.editorMinHeight > 0))
            {
                const auto w = juce::jmax (getWidth(), juce::roundToInt (spec.editorMinWidth * scale));
                const auto h = juce::jmax (getHeight(), juce::roundToInt (spec.editorMinHeight * scale));

                if (w != getWidth() || h != getHeight())
                    setSize (w, h);
            }

            if (spec.rememberedEditorSize != nullptr)
                *spec.rememberedEditorSize = { getWidth(), getHeight() };    // persisted on every resize
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1e1e2e));
            g.setColour (juce::Colour (0xffcdd6f4));
            g.drawText (plugin.getName(), getLocalBounds(), juce::Justification::centred);
        }

    private:
        FakePlugin& plugin;
        const FakePlugin::Spec& spec;
        std::shared_ptr<FakePlugin::EditorLog> log;
        float scale = 1.0f;
    };
}

//==============================================================================
FakePlugin::BusesProperties FakePlugin::makeBuses (const Spec& s)
{
    BusesProperties props;
    const auto ins = defaultInputChannels (s);

    if (! s.instrument)
        props = props.withInput ("Input", setFor (juce::jmax (1, ins)), ins > 0);

    if (s.sidechain && ! s.instrument)
        props = props.withInput ("Sidechain", s.mono ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo(), false);

    if (s.noOutputBus)
        return props;

    props = props.withOutput ("Output", setFor (defaultOutputChannels (s)), true);

    for (int i = 0; i < s.auxOutputBuses; ++i)
        props = props.withOutput ("Aux " + juce::String (i + 1), juce::AudioChannelSet::stereo(), true);

    return props;
}

FakePlugin::FakePlugin (Spec s)
    : juce::AudioPluginInstance (makeBuses (s)), spec (std::move (s))
{
    defaultLayout = getBusesLayout();
    latency = juce::jlimit (0, delayCapacity - 1, spec.latency);
    gain = spec.gain;
    crash = spec.crashOnProcess;
    setLatencySamples (latency.load());

    for (int i = 0; i < spec.numParameters; ++i)
        addHostedParameter (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "param_" + juce::String (i + 1), 1 },
                                                                         "Param " + juce::String (i + 1),
                                                                         juce::NormalisableRange<float> (0.0f, 1.0f), 0.5f));

    notesSeen.reserve (4096);
    positionsSeen.reserve (4096);
}

FakePlugin::~FakePlugin() = default;

void FakePlugin::setLatency (int samples)
{
    latency = juce::jlimit (0, delayCapacity - 1, samples);
    setLatencySamples (latency.load());
}

void FakePlugin::setGain (float linearGain) noexcept   { gain = linearGain; }
void FakePlugin::setCrashOnProcess (bool b) noexcept   { crash = b; }

std::vector<int> FakePlugin::getNotesSeen() const
{
    const juce::SpinLock::ScopedLockType sl (notesLock);
    return notesSeen;
}

void FakePlugin::clearNotesSeen()
{
    const juce::SpinLock::ScopedLockType sl (notesLock);
    notesSeen.clear();
}

std::vector<std::pair<juce::int64, double>> FakePlugin::getBlockPositionsSeen() const
{
    const juce::SpinLock::ScopedLockType sl (notesLock);
    return positionsSeen;
}

//==============================================================================
void FakePlugin::fillInPluginDescription (juce::PluginDescription& d) const
{
    d = describeFake (spec);
}

bool FakePlugin::isBusesLayoutSupported (const BusesLayout& layout) const
{
    if (spec.layoutLocked)
        return layout == defaultLayout;

    const auto busCount = [] (const juce::Array<juce::AudioChannelSet>& buses, int index)
    {
        return index < buses.size() ? buses.getReference (index).size() : -1;
    };

    // main input
    if (! spec.instrument)
    {
        const auto in = busCount (layout.inputBuses, 0);

        if (spec.fixedInputChannels >= 0)
        {
            if (in != spec.fixedInputChannels)
                return false;
        }
        else if (spec.mono ? in != 1 : (in < 1 || in > 2))
        {
            return false;
        }

        if (spec.sidechain)
        {
            const auto sc = busCount (layout.inputBuses, 1);

            if (sc < 0 || sc > (spec.mono ? 1 : 2))
                return false;
        }
    }

    if (spec.noOutputBus)
        return layout.outputBuses.isEmpty();

    // main output
    const auto out = busCount (layout.outputBuses, 0);

    if (spec.fixedOutputChannels >= 1)
    {
        if (out != spec.fixedOutputChannels)
            return false;
    }
    else if (spec.mono ? out != 1 : (out < 1 || out > 2))
    {
        return false;
    }

    for (int i = 1; i < layout.outputBuses.size(); ++i)
        if (layout.outputBuses.getReference (i).size() > 2)
            return false;

    return true;
}

void FakePlugin::prepareToPlay (double newSampleRate, int maximumExpectedSamplesPerBlock)
{
    sampleRate = newSampleRate;
    preparedSampleRate = newSampleRate;
    nonRealtimeAtPrepare = isNonRealtime();
    ++prepareCount;

    const auto channels = juce::jlimit (1, maxDelayChannels, juce::jmax (getTotalNumInputChannels(), 2));
    delayLine.setSize (channels, delayCapacity);
    delayLine.clear();
    delayWritePos = 0;
    temp.setSize (channels, juce::jmax (1, maximumExpectedSamplesPerBlock));
    midiTemp.ensureSize (8192);
    phase = 0.0;
    currentNote = -1;
    setLatencySamples (latency.load());
}

void FakePlugin::releaseResources() {}

void FakePlugin::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    if (crash.load())
        *nullTarget.load() = 42;

    const auto numSamples = buffer.getNumSamples();
    ++processCount;
    maxBlockSeen = juce::jmax (maxBlockSeen.load(), numSamples);
    nonRealtimeSeen = isNonRealtime();
    playHeadSeen = getPlayHead();

    {
        const juce::SpinLock::ScopedLockType sl (notesLock);

        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();

            if (msg.isNoteOn())
                notesSeen.push_back (msg.getNoteNumber());
        }

        std::pair<juce::int64, double> position { -1, -1.0 };

        if (auto* head = getPlayHead())
        {
            if (const auto pos = head->getPosition())
            {
                position.first = pos->getTimeInSamples().orFallback (-1);
                position.second = pos->getPpqPosition().orFallback (-1.0);
            }
        }

        if (positionsSeen.size() < 4096)
            positionsSeen.push_back (position);
    }

    const auto g = gain.load();
    auto out = getBusCount (false) > 0 ? getBusBuffer (buffer, false, 0) : juce::AudioBuffer<float>();
    const auto numOuts = out.getNumChannels();

    if (spec.instrument)
    {
        auto it = midi.begin();

        for (int i = 0; i < numSamples; ++i)
        {
            for (; it != midi.end() && (*it).samplePosition <= i; ++it)
            {
                const auto msg = (*it).getMessage();

                if (msg.isNoteOn())
                    currentNote = msg.getNoteNumber();
                else if ((msg.isNoteOff() && msg.getNoteNumber() == currentNote) || msg.isAllNotesOff())
                    currentNote = -1;
            }

            float s = 0.0f;

            if (currentNote >= 0)
            {
                s = 0.25f * g * (float) std::sin (phase);
                phase += juce::MathConstants<double>::twoPi * juce::MidiMessage::getMidiNoteInHertz (currentNote) / sampleRate;

                if (phase > juce::MathConstants<double>::twoPi)
                    phase -= juce::MathConstants<double>::twoPi;
            }

            for (int ch = 0; ch < numOuts; ++ch)
                out.setSample (ch, i, s);
        }
    }
    else
    {
        const auto in = getBusBuffer (buffer, true, 0);
        const auto numIns = juce::jmin (in.getNumChannels(), delayLine.getNumChannels());
        const auto d = latency.load();

        if (numIns > 0 && temp.getNumSamples() >= numSamples && delayLine.getNumSamples() == delayCapacity)
        {
            for (int ch = 0; ch < numIns; ++ch)
            {
                const auto* src = in.getReadPointer (ch);
                auto* line = delayLine.getWritePointer (ch);
                auto* dst = temp.getWritePointer (ch);
                auto w = delayWritePos;

                for (int i = 0; i < numSamples; ++i)
                {
                    line[w] = src[i];
                    dst[i] = line[(w - d + delayCapacity) & (delayCapacity - 1)];
                    w = (w + 1) & (delayCapacity - 1);
                }
            }

            delayWritePos = (delayWritePos + numSamples) & (delayCapacity - 1);

            for (int ch = 0; ch < numOuts; ++ch)
            {
                out.copyFrom (ch, 0, temp, juce::jmin (ch, numIns - 1), 0, numSamples);
                out.applyGain (ch, 0, numSamples, g);
            }
        }
        else
        {
            out.clear();
        }

        if (spec.sidechain && getBusCount (true) > 1)
        {
            const auto sc = getBusBuffer (buffer, true, 1);

            if (sc.getNumChannels() > 0)
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    float sum = 0.0f;

                    for (int ch = 0; ch < sc.getNumChannels(); ++ch)
                        sum += sc.getSample (ch, i);

                    const auto v = spec.scGain * sum / (float) sc.getNumChannels();

                    for (int ch = 0; ch < numOuts; ++ch)
                        out.addSample (ch, i, v);
                }
            }
        }
    }

    for (int bus = 1; bus < getBusCount (false); ++bus)
        getBusBuffer (buffer, false, bus).clear();

    if (spec.midiOut)
    {
        midiTemp.clear();

        for (const auto meta : midi)
        {
            auto msg = meta.getMessage();

            if (msg.isNoteOnOrOff())
                msg.setNoteNumber (juce::jmin (127, msg.getNoteNumber() + 12));

            midiTemp.addEvent (msg, meta.samplePosition);
        }

        midi.swapWith (midiTemp);
    }
}

juce::AudioProcessorEditor* FakePlugin::createEditor()
{
    return spec.hasEditor ? new FakeEditor (*this) : nullptr;
}

void FakePlugin::getStateInformation (juce::MemoryBlock& dest)
{
    ++stateRequestCount;
    juce::ValueTree state ("FAKESTATE");
    state.setProperty ("name", spec.name, nullptr);
    state.setProperty ("gain", gain.load(), nullptr);
    state.setProperty ("custom", customState, nullptr);

    for (auto* p : getParameters())
        state.setProperty ("p" + juce::String (p->getParameterIndex()), p->getValue(), nullptr);

    juce::MemoryOutputStream out (dest, false);
    state.writeToStream (out);
}

void FakePlugin::setStateInformation (const void* data, int sizeInBytes)
{
    const auto state = juce::ValueTree::readFromData (data, (size_t) juce::jmax (0, sizeInBytes));

    if (! state.hasType ("FAKESTATE"))
        return;

    gain = (float) state.getProperty ("gain", 1.0f);
    customState = state.getProperty ("custom").toString();

    for (auto* p : getParameters())
        if (const auto* v = state.getPropertyPointer ("p" + juce::String (p->getParameterIndex())))
            p->setValueNotifyingHost ((float) *v);
}

//==============================================================================
std::unique_ptr<FakePlugin> makeFake (FakePlugin::Spec spec)
{
    return std::make_unique<FakePlugin> (std::move (spec));
}

juce::PluginDescription describeFake (const FakePlugin::Spec& s)
{
    juce::PluginDescription d;
    d.name = s.name;
    d.descriptiveName = s.name;
    d.manufacturerName = s.manufacturer;
    d.pluginFormatName = "Fake";
    d.category = s.instrument ? "Instrument" : "Fx";
    d.version = "1.0.0";
    d.fileOrIdentifier = "fake:" + s.name;
    d.uniqueId = d.deprecatedUid = s.name.hashCode();
    d.isInstrument = s.instrument;
    d.numInputChannels = defaultInputChannels (s);
    d.numOutputChannels = s.noOutputBus ? 0 : defaultOutputChannels (s);
    d.hasSharedContainer = false;
    return d;
}

void fillNoise (juce::AudioBuffer<float>& buffer, juce::Random& random, float amplitude)
{
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            buffer.setSample (ch, i, amplitude * (random.nextFloat() * 2.0f - 1.0f));
}

void fillSine (juce::AudioBuffer<float>& buffer, double frequencyHz, double sampleRate, double& phase, float amplitude)
{
    const auto step = juce::MathConstants<double>::twoPi * frequencyHz / sampleRate;

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        const auto v = amplitude * (float) std::sin (phase);

        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.setSample (ch, i, v);

        phase += step;
    }

    phase = std::fmod (phase, juce::MathConstants<double>::twoPi);
}

bool allFinite (const juce::AudioBuffer<float>& buffer)
{
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < buffer.getNumSamples(); ++i)
            if (! std::isfinite (buffer.getSample (ch, i)))
                return false;

    return true;
}

} // namespace tr::test
