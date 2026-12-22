// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Taps.h"

#include "Alignment.h"
#include "Layout.h"
#include "SharedMemory.h"

#include <algorithm>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

namespace tr::link
{

using namespace shm;

namespace
{
    constexpr int kMaxFade = 1024;
    constexpr int kMidiHeaderBytes = 6;                 // what a MidiBuffer adds to every event
    constexpr int kMidiSoftLimit = 12288;               // beyond this only note-offs are delivered in one block
    constexpr float kSilence = 1.0e-4f;                 // -80 dB

    constexpr int kOfflineWaitMs = 20;
    constexpr int kMaxVainWaits = 3;

    juce::String tapName (const juce::String& group, std::uint64_t token)
    {
        return kernelName (group, "t." + toString (token));
    }

    /** A ring as one process sees it. */
    struct Ring
    {
        explicit Ring (std::unique_ptr<SharedMemory> m)
            : memory (std::move (m)), header (static_cast<TapHeader*> (memory->data()))
        {
        }

        void locate() noexcept
        {
            capacity = header->capacity;
            midiCapacity = header->midiCapacity;
            auto* base = static_cast<char*> (memory->data()) + kTapAudioOffset;
            channels[0] = reinterpret_cast<float*> (base);
            channels[1] = channels[0] + capacity;
            midi = reinterpret_cast<char*> (channels[1] + capacity);
        }

        bool isValid() const noexcept
        {
            const auto c = header->capacity, m = header->midiCapacity;
            return juce::isPowerOfTwo (c) && c >= 1024 && c <= (1 << 24)
                && juce::isPowerOfTwo (m) && m >= 4096 && m <= (1 << 24)
                && tapBytes (c, m) <= memory->size();
        }

        void copyIn (int channel, std::int64_t position, const float* source, int n) noexcept
        {
            const auto start = position & (capacity - 1);
            const auto first = (int) std::min<std::int64_t> (n, capacity - start);
            std::memcpy (channels[channel] + start, source, (size_t) first * sizeof (float));
            std::memcpy (channels[channel], source + first, (size_t) (n - first) * sizeof (float));
        }

        void clear (int channel, std::int64_t position, int n) noexcept
        {
            const auto start = position & (capacity - 1);
            const auto first = (int) std::min<std::int64_t> (n, capacity - start);
            std::memset (channels[channel] + start, 0, (size_t) first * sizeof (float));
            std::memset (channels[channel], 0, (size_t) (n - first) * sizeof (float));
        }

        void copyOut (int channel, std::int64_t position, float* dest, int n) const noexcept
        {
            const auto start = position & (capacity - 1);
            const auto first = (int) std::min<std::int64_t> (n, capacity - start);
            std::memcpy (dest, channels[channel] + start, (size_t) first * sizeof (float));
            std::memcpy (dest + first, channels[channel], (size_t) (n - first) * sizeof (float));
        }

        void copyMidiIn (std::int64_t position, const void* source, size_t n) noexcept
        {
            const auto start = (size_t) (position & (midiCapacity - 1));
            const auto first = std::min (n, (size_t) midiCapacity - start);
            std::memcpy (midi + start, source, first);
            std::memcpy (midi, static_cast<const char*> (source) + first, n - first);
        }

        void copyMidiOut (std::int64_t position, void* dest, size_t n) const noexcept
        {
            const auto start = (size_t) (position & (midiCapacity - 1));
            const auto first = std::min (n, (size_t) midiCapacity - start);
            std::memcpy (dest, midi + start, first);
            std::memcpy (static_cast<char*> (dest) + first, midi, n - first);
        }

        std::unique_ptr<SharedMemory> memory;
        TapHeader* header;
        std::int64_t headWhenOpened = 0;            // reader
        std::int64_t capacity = 0, midiCapacity = 0;
        float* channels[2] {};
        char* midi = nullptr;
    };

    std::int64_t recordBytes (std::uint32_t numBytes) noexcept
    {
        return (std::int64_t) (sizeof (MidiRecord) + ((numBytes + 7u) & ~7u));
    }
}

//==============================================================================
struct TapWriter::Impl
{
    explicit Impl (std::unique_ptr<SharedMemory> memory) : ring (std::move (memory)) {}

