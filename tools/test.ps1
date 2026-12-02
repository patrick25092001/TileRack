# Builds one test runner in a private build directory and runs it, so each area can link and run its own tests
# while other areas are still being written.
#
#   powershell -ExecutionPolicy Bypass -File tools\test.ps1 -BuildDir build\wf-wm -Target TRTest_wm
#   powershell -ExecutionPolicy Bypass -File tools\test.ps1 -BuildDir build\wf-wm -Target TRTest_wm -Filter "wm/dwindle"
#
# Targets: TRTest_wm, TRTest_cfg, TRTest_engine, TRTest_catalog, TRTest_session, TileRackTests (everything).
# Artefacts (WAVs, PNGs, logs) land in <BuildDir>\test-output.
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [Parameter(Mandatory = $true)] [string] $BuildDir,
    [Parameter(Mandatory = $true)] [string] $Target,
    [string] $Filter,
    [int] $TimeoutSeconds = 600
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

$env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
$env:PATH = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;$env:PATH"

$bd = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $root $BuildDir }

if (-not (Test-Path (Join-Path $bd 'build.ninja'))) {
    cmake -S $root -B $bd -G Ninja -DCMAKE_BUILD_TYPE=Release | Out-Host
} else {
    cmake -S $root -B $bd | Out-Null   # re-glob so newly added files get build rules
}
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Several agents build at once: cap the jobs so parallel builds don't exhaust RAM (override with TR_JOBS).
$jobs = if ($env:TR_JOBS) { $env:TR_JOBS } else { 10 }
ninja -C $bd -j $jobs $Target
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$exe = Join-Path $bd "${Target}_artefacts\Release\$Target.exe"
$runArgs = @('--out', (Join-Path $bd 'test-output'), '--timeout', $TimeoutSeconds)
if ($Filter) { $runArgs += @('--filter', $Filter) }
& $exe @runArgs
exit $LASTEXITCODE
