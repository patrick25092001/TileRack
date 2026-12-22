// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ui/PopoutWindows.h"

#include <limits>
#include <string_view>

namespace
{
    bool isMonoOrStereo (const juce::AudioChannelSet& set)
    {
        return set == juce::AudioChannelSet::mono() || set == juce::AudioChannelSet::stereo();
    }

    constexpr double kMaxMasterDelaySeconds = 2.0;
    constexpr double kBypassFadeSeconds = 0.010;
    const juce::Identifier kStateTag ("TILERACKPLUGIN");

    // Format version of the TILERACKPLUGIN wrapper (mix, output, the base64 session state). Every build so far wrote 1;
    // a wrapper without the attribute is read as 1. The session state inside carries its own version (RackSession).
    constexpr int kProcessorStateVersion = 1;

   #ifdef JucePlugin_VersionString
    static_assert (std::string_view (JucePlugin_VersionString) == std::string_view (TILERACK_VERSION_STRING),
                   "the plugin's version must come from project() in CMakeLists.txt");
   #endif

    /** The host's play head moved forward by a sample offset: what hosted plugins see for the second and later
        chunks of a block that is larger than prepareToPlay announced (otherwise every chunk would repeat the
        block-start position and tempo-synced plugins would restart there). */
    struct OffsetPlayHead final : public juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            if (source == nullptr)
                return {};

            auto pos = source->getPosition();

            if (! pos.hasValue() || offsetSamples <= 0 || ! pos->getIsPlaying())
                return pos;

            const auto seconds = (double) offsetSamples / sampleRate;

            if (const auto samples = pos->getTimeInSamples())
                pos->setTimeInSamples (*samples + offsetSamples);

            if (const auto time = pos->getTimeInSeconds())
                pos->setTimeInSeconds (*time + seconds);

            if (const auto hostTime = pos->getHostTimeNs())
                pos->setHostTimeNs (*hostTime + (juce::uint64) (seconds * 1.0e9));

            if (const auto ppq = pos->getPpqPosition())
                if (const auto bpm = pos->getBpm(); bpm.hasValue() && *bpm > 0.0)
                    pos->setPpqPosition (*ppq + seconds * *bpm / 60.0);

            return pos;
        }

        juce::AudioPlayHead* source = nullptr;
        int offsetSamples = 0;
        double sampleRate = 48000.0;
    };
}

//==============================================================================
struct TileRackProcessor::Impl : private tr::RackSession::Listener
{
    Impl (TileRackProcessor& p, tr::RackSession::InstanceFactory* factoryForTests) : owner (p)
    {
        mixParam = new juce::AudioParameterFloat (juce::ParameterID { "mix", 1 }, "Mix",
                                                  juce::NormalisableRange<float> (0.0f, 100.0f, 0.1f), 100.0f,
                                                  juce::AudioParameterFloatAttributes().withLabel ("%"));
        outputParam = new juce::AudioParameterFloat (juce::ParameterID { "output", 1 }, "Output",
                                                     juce::NormalisableRange<float> (-24.0f, 24.0f, 0.01f), 0.0f,
                                                     juce::AudioParameterFloatAttributes().withLabel ("dB"));
        owner.addParameter (mixParam);
        owner.addParameter (outputParam);

        macros = std::make_unique<tr::engine::MacroBank> (owner);
        session = std::make_unique<tr::RackSession> (TileRackProcessor::isInstrumentVariant, factoryForTests);
        session->setMacroBank (macros.get());
        session->addListener (this);

        session->onLatencyChanged = [this] (int samples)
        {
            latencySamples.store (samples);
            owner.setLatencySamples (samples);
            updateTail();
        };

        // The user edited the wiring, or another rack changed this one: the project has to be saved.
        session->onProjectChanged = [this]
        {
            owner.updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged (true));
        };