    void writeRun (const Run& run) noexcept
    {
        const auto n = ring.header->runCount.load (std::memory_order_relaxed);
        auto& r = ring.header->runs[n % kRunCapacity];
        r.start.store (run.start, std::memory_order_relaxed);
        r.host.store (run.host, std::memory_order_relaxed);
        r.flags.store (run.flags, std::memory_order_relaxed);
        ring.header->runCount.store (n + 1, std::memory_order_release);
        current = run;
        hasRun = true;
    }

    void writeMidi (const juce::MidiBuffer& midi, int numSamples) noexcept
    {
        auto& h = *ring.header;
        std::int64_t bytes = 0;

        const auto accepts = [&] (const juce::MidiMessageMetadata& e)
        {
            // Half the ring per block at most, a quarter for sysex, so that it never pushes out notes.
            return e.samplePosition >= 0 && e.samplePosition < numSamples && e.numBytes > 0 && e.numBytes <= kMaxMidiEventBytes
                && bytes + recordBytes ((std::uint32_t) e.numBytes) <= ring.midiCapacity / (e.numBytes > 3 ? 4 : 2);
        };

        for (const auto e : midi)
            if (accepts (e))
                bytes += recordBytes ((std::uint32_t) e.numBytes);

        if (bytes == 0)
            return;

        // The oldest records make room.
        const auto newEnd = midiPosition + bytes;

        while (midiTail < newEnd - ring.midiCapacity)
        {
            MidiRecord record;
            ring.copyMidiOut (midiTail, &record, sizeof (record));
            midiTail += recordBytes (record.numBytes);
        }

        h.midiTail.store (midiTail, std::memory_order_relaxed);
        h.midiReserved.store (newEnd, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);

        bytes = 0;

        for (const auto e : midi)
        {
            if (! accepts (e))
                continue;

            const MidiRecord record { position + e.samplePosition, (std::uint32_t) e.numBytes, 0 };
            ring.copyMidiIn (midiPosition + bytes, &record, sizeof (record));
            ring.copyMidiIn (midiPosition + bytes + (std::int64_t) sizeof (record), e.data, (size_t) e.numBytes);
            bytes += recordBytes ((std::uint32_t) e.numBytes);
        }

        midiPosition = newEnd;
        h.midiHead.store (midiPosition, std::memory_order_release);
    }

    Ring ring;
    std::uint64_t token = 0;

