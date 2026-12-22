// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Finds out which sample of a sender belongs to which sample of a receiver. Pure logic, no shared memory; everything
// here runs on the audio thread (fixed size, no allocation).
//
// Both sides count their samples and note the host's position with them as "runs". The wanted number is constant while
// both are processed block for block: offset = sender position - receiver counter at the same host time. The current
// offset is checked against the newest moment that both sides have rendered, never against a prediction. So it doesn't
// matter who is processed first, or how far one is rendered ahead: a loop or locate that one side reaches earlier is no
// contradiction until the other side has rendered that moment too.

#include "LinkTypes.h"

#include <array>

namespace tr::link
{

/** Samples from 'start' on for which hostPosition = host + (position - start), or without usable positions. */
struct Run
{
    static constexpr std::uint32_t timed = 1;       // playing, with a host position
    static constexpr std::uint32_t offline = 2;
    static constexpr std::uint32_t hole = 4;        // the sender skipped these samples: there is no data
    static constexpr std::uint32_t birth = 8;       // an offline render starts with the very first block of the sender: silence before it

    std::int64_t start = 0, host = 0;
    std::uint32_t flags = 0;

    bool isTimed() const noexcept                               { return (flags & timed) != 0; }
    bool isHole() const noexcept                                { return (flags & hole) != 0; }
    std::int64_t hostAt (std::int64_t position) const noexcept  { return host + (position - start); }
    std::int64_t hostLine() const noexcept                      { return start - host; }      // equal: same line

    static Run fromBlock (std::int64_t start, const BlockTime&) noexcept;
    /** The block 'next' goes on where this run would be. */
    bool continuesWith (const Run& next) const noexcept;
};

/** The latest runs of one side, oldest first. */
class RunList
{
public:
    void clear() noexcept                           { count = 0; trimmed = false; }
    void push (const Run&) noexcept;
    /** Pushes the block as a new run unless it continues the last one. */
    void append (const Run&) noexcept;

    int size() const noexcept                       { return count; }
    const Run& operator[] (int i) const noexcept    { return runs[(size_t) i]; }
    /** Index of the run a position lies in, -1 = before the first. Fast for recent positions. */
    int find (std::int64_t position) const noexcept;
    /** Older runs existed but were forgotten. */
    bool isTrimmed() const noexcept                 { return trimmed; }

    static constexpr int capacity = 256;

private:
    std::array<Run, (size_t) capacity> runs;
    int count = 0;
    bool trimmed = false;
};

//==============================================================================
class Aligner
{
public:
    struct Sender
    {
        const RunList& runs;
        std::int64_t head = 0;                      // all samples before it are written
        int lastBlock = 0;                          // size of the last written block
        int maxBlock = 0;                           // the larger one of both sides
    };

    /** Forgets everything. */
    void reset() noexcept;
    /** Another sender (or the same one with a new counter): only the receiver's own history is kept. knownHead: how far
        it was a while ago (-1: unknown), so that data which is fresh can be told from what an idle sender left behind. */
    void resetSender (std::int64_t knownHead = -1) noexcept;
    /** Processing was interrupted: keeps the offset, but believes the first contradiction. */
    void distrust() noexcept                        { trusted = false; }

    /** First step of a receiver block. */
    void addReceiverBlock (const BlockTime&, int numSamples) noexcept;
    /** Second step: checks or finds the offset for that block. delay: how far behind the receiver reads.
        delivering: the last block had data. */
    void update (const Sender&, int delay, bool delivering) noexcept;

    /** sender position = receiver counter + offset, for the same host time. */
    std::optional<std::int64_t> getOffset() const noexcept      { return offset; }
    /** Found by host positions (false: assumed) and the transport hasn't stopped since. */
    bool isTrusted() const noexcept                             { return trusted; }
    /** Sender samples before this one don't belong to what the receiver plays: they are from before a pause. */
    std::int64_t getFirstValid() const noexcept                 { return firstValid; }
    /** The sender's own signal has a gap at the start of this run: only the sender's host position jumps there. */
    bool isGapBefore (const RunList& senderRuns, int run, int maxBlock) const noexcept;
    /** The sender writes. */
    bool isFlowing() const noexcept                             { return flowing; }
    const RunList& getReceiverRuns() const noexcept             { return receiver; }

private:
    enum class Evidence { none, stale, agrees, contradicts };

    Evidence judge (const Sender&) noexcept;
    std::optional<std::int64_t> findCandidate (const Sender&, int delay) const noexcept;
    bool confirm (std::int64_t candidate, int maxBlock) noexcept;
    bool isPlausible (std::int64_t candidate, const Sender&, int delay) const noexcept;
    void adopt (std::int64_t newOffset, const Sender&, bool byHostPosition) noexcept;
    std::int64_t findFirstValid (const Sender&) const noexcept;
    void assumeSameCycle (const Sender&) noexcept;
    std::int64_t leadOf (std::int64_t someOffset, const Sender& s) const noexcept   { return s.head - (counter + someOffset); }

    RunList receiver;
    std::int64_t counter = 0;                       // of the current receiver block
    int blockSize = 0;
    bool hasBlock = false, wasOffline = false;

    std::optional<std::int64_t> offset;
    bool trusted = false;
    std::int64_t firstValid = 0;

    std::int64_t lastHead = -1;
    std::int64_t sinceFlow = 0;
    bool flowing = false;
    bool hasLooked = false, seenMoving = false;

    std::int64_t judgedUpTo = 0;                    // sender position the evidence was last taken from
    std::int64_t leadMin = 0, leadMax = 0;          // how far the sender usually is ahead (slowly forgetting)

    std::int64_t candidateOffset = 0, candidateSamples = 0;
    int candidateBlocks = 0;
    std::int64_t untimed = 0;                       // samples since either side last played
    std::int64_t searching = 0;                     // samples without an offset although both play
    std::int64_t lateSamples = 0, farSamples = 0;
    int lateBlocks = 0;
};

} // namespace tr::link
