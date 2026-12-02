# Tests the installer without admin rights: compiles installer\TileRack.iss in TestMode (per-user; the VST3 folder and
# the Start-menu shortcuts go under the install directory too), then in a fresh folder under build\installer-test:
#   1. silent full install          -> every installed file matches the staged file (SHA-256), nothing extra
#   2. reinstall over it (upgrade)  -> a stale file planted in a bundle is gone (bundles are replaced as a whole),
#                                      still exactly one uninstaller
#   3. reinstall as "compact"       -> the deselected Standalone app and its shortcut are removed, the plugins stay
#   4. silent uninstall             -> the install folder is gone completely
#   5. first install over a bundle folder holding a locked file, then uninstall -> no empty bundle folders are left
# and %APPDATA%\TileRack is byte-identical before and after (it is only read, never written).
#
#   powershell -ExecutionPolicy Bypass -File tools\test-installer.ps1                    (stage from build\Dist, or
#                                                                                         build\Release when no Dist)
#   powershell -ExecutionPolicy Bypass -File tools\test-installer.ps1 -BuildDir build\Release
#   powershell -ExecutionPolicy Bypass -File tools\test-installer.ps1 -StageDir build\Dist\stage   (release stage)
# Exit code = number of failed checks (0 = all passed).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
[CmdletBinding()]
param(
    [string] $BuildDir = '',
    [string] $StageDir = '',
    [switch] $KeepInstall,
    [int] $TimeoutSeconds = 300
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-common.ps1')
$root = $script:RepoRoot

function Resolve-RepoPath ([string] $p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $root $p } }

$script:failures = 0
function Test-Check ([bool] $ok, [string] $what) {
    if ($ok) { Write-Host "    PASS  $what" -ForegroundColor Green }
    else     { Write-Host "    FAIL  $what" -ForegroundColor Red; $script:failures++ }
}

# Runs Setup / the uninstaller and waits; returns the exit code.
function Invoke-Silent ([string] $exe, [string[]] $arguments) {
    $p = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru -Wait
    return $p.ExitCode
}

function Compare-Tree ([hashtable] $expected, [hashtable] $actual, [string] $label) {
    $missing = @($expected.Keys | Where-Object { -not $actual.ContainsKey($_) } | Sort-Object)
    $extra   = @($actual.Keys | Where-Object { -not $expected.ContainsKey($_) } | Sort-Object)
    $changed = @($expected.Keys | Where-Object { $actual.ContainsKey($_) -and $expected[$_] -and $actual[$_] -ne $expected[$_] } | Sort-Object)
    Test-Check ($missing.Count -eq 0) "$label - no missing files$(if ($missing) { ': ' + ($missing -join ', ') })"
    Test-Check ($extra.Count -eq 0)   "$label - no unexpected files$(if ($extra) { ': ' + ($extra -join ', ') })"
    Test-Check ($changed.Count -eq 0) "$label - installed files identical to the staged ones (SHA-256)$(if ($changed) { ': ' + ($changed -join ', ') })"
}

# A bundle with an icon (desktop.ini + Plugin.ico) needs the System attribute on desktop.ini and on the bundle folder.
function Test-BundleIcons ([string] $stage, [string] $install) {
    foreach ($b in 'TileRack.vst3', 'TileRack Instrument.vst3') {
        if (-not (Test-Path (Join-Path $stage "VST3\$b\desktop.ini"))) { continue }
        $sys = [IO.FileAttributes]::System
        $ini = Join-Path $install "VST3\$b\desktop.ini"
        $dir = Join-Path $install "VST3\$b"
        Test-Check ((Test-Path $ini) -and ((Get-Item -Force $ini).Attributes -band $sys)) "$b\desktop.ini has the System attribute"
        Test-Check ((Test-Path $dir) -and ((Get-Item -Force $dir).Attributes -band $sys)) "$b folder has the System attribute (Explorer shows the icon)"
    }
}