    // audio thread
    std::int64_t position = 0;                  // the next sample goes here
    std::int64_t midiPosition = 0, midiTail = 0;
    std::int64_t nextCounter = 0;
    bool started = false, hasRun = false;
    Run current;
};

std::shared_ptr<TapWriter> TapWriter::create (const juce::String& group)
{
    const auto token = randomId() & ~(std::uint64_t) 3;
    auto memory = SharedMemory::create (tapName (group, token), tapBytes (kTapCapacity, kMidiCapacity));

    if (token == 0 || memory == nullptr || ! memory->wasCreated())
        return nullptr;

    memory->touchPages (true);

    auto impl = std::make_unique<Impl> (std::move (memory));
    impl->token = token;
    impl->ring.header->capacity = kTapCapacity;
    impl->ring.header->midiCapacity = kMidiCapacity;
    impl->ring.locate();
    return std::shared_ptr<TapWriter> (new TapWriter (std::move (impl)));
}

TapWriter::TapWriter (std::unique_ptr<Impl> i) : impl (std::move (i)) {}

TapWriter::~TapWriter()
{
    impl->ring.header->closed.store (1, std::memory_order_release);

    if (onDestroyed != nullptr)
        onDestroyed();
}

void TapWriter::prepare (double sampleRate, int maxBlockSize)
{
    impl->ring.header->sampleRate.store (sampleRate, std::memory_order_relaxed);
    impl->ring.header->maxBlock.store ((std::uint32_t) juce::jmax (1, maxBlockSize), std::memory_order_release);
}

std::uint64_t TapWriter::getToken() const noexcept      { return impl->token; }

void TapWriter::write (const juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi, int numSamples,
                       const BlockTime& time) noexcept
{
    auto& w = *impl;
    auto& h = *w.ring.header;

    if (numSamples <= 0 || numSamples > w.ring.capacity / 4)
        return;

    const auto isBirth = ! w.started && time.counter == 0 && time.offline;

    // Samples that were processed without us: a hole of the same length, so positions stay in step with the counter.
    auto skipped = w.started ? time.counter - w.nextCounter : 0;

    if (skipped < 0)
        skipped = 1;                            // not supposed to happen; the readers only need to see a cut

    w.started = true;
    w.nextCounter = time.counter + numSamples;

    h.reserved.store (w.position + skipped + numSamples, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);

    if (skipped > 0)
    {
        w.writeRun ({ w.position, 0, Run::hole });
        w.position += skipped;
    }

    auto run = Run::fromBlock (w.position, time);

    if (isBirth)
        run.flags |= Run::birth;

    if (! w.hasRun || ! w.current.continuesWith (run))
        w.writeRun (run);

    const auto numChannels = audio.getNumChannels();
    const auto numAvailable = numChannels > 0 ? juce::jmin (numSamples, audio.getNumSamples()) : 0;

    for (int ch = 0; ch < 2; ++ch)
    {
        if (numAvailable > 0)
            w.ring.copyIn (ch, w.position, audio.getReadPointer (juce::jmin (ch, numChannels - 1)), numAvailable);

        if (numAvailable < numSamples)
            w.ring.clear (ch, w.position + numAvailable, numSamples - numAvailable);
    }

    w.writeMidi (midi, numSamples);
    w.position += numSamples;
    h.lastBlock.store ((std::uint32_t) numSamples, std::memory_order_relaxed);
    h.head.store (w.position, std::memory_order_release);
}

//==============================================================================
namespace
{
    /** The end of the reader: keeps the output free of clicks. Wherever the signal is cut, the last output goes on
        mirrored in time and fades out, and what follows fades in. */
    class Output
    {
    public:
        void prepare (double sampleRate) noexcept
        {
            length = juce::jlimit (64, kMaxFade, juce::roundToInt (sampleRate * 0.005));

            for (int i = 0; i < length; ++i)
                fadeOut[(size_t) i] = 0.5f * (1.0f + std::cos (juce::MathConstants<float>::pi * (float) i / (float) length));

            for (auto& h : history)
                h.fill (0.0f);

            tailPosition = fadePosition = length;
            live = false;
        }

        bool isLive() const noexcept            { return live; }

        /** Nothing can be heard and nothing is about to be. */
        bool isSilent() const noexcept
        {
            return tailPosition >= length && std::abs (history[0][(size_t) length - 1]) <= kSilence
                && std::abs (history[1][(size_t) length - 1]) <= kSilence;
        }

        void cut() noexcept
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < length; ++i)
                    tail[(size_t) ch][(size_t) i] = history[(size_t) ch][(size_t) (length - 1 - i)];

            tailPosition = 0;
            live = false;
        }

        void start (bool withFade) noexcept
        {
            live = true;
            fadePosition = withFade ? 0 : length;
        }

        /** The samples hold the new signal if live, else anything. */
        void process (float* const* samples, int n) noexcept
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* data = samples[ch];

                if (! live)
                    juce::FloatVectorOperations::clear (data, n);
                else
                    for (int i = 0, end = juce::jmin (n, length - fadePosition); i < end; ++i)
                        data[i] *= 1.0f - fadeOut[(size_t) (fadePosition + i)];

                for (int i = 0, end = juce::jmin (n, length - tailPosition); i < end; ++i)
                    data[i] += tail[(size_t) ch][(size_t) (tailPosition + i)] * fadeOut[(size_t) (tailPosition + i)];

                auto& h = history[(size_t) ch];

