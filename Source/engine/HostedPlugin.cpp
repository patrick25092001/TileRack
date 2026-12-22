// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "HostedPlugin.h"

#if JUCE_WINDOWS && defined (_MSC_VER)
 #include <excpt.h>
 #include <malloc.h>
 #define TR_ENGINE_HAS_SEH 1
#else
 #define TR_ENGINE_HAS_SEH 0
#endif

namespace tr::engine
{

namespace
{
    constexpr double maxLatencySeconds = 2.0;
    constexpr double bypassFadeSeconds = 0.010;
    constexpr double smoothingSeconds = 0.020;
    constexpr int minDelayCapacity = 8192;
    constexpr int midiReserveBytes = 16384;

   #if TR_ENGINE_HAS_SEH
    // Runs processBlock inside a structured-exception frame. MSVC forbids __try in functions with objects that need
    // unwinding (C2712), so this function only touches raw pointers.
    bool processBlockGuarded (juce::AudioPluginInstance* instance, juce::AudioBuffer<float>* buffer, juce::MidiBuffer* midi)
    {
        __try
        {
            instance->processBlock (*buffer, *midi);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            if ((unsigned long) GetExceptionCode() == 0xC00000FDul)   // stack overflow: restore the guard page
                _resetstkoflw();

            return false;
        }
    }

    /** getStateInformation of an instance that already crashed in processBlock (same raw-pointer rule). */
    bool getStateGuarded (juce::AudioPluginInstance* instance, juce::MemoryBlock* dest)
    {
        __try
        {
            instance->getStateInformation (*dest);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            if ((unsigned long) GetExceptionCode() == 0xC00000FDul)
                _resetstkoflw();

            return false;
        }
    }
   #endif

    /** Circular buffer holding the last 'capacity' input samples (2 channels) for the latency-aligned dry signal. */
    struct DryDelay
    {
        explicit DryDelay (int capacityIn)
            : capacity (juce::jmax (1, capacityIn))
        {
            data.setSize (2, capacity);
            data.clear();
        }

        juce::AudioBuffer<float> data;
        int capacity = 1;
        int writePos = 0;
    };

    int delayCapacityFor (int latency)
    {
        return juce::jmax (minDelayCapacity, (int) juce::nextPowerOfTwo (latency + 1));
    }

    using Layout = juce::AudioProcessor::BusesLayout;
}

//==============================================================================
struct HostedPlugin::Impl : private juce::AsyncUpdater
{
    Impl (HostedPlugin& o, std::unique_ptr<juce::AudioPluginInstance> i)
        : owner (o), instance (std::move (i))
    {
        jassert (instance != nullptr);
        description = instance->getPluginDescription();
        midiIn = instance->acceptsMidi();
        midiOut = instance->producesMidi();
        instrument = description.isInstrument || instance->getBusCount (true) == 0;
        reportedLatency = readClampedLatency();
        stagedLatency = reportedLatency.load();
    }

    ~Impl() override
    {
        cancelPendingUpdate();
    }

    void postLatencyMaybeChanged()
    {
        triggerAsyncUpdate();
    }

    //==========================================================================
    int readClampedLatency() const
    {
        if (crashed.load())
            return reportedLatency.load();

        if (audioPassThrough)
            return 0;   // the rack's audio never goes through this plugin, so there is nothing to compensate

        const auto maxLatency = (int) std::ceil (sampleRate * maxLatencySeconds);
        return juce::jlimit (0, juce::jmax (0, maxLatency), instance->getLatencySamples());
    }

    //==========================================================================
    bool tryLayout (const Layout& layout)
    {
        if (! instance->checkBusesLayoutSupported (layout))
            return false;

        return instance->setBusesLayout (layout);
    }

    Layout makeLayout (const juce::AudioChannelSet& mainIn, const juce::AudioChannelSet& sidechain,
                       const juce::AudioChannelSet& mainOut) const
    {
        Layout layout;

        for (int i = 0; i < instance->getBusCount (true); ++i)
            layout.inputBuses.add (i == 0 ? mainIn : (i == 1 ? sidechain : juce::AudioChannelSet::disabled()));

        for (int i = 0; i < instance->getBusCount (false); ++i)
            layout.outputBuses.add (i == 0 ? mainOut : juce::AudioChannelSet::disabled());

        return layout;
    }