        popouts = std::make_unique<tr::ui::PopoutWindows> (*session);
        session->startLink();
    }

    ~Impl() override
    {
        popouts.reset();        // the plugins' editors go before the plugins

        if (session != nullptr)
        {
            session->removeListener (this);
            session->onLatencyChanged = nullptr;
            session->onProjectChanged = nullptr;
            session->setMacroBank (nullptr);
        }

        if (macros != nullptr)
            macros->setEngine (nullptr);

        session.reset();   // destroys the hosted plugins
        macros.reset();
    }

    //==========================================================================================================
    void prepare (double sampleRate, int samplesPerBlock)
    {
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        blockCapacity = juce::jmax (1, samplesPerBlock);

        work.setSize (2, blockCapacity, false, true, false);
        sidechainWork.setSize (2, blockCapacity, false, true, false);
        chunkMidi.ensureSize (4096);

        dryCapacity = juce::nextPowerOfTwo ((int) (currentSampleRate * kMaxMasterDelaySeconds) + blockCapacity + 1);
        dryRing.setSize (2, dryCapacity, false, true, false);
        dryRing.clear();
        dryWritePos = 0;

        mixSmoothed.reset (currentSampleRate, 0.02);
        gainSmoothed.reset (currentSampleRate, 0.02);
        mixSmoothed.setCurrentAndTargetValue (mixParam->get() / 100.0f);
        gainSmoothed.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (outputParam->get()));
        bypassStep = (float) (1.0 / juce::jmax (1.0, kBypassFadeSeconds * currentSampleRate));
        bypassFade = bypassFade >= 0.5f ? 1.0f : 0.0f;

        const int mainInputs = TileRackProcessor::isInstrumentVariant ? 0 : 2;
        session->prepare (currentSampleRate, blockCapacity, mainInputs, sidechainEnabled() ? 2 : 0, owner.isNonRealtime());

        latencySamples.store (session->getLatencySamples());
        owner.setLatencySamples (latencySamples.load());
    }

    void release()
    {
        session->release();
    }

    int mainInputChannels() const
    {
       #if TILERACK_INSTRUMENT
        return 0;
       #else
        return owner.getMainBusNumInputChannels();
       #endif
    }

    bool sidechainEnabled() const
    {
       #if TILERACK_INSTRUMENT
        return false;
       #else
        if (auto* bus = owner.getBus (true, 1))
            return bus->isEnabled() && bus->getNumberOfChannels() > 0;

        return false;
       #endif
    }

    //==========================================================================================================
    /** hostBypassed: the host's bypass (processBlockBypassed). The rack keeps running, so the hosted plugins stay
        warm and their tails continue, but the output crossfades to the input delayed by the reported latency: the
        host keeps compensating that latency while the plugin is bypassed. */
    void process (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, bool hostBypassed)
    {
        const int numSamples = buffer.getNumSamples();

        if (numSamples <= 0)
            return;

        auto* hostPlayHead = owner.getPlayHead();

        if (numSamples <= blockCapacity)
        {
            processChunk (buffer, 0, numSamples, midi, hostPlayHead, hostBypassed);
            return;
        }

        // The host sent more than it promised in prepareToPlay: process in chunks (MIDI split by position, the play
        // head advanced by each chunk's offset).
        chunkPlayHead.source = hostPlayHead;
        chunkPlayHead.sampleRate = currentSampleRate;

        for (int start = 0; start < numSamples; start += blockCapacity)
        {
            const int length = juce::jmin (blockCapacity, numSamples - start);
            chunkMidi.clear();
            chunkMidi.addEvents (midi, start, length, -start);
            chunkPlayHead.offsetSamples = start;
            processChunk (buffer, start, length, chunkMidi,
                          (start > 0 && hostPlayHead != nullptr) ? &chunkPlayHead : hostPlayHead, hostBypassed);
        }

        // Hosted plugins may keep the last play head they were given: never leave them with a dangling host pointer.
        chunkPlayHead.source = nullptr;
        chunkPlayHead.offsetSamples = 0;
        midi.clear();
    }

    void processChunk (juce::AudioBuffer<float>& buffer, int start, int length, juce::MidiBuffer& midi,
                       juce::AudioPlayHead* chunkHead, bool hostBypassed)
    {
        const int numIn = mainInputChannels();
        const int numOut = owner.getMainBusNumOutputChannels();

        // Main input -> stereo work buffer (mono is duplicated).
        if (numIn >= 2)
        {
            work.copyFrom (0, 0, buffer, 0, start, length);
            work.copyFrom (1, 0, buffer, 1, start, length);
        }
        else if (numIn == 1)
        {
            work.copyFrom (0, 0, buffer, 0, start, length);
            work.copyFrom (1, 0, buffer, 0, start, length);
        }
        else
        {
            work.clear (0, length);
        }

        // Sidechain -> stereo sidechain buffer.
        const juce::AudioBuffer<float>* sidechainView = nullptr;
        juce::AudioBuffer<float> sidechainRef;

        if (sidechainEnabled())
        {
            const int scChannels = owner.getChannelCountOfBus (true, 1);
            const int scOffset = owner.getChannelIndexInProcessBlockBuffer (true, 1, 0);

            if (scChannels > 0 && scOffset + scChannels <= buffer.getNumChannels())
            {
                sidechainWork.copyFrom (0, 0, buffer, scOffset, start, length);
                sidechainWork.copyFrom (1, 0, buffer, scChannels > 1 ? scOffset + 1 : scOffset, start, length);
                sidechainRef.setDataToReferTo (sidechainWork.getArrayOfWritePointers(), 2, length);
                sidechainView = &sidechainRef;
            }
        }

        // Master dry path: remember the input, read it back delayed by the rack's latency.
        writeDry (length);

        juce::AudioBuffer<float> io (work.getArrayOfWritePointers(), 2, length);
        session->process (io, sidechainView, midi, chunkHead, owner.isNonRealtime());

        mixSmoothed.setTargetValue (mixParam->get() / 100.0f);
        gainSmoothed.setTargetValue (juce::Decibels::decibelsToGain (outputParam->get()));

        applyMixAndGain (length, hostBypassed);

        // Stereo work buffer -> main output (mono = average), extra channels cleared.
        if (numOut >= 2)
        {
            buffer.copyFrom (0, start, work, 0, 0, length);
            buffer.copyFrom (1, start, work, 1, 0, length);
        }
        else if (numOut == 1)
        {
            buffer.copyFrom (0, start, work, 0, 0, length);
            buffer.addFrom (0, start, work, 1, 0, length);
            buffer.applyGain (0, start, length, 0.5f);
        }

        for (int ch = juce::jmax (numOut, 0); ch < buffer.getNumChannels(); ++ch)
            buffer.clear (ch, start, length);
    }

    void writeDry (int length)
    {
        int pos = dryWritePos;

        for (int i = 0; i < length;)
        {
            const int n = juce::jmin (length - i, dryCapacity - pos);
            dryRing.copyFrom (0, pos, work, 0, i, n);
            dryRing.copyFrom (1, pos, work, 1, i, n);
            i += n;
            pos = (pos + n) & (dryCapacity - 1);
        }
    }

    void applyMixAndGain (int length, bool hostBypassed)
    {
        const bool mixActive = mixSmoothed.isSmoothing() || mixSmoothed.getTargetValue() < 0.9999f;
        const int delay = juce::jlimit (0, dryCapacity - blockCapacity - 1, latencySamples.load());
        int readPos = (dryWritePos - delay) & (dryCapacity - 1);

        // Host bypass: 10 ms crossfade to the latency-aligned dry signal (untouched by mix and output gain).
        const float fadeTarget = hostBypassed ? 1.0f : 0.0f;
        const bool bypassActive = hostBypassed || bypassFade > 0.0f;

        auto* left = work.getWritePointer (0);
        auto* right = work.getWritePointer (1);
        const auto* dryL = dryRing.getReadPointer (0);
        const auto* dryR = dryRing.getReadPointer (1);

        for (int i = 0; i < length; ++i)
        {
            const float gain = gainSmoothed.getNextValue();

            if (mixActive)
            {
                const float wet = mixSmoothed.getNextValue();
                left[i]  = (left[i]  * wet + dryL[readPos] * (1.0f - wet)) * gain;
                right[i] = (right[i] * wet + dryR[readPos] * (1.0f - wet)) * gain;
            }
            else
            {
                left[i] *= gain;
                right[i] *= gain;
            }

            if (bypassActive)
            {
                if (bypassFade < fadeTarget)
                    bypassFade = juce::jmin (fadeTarget, bypassFade + bypassStep);
                else if (bypassFade > fadeTarget)
                    bypassFade = juce::jmax (fadeTarget, bypassFade - bypassStep);

                if (bypassFade >= 1.0f)
                {
                    left[i] = dryL[readPos];
                    right[i] = dryR[readPos];
                }
                else
                {
                    left[i]  += (dryL[readPos] - left[i])  * bypassFade;
                    right[i] += (dryR[readPos] - right[i]) * bypassFade;
                }
            }

            readPos = (readPos + 1) & (dryCapacity - 1);
        }

        if (! mixActive)
            mixSmoothed.skip (length);

        dryWritePos = (dryWritePos + length) & (dryCapacity - 1);
    }

    //==========================================================================================================
    void chainChanged() override      { updateTail(); }

    void updateTail()
    {
        double tail = 0.0;
        auto& engine = session->getEngine();

        for (auto id : engine.getPluginIds())
            if (auto* plugin = engine.getPlugin (id))
                tail = juce::jmax (tail, plugin->getInstance().getTailLengthSeconds());

        // While something comes in from another track, silence on this one is no reason for the host to stop processing it.
        tailSeconds.store (session->hasIncomingCrossWires() ? std::numeric_limits<double>::infinity()
                                                            : juce::jlimit (0.0, 600.0, tail));
    }

    //==========================================================================================================
    void getState (juce::MemoryBlock& dest)
    {
        juce::MemoryBlock sessionState;
        session->getState (sessionState);

        juce::XmlElement xml (kStateTag);
        xml.setAttribute ("version", kProcessorStateVersion);
        xml.setAttribute ("mix", (double) mixParam->get());
        xml.setAttribute ("output", (double) outputParam->get());
        xml.createNewChildElement ("SESSION")->addTextElement (sessionState.toBase64Encoding());

        juce::AudioProcessor::copyXmlToBinary (xml, dest);
    }

    void setState (const void* data, int size)
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (data, size);

        if (xml == nullptr || ! xml->hasTagName (kStateTag))
            return;

        // Only format version 1 exists (kProcessorStateVersion; no attribute = 1). A newer wrapper is read best
        // effort: unknown attributes are ignored. When the format changes, convert older layouts here first.

        // "nan" parses to NaN and jlimit passes NaN through: a garbage state must not make the output NaN.
        const auto mix = xml->getDoubleAttribute ("mix", 100.0);
        const auto output = xml->getDoubleAttribute ("output", 0.0);
        *mixParam = (float) juce::jlimit (0.0, 100.0, std::isfinite (mix) ? mix : 100.0);
        *outputParam = (float) juce::jlimit (-24.0, 24.0, std::isfinite (output) ? output : 0.0);

        if (auto* sessionXml = xml->getChildByName ("SESSION"))
        {
            juce::MemoryBlock sessionState;

            if (sessionState.fromBase64Encoding (sessionXml->getAllSubText().trim()) && sessionState.getSize() > 0)
                session->setState (sessionState.getData(), (int) sessionState.getSize());
        }
    }

    //==========================================================================================================
    TileRackProcessor& owner;
    std::unique_ptr<tr::engine::MacroBank> macros;
    std::unique_ptr<tr::RackSession> session;
    std::unique_ptr<tr::ui::PopoutWindows> popouts;
    juce::AudioParameterFloat* mixParam = nullptr;
    juce::AudioParameterFloat* outputParam = nullptr;

    double currentSampleRate = 48000.0;
    int blockCapacity = 512;
    juce::AudioBuffer<float> work, sidechainWork, dryRing;
    juce::MidiBuffer chunkMidi;
    OffsetPlayHead chunkPlayHead;                   // audio thread, oversized host blocks only
    int dryCapacity = 0, dryWritePos = 0;
    juce::SmoothedValue<float> mixSmoothed, gainSmoothed;
    float bypassFade = 0.0f, bypassStep = 0.01f;    // audio thread: 0 = processed, 1 = host-bypassed (delayed dry)
    std::atomic<int> latencySamples { 0 };
    std::atomic<double> tailSeconds { 0.0 };
};

