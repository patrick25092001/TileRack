// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Process-wide owner of the parsed config file with hot reload (Hyprland reloads its config on save).
// Use through juce::SharedResourcePointer<tr::cfg::ConfigManager>. Message thread only.

#include "Config.h"
#include <juce_events/juce_events.h>

namespace tr::cfg
{

class ConfigManager : private juce::Timer
{
public:
    /** Loads getConfigFile(); writes Config::defaultConfigText() there first if the file doesn't exist. Then polls the
        file's modification time once a second and reloads + notifies listeners when it changes (also when a sourced
        file changes, a missing sourced file appears or a sourced glob gets a new match). A file that is missing for a
        single poll is left alone (an editor's delete-and-rename save); missing on the next poll too, the default
        file is written again. */
    ConfigManager();
    ~ConfigManager() override;

    const Config& get() const noexcept;
    juce::File getFile() const;
    juce::String getText() const;              // the file's current text (default text if unreadable)

    /** Re-reads the file now and notifies listeners (even if unchanged). */
    void reload();

    /** Writes text to the file and reloads. Returns false if the file couldn't be written. */
    bool save (const juce::String& text);

   #if TILERACK_DEV_TOOLS
    /** Tests: parse this text instead of reading the file (no file access afterwards; reload() re-applies it). */
    void setTextForTesting (const juce::String& text);

    /** Tests: one poll of the hot-reload timer, now. */
    void pollForTesting();

    /** Tests: called after the files were read and before their stamps are recorded (to simulate a save that lands
        in between). Empty = none. */
    void setAfterReadHookForTesting (std::function<void()> hook);
   #endif

    struct Listener
    {
        virtual ~Listener() = default;
        virtual void configReloaded (const Config&) = 0;
    };

    void addListener (Listener*);
    void removeListener (Listener*);

private:
    void timerCallback() override;

    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace tr::cfg