    void negotiateBuses (int sidechainChannels)
    {
        const auto stereo = juce::AudioChannelSet::stereo();
        const auto mono = juce::AudioChannelSet::mono();
        const auto off = juce::AudioChannelSet::disabled();

        const auto numIns = instance->getBusCount (true);
        const auto numOuts = instance->getBusCount (false);

        if (numOuts == 0)
            return;   // MIDI effect or analyser without audio output: keep whatever it has

        // Sidechain candidates in order of preference. When the rack has no sidechain we still accept an enabled
        // sidechain bus as a fallback (fed with silence) for plugins that refuse to disable it.
        std::vector<juce::AudioChannelSet> sidechains;

        if (numIns >= 2)
        {
            if (sidechainChannels >= 2)       sidechains = { stereo, mono, off };
            else if (sidechainChannels == 1)  sidechains = { mono, stereo, off };
            else                              sidechains = { off, stereo, mono };
        }
        else
        {
            sidechains = { off };
        }

        // (e): main input disabled (or absent), stereo (else mono) out
        const auto tryInstrumentLayouts = [&]
        {
            return tryLayout (makeLayout (off, off, stereo))
                || tryLayout (makeLayout (off, off, mono))
                || (numIns >= 2 && (tryLayout (makeLayout (off, sidechains.front(), stereo))
                                    || tryLayout (makeLayout (off, sidechains.front(), mono))));
        };

        if (description.isInstrument && tryInstrumentLayouts())
            return;

        if (numIns > 0)
        {
            const std::pair<juce::AudioChannelSet, juce::AudioChannelSet> mains[] = {
                { stereo, stereo },   // (a)/(b)
                { mono,   stereo },   // (c)
                { mono,   mono   },   // (d)
            };

            for (auto& [in, out] : mains)
                for (auto& sc : sidechains)
                    if (tryLayout (makeLayout (in, sc, out)))
                        return;
        }

        if (tryInstrumentLayouts())   // (e)
            return;

        // (f) whatever the plugin has now
    }

    void recordMapping()
    {
        const auto numIns = instance->getBusCount (true);

        mainInChannels = numIns > 0 ? instance->getChannelCountOfBus (true, 0) : 0;
        mainInStart = mainInChannels > 0 ? instance->getChannelIndexInProcessBlockBuffer (true, 0, 0) : 0;
        mainOutChannels = instance->getBusCount (false) > 0 ? instance->getChannelCountOfBus (false, 0) : 0;
        mainOutStart = mainOutChannels > 0 ? instance->getChannelIndexInProcessBlockBuffer (false, 0, 0) : 0;
        scChannels = numIns > 1 ? instance->getChannelCountOfBus (true, 1) : 0;
        scStart = scChannels > 0 ? instance->getChannelIndexInProcessBlockBuffer (true, 1, 0) : 0;
        numBufferChannels = juce::jmax (instance->getTotalNumInputChannels(), instance->getTotalNumOutputChannels(), 1);

        midiIn = instance->acceptsMidi();
        midiOut = instance->producesMidi();
        instrument = description.isInstrument || mainInChannels == 0;

        // No (enabled) main audio output: a MIDI effect or an analyser. Its slot passes the audio through unchanged
        // instead of silencing everything behind it.
        audioPassThrough = mainOutChannels == 0;

        if (scChannels > 0)
            sidechainRefused = false;
        else if (requestedSidechain > 0)
            sidechainRefused = true;

        mappingKnown = true;
    }

    bool supportsSidechain() const
    {
        if (scChannels > 0)
            return true;

        // Only layouts with a main input and output are ever negotiated with a sidechain (see negotiateBuses).
        return ! sidechainRefused && instance->getBusCount (true) >= 2 && hasMainInput() && hasMainOutput();
    }

    bool hasMainInput() const
    {
        return mappingKnown ? mainInChannels > 0 : ! instrument;
    }