//==============================================================================
TileRackProcessor::TileRackProcessor (tr::RackSession::InstanceFactory* factoryForTests)
    : AudioProcessor (BusesProperties()
                     #if TILERACK_INSTRUMENT
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                     #else
                       .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
                       .withInput ("Sidechain", juce::AudioChannelSet::stereo(), false)
                     #endif
                     )
{
    impl = std::make_unique<Impl> (*this, factoryForTests);
}

TileRackProcessor::~TileRackProcessor()
{
    impl.reset();
}

const juce::String TileRackProcessor::getName() const       { return tr::kProductName; }
bool TileRackProcessor::acceptsMidi() const                 { return true; }
bool TileRackProcessor::producesMidi() const                { return false; }
bool TileRackProcessor::isMidiEffect() const                { return false; }
double TileRackProcessor::getTailLengthSeconds() const      { return impl->tailSeconds.load(); }

int TileRackProcessor::getNumPrograms()                     { return 1; }
int TileRackProcessor::getCurrentProgram()                  { return 0; }
void TileRackProcessor::setCurrentProgram (int)             {}
const juce::String TileRackProcessor::getProgramName (int)  { return "Default"; }
void TileRackProcessor::changeProgramName (int, const juce::String&) {}

bool TileRackProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (! isMonoOrStereo (layouts.getMainOutputChannelSet()))
        return false;

   #if TILERACK_INSTRUMENT
    for (const auto& in : layouts.inputBuses)
        if (! in.isDisabled())
            return false;

    return true;
   #else
    if (! isMonoOrStereo (layouts.getMainInputChannelSet()))
        return false;

    if (layouts.inputBuses.size() > 1)
    {
        const auto& sidechain = layouts.inputBuses.getReference (1);

        if (! sidechain.isDisabled() && ! isMonoOrStereo (sidechain))
            return false;
    }

    return true;
   #endif
}

void TileRackProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    impl->prepare (sampleRate, samplesPerBlock);
}

void TileRackProcessor::releaseResources()
{
    impl->release();
}

void TileRackProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    impl->process (buffer, midi, false);
}

void TileRackProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // The default implementation passes the input through undelayed while the host still compensates the rack's
    // latency (and clears the second channel of a mono-in/stereo-out layout).
    juce::ScopedNoDenormals noDenormals;
    impl->process (buffer, midi, true);
}

bool TileRackProcessor::hasEditor() const                   { return true; }
juce::AudioProcessorEditor* TileRackProcessor::createEditor() { return new TileRackEditor (*this); }

void TileRackProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    impl->getState (dest);
}

void TileRackProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    impl->setState (data, sizeInBytes);
}

void TileRackProcessor::updateTrackProperties (const TrackProperties& properties)
{
    impl->session->setTrackProperties (properties.name, properties.colourARGB.has_value()
                                                            ? std::optional (juce::Colour (*properties.colourARGB))
                                                            : std::nullopt);
}

tr::RackSession& TileRackProcessor::getSession() noexcept          { return *impl->session; }
tr::engine::MacroBank& TileRackProcessor::getMacroBank() noexcept  { return *impl->macros; }
tr::ui::PopoutWindows& TileRackProcessor::getPopouts() noexcept    { return *impl->popouts; }

//==============================================================================
// Not compiled into the test runners' entry points (they never call it), but defined for the plugin wrappers.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new TileRackProcessor();
}
