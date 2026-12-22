// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Alignment.h"

#include <algorithm>
#include <limits>

namespace tr::link
{

namespace
{
    constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::min();

    constexpr int kConfirmBlocks = 4;               // a different offset must hold for so many blocks ...
    constexpr int kConfirmMaxBlocks = 3;            // ... and for so many samples, in maximum block sizes
    constexpr std::int64_t kFlowTimeout = 16384;    // longer than a host's bursts when it renders ahead
    constexpr std::int64_t kSearchTimeout = 32768;
    constexpr int kSearchRuns = 8;
}

//==============================================================================
Run Run::fromBlock (std::int64_t start, const BlockTime& t) noexcept
{
    Run run;
    run.start = start;
    run.flags = t.offline ? offline : 0;

    if (t.playing && t.hasPosition)
    {
        run.flags |= timed;
        run.host = t.hostPosition;
    }

    return run;
}

bool Run::continuesWith (const Run& next) const noexcept
{
    return flags == next.flags && (! isTimed() || hostLine() == next.hostLine());
}

void RunList::push (const Run& run) noexcept
{
    if (count == capacity)
    {
        constexpr int drop = capacity / 4;
        std::copy (runs.begin() + drop, runs.end(), runs.begin());
        count -= drop;
        trimmed = true;
    }

    runs[(size_t) count++] = run;
}

void RunList::append (const Run& run) noexcept
{
    if (count == 0 || ! runs[(size_t) count - 1].continuesWith (run))
        push (run);
}

int RunList::find (std::int64_t position) const noexcept
{
    auto i = count - 1;

    while (i >= 0 && runs[(size_t) i].start > position)
        --i;

    return i;
}

//==============================================================================
void Aligner::reset() noexcept
{
    receiver.clear();
    hasBlock = false;
    resetSender();
}

void Aligner::resetSender (std::int64_t knownHead) noexcept
{
    offset.reset();
    trusted = false;
    firstValid = kNever;
    lastHead = knownHead;
    hasLooked = seenMoving = false;
    sinceFlow = 0;
    flowing = false;
    judgedUpTo = kNever;
    leadMin = leadMax = 0;
    candidateBlocks = 0;
    candidateSamples = 0;
    untimed = 0;
    searching = 0;
    lateSamples = farSamples = 0;
    lateBlocks = 0;
}

void Aligner::addReceiverBlock (const BlockTime& t, int numSamples) noexcept
{
    if (hasBlock && t.counter < counter)            // not supposed to happen
        reset();

    if (hasBlock && t.offline != wasOffline)
        trusted = false;

    counter = t.counter;
    blockSize = numSamples;
    wasOffline = t.offline;
    hasBlock = true;
    receiver.append (Run::fromBlock (t.counter, t));
}

void Aligner::update (const Sender& s, int delay, bool delivering) noexcept
{
    if (! hasBlock)
        return;

    if (s.head != lastHead)
    {
        flowing = flowing || lastHead >= 0;
        seenMoving = seenMoving || hasLooked;
        lastHead = s.head;
        sinceFlow = 0;
    }
    else if ((sinceFlow += blockSize) > std::max (kFlowTimeout, (std::int64_t) s.maxBlock * 8))
    {
        flowing = false;
    }

    hasLooked = true;

    if (! flowing)
        return;

    const auto last = s.runs.find (s.head - 1);
    const auto bothPlay = last >= 0 && s.runs[last].isTimed() && receiver[receiver.size() - 1].isTimed();

    if (bothPlay)
        untimed = 0;
    else if ((untimed += blockSize) >= 2 * (std::int64_t) s.maxBlock)
        trusted = false;

    if (! offset.has_value())
    {
        if (! bothPlay)
            return seenMoving ? assumeSameCycle (s) : void();

        if (const auto found = findCandidate (s, delay))
            if (isPlausible (*found, s, delay) || confirm (*found, s.maxBlock))
                return adopt (*found, s, true);

        // Positions that never meet: better an assumption than silence.
        if ((searching += blockSize) > kSearchTimeout)
            assumeSameCycle (s);

        return;
    }

    // After a stop the first common moment decides at once: a host that renders ahead throws some of it away when it
    // stops, so the old offset may be off, and comparing at the old offset would notice that too late.
    if (! trusted && bothPlay)
        if (const auto found = findCandidate (s, delay); found.has_value() && *found != *offset && isPlausible (*found, s, delay))
            return adopt (*found, s, true);

    const auto lead = leadOf (*offset, s);

    switch (judge (s))
    {
        case Evidence::stale:
            return;

        case Evidence::agrees:
            trusted = true;
            candidateBlocks = 0;
            lateBlocks = 0;
            lateSamples = farSamples = 0;
            leadMax = lead > leadMax ? lead : leadMax - (leadMax - lead) / 64;
            leadMin = lead < leadMin ? lead : leadMin + (lead - leadMin) / 64;
            return;

        case Evidence::contradicts:
        {
            const auto found = findCandidate (s, delay);

            if (! found.has_value() || *found == *offset)
                return;

            // One side was paused: the distance between the two has changed by more than the order of processing explains.
            const auto wasPaused = lead > leadMax + 3 * (std::int64_t) s.maxBlock || lead < leadMin - 3 * (std::int64_t) s.maxBlock;
            const auto confirmed = confirm (*found, s.maxBlock);

            if (confirmed || ((! trusted || ! delivering || wasPaused) && isPlausible (*found, s, delay)))
                adopt (*found, s, true);

            return;
        }

        case Evidence::none:
            break;
    }

    // Nothing to compare: keep the offset as long as it works.
    candidateBlocks = 0;

    if (lead + delay < blockSize)
    {
        ++lateBlocks;
        lateSamples += blockSize;
    }
    else
    {
        lateBlocks = 0;
        lateSamples = 0;
    }

    if (lead > std::max<std::int64_t> (leadMax, 0) + 4 * (std::int64_t) s.maxBlock)
        farSamples += blockSize;
    else
        farSamples = 0;

    if ((lateBlocks >= 3 && lateSamples >= 2 * (std::int64_t) s.maxBlock) || farSamples > kFlowTimeout)
        assumeSameCycle (s);
}

Aligner::Evidence Aligner::judge (const Sender& s) noexcept
{
    const auto end = std::min (s.head, counter + blockSize + *offset);      // the newest moment both know

    if (end <= judgedUpTo)
        return Evidence::stale;

    judgedUpTo = end;

    const auto position = end - 1;
    const auto a = s.runs.find (position), b = receiver.find (position - *offset);

    if (a < 0 || b < 0 || ! s.runs[a].isTimed() || ! receiver[b].isTimed())
        return Evidence::none;

    return s.runs[a].hostAt (position) == receiver[b].hostAt (position - *offset) ? Evidence::agrees
                                                                                 : Evidence::contradicts;
}

std::optional<std::int64_t> Aligner::findCandidate (const Sender& s, int delay) const noexcept
{
    const auto newestS = s.runs.find (s.head - 1), newestR = receiver.size() - 1;
    std::optional<std::int64_t> best;
    auto bestCost = std::numeric_limits<std::int64_t>::max();

    const auto consider = [&] (int si, int ri)
    {
        const auto &a = s.runs[si], &b = receiver[ri];

        if (! a.isTimed() || ! b.isTimed())
            return;

        const auto lengthA = (si == newestS ? s.head : s.runs[si + 1].start) - a.start;
        const auto lengthB = (ri == newestR ? counter + blockSize : receiver[ri + 1].start) - b.start;

        // Both must have rendered the same stretch of the song.
        if (std::max (a.host, b.host) >= std::min (a.host + lengthA, b.host + lengthB))
            return;

        // In a loop every pass matches: take the nearest one that can be delivered in time.
        const auto found = a.hostLine() - b.hostLine();
        const auto lead = leadOf (found, s);
        auto cost = std::abs (lead);

        if (lead + delay < blockSize)
            cost += (std::int64_t) 1 << 40;

        if (cost < bestCost)
        {
            best = found;
            bestCost = cost;
        }
    };

    for (int i = 0; i < kSearchRuns; ++i)
    {
        if (newestS - i >= 0)
            consider (newestS - i, newestR);

        if (i > 0 && newestS >= 0 && newestR - i >= 0)
            consider (newestS, newestR - i);
    }

    return best;
}

bool Aligner::confirm (std::int64_t candidate, int maxBlock) noexcept
{
    if (candidateBlocks == 0 || candidate != candidateOffset)
    {
        candidateOffset = candidate;
        candidateBlocks = 0;
        candidateSamples = 0;
    }

    ++candidateBlocks;
    candidateSamples += blockSize;
    return candidateBlocks >= kConfirmBlocks && candidateSamples >= kConfirmMaxBlocks * (std::int64_t) maxBlock;
}

bool Aligner::isPlausible (std::int64_t candidate, const Sender& s, int delay) const noexcept
{
    // Offline, a sender on another thread may be ahead by any amount.
    if (wasOffline && leadOf (candidate, s) >= 0)
        return true;

    const auto usual = std::max ({ (std::int64_t) s.maxBlock * 4, (std::int64_t) delay + s.maxBlock,
                                   std::max (std::abs (leadMin), std::abs (leadMax)) + 2 * (std::int64_t) s.maxBlock });
    return std::abs (leadOf (candidate, s)) <= usual;
}

void Aligner::adopt (std::int64_t newOffset, const Sender& s, bool byHostPosition) noexcept
{
    offset = newOffset;
    trusted = byHostPosition;
    firstValid = findFirstValid (s);
    judgedUpTo = kNever;
    leadMin = leadMax = leadOf (newOffset, s);
    candidateBlocks = 0;
    searching = 0;
    lateBlocks = 0;
    lateSamples = farSamples = 0;
}

std::int64_t Aligner::findFirstValid (const Sender& s) const noexcept
{
    // Back through the sender's runs until one was played at another time than the receiver's samples beside it.
    for (int i = s.runs.find (s.head - 1); i > 0; --i)
    {
        const auto position = s.runs[i].start - 1;
        const auto mine = receiver.find (position - *offset);

        if (s.runs[i - 1].isTimed() && mine >= 0 && receiver[mine].isTimed()
            && s.runs[i - 1].hostAt (position) != receiver[mine].hostAt (position - *offset))
            return s.runs[i].start;
    }

    return kNever;
}

bool Aligner::isGapBefore (const RunList& senderRuns, int run, int maxBlock) const noexcept
{
    if (run < 1 || ! offset.has_value())
        return false;

    const auto &before = senderRuns[run - 1], &after = senderRuns[run];

    if (! before.isTimed() || ! after.isTimed() || before.hostLine() == after.hostLine())
        return false;

    // A jump of the transport reaches the receiver as well, at most a block earlier or later.
    const auto here = after.start - *offset;

    for (int i = receiver.find (here + maxBlock); i > 0 && receiver[i].start >= here - maxBlock; --i)
        if (! receiver[i].isTimed() || ! receiver[i - 1].isTimed() || receiver[i].hostLine() != receiver[i - 1].hostLine())
            return false;

    return true;
}

void Aligner::assumeSameCycle (const Sender& s) noexcept
{
    // The last block of the sender belongs to this cycle or, if the receiver goes first, to the one before. Taking the
    // former is right or one block too late, and never too early when the order changes.
    adopt (s.head - s.lastBlock - counter, s, false);
}

} // namespace tr::link