    bool hasMainOutput() const
    {
        return mappingKnown ? mainOutChannels > 0 : instance->getBusCount (false) > 0;
    }

    //==========================================================================
    void prepare (double newSampleRate, int newMaxBlockSize, int sidechainChannels, bool nonRealtime)
    {
        const auto wasPrepared = prepared;
        prepared = false;
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        maxBlockSize = juce::jmax (1, newMaxBlockSize);
        requestedSidechain = juce::jlimit (0, 2, sidechainChannels);

        if (! crashed.load())
        {
            if (wasPrepared)
                instance->releaseResources();

            negotiateBuses (requestedSidechain);
            recordMapping();

            if (instance->getProcessingPrecision() != juce::AudioProcessor::singlePrecision)
                instance->setProcessingPrecision (juce::AudioProcessor::singlePrecision);

            // Before prepareToPlay: JUCE's VST3 host builds ProcessSetup.processMode from this flag there.
            instance->setNonRealtime (nonRealtime);
            lastNonRealtime = nonRealtime;

            instance->setRateAndBufferSizeDetails (sampleRate, maxBlockSize);
            instance->prepareToPlay (sampleRate, maxBlockSize);
        }

        scratch.setSize (juce::jmax (2, numBufferChannels), maxBlockSize);
        scratch.clear();
        dryBuffer.setSize (2, maxBlockSize);
        dryBuffer.clear();
        midiScratch.ensureSize (midiReserveBytes);
        midiChunk.ensureSize (midiReserveBytes);
        midiResult.ensureSize (midiReserveBytes);

        const auto latency = readClampedLatency();
        reportedLatency = latency;
        stagedLatency = latency;
        activeLatency = latency;
        delay = std::make_unique<DryDelay> (delayCapacityFor (latency));
        staged.reset();
        retired.reset();

        mixSmooth.reset (sampleRate, smoothingSeconds);
        mixSmooth.setCurrentAndTargetValue (mix.load());
        gainSmooth.reset (sampleRate, smoothingSeconds);
        gainSmooth.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (gainDb.load(), -100.0f));
        bypassFade = bypassed.load() ? 1.0f : 0.0f;
        bypassStep = (float) (1.0 / juce::jmax (1.0, bypassFadeSeconds * sampleRate));
        lastMidiBypassed = midiOut && bypassed.load();

        prepared = true;
    }

    void release()
    {
        if (prepared && ! crashed.load())
            instance->releaseResources();

        prepared = false;
    }

    bool stageLatency()
    {
        retired.reset();
        const auto latency = readClampedLatency();
        stagedLatency = latency;

        if (prepared)
        {
            const auto fits = [latency] (const std::unique_ptr<DryDelay>& d) { return d != nullptr && d->capacity > latency; };

            if (! fits (delay) && ! fits (staged))
                staged = std::make_unique<DryDelay> (delayCapacityFor (latency));
        }

        return reportedLatency.exchange (latency) != latency;
    }

    void commitStagedLatency() noexcept
    {
        if (staged != nullptr)
        {
            retired = std::move (delay);
            delay = std::move (staged);
        }

        activeLatency = (delay != nullptr) ? juce::jmin (stagedLatency, delay->capacity - 1) : 0;
    }

