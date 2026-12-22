// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Small types shared by the instance link (Source/link), the engine (remote nodes and taps) and the session: who a
// TileRack instance is, and when an audio block happens. Header-only, no dependencies on other areas.

#include <juce_core/juce_core.h>

#include <cstdint>
#include <optional>

namespace tr::link
{

/** Identifies one TileRack instance (one rack) of a project; random, saved with the project. */
using InstanceId = std::uint64_t;
constexpr InstanceId kNoInstance = 0;       // none; in a reference: this rack

/** 16 lower-case hex digits. */
inline juce::String toString (InstanceId id)
{
    return juce::String::toHexString ((juce::int64) id).paddedLeft ('0', 16);
}

/** Exactly 16 hex digits, not all zero. */
inline std::optional<InstanceId> parseInstanceId (const juce::String& text)
{
    const auto t = text.trim();

    if (t.length() != 16 || ! t.containsOnly ("0123456789abcdefABCDEF"))
        return std::nullopt;

    const auto id = (InstanceId) t.getHexValue64();
    return id != kNoInstance ? std::optional (id) : std::nullopt;
}

/** When a block is processed (audio thread). */
struct BlockTime
{
    std::int64_t counter = 0;               // samples this instance has processed before the block; never jumps back
    std::int64_t hostPosition = 0;          // the host's position of the block's first sample, if hasPosition
    bool hasPosition = false;
    bool playing = false;
    bool offline = false;                   // the host renders faster (or slower) than real time

    /** The time of a chunk that starts 'samples' later within the same block. */
    BlockTime advancedBy (int samples) const noexcept
    {
        auto t = *this;
        t.counter += samples;

        if (playing)
            t.hostPosition += samples;

        return t;
    }
};

} // namespace tr::link
