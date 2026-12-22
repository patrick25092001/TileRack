// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// What lies in shared memory (internal to Source/link). Only fixed-size types and lock-free atomics; everything
// starts as zeros, so all-zero is a valid empty state. Any change here needs a new kProtocol (SharedMemory.h).
//
//   <group>               Registry: one small slot per instance
//   <group>.lock          mutex, held while an instance joins
//   <group>.i.<token>     InstanceBlock: snapshot, mailbox and tap directory of one instance
//   <group>.a.<token>     exists as long as the instance (LifeToken)
//   <group>.t.<token>     TapHeader + audio + MIDI: what one tapped node sends
//
// A token is a random number whose lowest two bits are 0; every join and every tap gets a new one.

#include <atomic>
#include <cstdint>

namespace tr::link::shm
{

using U32 = std::atomic<std::uint32_t>;
using U64 = std::atomic<std::uint64_t>;
using I64 = std::atomic<std::int64_t>;

static_assert (U32::is_always_lock_free && U64::is_always_lock_free && I64::is_always_lock_free);

//== registry ==========================================================================================================
constexpr int kMaxInstances = 128;

struct Slot
{
    U64 token;                      // 0 = free; written last when joining, first when leaving
    U64 id, origin;
    U64 order;                      // ascending in the order of joining
    U32 number;
    U32 snapshotRevision;
    U32 tapsRevision;
    U32 reserved;
};

struct Registry
{
    U64 nextOrder;
    U32 changes;                    // bumped after every change in a slot: nothing to do while it stays the same
    U32 reserved;
    Slot slots[kMaxInstances];
};

//== one instance ======================================================================================================
constexpr size_t kMaxSnapshotBytes = 512 * 1024;
constexpr size_t kMaxCommandBytes  = 64 * 1024;
constexpr size_t kMaxReplyBytes    = 4 * 1024;      // longer replies are cut
constexpr int kQueueLength = 64;                    // commands and replies each
constexpr int kMaxTaps = 128;
constexpr int kMaxTapKeyBytes = 56;                 // with the terminating 0

/** The snapshot with the revision r lies in buffer r & 1, so the last complete one survives while the next is written. */
struct SnapshotBuffer
{
    U64 sequence;                   // 2 r when complete, 2 r - 1 while being written
    U32 numBytes;
    U32 reserved;
};

/** state: 0 = free; token | writing; ticket << 2 | ready; ticket << 2 | taken. Whoever changes it does so with a
    compare-exchange, so a message is either taken by the receiver or withdrawn by the sender. */
struct Message
{
    static constexpr std::uint64_t writing = 1, ready = 2, taken = 3, mask = 3;

    U64 state;
    std::uint64_t fromId, fromToken, request;
    std::uint32_t numBytes, ok;
};

struct Tap
{
    U64 token;                      // 0 = free, written last
    char key[kMaxTapKeyBytes];
};

struct InstanceBlock
{
    U32 snapshotRevision;           // 0 = nothing published yet
    U32 reserved;
    SnapshotBuffer snapshots[2];
    U64 nextTicket;                 // bumped for every message (command or reply)
    Message commands[kQueueLength];
    Message replies[kQueueLength];
    Tap taps[kMaxTaps];
};

// The data after the block; pages are committed by whoever writes them first.
constexpr size_t kBlockBytes      = (sizeof (InstanceBlock) + 4095) & ~(size_t) 4095;
constexpr size_t kCommandsOffset  = kBlockBytes + 2 * kMaxSnapshotBytes;
constexpr size_t kRepliesOffset   = kCommandsOffset + kQueueLength * kMaxCommandBytes;
constexpr size_t kInstanceBytes   = kRepliesOffset + kQueueLength * kMaxReplyBytes;

//== one tap ===========================================================================================================
constexpr int kRunCapacity = 512;
constexpr std::int64_t kTapCapacity = 1 << 17;      // samples
constexpr std::int64_t kMidiCapacity = 1 << 18;     // bytes
constexpr int kMaxMidiEventBytes = 1024;

/** A stretch of the sender's samples that one straight line maps to host positions, or a hole (see Alignment.h). */
struct TapRun
{
    I64 start, host;
    U32 flags;
    U32 reserved;
};

/** Positions count up for ever; the place in the ring is position modulo capacity. Writer: raise 'reserved', write,
    raise 'head'. Reader: check 'head', copy, check that 'reserved' hasn't come round to what was copied. */
struct TapHeader
{
    std::int64_t capacity, midiCapacity;
    std::atomic<double> sampleRate;
    U32 maxBlock;
    U32 closed;                     // the writer is gone for good

    char padding0[64];              // what writer and readers touch all the time: apart from the rest
    I64 reserved;
    I64 midiReserved;
    I64 midiTail;                   // the oldest complete MIDI record
    char padding1[64];
    I64 head;                       // published last: runs and MIDI of all samples before it are there
    I64 midiHead;
    U64 runCount;                   // runs written so far, the last kRunCapacity are kept
    U32 lastBlock;
    U32 reserved2;

    TapRun runs[kRunCapacity];
};

/** Followed by numBytes bytes, padded to 8; may wrap around at the end of the ring. */
struct MidiRecord
{
    std::int64_t position;
    std::uint32_t numBytes, reserved;
};

constexpr size_t kTapAudioOffset = (sizeof (TapHeader) + 4095) & ~(size_t) 4095;

inline size_t tapBytes (std::int64_t capacity, std::int64_t midiCapacity) noexcept
{
    return kTapAudioOffset + (size_t) capacity * 2 * sizeof (float) + (size_t) midiCapacity;
}

} // namespace tr::link::shm