    //==========================================================================
    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                  bool isNonRealtime) noexcept
    {
        const auto numSamples = io.getNumSamples();

        if (! prepared || numSamples <= 0 || io.getNumChannels() < 2 || delay == nullptr)
            return;

        if (sidechain != nullptr && (sidechain->getNumSamples() < numSamples || sidechain->getNumChannels() == 0))
            sidechain = nullptr;

        if (numSamples <= maxBlockSize)
        {
            processChunk (io, sidechain, midi, isNonRealtime);
            return;
        }

        midiResult.clear();

        for (int start = 0; start < numSamples; start += maxBlockSize)
        {
            const auto len = juce::jmin (maxBlockSize, numSamples - start);
            juce::AudioBuffer<float> ioView (io.getArrayOfWritePointers(), 2, start, len);

            midiChunk.clear();
            midiChunk.addEvents (midi, start, len, -start);

            if (sidechain != nullptr)
            {
                const juce::AudioBuffer<float> scView (const_cast<float* const*> (sidechain->getArrayOfReadPointers()),
                                                       juce::jmin (2, sidechain->getNumChannels()), start, len);
                processChunk (ioView, &scView, midiChunk, isNonRealtime);
            }
            else
            {
                processChunk (ioView, nullptr, midiChunk, isNonRealtime);
            }

            if (midiOut)
                midiResult.addEvents (midiChunk, 0, len, start);
        }

        if (midiOut)
        {
            midi.clear();
            midi.addEvents (midiResult, 0, -1, 0);
        }
    }

    void pushDry (const float* inL, const float* inR, int numSamples) noexcept
    {
        auto& d = *delay;
        const auto capacity = d.capacity;
        auto* bufL = d.data.getWritePointer (0);
        auto* bufR = d.data.getWritePointer (1);
        auto* outL = dryBuffer.getWritePointer (0);
        auto* outR = dryBuffer.getWritePointer (1);

        auto w = d.writePos;
        auto r = w - activeLatency;

        if (r < 0)
            r += capacity;

        for (int i = 0; i < numSamples; ++i)
        {
            bufL[w] = inL[i];
            bufR[w] = inR[i];
            outL[i] = bufL[r];
            outR[i] = bufR[r];

            if (++w == capacity) w = 0;
            if (++r == capacity) r = 0;
        }

        d.writePos = w;
    }

    bool runPlugin (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                    bool isNonRealtime) noexcept
    {
        const auto numSamples = io.getNumSamples();
        auto* L = io.getWritePointer (0);
        auto* R = io.getWritePointer (1);

        if (isNonRealtime != lastNonRealtime)
        {
            lastNonRealtime = isNonRealtime;
            instance->setNonRealtime (isNonRealtime);
        }

        scratch.setSize (numBufferChannels, numSamples, false, false, true);
        scratch.clear();

        if (mainInChannels == 1)
        {
            auto* dst = scratch.getWritePointer (mainInStart);

            for (int i = 0; i < numSamples; ++i)
                dst[i] = 0.5f * (L[i] + R[i]);
        }
        else if (mainInChannels >= 2)
        {
            scratch.copyFrom (mainInStart, 0, L, numSamples);
            scratch.copyFrom (mainInStart + 1, 0, R, numSamples);
        }

        if (scChannels > 0 && sidechain != nullptr)
        {
            const auto srcChannels = juce::jmin (2, sidechain->getNumChannels());

            if (scChannels == 1)
            {
                scratch.copyFrom (scStart, 0, *sidechain, 0, 0, numSamples);

                if (srcChannels > 1)
                {
                    scratch.addFrom (scStart, 0, *sidechain, 1, 0, numSamples);
                    scratch.applyGain (scStart, 0, numSamples, 0.5f);
                }
            }
            else
            {
                scratch.copyFrom (scStart, 0, *sidechain, 0, 0, numSamples);
                scratch.copyFrom (scStart + 1, 0, *sidechain, srcChannels > 1 ? 1 : 0, 0, numSamples);
            }
        }

        // A bypassed slot is transparent for MIDI as well: the plugin keeps running (warm) on a private copy of the
        // events, and whatever it produces is dropped, so the next plugin gets the unmodified input.
        const auto midiBypassed = midiOut && bypassed.load (std::memory_order_relaxed);
        const auto release = notesToRelease.exchange (false, std::memory_order_relaxed);
        juce::MidiBuffer* pluginMidi = &midiScratch;

        if (midiIn && midiOut && ! midiBypassed && ! release)
        {
            pluginMidi = &midi;
        }
        else
        {
            midiScratch.clear();

            if (midiIn && release)
                for (int channel = 1; channel <= 16; ++channel)
                    midiScratch.addEvent (juce::MidiMessage::allNotesOff (channel), 0);

            if (midiIn)
                midiScratch.addEvents (midi, 0, numSamples, 0);
        }

        bool ok = true;

       #if TR_ENGINE_HAS_SEH
        if (crashGuard.load (std::memory_order_relaxed))
            ok = processBlockGuarded (instance.get(), &scratch, pluginMidi);
        else
            instance->processBlock (scratch, *pluginMidi);
       #else
        instance->processBlock (scratch, *pluginMidi);
       #endif

        if (! ok)
        {
            crashed = true;

            if (pluginMidi == &midi)
                midi.clear();

            return false;
        }

        if (midiOut && pluginMidi != &midi && ! midiBypassed)
        {
            midi.clear();
            midi.addEvents (midiScratch, 0, numSamples, 0);
        }

        if (midiOut && midiBypassed != lastMidiBypassed)
        {
            // The source of the downstream MIDI just switched between the plugin's output and its input: release the
            // notes the previous source left sounding (their note-offs would never arrive).
            lastMidiBypassed = midiBypassed;

            for (int channel = 1; channel <= 16; ++channel)
                midi.addEvent (juce::MidiMessage::allNotesOff (channel), 0);
        }

        if (audioPassThrough)
            return true;   // nothing to copy back: L/R still hold the input

        if (mainOutChannels >= 2)
        {
            juce::FloatVectorOperations::copy (L, scratch.getReadPointer (mainOutStart), numSamples);
            juce::FloatVectorOperations::copy (R, scratch.getReadPointer (mainOutStart + 1), numSamples);
        }
        else if (mainOutChannels == 1)
        {
            juce::FloatVectorOperations::copy (L, scratch.getReadPointer (mainOutStart), numSamples);
            juce::FloatVectorOperations::copy (R, scratch.getReadPointer (mainOutStart), numSamples);
        }

        return true;
    }

    void processChunk (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain, juce::MidiBuffer& midi,
                       bool isNonRealtime) noexcept
    {
        const auto numSamples = io.getNumSamples();
        auto* L = io.getWritePointer (0);
        auto* R = io.getWritePointer (1);

        pushDry (L, R, numSamples);

        const auto* dryL = dryBuffer.getReadPointer (0);
        const auto* dryR = dryBuffer.getReadPointer (1);

        if (crashed.load (std::memory_order_relaxed) || ! runPlugin (io, sidechain, midi, isNonRealtime))
        {
            juce::FloatVectorOperations::copy (L, dryL, numSamples);
            juce::FloatVectorOperations::copy (R, dryR, numSamples);
            bypassFade = 1.0f;
            return;
        }

        mixSmooth.setTargetValue (juce::jlimit (0.0f, 1.0f, mix.load (std::memory_order_relaxed)));
        gainSmooth.setTargetValue (juce::Decibels::decibelsToGain (gainDb.load (std::memory_order_relaxed), -100.0f));
        const auto fadeTarget = bypassed.load (std::memory_order_relaxed) ? 1.0f : 0.0f;

        const auto steady = ! mixSmooth.isSmoothing() && ! gainSmooth.isSmoothing() && bypassFade == fadeTarget;

        if (steady)
        {
            if (bypassFade >= 1.0f)
            {
                juce::FloatVectorOperations::copy (L, dryL, numSamples);
                juce::FloatVectorOperations::copy (R, dryR, numSamples);
                return;
            }

            const auto m = mixSmooth.getTargetValue();
            const auto g = gainSmooth.getTargetValue();

            if (m >= 1.0f && g == 1.0f)
                return;   // pure wet: the plugin output is already in io

            for (int i = 0; i < numSamples; ++i)
            {
                L[i] = (dryL[i] + (L[i] - dryL[i]) * m) * g;
                R[i] = (dryR[i] + (R[i] - dryR[i]) * m) * g;
            }

            return;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const auto m = mixSmooth.getNextValue();
            const auto g = gainSmooth.getNextValue();

            if (bypassFade < fadeTarget)
                bypassFade = juce::jmin (fadeTarget, bypassFade + bypassStep);
            else if (bypassFade > fadeTarget)
                bypassFade = juce::jmax (fadeTarget, bypassFade - bypassStep);

            // Equal-gain crossfade is right here: both signals are time-aligned (same latency) and correlated.
            const auto mixedL = (dryL[i] + (L[i] - dryL[i]) * m) * g;
            const auto mixedR = (dryR[i] + (R[i] - dryR[i]) * m) * g;
            L[i] = mixedL + (dryL[i] - mixedL) * bypassFade;
            R[i] = mixedR + (dryR[i] - mixedR) * bypassFade;
        }
    }

    //==========================================================================
    HostedPlugin& owner;
    std::unique_ptr<juce::AudioPluginInstance> instance;
    juce::PluginDescription description;

    bool prepared = false;
    double sampleRate = 44100.0;
    int maxBlockSize = 512;
    int requestedSidechain = 0;

    int mainInChannels = 0, mainInStart = 0, mainOutChannels = 0, mainOutStart = 0;
    int scChannels = 0, scStart = 0, numBufferChannels = 2;
    bool instrument = false, midiIn = false, midiOut = false;
    bool audioPassThrough = false;   // no main audio output (set by recordMapping)
    bool lastMidiBypassed = false;   // audio thread
    bool mappingKnown = false;       // recordMapping ran
    bool sidechainRefused = false;   // asked for a sidechain, but no layout with one was accepted

    juce::MemoryBlock lastGoodState;   // message thread: what a crashed instance is saved with

    juce::AudioBuffer<float> scratch, dryBuffer;
    juce::MidiBuffer midiScratch, midiChunk, midiResult;

    std::unique_ptr<DryDelay> delay, staged, retired;
    std::atomic<int> reportedLatency { 0 };
    int stagedLatency = 0;
    int activeLatency = 0;   // audio side, changed only in prepare/commit

    std::atomic<bool> bypassed { false };
    std::atomic<float> mix { 1.0f };
    std::atomic<float> gainDb { 0.0f };
    std::atomic<bool> crashed { false };
    std::atomic<bool> crashGuard { true };
    std::atomic<bool> notesToRelease { false };
    std::atomic<bool> stateChanged { false };

    juce::SmoothedValue<float> mixSmooth { 1.0f }, gainSmooth { 1.0f };
    float bypassFade = 0.0f;
    float bypassStep = 0.01f;
    bool lastNonRealtime = false;

