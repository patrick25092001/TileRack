// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Session states exactly as earlier TileRack builds (0.1.0, state format version 1) wrote them into DAW projects.
// Frozen: never regenerate these from the current code - they are what users' saved projects contain, and every
// later version must keep loading them (docs/SPEC.md 7.4; RackSession kStateVersion / migrateState).

#include <juce_audio_processors/juce_audio_processors.h>

namespace tr::test::legacy
{

/** Saved by 0.1.0 with the session test fakes: Alpha (window 1, custom state "alpha-0.1.0", macro 1 -> parameter 1)
    and Beta (window 2, bypassed, mix 0.5, gain -3 dB, custom state "beta-0.1.0") side by side on workspace 1,
    serial routing, editor 1500 x 850. */
inline const char* const kSessionV1 = R"xml(<?xml version="1.0" encoding="UTF-8"?>
<TILERACK version="1" variant="fx" editorW="1500" editorH="850" routing="serial">
  <WM version="1" active="1" previous="1" specialVisible="0" focused="2"
      nextWindowId="3" nextGroupId="1" history="2,1">
    <WINDOW id="1" workspace="1" title="Alpha" class="Acme" floating="0"
            pseudo="0" fullscreen="-1" fx="0" fy="0" fw="0" fh="0" pw="0"
            ph="0" resizable="1" group="0"/>
    <WINDOW id="2" workspace="1" title="Beta" class="Acme" floating="0" pseudo="0"
            fullscreen="-1" fx="0" fy="0" fw="0" fh="0" pw="0" ph="0" resizable="1"
            group="0"/>
    <WORKSPACE id="1">
      <DWINDLE nextNode="4">
        <NODE id="1" splitTop="0" ratio="0.5" locked="0">
          <NODE id="2" window="1"/>
          <NODE id="3" window="2"/>
        </NODE>
      </DWINDLE>
      <MASTER nMasters="1">
        <WIN id="1" weight="1.0"/>
        <WIN id="2" weight="1.0"/>
      </MASTER>
    </WORKSPACE>
  </WM>
  <CHAIN order="1,2"/>
  <PLUGINS>
    <PLUGIN window="1" bypass="0" mix="1.0" gain="0.0">
      <PLUGIN name="Alpha" format="Fake" category="Fx" manufacturer="Acme"
              version="1.0.0" file="fake:Alpha" uniqueId="3c6c13e" isInstrument="0"
              fileTime="0" infoUpdateTime="0" numInputs="2" numOutputs="2"
              isShell="0" hasARAExtension="0" uid="3c6c13e"/>
      <STATE>121.FEzREMEUAQUQ.DvAtEVakAP.GTPPrAGZgAvYgkla.DPBD.........+OiU2bz8Va.DPCEDFavgVXs.iKw3BL..GL.DPBD.........9OvEC.Aj.A........f+Cbx.P.IP.........3+.2L.DPBD.........9O..</STATE>
    </PLUGIN>
    <PLUGIN window="2" bypass="1" mix="0.5" gain="-3.0">
      <PLUGIN name="Beta" format="Fake" category="Fx" manufacturer="Acme" version="1.0.0"
              file="fake:Beta" uniqueId="1f8a10" isInstrument="0" fileTime="0"
              infoUpdateTime="0" numInputs="2" numOutputs="2" isShell="0" hasARAExtension="0"
              uid="1f8a10"/>
      <STATE>91.FEzREMEUAQUQ.DPAtEVakAP.FTfPkQWX.bVXo4F.Aj.A........v+yX0MGcu0F.AvPAhUFcg0BLtDiKv..bv.P.IP.........3+.WL.DPBD.........9O..</STATE>
    </PLUGIN>
  </PLUGINS>
  <MACROS values="0.500000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000 0.000000">
    <MAP macro="1" window="1" param="1" name="Param 2" plugin="Alpha"/>
  </MACROS>
</TILERACK>
)xml";

/** The session state above in the binary form hosts store (AudioProcessor::copyXmlToBinary). */
inline juce::MemoryBlock sessionV1Binary (const juce::String& xmlText = kSessionV1)
{
    juce::MemoryBlock mb;

    if (auto xml = juce::parseXML (xmlText))
        juce::AudioProcessor::copyXmlToBinary (*xml, mb);

    return mb;
}

} // namespace tr::test::legacy
