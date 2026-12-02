# Validates the built (or installed) VST3 bundles with pluginval.
#   powershell -ExecutionPolicy Bypass -File tools\pluginval.ps1                 -> build\Release bundles, strictness 10
#   powershell -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Installed      -> the copies in Common Files\VST3
#   powershell -ExecutionPolicy Bypass -File tools\pluginval.ps1 -Strictness 5 -SkipGui
#   powershell -ExecutionPolicy Bypass -File tools\pluginval.ps1 -BuildDir build\Dist   -> the release (dist) build
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [string] $Config = 'Release',
    [string] $BuildDir,              # default build\<Config>; relative paths are relative to the project root
    [int] $Strictness = 10,
    [switch] $Installed,
    [switch] $SkipGui
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$pluginval = Join-Path $root 'external\tools\pluginval\pluginval.exe'
$outDir = Join-Path $root 'build\pluginval'
New-Item -ItemType Directory -Force $outDir | Out-Null

if (-not $BuildDir) { $BuildDir = "build\$Config" }
$bd = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }

$bundles = if ($Installed) {
    @((Join-Path $env:CommonProgramW6432 'VST3\TileRack.vst3'),
      (Join-Path $env:CommonProgramW6432 'VST3\TileRack Instrument.vst3'))
} else {
    @((Join-Path $bd "TileRack_artefacts\$Config\VST3\TileRack.vst3"),
      (Join-Path $bd "TileRackInstrument_artefacts\$Config\VST3\TileRack Instrument.vst3"))
}

$failed = 0
foreach ($bundle in $bundles) {
    if (-not (Test-Path $bundle)) { Write-Host "MISSING $bundle"; $failed++; continue }
    Write-Host "=== pluginval strictness $Strictness : $bundle"
    $pvArgs = @('--strictness-level', $Strictness, '--validate-in-process', '--timeout-ms', '900000',
                '--output-dir', $outDir)
    if ($SkipGui) { $pvArgs += '--skip-gui-tests' }
    $pvArgs += @('--validate', $bundle)
    # pluginval is a GUI-subsystem exe: without the pipe PowerShell neither waits for it nor sets $LASTEXITCODE.
    & $pluginval @pvArgs | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host "FAILED ($LASTEXITCODE): $bundle"; $failed++ } else { Write-Host "SUCCESS: $bundle" }
}

exit $failed