private:
    void handleAsyncUpdate() override
    {
        if (owner.onLatencyMaybeChanged != nullptr)
            owner.onLatencyMaybeChanged();
    }
};

//==============================================================================
HostedPlugin::HostedPlugin (std::unique_ptr<juce::AudioPluginInstance> instance)
    : impl (std::make_unique<Impl> (*this, std::move (instance)))
{
    impl->instance->addListener (this);
}

HostedPlugin::~HostedPlugin()
{
    impl->instance->removeListener (this);
    impl->release();
}

juce::AudioPluginInstance& HostedPlugin::getInstance() noexcept              { return *impl->instance; }
const juce::AudioPluginInstance& HostedPlugin::getInstance() const noexcept  { return *impl->instance; }
juce::PluginDescription HostedPlugin::getDescription() const                 { return impl->instance->getPluginDescription(); }
juce::String HostedPlugin::getName() const                                   { return impl->instance->getName(); }

void HostedPlugin::prepare (double sampleRate, int maxBlockSize, int sidechainChannels, bool nonRealtime)
{
    impl->prepare (sampleRate, maxBlockSize, sidechainChannels, nonRealtime);
}

void HostedPlugin::release()                    { impl->release(); }
bool HostedPlugin::isPrepared() const noexcept  { return impl->prepared; }

