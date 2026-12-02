// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

// TileRackScanner.exe: scans one VST3 file in its own process (docs/SPEC.md section 6, catalog/ScanProtocol.h).
//
//   TileRackScanner.exe --scan "<plugin file>" --out "<result.xml>"
//
// No UI, no message boxes. Plugins may print to stdout/stderr: the catalog starts us without pipes, so that output
// goes nowhere and can never block us.

#include "catalog/ScanProtocol.h"

#include <cstdio>
#include <cstdlib>

#if JUCE_WINDOWS
 // Declared here rather than including <windows.h> next to JUCE (the signatures match the SDK's).
 extern "C" __declspec (dllimport) unsigned int __stdcall SetErrorMode (unsigned int mode);
 extern "C" __declspec (dllimport) wchar_t* __stdcall GetCommandLineW();
#endif

namespace
{
    juce::StringArray getArguments ([[maybe_unused]] int argc, [[maybe_unused]] char* argv[])
    {
       #if JUCE_WINDOWS
        // argv is in the ANSI code page on Windows; the wide command line keeps non-ASCII plugin paths intact.
        // Arguments are quoted when they contain spaces (ChildProcess does that); runScanner unquotes them.
        auto args = juce::StringArray::fromTokens (juce::String (GetCommandLineW()), true);
        args.removeEmptyStrings();
        args.remove (0);
        return args;
       #else
        juce::StringArray args;

        for (int i = 1; i < argc; ++i)
            args.add (juce::String (juce::CharPointer_UTF8 (argv[i])));

        return args;
       #endif
    }
}

int main (int argc, char* argv[])
{
   #if JUCE_WINDOWS
    // SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX: a crashing or broken plugin must not
    // pop up a Windows error dialog (which would also keep this process alive until the catalog's timeout).
    SetErrorMode (0x0001u | 0x0002u | 0x8000u);
   #endif

    juce::ScopedJuceInitialiser_GUI init;
    const auto exitCode = tr::catalog::scanproto::runScanner (getArguments (argc, argv));

    // The result is on disk. Skip the normal shutdown: some plugins hang or crash in their static destructors or
    // when their DLL unloads, which would turn a successful scan into a timeout.
    std::fflush (stdout);
    std::fflush (stderr);
    std::_Exit (exitCode);
}