try {
    $version = Get-TileRackVersion
    $testRoot = Join-Path $root 'build\installer-test'
    $run = Join-Path $testRoot ('run-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    New-Item -ItemType Directory -Force $run | Out-Null

    #==================================================================================================================
    Write-Step 'Find ISCC'
    $iscc = Find-Iscc
    if (-not $iscc) { throw 'Inno Setup 7 or 6 (ISCC.exe) not found - install it first (see tools\release.ps1 for the searched locations).' }
    Write-Note $iscc

    #==================================================================================================================
    if ($StageDir) {
        $StageDir = Resolve-RepoPath $StageDir
        Write-Step "Stage: using $StageDir"
        if (-not (Test-Path (Join-Path $StageDir 'VST3\TileRack.vst3'))) { throw "Not a stage folder: $StageDir" }
    } else {
        if (-not $BuildDir) {
            $BuildDir = Join-Path $root 'build\Dist'
            if (-not (Test-Path (Join-Path $BuildDir 'TileRack_artefacts'))) { $BuildDir = Join-Path $root 'build\Release' }
        }
        $BuildDir = Resolve-RepoPath $BuildDir
        $StageDir = Join-Path $testRoot 'stage'
        Write-Step "Stage from $BuildDir into $StageDir"
        New-InstallerStage -BuildDir $BuildDir -StageDir $StageDir -AllowPlaceholderDocs
    }

    #==================================================================================================================
    Write-Step 'Compile the TestMode installer'
    $outDir = Join-Path $run 'setup'
    Invoke-Native $iscc @('/Q', '/DTestMode=1', "/DAppVersion=$version", "/DStageDir=$StageDir", "/DOutputDir=$outDir",
                          (Join-Path $root 'installer\TileRack.iss')) 'ISCC (TestMode)'
    $setup = Join-Path $outDir "TileRack-$version-Setup-x64-TestMode.exe"
    if (-not (Test-Path $setup)) { throw "ISCC did not produce $setup" }
    Write-Note $setup

    #==================================================================================================================
    Write-Step 'Snapshot %APPDATA%\TileRack (read-only)'
    $userData = Join-Path $env:APPDATA 'TileRack'
    $userDataBefore = Get-FileHashMap $userData
    $confPath = Join-Path $userData 'tilerack.conf'
    $confBefore = if (Test-Path $confPath) { (Get-FileHash -Algorithm SHA256 $confPath).Hash } else { $null }
    Write-Note ("{0} file(s); tilerack.conf {1}" -f $userDataBefore.Count, $(if ($confBefore) { $confBefore.Substring(0, 16) + '...' } else { 'absent' }))

    # What a full install must produce, relative to the install dir (hash $null = exists, content not compared).
    $expectedFull = @{}
    foreach ($kv in (Get-FileHashMap (Join-Path $StageDir 'VST3')).GetEnumerator()) { $expectedFull["VST3\$($kv.Key)"] = $kv.Value }
    foreach ($kv in (Get-FileHashMap (Join-Path $StageDir 'app')).GetEnumerator())  { $expectedFull["Program\$($kv.Key)"] = $kv.Value }
    foreach ($kv in (Get-FileHashMap (Join-Path $StageDir 'docs')).GetEnumerator()) { $expectedFull["Program\$($kv.Key)"] = $kv.Value }
    foreach ($f in 'StartMenu\TileRack.lnk', 'StartMenu\Uninstall TileRack.lnk', 'unins000.exe', 'unins000.dat') { $expectedFull[$f] = $null }

    $installDir = Join-Path $run 'install'
    $logs = Join-Path $run 'logs'
    New-Item -ItemType Directory -Force $logs | Out-Null
    $common = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/NOCANCEL', "/DIR=`"$installDir`"")

    #==================================================================================================================
    Write-Step "1. Silent full install into $installDir"
    $code = Invoke-Silent $setup ($common + @('/TYPE=full', "/LOG=`"$logs\1-install.log`""))
    Test-Check ($code -eq 0) "Setup exit code 0 (got $code)"
    Compare-Tree $expectedFull (Get-FileHashMap $installDir) 'full install'
    Test-BundleIcons $StageDir $installDir

    #==================================================================================================================
    Write-Step '2. Reinstall over it (upgrade): bundles are replaced as a whole'
    $stale = Join-Path $installDir 'VST3\TileRack.vst3\Contents\x86_64-win\stale-from-older-version.txt'
    Set-Content -Encoding ascii -Path $stale -Value 'stale'
    $staleInstr = Join-Path $installDir 'VST3\TileRack Instrument.vst3\Contents\stale.txt'
    Set-Content -Encoding ascii -Path $staleInstr -Value 'stale'
    $code = Invoke-Silent $setup ($common + @('/TYPE=full', "/LOG=`"$logs\2-upgrade.log`""))
    Test-Check ($code -eq 0) "Setup exit code 0 (got $code)"
    Test-Check (-not (Test-Path $stale) -and -not (Test-Path $staleInstr)) 'stale files inside the old bundles are gone'
    Compare-Tree $expectedFull (Get-FileHashMap $installDir) 'upgrade'
    Test-BundleIcons $StageDir $installDir

    #==================================================================================================================
    Write-Step '3. Reinstall as "compact": the deselected Standalone app is removed'
    $code = Invoke-Silent $setup ($common + @('/TYPE=compact', "/LOG=`"$logs\3-compact.log`""))
    Test-Check ($code -eq 0) "Setup exit code 0 (got $code)"
    $expectedCompact = @{}
    foreach ($kv in $expectedFull.GetEnumerator()) {
        if ($kv.Key -in 'Program\TileRack.exe', 'Program\TileRackScanner.exe', 'StartMenu\TileRack.lnk') { continue }
        $expectedCompact[$kv.Key] = $kv.Value
    }
    Compare-Tree $expectedCompact (Get-FileHashMap $installDir) 'compact reinstall'

    #==================================================================================================================
    if ($KeepInstall) {
        Write-Step "Uninstall: skipped (-KeepInstall), installed copy left in $installDir"
    } else {
        Write-Step '4. Silent uninstall'
        $uninst = Join-Path $installDir 'unins000.exe'
        $code = Invoke-Silent $uninst @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$logs\4-uninstall.log`"")
        Test-Check ($code -eq 0) "uninstaller exit code 0 (got $code)"
        # The uninstaller hands over to a copy of itself in %TEMP%; wait until that has removed the folder.
        $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
        while ((Test-Path $installDir) -and (Get-Date) -lt $deadline) { Start-Sleep -Milliseconds 500 }
        $left = @(if (Test-Path $installDir) { Get-ChildItem -Recurse -Force $installDir | ForEach-Object { $_.FullName.Substring($installDir.Length + 1) } })
        Test-Check (-not (Test-Path $installDir)) "install folder removed completely$(if ($left) { '; left: ' + ($left -join ', ') } elseif (Test-Path $installDir) { ' (an empty folder is left)' })"

        #==============================================================================================================
        Write-Step '5. First install over a hand-copied bundle a DAW holds open, then uninstall: no empty bundle is left'
        # [InstallDelete] cannot remove a bundle whose file is locked, so its folders exist before Setup creates them;
        # the uninstaller must still remove them once they are empty ([Dirs] uninsalwaysuninstall).
        $installDir2 = Join-Path $run 'install-over-locked'
        $held = Join-Path $installDir2 'VST3\TileRack.vst3\Contents\x86_64-win\held-by-a-daw.txt'
        New-Item -ItemType Directory -Force (Split-Path $held -Parent) | Out-Null
        Set-Content -Encoding ascii -Path $held -Value 'locked'
        $lock = [IO.File]::Open($held, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)   # no delete sharing
        try {
            $common2 = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/NOCANCEL', "/DIR=`"$installDir2`"")
            $code = Invoke-Silent $setup ($common2 + @('/TYPE=full', "/LOG=`"$logs\5-install-over-locked.log`""))
            Test-Check ($code -eq 0) "Setup exit code 0 (got $code)"
            Test-Check (Test-Path $held) 'the locked file survived [InstallDelete] (scenario set up as intended)'
        }
        finally { $lock.Dispose() }
        Remove-Item -Force $held      # the DAW let go of it (in a real install: replaced at the next restart)
        $uninst2 = Join-Path $installDir2 'unins000.exe'
        $code = Invoke-Silent $uninst2 @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$logs\5-uninstall.log`"")
        Test-Check ($code -eq 0) "uninstaller exit code 0 (got $code)"
        # The VST3 folder itself existed before Setup ran (like Common Files\VST3) and stays; nothing below it may.
        $vst3Dir2 = Join-Path $installDir2 'VST3'
        $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
        $left = @('?')
        while ((Get-Date) -lt $deadline) {
            # @(...) around the whole if: an if statement unrolls a one-element array into a plain string.
            $left = @(if (Test-Path $installDir2) { Get-ChildItem -Recurse -Force $installDir2 | ForEach-Object { $_.FullName.Substring($installDir2.Length + 1) } })
            if ($left.Count -le 1) { break }
            Start-Sleep -Milliseconds 500
        }
        Test-Check (($left.Count -eq 0) -or ($left.Count -eq 1 -and $left[0] -eq 'VST3')) "no bundle folders left after uninstall$(if ($left | Where-Object { $_ -ne 'VST3' }) { '; left: ' + ($left -join ', ') })"
        if (Test-Path $installDir2) { Remove-Item -Recurse -Force $installDir2 }
    }

    #==================================================================================================================
    Write-Step 'User data and registry untouched'
    $userDataAfter = Get-FileHashMap $userData
    $confAfter = if (Test-Path $confPath) { (Get-FileHash -Algorithm SHA256 $confPath).Hash } else { $null }
    Test-Check ($confBefore -eq $confAfter) 'tilerack.conf byte-identical (or still absent)'
    $diff = @($userDataBefore.Keys + $userDataAfter.Keys | Sort-Object -Unique | Where-Object { $userDataBefore[$_] -ne $userDataAfter[$_] })
    Test-Check ($diff.Count -eq 0) "%APPDATA%\TileRack unchanged$(if ($diff) { ': ' + ($diff -join ', ') })"
    $regKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{FA430891-B1DA-4BD0-A6E5-6D5465F6DD07}-TestMode_is1'
    Test-Check (-not (Test-Path $regKey)) 'TestMode left no Add/Remove Programs entry'

    Write-Host ''
    if ($script:failures -eq 0) { Write-Host "INSTALLER TEST PASSED (logs: $logs)" -ForegroundColor Green }
    else { Write-Host "INSTALLER TEST: $($script:failures) check(s) FAILED (logs: $logs)" -ForegroundColor Red }
    exit $script:failures
}
catch {
    Write-Host ''
    Write-Host "INSTALLER TEST ERROR: $($_.Exception.Message)" -ForegroundColor Red
    exit 100
}
