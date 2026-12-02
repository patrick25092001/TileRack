# Installs the built VST3 bundles (TileRack.vst3 + TileRack Instrument.vst3) into C:\Program Files\Common Files\VST3.
# That folder needs admin rights: the script asks for them (Windows UAC prompt) and replaces older TileRack bundles.
#   powershell -ExecutionPolicy Bypass -File tools\install.ps1
# Close DAWs that have TileRack loaded first (Windows keeps a loaded plugin DLL locked).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [string] $Config = 'Release',
    [string] $Log
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$dest = Join-Path $env:CommonProgramW6432 'VST3'      # the 64-bit Common Files, also from a 32-bit shell
$bundles = @(
    (Join-Path $root "build\$Config\TileRack_artefacts\$Config\VST3\TileRack.vst3"),
    (Join-Path $root "build\$Config\TileRackInstrument_artefacts\$Config\VST3\TileRack Instrument.vst3")
)

foreach ($b in $bundles) {
    if (-not (Test-Path (Join-Path $b 'Contents\x86_64-win\TileRackScanner.exe'))) {
        throw "Bundle missing or incomplete (build first with .\build.ps1): $b"
    }
}

$isAdmin = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin) {
    # Re-run elevated; the elevated copy writes its report to a log file that this process prints.
    $logFile = Join-Path $env:TEMP ('tilerack-install-' + [guid]::NewGuid().ToString('N') + '.log')
    $argList = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Config $Config -Log `"$logFile`""

    try {
        $p = Start-Process -FilePath 'powershell.exe' -Verb RunAs -Wait -PassThru -WindowStyle Hidden -ArgumentList $argList
    }
    catch {
        Write-Host "Not installed: the admin prompt was declined or failed ($($_.Exception.Message))."
        exit 2
    }

    if (Test-Path $logFile) { Get-Content $logFile | Write-Host; Remove-Item $logFile -Force }
    exit $p.ExitCode
}

function Write-Log ([string] $text) {
    if ($Log) { $text | Out-File -FilePath $Log -Append -Encoding utf8 } else { Write-Host $text }
}

try {
    New-Item -ItemType Directory -Force $dest | Out-Null

    foreach ($b in $bundles) {
        $target = Join-Path $dest (Split-Path $b -Leaf)

        if (Test-Path $target) {
            try { Remove-Item -Recurse -Force $target }
            catch { throw "Could not replace $target - is a DAW with TileRack loaded still running? ($($_.Exception.Message))" }
        }

        Copy-Item -Recurse $b $target

        # Every file must arrive byte-identical.
        foreach ($f in Get-ChildItem -Recurse -File $b) {
            $rel = $f.FullName.Substring($b.Length)
            $copy = Join-Path $target $rel
            if (-not (Test-Path $copy) -or (Get-FileHash $copy).Hash -ne (Get-FileHash $f.FullName).Hash) {
                throw "Copy check failed: $copy"
            }
        }

        Write-Log ("Installed {0}  ({1} files, {2:N0} bytes)" -f $target, (Get-ChildItem -Recurse -File $target).Count,
                   (Get-ChildItem -Recurse -File $target | Measure-Object Length -Sum).Sum)
    }

    Write-Log 'Done. Rescan plugins in your DAW to pick up the new version.'
    exit 0
}
catch {
    Write-Log "FAILED: $($_.Exception.Message)"
    exit 1
}
