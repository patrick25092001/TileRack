// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// One hosted plugin instance plus everything the rack adds around it (docs/SPEC.md section 5): stereo adaptation of
// arbitrary bus layouts, sidechain feed, latency-compensated dry/wet mix, click-free bypass, output trim, crash guard.

#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>

namespace tr::engine
{

class HostedPlugin : private juce::AudioProcessorListener
{
public:
    explicit HostedPlugin (std::unique_ptr<juce::AudioPluginInstance> instance);
    ~HostedPlugin() override;   // releases resources; the plugin's editor must already be deleted

    juce::AudioPluginInstance& getInstance() noexcept;
    const juce::AudioPluginInstance& getInstance() const noexcept;
    juce::PluginDescription getDescription() const;
    juce::String getName() const;

    //== message thread (never concurrently with process) =======================================================
    /** Negotiates buses (stereo main in/out preferred, then mono, then whatever the plugin has; a sidechain bus is
        enabled when the plugin has one and sidechainChannels > 0), calls prepareToPlay, sizes scratch buffers and the
        dry delay line. Safe to call again (sample rate / block size change). nonRealtime is the host's processing
        mode (offline render): it is handed to the plugin BEFORE prepareToPlay, because a VST3 picks its realtime /
        offline setup there. */
    void prepare (double sampleRate, int maxBlockSize, int sidechainChannels, bool nonRealtime = false);
    void release();
    bool isPrepared() const noexcept;

    /** Re-reads the plugin's latency (call after audioProcessorChanged); returns true if it changed. Resizes the dry
        delay, so call it only while the audio thread can't run process (RackEngine does this inside a plan swap). */
    bool refreshLatency();
    int getLatencySamples() const noexcept;

    /** The two-phase form of refreshLatency that RackEngine uses to keep allocations out of its lock:
        stageLatency() re-reads the latency and allocates a larger dry delay if needed (message thread; safe while
        process runs) and returns true if the latency changed; commitStagedLatency() only swaps pointers (call while
        process can't run); freeRetiredBuffers() frees the replaced delay afterwards (message thread). */
    bool stageLatency();
    void commitStagedLatency() noexcept;
    void freeRetiredBuffers();

    /** Called on the message thread when the plugin reports a latency/parameter-info change. */
    std::function<void()> onLatencyMaybeChanged;

    //== thread-safe controls (atomics; changes are smoothed/crossfaded on the audio thread) ====================
    void setBypassed (bool) noexcept;
    bool isBypassed() const noexcept;
    void setMix (float wet01) noexcept;         // 0 = dry, 1 = wet (default)
    float getMix() const noexcept;
    void setGainDb (float db) noexcept;         // output trim, clamped to -48..+24 dB
    float getGainDb() const noexcept;

    /** The crash guard caught a structured exception in processBlock: the plugin is permanently bypassed. */
    bool hasCrashed() const noexcept;

    //== capabilities (valid after prepare) =====================================================================
    bool hasSidechainInput() const noexcept;    // a sidechain bus was enabled by the negotiation
    bool isInstrument() const noexcept;         // no main audio input (or described as an instrument)
    /** The plugin has a sidechain bus that prepare (..., sidechainChannels > 0) can enable, whether or not it is
        enabled now. Before the first prepare a guess; false once the plugin has refused to enable it. */
    bool supportsSidechain() const noexcept;
    /** Before the first prepare a guess (the bus layout isn't negotiated yet). */
    bool hasMainInput() const noexcept;
    bool hasMainOutput() const noexcept;
    bool wasEverPrepared() const noexcept;
    int getMainInputChannels() const noexcept;  // negotiated main bus widths (0 = no/disabled main input)
    int getMainOutputChannels() const noexcept;
    int getSidechainChannels() const noexcept;
    bool acceptsMidi() const noexcept;
    bool producesMidi() const noexcept;

    //== audio thread ===========================================================================================
    /** io: at least 2 channels, numSamples <= maxBlockSize (larger blocks are processed in chunks). midi: input
        events; replaced by the plugin's MIDI output if it producesMidi() and isn't bypassed, otherwise left untouched
        (toggling the bypass of such a plugin adds all-notes-off). Dry signal for mix/bypass is the input delayed by
        getLatencySamples(), so the total latency is constant in every state. A plugin without an audio output passes
        the audio through unchanged (latency 0). */
    void process (juce::AudioBuffer<float>& io, const juce::AudioBuffer<float>* sidechain,
                  juce::MidiBuffer& midi, bool isNonRealtime) noexcept;

    /** Any thread: the next process() call starts with all-notes-off for this plugin (not passed on to the next one),
        because what played its notes doesn't reach it any more. */
    void releaseNotes() noexcept;

    //== state (message thread) =================================================================================
    /** The plugin's state. A plugin that crashed is not asked again: the last state it returned or was given is used
        (so saving a project can't fault in a plugin the crash guard already caught). */
    juce::MemoryBlock getStateBlob() const;
    void setStateBlob (const juce::MemoryBlock&);

    /** For RackSession's fallback snapshot (a state it can hand out when the message thread is blocked): the state
        of the last getStateBlob / setStateBlob. The plugin itself is only asked when nothing is cached yet, or - with
        askIfChanged - when it reported a parameter or other change since then. Never use this for a real save:
        plugins don't report every state change. */
    juce::MemoryBlock getStateBlobCached (bool askIfChanged = true) const;
    /** The plugin reported a change (any thread) since its state was last read or set. */
    bool hasUnsavedStateChange() const noexcept;

    /** Optional: SEH crash guard around processBlock (Windows). On by default. */
    void setCrashGuardEnabled (bool) noexcept;

private:
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override;
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override;

    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HostedPlugin)
};

} // namespace tr::engine