                if (n >= length)
                {
                    std::copy (data + n - length, data + n, h.begin());
                }
                else
                {
                    std::copy (h.begin() + n, h.begin() + length, h.begin());
                    std::copy (data, data + n, h.begin() + (length - n));
                }
            }

            tailPosition = juce::jmin (length, tailPosition + n);

            if (live)
                fadePosition = juce::jmin (length, fadePosition + n);
        }

    private:
        using Samples = std::array<float, (size_t) kMaxFade>;

        int length = 64;
        Samples fadeOut {};
        std::array<Samples, 2> history {}, tail {};
        int tailPosition = 64, fadePosition = 64;
        bool live = false;
    };

    /** What was switched on downstream and must be switched off when the stream breaks. */
    class HeldNotes
    {
    public:
        void track (const juce::uint8* data, int n) noexcept
        {
            if (n < 2 || data[0] < 0x80 || data[0] >= 0xf0)
                return;

            const auto channel = (size_t) (data[0] & 0x0f);
            const auto number = (size_t) (data[1] & 0x7f);
            const auto type = data[0] & 0xf0;

            if (type == 0x90 && n >= 3 && data[2] > 0)              notes.set (channel * 128 + number);
            else if (type == 0x80 || type == 0x90)                  notes.reset (channel * 128 + number);
            else if (type == 0xb0 && number == 64 && n >= 3)        pedals.set (channel, data[2] >= 64);
            else if (type == 0xb0 && (number == 120 || number == 123))
                for (size_t i = 0; i < 128; ++i)
                    notes.reset (channel * 128 + i);
        }

        void releaseAll (juce::MidiBuffer& midi, int position) noexcept
        {
            if (notes.any())
                for (size_t i = 0; i < notes.size(); ++i)
                    if (notes.test (i))
                        add (midi, position, 0x80 | (int) (i / 128), (int) (i % 128));

            if (pedals.any())
                for (size_t ch = 0; ch < pedals.size(); ++ch)
                    if (pedals.test (ch))
                        add (midi, position, 0xb0 | (int) ch, 64);

            notes.reset();
            pedals.reset();
        }

    private:
        static void add (juce::MidiBuffer& midi, int position, int status, int number) noexcept
        {
            const juce::uint8 data[] = { (juce::uint8) status, (juce::uint8) number, 0 };

            if (midi.data.size() + 3 + kMidiHeaderBytes <= TapReader::kMidiReserveBytes)
                midi.addEvent (data, 3, position);
        }

        std::bitset<16 * 128> notes;
        std::bitset<16> pedals;
    };

    bool isNoteOff (const juce::uint8* data, int n) noexcept
    {
        return n == 3 && ((data[0] & 0xf0) == 0x80 || ((data[0] & 0xf0) == 0x90 && data[2] == 0)
                            || ((data[0] & 0xf0) == 0xb0 && data[1] == 64 && data[2] < 64));
    }
}

//==============================================================================
struct TapReader::Impl
{
    //== message thread =========================================================================================
    void updateLatency()
    {
        const auto senderBlock = connected != nullptr ? (int) connected->header->maxBlock.load (std::memory_order_acquire) : 0;
        // Leaves room for a sender that is far ahead.
        latency.store (juce::jmin ((int) (kTapCapacity / 2), juce::jmax (maxBlock, senderBlock, minimumLatency)),
                       std::memory_order_relaxed);
    }

    //== audio thread ===========================================================================================
    void takeNewRing (juce::MidiBuffer& midi) noexcept
    {
        if (pending.load (std::memory_order_relaxed) == nullptr || retired.load (std::memory_order_acquire) != nullptr)
            return;

        if (auto* fresh = pending.exchange (nullptr, std::memory_order_acq_rel))
        {
            retired.store (ring, std::memory_order_release);
            ring = fresh;
            stop (midi, 0);
            aligner.resetSender (ring->headWhenOpened);
            senderRuns.clear();
            runsSeen = 0;
            runsLost = false;
            midiCursor = 0;
            head = -1;
            vainWaits = 0;
        }
    }

    /** Reads the sender's progress. False: there is nothing usable. */
    bool look() noexcept
    {
        if (ring == nullptr)
            return false;

        const auto& h = *ring->header;

        if (std::abs (h.sampleRate.load (std::memory_order_relaxed) - sampleRate) > 0.5)
            return false;

        const auto newHead = h.head.load (std::memory_order_acquire);
        const auto count = h.runCount.load (std::memory_order_acquire);

        if (count != runsSeen)
        {
            // Never more than half the ring, so the writer has no chance to come round meanwhile.
            if (count - runsSeen > (std::uint64_t) RunList::capacity)
            {
                senderRuns.clear();
                runsSeen = count - (std::uint64_t) RunList::capacity;
                runsLost = true;
            }

            for (; runsSeen < count; ++runsSeen)
            {
                const auto& r = h.runs[runsSeen % kRunCapacity];
                Run run;
                run.start = r.start.load (std::memory_order_relaxed);
                run.host = r.host.load (std::memory_order_relaxed);
                run.flags = r.flags.load (std::memory_order_relaxed);
                senderRuns.push (run);
            }

            std::atomic_thread_fence (std::memory_order_acquire);

            // This thread was asleep for hundreds of the writer's blocks: start over with the next block.
            if (h.runCount.load (std::memory_order_relaxed) - count > (std::uint64_t) (kRunCapacity - RunList::capacity))
            {
                senderRuns.clear();
                runsSeen = h.runCount.load (std::memory_order_acquire);
                runsLost = true;
                return false;
            }
        }

        head = newHead;
        lastBlock = (int) h.lastBlock.load (std::memory_order_relaxed);
        return true;
    }