bool HostedPlugin::refreshLatency()
{
    const auto changed = impl->stageLatency();
    impl->commitStagedLatency();
    impl->retired.reset();
    return changed;
}

int HostedPlugin::getLatencySamples() const noexcept  { return impl->reportedLatency.load(); }
bool HostedPlugin::stageLatency()                     { return impl->stageLatency(); }
void HostedPlugin::commitStagedLatency() noexcept     { impl->commitStagedLatency(); }
void HostedPlugin::freeRetiredBuffers()               { impl->retired.reset(); }

void HostedPlugin::releaseNotes() noexcept            { impl->notesToRelease = true; }

void HostedPlugin::setBypassed (bool b) noexcept      { impl->bypassed = b; }
bool HostedPlugin::isBypassed() const noexcept        { return impl->bypassed.load(); }
void HostedPlugin::setMix (float wet01) noexcept      { impl->mix = juce::jlimit (0.0f, 1.0f, wet01); }
float HostedPlugin::getMix() const noexcept           { return impl->mix.load(); }
void HostedPlugin::setGainDb (float db) noexcept      { impl->gainDb = juce::jlimit (-48.0f, 24.0f, db); }
float HostedPlugin::getGainDb() const noexcept        { return impl->gainDb.load(); }
bool HostedPlugin::hasCrashed() const noexcept        { return impl->crashed.load(); }

