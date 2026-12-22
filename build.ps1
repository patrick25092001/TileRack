# Builds TileRack with MSVC + Ninja.
#   .\build.ps1                      -> Release build of everything (VST3 x2, Standalone, scanner, test runners)
#   .\build.ps1 -Config Debug
#   .\build.ps1 -Target TileRack_VST3,TileRackTests
#   .\build.ps1 -Clean
# The environment variable TR_JOBS limits the parallel compiler jobs (default: one per CPU thread).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [ValidateSet('Release', 'Debug', 'RelWithDebInfo')] [string] $Config = 'Release',
    [string[]] $Target,
    [switch] $Clean
)

$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot

$env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ build tools not found.' }

Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
$env:PATH = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;$env:PATH"

$buildDir = Join-Path $root "build\$Config"
if ($Clean -and (Test-Path $buildDir)) { Remove-Item $buildDir -Recurse -Force }

if (-not (Test-Path (Join-Path $buildDir 'build.ninja'))) {
    cmake -S $root -B $buildDir -G Ninja "-DCMAKE_BUILD_TYPE=$Config"
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} else {
    cmake -S $root -B $buildDir | Out-Null   # re-glob so newly added files get build rules
}

$buildArgs = @('--build', $buildDir, '--parallel')
if ($env:TR_JOBS) { $buildArgs += $env:TR_JOBS }
# "powershell -File" passes "a,b" as ONE string, so split on commas ourselves.
$targets = @($Target | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($targets) { $buildArgs += @('--target') + $targets }
cmake @buildArgs
exit $LASTEXITCODE
