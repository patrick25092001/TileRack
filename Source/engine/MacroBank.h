// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// 64 host-automatable "macro" parameters that can be mapped (learned) onto parameters of hosted plugins
// (docs/SPEC.md 5.4). The DAW only ever sees TileRack's fixed parameter list; mappings make hosted parameters
// automatable. Mapped macros rename themselves ("M3 Pro-Q 4: Band 1 Gain") and notify the host.

#include "RackEngine.h"

namespace tr::engine
{

class MacroBank
{
public:
    static constexpr int numMacros = 64;

    /** Creates the macro parameters (ids "macro_01".."macro_64") and adds them to the owner. Call from the owner's
        constructor, after any parameters that must come first. */
    explicit MacroBank (juce::AudioProcessor& owner);
    ~MacroBank();

    struct Mapping
    {
        wm::WindowId window = wm::kNoWindow;   // kNoWindow = unmapped
        int parameterIndex = -1;               // index into the hosted instance's getParameters()
        juce::String parameterName;            // cached for display and missing plugins
        bool operator== (const Mapping&) const = default;
    };

    // Macro indices in this API are 0-based (0..numMacros-1); names and ids shown to users are 1-based
    // ("Macro 1", "macro_01").

    /** The session's engine (message thread). Call setEngine (nullptr) before the engine or this bank is destroyed:
        it detaches the parameter listeners from the hosted instances. */
    void setEngine (RackEngine*);

    //== message thread =========================================================================================
    Mapping getMapping (int macro) const;
    /** Maps macro -> (window, parameter); the macro takes the parameter's current value. Replaces existing mappings of
        that macro and of that hosted parameter. */
    bool map (int macro, wm::WindowId window, int parameterIndex);
    void unmap (int macro);
    void unmapWindow (wm::WindowId);           // window closed
    int findMacroFor (wm::WindowId window, int parameterIndex) const;   // -1 if none

    /** Learn: the next hosted parameter the user touches (gesture or value change on any hosted plugin) is mapped to
        'macro' (-1 = the macro already mapped to that parameter, else the first free one). getLearnTarget returns the
        value passed here (-1 included); isLearning turns false once learn mapped something or was cancelled. */
    void startLearn (int macro = -1);
    void cancelLearn();
    bool isLearning() const noexcept;
    int getLearnTarget() const noexcept;

    /** Must be called after plugins are added/removed so learn/feedback listeners attach to them. */
    void pluginsChanged();

    std::function<void (int macro)> onMappingChanged;   // message thread

    //== audio thread ===========================================================================================
    /** Pushes changed macro values to their mapped hosted parameters (call at the start of every block). */
    void pushToHostedParameters() noexcept;

    //== state ==================================================================================================
    juce::ValueTree toValueTree() const;
    void fromValueTree (const juce::ValueTree&);

    juce::AudioProcessorParameter* getParameter (int macro) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MacroBank)
};

} // namespace tr::engine