    int commonMaxBlock (int numSamples) const noexcept
    {
        return juce::jmax (maxBlock, numSamples, (int) ring->header->maxBlock.load (std::memory_order_relaxed));
    }

    /** Offline, several threads: has the sender rendered what this block needs? */
    bool hasWhatIsNeeded (int numSamples, const BlockTime& time) const noexcept
    {
        const auto delay = latency.load (std::memory_order_relaxed);
        const auto& receiverRuns = aligner.getReceiverRuns();
        const auto& mine = receiverRuns[receiverRuns.size() - 1];

        if (aligner.getOffset().has_value() && (aligner.isTrusted() || ! mine.isTimed()))
            return head >= time.counter + *aligner.getOffset() - delay + numSamples;

        if (! mine.isTimed())
            return true;

        const auto neededEnd = time.hostPosition + numSamples - delay;

        if (neededEnd <= mine.host)
            return true;                        // from before the start of the song: nothing to wait for

        const auto last = senderRuns.find (head - 1);
        return last >= 0 && senderRuns[last].isTimed() && senderRuns[last].host < neededEnd
            && senderRuns[last].hostAt (head) >= neededEnd;
    }

    void waitForSender (int numSamples, const BlockTime& time) noexcept
    {
        if (head != headAtLastRead)
            vainWaits = 0;

        if (vainWaits >= kMaxVainWaits || hasWhatIsNeeded (numSamples, time))
            return;

        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();

        for (;;)
        {
            const auto waited = Clock::now() - start;

            if (waited > std::chrono::milliseconds (kOfflineWaitMs))
                break;

            if (waited < std::chrono::milliseconds (1))
                std::this_thread::yield();
            else
                std::this_thread::sleep_for (std::chrono::milliseconds (1));

            if (look() && hasWhatIsNeeded (numSamples, time))
                return;
        }

        ++vainWaits;
    }

    /** Is there a sample at the position, and up to where does the answer hold? gap: the signal doesn't go on from
        the sample before. */
    bool isAvailable (std::int64_t position, std::int64_t& until, bool& gap) const noexcept
    {
        until = std::numeric_limits<std::int64_t>::max();
        gap = false;

        if (position >= head)
            return false;

        if (const auto oldest = ring->header->reserved.load (std::memory_order_acquire) - ring->capacity; position < oldest)
        {
            until = oldest;
            return false;
        }

        if (position < aligner.getFirstValid())
        {
            until = aligner.getFirstValid();
            return false;
        }

        const auto i = senderRuns.find (position);
        const auto block = commonMaxBlock (0);

        if (i < 0)
        {
            until = senderRuns.size() > 0 ? senderRuns[0].start : head;
            return runsLost || senderRuns.isTrimmed();
        }

        if (senderRuns[i].isHole())
        {
            until = i + 1 < senderRuns.size() ? senderRuns[i + 1].start : head;
            return false;
        }

        until = head;
        gap = senderRuns[i].start == position && aligner.isGapBefore (senderRuns, i, block);

        for (int next = i + 1; next < senderRuns.size() && senderRuns[next].start < head; ++next)
        {
            if (senderRuns[next].isHole() || aligner.isGapBefore (senderRuns, next, block))
            {
                until = senderRuns[next].start;
                break;
            }
        }

        return true;
    }

    bool isSilentBefore (std::int64_t position) const noexcept
    {
        if (const auto run = senderRuns.find (position);
            run >= 0 && senderRuns[run].start == position && (senderRuns[run].flags & Run::birth) != 0)
            return true;

        std::int64_t until = 0;
        auto gap = false;

        if (! isAvailable (position - 1, until, gap))
            return false;

        const auto i = (position - 1) & (ring->capacity - 1);
        return std::abs (ring->channels[0][i]) <= kSilence && std::abs (ring->channels[1][i]) <= kSilence;
    }

