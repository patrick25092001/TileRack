# Compiles individual translation units (no linking) in a private build directory, so several people/agents
# can check their own files in parallel without touching each other's builds.
#
#   powershell -ExecutionPolicy Bypass -File tools\compile.ps1 -BuildDir build\wf-wm -Target TRTest_wm -Files Source\wm\WindowManager.cpp
#   powershell -ExecutionPolicy Bypass -File tools\compile.ps1 -BuildDir build\wf-ui -Target TileRack -Files Source\ui\Bar.cpp
#
# -Files are paths relative to the project root. New files are picked up automatically (CMake re-globs).
# -Target is any target from CMakeLists.txt (TileRack, TileRackTests, TRTest_<area>). A file only has a build rule in
# targets whose globs include it (Source\ui\* only exists in TileRack, TileRackInstrument and TileRackTests).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [Parameter(Mandatory = $true)] [string] $BuildDir,
    [Parameter(Mandatory = $true)] [string[]] $Files,
    [string] $Target = 'TileRack'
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

# "powershell -File" passes "a.cpp,b.cpp" as ONE string, so split on commas ourselves.
$fileList = @($Files | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })

$objects = @(foreach ($f in $fileList) {
    $rel = ($f -replace '\\', '/').TrimStart('.', '/')
    "CMakeFiles/$Target.dir/$rel.obj"
})

# Several agents build at once: cap the jobs so parallel builds don't exhaust RAM (override with TR_JOBS).
$jobs = if ($env:TR_JOBS) { $env:TR_JOBS } else { 10 }
ninja -C $bd -j $jobs @objects
exit $LASTEXITCODE