bool HostedPlugin::hasSidechainInput() const noexcept     { return impl->scChannels > 0; }
bool HostedPlugin::supportsSidechain() const noexcept     { return impl->supportsSidechain(); }
bool HostedPlugin::hasMainInput() const noexcept          { return impl->hasMainInput(); }
bool HostedPlugin::hasMainOutput() const noexcept         { return impl->hasMainOutput(); }
bool HostedPlugin::wasEverPrepared() const noexcept       { return impl->mappingKnown; }
bool HostedPlugin::isInstrument() const noexcept          { return impl->instrument; }
int HostedPlugin::getMainInputChannels() const noexcept   { return impl->mainInChannels; }
int HostedPlugin::getMainOutputChannels() const noexcept  { return impl->mainOutChannels; }
int HostedPlugin::getSidechainChannels() const noexcept   { return impl->scChannels; }
bool HostedPlugin::acceptsMidi() const noexcept           { return impl->midiIn; }
bool HostedPlugin::producesMidi() const noexcept          { return impl->midiOut; }

void HostedPlugin::process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain,
                            juce::MidiBuffer& midi, bool isNonRealtime) noexcept
{
    impl->process (io, sidechain, midi, isNonRealtime);
}

juce::MemoryBlock HostedPlugin::getStateBlob() const
{
    if (impl->crashed.load())
    {
        // Never call into an instance that already faulted when the host saves (the save is what protects the user's
        // work): use the last state it gave or was given. Only if there is none, ask it once behind the SEH guard.
        if (impl->lastGoodState.getSize() == 0)
        {
           #if TR_ENGINE_HAS_SEH
            juce::MemoryBlock block;

            if (getStateGuarded (impl->instance.get(), &block))
                impl->lastGoodState = std::move (block);
           #endif
        }

        return impl->lastGoodState;
    }

    impl->stateChanged = false;   // before the call: a change reported while it runs stays flagged

    juce::MemoryBlock block;
    impl->instance->getStateInformation (block);
    impl->lastGoodState = block;
    return block;
}

void HostedPlugin::setStateBlob (const juce::MemoryBlock& block)
{
    if (block.getSize() == 0 || impl->crashed.load())
        return;

    impl->instance->setStateInformation (block.getData(), (int) block.getSize());
    impl->lastGoodState = block;
    impl->stateChanged = false;   // the notifications setStateInformation just sent describe this very state
}

void HostedPlugin::setCrashGuardEnabled (bool enabled) noexcept  { impl->crashGuard = enabled; }

juce::MemoryBlock HostedPlugin::getStateBlobCached (bool askIfChanged) const
{
    if (impl->crashed.load() || impl->lastGoodState.getSize() == 0 || (askIfChanged && impl->stateChanged.load()))
        return getStateBlob();

    return impl->lastGoodState;
}

bool HostedPlugin::hasUnsavedStateChange() const noexcept
{
    return impl->stateChanged.load();
}

void HostedPlugin::audioProcessorParameterChanged (juce::AudioProcessor*, int, float)
{
    impl->stateChanged = true;   // any thread
}

void HostedPlugin::audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& details)
{
    // May arrive on any thread (plugins call this from their audio callback too).
    impl->stateChanged = true;

    if (details.latencyChanged || details.parameterInfoChanged)
        impl->postLatencyMaybeChanged();
}

} // namespace tr::engine
