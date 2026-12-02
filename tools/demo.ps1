# Runs the Standalone app with a demo script (docs/SPEC.md section 9) and collects its screenshots.
#   powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\basic.txt
#   powershell -ExecutionPolicy Bypass -File tools\demo.ps1 -Script docs\demo\basic.txt -Out build\demo-output\basic
# The app window appears on the desktop while the script runs (screenshots copy what is on screen).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [Parameter(Mandatory = $true)] [string] $Script,
    [string] $Out,
    [int] $TimeoutSeconds = 240,
    [string] $Config = 'Release'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$exe = Join-Path $root "build\$Config\TileRack_artefacts\$Config\Standalone\TileRack.exe"
if (-not (Test-Path $exe)) { throw "Standalone not built: $exe" }

$scriptPath = (Resolve-Path $Script).Path
if (-not $Out) { $Out = Join-Path $root ('build\demo-output\' + [IO.Path]::GetFileNameWithoutExtension($scriptPath)) }
if (Test-Path $Out) { Get-ChildItem $Out -File | Remove-Item -Force }
New-Item -ItemType Directory -Force $Out | Out-Null

$env:TILERACK_DEMO = $scriptPath
$env:TILERACK_DEMO_OUT = (Resolve-Path $Out).Path

$proc = Start-Process -FilePath $exe -PassThru
if (-not $proc.WaitForExit($TimeoutSeconds * 1000)) {
    Write-Host "TIMEOUT after $TimeoutSeconds s - killing the app"
    Stop-Process -Id $proc.Id -Force
    Get-ChildItem $Out | Format-Table Name, Length
    exit 3
}

Get-ChildItem $Out | Format-Table Name, Length
if (Test-Path (Join-Path $Out 'demo.log')) { Get-Content (Join-Path $Out 'demo.log') }
exit $proc.ExitCode