    void stop (juce::MidiBuffer& midi, int at) noexcept
    {
        if (output.isLive())
            output.cut();

        held.releaseAll (midi, at);
    }

    /** Delivers sender samples [position, position + n) to the block's samples from 'at' on; false if they were
        overwritten meanwhile. */
    bool deliver (std::int64_t position, bool afterGap, float* const* dest, int n, juce::MidiBuffer& midi, int at) noexcept
    {
        for (int ch = 0; ch < 2; ++ch)
            ring->copyOut (ch, position, dest[ch], n);

        std::atomic_thread_fence (std::memory_order_acquire);

        if (ring->header->reserved.load (std::memory_order_relaxed) - ring->capacity > position)
            return false;

        if (! output.isLive() || position != nextPosition || afterGap)
        {
            // A signal that begins just here (the first beat after pressing play) keeps its attack.
            const auto withFade = ! output.isSilent() || ! isSilentBefore (position);
            stop (midi, at);
            output.start (withFade);
            midiCursor = ring->header->midiTail.load (std::memory_order_acquire);
        }

        nextPosition = position + n;
        deliverMidi (position, n, midi, at);
        return true;
    }

    void deliverMidi (std::int64_t position, int n, juce::MidiBuffer& midi, int at) noexcept
    {
        const auto& h = *ring->header;
        const auto midiHead = h.midiHead.load (std::memory_order_acquire);
        int restarts = 0;

        while (midiCursor < midiHead)
        {
            MidiRecord record {};
            juce::uint8 data[kMaxMidiEventBytes];

            ring->copyMidiOut (midiCursor, &record, sizeof (record));
            const auto isWanted = record.position >= position && record.position < position + n
                                    && record.numBytes > 0 && record.numBytes <= (std::uint32_t) kMaxMidiEventBytes;

            if (isWanted)
                ring->copyMidiOut (midiCursor + (std::int64_t) sizeof (record), data, record.numBytes);

            std::atomic_thread_fence (std::memory_order_acquire);

            if (h.midiReserved.load (std::memory_order_relaxed) - ring->midiCapacity > midiCursor)
            {
                // Overwritten before it was read: events are missing.
                held.releaseAll (midi, at);
                midiCursor = h.midiTail.load (std::memory_order_acquire);

                if (++restarts > 3)
                    return;

                continue;
            }

            if (record.position >= position + n)
                return;

            if (isWanted)
            {
                const auto numBytes = (int) record.numBytes;
                const auto size = midi.data.size() + numBytes + kMidiHeaderBytes;

                if (size <= kMidiSoftLimit || (size <= kMidiReserveBytes && isNoteOff (data, numBytes)))
                {
                    midi.addEvent (data, numBytes, at + (int) (record.position - position));
                    held.track (data, numBytes);
                }
            }

            midiCursor += recordBytes (record.numBytes);
        }
    }

    void read (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, int numSamples, const BlockTime& time) noexcept
    {
        takeNewRing (midi);
        aligner.addReceiverBlock (time, numSamples);

        const auto delay = latency.load (std::memory_order_relaxed);
        std::optional<std::int64_t> offset;

        if (look())
        {
            if (time.offline)
                waitForSender (numSamples, time);

            aligner.update ({ senderRuns, head, lastBlock, commonMaxBlock (numSamples) }, delay, output.isLive());
            offset = aligner.getOffset();
        }

        auto missed = ! offset.has_value(), tooLate = false;
        const auto numChannels = audio.getNumChannels();
        float dummy[2][64];

        for (int done = 0; done < numSamples;)
        {
            auto n = numSamples - done;
            auto available = false, afterGap = false;
            const auto position = offset.has_value() ? time.counter + *offset - delay + done : 0;

            if (offset.has_value())
            {
                std::int64_t until = 0;
                available = isAvailable (position, until, afterGap);
                n = (int) std::min<std::int64_t> (n, until - position);
                tooLate = tooLate || (! available && position >= head);

                // Data that trickles in too late: rather silence than scraps of sound.
                if (! output.isLive() && time.counter + *offset - delay + numSamples > head)
                    available = false;
            }

            float* dest[2];

            for (int ch = 0; ch < 2; ++ch)
            {
                if (ch < numChannels)
                {
                    dest[ch] = audio.getWritePointer (ch, done);
                }
                else
                {
                    dest[ch] = dummy[ch];
                    n = juce::jmin (n, (int) std::size (dummy[0]));
                }
            }

            if (! available || ! deliver (position, afterGap, dest, n, midi, done))
            {
                stop (midi, done);
                missed = true;
            }

            output.process (dest, n);
            done += n;
        }

        for (int ch = 2; ch < numChannels; ++ch)
            audio.clear (ch, 0, numSamples);

        updateState (missed, tooLate && aligner.isFlowing() && head != headAtLastRead, numSamples);
        headAtLastRead = head;
    }

    void updateState (bool missed, bool cameTooLate, int numSamples) noexcept
    {
        // Stopping also misses a block or two; being late means that it goes on, or happens again and again.
        if (cameTooLate)
        {
            ++lateEvents;
            sinceLate = 0;
        }
        else if ((sinceLate += numSamples) > (std::int64_t) sampleRate)
        {
            lateEvents = 0;
        }

        state.store (lateEvents >= 4 ? TapState::late : missed ? TapState::waiting : TapState::active,
                     std::memory_order_relaxed);
    }

    //==========================================================================================================
    juce::String group;

    // message thread
    double sampleRate = 44100.0;                    // also read by the audio thread, changed by prepare only
    int maxBlock = 512, minimumLatency = 0;
    std::uint64_t connectedToken = 0;
    Ring* connected = nullptr;                      // the newest ring, also when the audio thread hasn't taken it yet

    // handed over
    std::atomic<Ring*> pending { nullptr }, retired { nullptr };
    std::atomic<int> latency { 512 };
    std::atomic<TapState> state { TapState::waiting };

    // audio thread
    Ring* ring = nullptr;
    RunList senderRuns;
    std::uint64_t runsSeen = 0;
    bool runsLost = false;
    std::int64_t head = -1, headAtLastRead = -1;
    int lastBlock = 0;
    Aligner aligner;
    Output output;
    HeldNotes held;
    std::int64_t nextPosition = 0, midiCursor = 0;
    int vainWaits = 0;
    int lateEvents = 0;
    std::int64_t sinceLate = 0;
};

//==============================================================================
TapReader::TapReader (const juce::String& group) : impl (std::make_unique<Impl>())
{
    impl->group = group;
    impl->output.prepare (impl->sampleRate);
}

TapReader::~TapReader()
{
    delete impl->pending.load();
    delete impl->retired.load();
    delete impl->ring;
}

void TapReader::prepare (double sampleRate, int maxBlockSize)
{
    auto& r = *impl;
    r.sampleRate = sampleRate;
    r.maxBlock = juce::jmax (1, maxBlockSize);
    r.updateLatency();
    r.output.prepare (sampleRate);
    r.aligner.distrust();
}

void TapReader::setMinimumLatency (int samples)
{
    impl->minimumLatency = juce::jmax (0, samples);
    impl->updateLatency();
}

int TapReader::getLatency() const noexcept          { return impl->latency.load (std::memory_order_relaxed); }
TapState TapReader::getState() const noexcept       { return impl->state.load (std::memory_order_relaxed); }

void TapReader::poll (std::uint64_t token)
{
    auto& r = *impl;
    delete r.retired.exchange (nullptr, std::memory_order_acq_rel);

    if (token != 0 && token != r.connectedToken)
    {
        if (auto memory = SharedMemory::open (tapName (r.group, token), 0))
        {
            auto ring = std::make_unique<Ring> (std::move (memory));

            if (ring->memory->size() >= sizeof (TapHeader) && ring->isValid())
            {
                ring->memory->touchPages (false);
                ring->locate();
                ring->headWhenOpened = ring->header->head.load (std::memory_order_acquire);
                r.connected = ring.get();
                r.connectedToken = token;
                delete r.pending.exchange (ring.release(), std::memory_order_acq_rel);
            }
        }
    }

    const auto before = getLatency();
    r.updateLatency();

    if (before != getLatency() && onLatencyChanged != nullptr)
        onLatencyChanged();
}

void TapReader::read (juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, int numSamples, const BlockTime& time) noexcept
{
    if (numSamples > 0)
        impl->read (audio, midi, numSamples, time);
}

} // namespace tr::link
