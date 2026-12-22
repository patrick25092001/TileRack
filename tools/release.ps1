# Builds a TileRack release into dist\ (git-ignored):
#   TileRack-<ver>-Setup-x64.exe   Inno Setup installer (VST3 effect + instrument + Standalone app)
#   TileRack-<ver>-VST3-x64.zip    both VST3 bundles + LICENSE, THIRD_PARTY_NOTICES.md, README.md (manual install)
#   TileRack-<ver>-src.zip         complete corresponding source (AGPL): the TileRack files git would commit, minus
#                                  docs/progress, plus the JUCE tree needed to build offline under external/JUCE
#   SHA256SUMS.txt                 checksums of the three files above (sha256sum -c format)
#
#   powershell -ExecutionPolicy Bypass -File tools\release.ps1
#   powershell -ExecutionPolicy Bypass -File tools\release.ps1 -Clean -SourceUrl https://example.org/tilerack
#   powershell -ExecutionPolicy Bypass -File tools\release.ps1 -CertThumbprint <sha1 of a code-signing cert>
#   powershell -ExecutionPolicy Bypass -File tools\release.ps1 -PfxPath cert.pfx   (password: the
#                                                                                   TILERACK_PFX_PASSWORD env variable)
# docs/RELEASING.md describes the whole release procedure.
#
# The version comes from project(TileRack VERSION x.y.z) in CMakeLists.txt. The binaries are built in build\Dist with
# -DTILERACK_DEV_TOOLS=OFF -DTILERACK_BUILD_TESTS=OFF (no test/automation hooks in what ships).
#
# The source zip holds exactly the source snapshot taken before the build: the file list (git ls-files -co
# --exclude-standard, or the files on disk when the tree is not a git work tree, e.g. an unpacked source archive) and
# the SHA-256 of every file. A file that changes while the release runs stops it (re-run once nobody edits the tree).
#
# Switches:
#   -Clean           delete build\Dist first (full rebuild)
#   -SkipBuild       reuse the binaries already in build\Dist. They must have been configured with the same -SourceUrl
#                    (checked); the script cannot prove they were built from the current sources (warns when a source
#                    file is newer than the binaries)
#   -SkipTests       do not build and run the dev test suite (TileRackTests in build\Release)
#   -SkipPluginval   do not run pluginval (it is also skipped when external\tools\pluginval is missing)
#   -SkipInstaller   no Setup.exe (zips + checksums only)
#   -VerifySource    unpack the source zip into build\SourceCheck and configure + build it (proves it builds offline)
#   -SourceUrl <url> where the source is published: goes into the About text (CMake TILERACK_SOURCE_URL), the
#                    installer's Add/Remove Programs links, the README files and SOURCE_ARCHIVE.txt
#   -SkipPrivacyScan do not scan the shipped files for the current Windows user name / home path / git e-mail
#   -BuildDir/-OutDir for testing this script only (e.g. against a dev build); a warning marks such runs
#
# The environment variable TR_JOBS limits the parallel compiler jobs (default: one per CPU thread).
#
# Signing (optional; without a certificate everything ships unsigned and Windows SmartScreen shows "unknown publisher"):
#   -CertThumbprint  SHA-1 thumbprint of a code-signing certificate in the current user's store (CurrentUser\My), or
#                    with -MachineStore in the machine's store (LocalMachine\My, e.g. HSM / EV token setups)
#   -PfxPath         a .pfx file. Its password comes from the TILERACK_PFX_PASSWORD environment variable (preferred)
#                    or -PfxPassword. Either way the password never appears in this script's or ISCC's output: signing
#                    runs through a generated build\Dist\release-work\sign.cmd that reads the variable. Note that a
#                    password given as -PfxPassword is visible in the process list while this script runs, and
#                    signtool's own command line holds it while signtool runs; importing the certificate into the
#                    store and using -CertThumbprint avoids passwords altogether. A password must not contain '"'.
#   -TimestampUrl    RFC 3161 timestamp server (default below; '' = no timestamp, not recommended)
# signtool.exe comes from the Windows SDK. Every shipped .exe and .vst3 binary is signed, then Setup and its
# uninstaller (through ISCC's SignTool support).
#
# Exit code 0 = release complete; anything else = a step failed (the message says which).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
[CmdletBinding()]
param(
    [switch] $Clean,
    [switch] $SkipBuild,
    [switch] $SkipTests,
    [switch] $SkipPluginval,
    [switch] $SkipInstaller,
    [switch] $VerifySource,
    [switch] $SkipPrivacyScan,
    [string] $SourceUrl = '',
    [string] $CertThumbprint = '',
    [switch] $MachineStore,
    [string] $PfxPath = '',
    [string] $PfxPassword = '',
    [string] $TimestampUrl = 'http://timestamp.digicert.com',
    [string] $BuildDir = '',
    [string] $OutDir = ''
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-common.ps1')
$root = $script:RepoRoot
$started = Get-Date

function Resolve-RepoPath ([string] $p) { if ([IO.Path]::IsPathRooted($p)) { $p } else { Join-Path $root $p } }

$officialBuildDir = Join-Path $root 'build\Dist'
$BuildDir = if ($BuildDir) { Resolve-RepoPath $BuildDir } else { $officialBuildDir }
$OutDir   = if ($OutDir)   { Resolve-RepoPath $OutDir }   else { Join-Path $root 'dist' }
$isOfficialBuildDir = ([IO.Path]::GetFullPath($BuildDir).TrimEnd('\') -eq [IO.Path]::GetFullPath($officialBuildDir).TrimEnd('\'))
$stageDir = Join-Path $BuildDir 'stage'
$workDir  = Join-Path $BuildDir 'release-work'
$SourceUrl = $SourceUrl.Trim()

# Runs $body (dot-sourced, so it shares this scope) with TILERACK_PFX_PASSWORD set from -PfxPassword, if one was given;
# the variable is restored afterwards. Child processes (sign.cmd via ISCC) inherit it; it is never on a command line.
function Invoke-WithPfxPassword ([scriptblock] $body) {
    $prev = $env:TILERACK_PFX_PASSWORD
    try {
        if ($PfxPassword) { $env:TILERACK_PFX_PASSWORD = $PfxPassword }
        . $body
    }
    finally { $env:TILERACK_PFX_PASSWORD = $prev }
}

try {
    #==================================================================================================================
    Write-Step 'Version and source tree'
    $version = Get-TileRackVersion
    Write-Note "TileRack $version"
    if ($SourceUrl) { Write-Note "Source URL: $SourceUrl" } else { Write-Note 'Source URL: none (-SourceUrl not given)' }
    if (-not $isOfficialBuildDir) { Write-Warn "TEST RUN: binaries from $BuildDir, not build\Dist - do not publish this output" }

    $git = Find-Git
    $srcList = Get-ReleaseSourceList $root $git
    $commit = $srcList.Commit
    $dirty = $null
    $revisionText = ''
    if ($srcList.FromGit) {
        $dirty = ($srcList.Status.Count -gt 0)
        Write-Note ("Commit: " + $(if ($commit) { $commit } else { '(none yet)' }))
        if ($dirty) {
            Write-Warn "the working tree has $($srcList.Status.Count) uncommitted change(s); the source zip contains the working-tree files:"
            $srcList.Status | Select-Object -First 20 | ForEach-Object { Write-Note "  $_" }
            if ($srcList.Status.Count -gt 20) { Write-Note '  ...' }
        }
        if ($srcList.Missing.Count -gt 0) {
            Write-Warn "$($srcList.Missing.Count) tracked file(s) are deleted in the working tree and left out: $($srcList.Missing -join ', ')"
        }
        $revisionText = $(if ($commit) { $commit } else { 'unknown' }) +
                        $(if ($dirty) { ' plus uncommitted working-tree changes (this archive holds the working-tree files)' } else { '' })
    } else {
        Write-Warn ("$root is not a git work tree (e.g. an unpacked source archive" +
                    $(if (-not $git) { '; no git found' } else { '' }) + '): the source zip is built from the files on disk')
        $prevInfo = Join-Path $root 'SOURCE_ARCHIVE.txt'
        $prevRev = ''
        if (Test-Path $prevInfo) {
            $m = [regex]::Match([IO.File]::ReadAllText($prevInfo), '(?m)^Source revision:\s*(.+?)\s*$')
            if ($m.Success) { $prevRev = $m.Groups[1].Value }
        }
        $revisionText = $(if ($prevRev) { "$prevRev; " } else { '' }) + 'rebuilt from a source tree without git (the files on disk)'
        Write-Note "Revision: $revisionText"
    }
    Write-Note "$($srcList.Files.Count) TileRack source files"

    #==================================================================================================================
    Write-Step 'Prerequisites'
    foreach ($f in 'LICENSE', 'README.md', 'THIRD_PARTY_NOTICES.md', 'docs\INSTALLER_README.txt', 'installer\TileRack.iss',
                   'resources\icons\TileRack.ico') {
        if (-not (Test-Path (Join-Path $root $f))) { throw "Missing $f" }
    }
    if (-not (Test-Path (Join-Path $root 'CHANGELOG.md'))) { Write-Warn 'CHANGELOG.md is missing' }

    $jucePath = Join-Path $root 'external\JUCE'
    $juceCMake = Join-Path $jucePath 'CMakeLists.txt'
    if (-not (Test-Path $juceCMake)) { throw 'external\JUCE is missing: the source zip must contain JUCE so it builds offline' }
    $juceVersion = [regex]::Match((Get-Content -Raw $juceCMake), 'project\s*\(\s*JUCE\s+VERSION\s+([\d.]+)').Groups[1].Value
    Write-Note "JUCE $juceVersion"
    if ($juceVersion -ne '8.0.15') { Write-Warn "expected JUCE 8.0.15, found '$juceVersion'" }

    $iscc = $null
    if (-not $SkipInstaller) {
        $iscc = Find-Iscc
        if (-not $iscc) {
            throw ('Inno Setup (ISCC.exe) not found in external\tools\innosetup, %LOCALAPPDATA%\Programs\Inno Setup 7 or 6, ' +
                   'Program Files\Inno Setup 7 or 6 or Program Files (x86)\Inno Setup 7 or 6. Install it or use -SkipInstaller.')
        }
        Write-Note "ISCC: $iscc"
    }

    $signing = [bool] ($CertThumbprint -or $PfxPath)
    if ($CertThumbprint -and $PfxPath) { throw 'Give either -CertThumbprint or -PfxPath, not both.' }
    if ($MachineStore -and -not $CertThumbprint) { throw '-MachineStore only applies to -CertThumbprint.' }
    $usePfxPassword = $false
    if ($PfxPath) {
        $PfxPath = Resolve-RepoPath $PfxPath
        if (-not (Test-Path $PfxPath)) { throw "PFX file not found: $PfxPath" }
        $pw = if ($PfxPassword) { $PfxPassword } else { $env:TILERACK_PFX_PASSWORD }
        if ($pw -and $pw.Contains('"')) { throw 'The PFX password contains a double quote, which sign.cmd cannot pass on; import the certificate and use -CertThumbprint.' }
        $usePfxPassword = [bool] $pw
        $pw = $null
    } elseif ($PfxPassword) { throw '-PfxPassword only applies to -PfxPath.' }

    Enter-MsvcShell

    $signtool = $null
    $signScript = $null
    if ($signing) {
        $cmd = Get-Command signtool.exe -ErrorAction SilentlyContinue
        if ($cmd) { $signtool = $cmd.Source }
        if (-not $signtool) {
            $signtool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe" -ErrorAction SilentlyContinue |
                Sort-Object { [version] ($_.Directory.Parent.Name -replace '[^\d.]', '') } -Descending |
                Select-Object -First 1 -ExpandProperty FullName
        }
        if (-not $signtool) { throw 'signtool.exe not found (install the Windows SDK signing tools).' }
        Write-Note "signtool: $signtool"
        $signScript = New-SignScript -SignTool $signtool -Dir $workDir -CertThumbprint $CertThumbprint -MachineStore:$MachineStore `
                                     -PfxPath $PfxPath -UsePfxPassword:$usePfxPassword -TimestampUrl $TimestampUrl
        Write-Note ("Signing with " + $(if ($CertThumbprint) { "certificate $CertThumbprint (" + $(if ($MachineStore) { 'LocalMachine\My' } else { 'CurrentUser\My' }) + ')' }
                                        else { "$PfxPath" + $(if ($usePfxPassword) { ' (password from TILERACK_PFX_PASSWORD)' } else { ' (no password)' }) }))
    } else {
        Write-Note 'Code signing: OFF (no -CertThumbprint / -PfxPath) - everything ships UNSIGNED.'
    }

    #==================================================================================================================
    Write-Step 'Source snapshot (file list + SHA-256, before the build)'
    $srcFiles = @($srcList.Files)
    $srcHashes = Get-SourceHashes $root $srcFiles
    # JUCE: the top-level files, modules/ and extras/Build (CMake support + juceaide). Its examples, docs, other extras
    # (Projucer, AudioPluginHost, ...) and CI files are not needed to build TileRack.
    $juceEntries = @()
    foreach ($f in Get-ChildItem -File -Force $jucePath) {
        $juceEntries += [pscustomobject] @{ Source = $f.FullName; Name = "external/JUCE/$($f.Name)" }
    }
    foreach ($sub in 'modules', 'extras\Build') {
        $juceEntries += @(Get-FolderZipEntries (Join-Path $jucePath $sub) "external/JUCE/$($sub -replace '\\', '/')")
    }
    if (@($juceEntries | Where-Object { $_.Name -match '^external/JUCE/(.*/)?\.git/' }).Count -gt 0) {
        throw 'external/JUCE contains .git data; refusing to put it into the source zip'
    }
    foreach ($e in $juceEntries) { $e | Add-Member -NotePropertyName Sha256 -NotePropertyValue (Get-Sha256Hex ([IO.File]::ReadAllBytes($e.Source))) }
    # The README as of the snapshot: the staged README (installer, VST3 zip) and the source zip's are made from it.
    $readmeBytes = [IO.File]::ReadAllBytes((Join-Path $root 'README.md'))
    if ((Get-Sha256Hex $readmeBytes) -ne $srcHashes['README.md']) { throw 'README.md changed while the snapshot was taken; re-run.' }
    $readmeText = (New-Object Text.UTF8Encoding($false)).GetString($readmeBytes)
    if ($readmeText.Length -gt 0 -and $readmeText[0] -eq [char] 0xFEFF) { $readmeText = $readmeText.Substring(1) }
    Write-Note "$($srcFiles.Count) TileRack files + $($juceEntries.Count) JUCE files hashed"

    # Privacy: the current Windows user name / home path and the git author e-mail must not appear in what ships.
    $needles = @()     # @{ Text; Kind } - the log names the kind only, never the text
    if ($env:USERNAME -and $env:USERNAME.Length -ge 3) { $needles += @{ Text = $env:USERNAME; Kind = 'Windows user name' } }
    if ($env:USERPROFILE) {
        $needles += @{ Text = $env:USERPROFILE; Kind = 'home path' }
        $needles += @{ Text = ($env:USERPROFILE -replace '\\', '/'); Kind = 'home path' }
    }
    if ($srcList.FromGit) {
        # Addresses the authors chose to publish (tools/public-emails.txt, one per line, # comments) are not private:
        # neither a privacy needle nor a reason for the history warning.
        $public = Get-PublicEmails
        $ErrorActionPreference = 'Continue'
        try {
            $mail = @(& $git -C $root config --get user.email)
            if ($LASTEXITCODE -eq 0 -and $mail.Count -gt 0 -and "$($mail[0])".Trim().Length -ge 3) {
                $addr = "$($mail[0])".Trim()
                if (-not (Test-PublicEmail $addr $public)) { $needles += @{ Text = $addr; Kind = 'git user.email' } }
            }
            # Not part of what ships, but the repository may be published later: its history keeps every author address.
            $addresses = @(& $git -C $root log --all --format='%ae%n%ce' | Where-Object { $_ } | Sort-Object -Unique)
        }
        finally { $ErrorActionPreference = 'Stop' }
        $personal = @($addresses | Where-Object { $_ -notmatch '(?i)noreply|@example\.(com|org|net)$|@localhost$' } |
                      Where-Object { -not (Test-PublicEmail $_ $public) })
        if ($personal.Count -gt 0) {
            Write-Warn ("the git history has $($personal.Count) author/committer e-mail address(es) that are neither " +
                        'no-reply addresses nor listed in tools/public-emails.txt. Do NOT push this repository''s history ' +
                        'to a public host: publish from a fresh history (docs/RELEASING.md, "Publishing the repository").')
        }
    }
    $script:privacyHits = @()
    $scanFile = {
        param([string] $path, [string] $label)
        $bytes = [IO.File]::ReadAllBytes($path)
        $texts = @([Text.Encoding]::GetEncoding(28591).GetString($bytes), [Text.Encoding]::Unicode.GetString($bytes))
        if ($bytes.Length -gt 1) { $texts += [Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1) }
        foreach ($n in $needles) {
            $rx = '(?i)(?<![A-Za-z0-9])' + [regex]::Escape($n.Text) + '(?![A-Za-z0-9])'
            foreach ($t in $texts) { if ([regex]::IsMatch($t, $rx)) { $script:privacyHits += "$label  (contains the $($n.Kind))"; return } }
        }
    }
    $reportPrivacy = {
        if ($script:privacyHits.Count -gt 0) {
            $script:privacyHits | ForEach-Object { Write-Host "    PRIVACY: $_" -ForegroundColor Red }
            throw "Privacy scan: $($script:privacyHits.Count) shipped file(s) contain the user name, home path or git e-mail (see above)."
        }
    }
    if ($SkipPrivacyScan) {
        Write-Note 'Privacy scan: skipped (-SkipPrivacyScan)'
    } else {
        foreach ($f in $srcFiles) { & $scanFile (Join-Path $root $f) $f }
        & $reportPrivacy
        Write-Note "Privacy scan of the TileRack sources clean ($($needles.Count) needle(s))."
    }

    #==================================================================================================================
    if ($SkipBuild) {
        Write-Step "Build: skipped (-SkipBuild), using $BuildDir"
        Write-Warn 'reusing binaries: this script cannot prove they were built from the snapshot above.'
    } else {
        Write-Step "Build (Release, dev tools OFF, tests OFF) in $BuildDir"
        if (-not $isOfficialBuildDir) { throw '-BuildDir is for testing with -SkipBuild only; the release build always goes to build\Dist.' }
        if ($Clean -and (Test-Path $BuildDir)) { Write-Note 'Clean: deleting build\Dist'; Remove-Item -Recurse -Force $BuildDir }
        $cfgArgs = @('-S', $root, '-B', $BuildDir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                     '-DTILERACK_DEV_TOOLS=OFF', '-DTILERACK_BUILD_TESTS=OFF', "-DTILERACK_SOURCE_URL=$SourceUrl")
        Invoke-Native cmake $cfgArgs 'CMake configure'
        Invoke-Native cmake (@('--build', $BuildDir, '--parallel') + @($env:TR_JOBS | Where-Object { $_ })) 'Build'
    }

    $outputs = Assert-BuildOutputs $BuildDir
    $cache = Join-Path $BuildDir 'CMakeCache.txt'
    $cacheText = if (Test-Path $cache) { Get-Content -Raw $cache } else { '' }
    foreach ($mismatch in Get-ReleaseCacheMismatches $cacheText $SourceUrl) {
        $msg = "$mismatch in $cache"
        if ($SkipBuild) { $msg += '; run without -SkipBuild to re-configure and rebuild' }
        if ($isOfficialBuildDir) { throw $msg } else { Write-Warn $msg }
    }
    if ($SkipBuild) {
        $binTime = (Get-Item (Join-Path $outputs.FxBundle 'Contents\x86_64-win\TileRack.vst3')).LastWriteTime
        $newer = @($srcFiles | Where-Object { $_ -match '^(Source|Scanner|resources|cmake)/' -or $_ -eq 'CMakeLists.txt' } |
                   Where-Object { (Get-Item -LiteralPath (Join-Path $root $_)).LastWriteTime -gt $binTime })
        if ($newer.Count -gt 0) {
            Write-Warn "$($newer.Count) build input(s) are newer than the binaries in $BuildDir (e.g. $($newer[0])): rebuild without -SkipBuild"
        }
    }
    Write-Note 'Build outputs present.'

    #==================================================================================================================
    if ($SkipTests) {
        Write-Step 'Tests: skipped (-SkipTests)'
    } else {
        Write-Step 'Tests (TileRackTests, dev build in build\Release)'
        Invoke-Native 'powershell.exe' @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $root 'build.ps1'),
                                          '-Target', 'TileRackTests') 'Building TileRackTests'
        $testExe = Join-Path $root 'build\Release\TileRackTests_artefacts\Release\TileRackTests.exe'
        if (-not (Test-Path $testExe)) { throw "Test runner not found: $testExe" }
        Invoke-Native $testExe @('--out', (Join-Path $root 'build\Release\test-output')) 'TileRackTests'
        Write-Note 'All tests passed.'
    }

    #==================================================================================================================
    Write-Step "Stage shipped files in $stageDir"
    # README.md: from the snapshot, without the docs/images screenshots (not shipped), source URL filled in if known.
    New-InstallerStage -BuildDir $BuildDir -StageDir $stageDir -ReadmeText $readmeText -SourceUrl $SourceUrl
    $stagedReadme = [IO.File]::ReadAllText((Join-Path $stageDir 'docs\README.md'))
    if ($stagedReadme.Contains('docs/images/')) { throw 'The staged README still references docs/images.' }
    if ($SourceUrl -and -not $readmeText.Contains($script:ReadmeSourceUrlMarker)) {
        Write-Warn "README.md has no $($script:ReadmeSourceUrlMarker) marker: the source URL is not in the shipped README"
    }
    Write-Note ('README.md: screenshots left out' + $(if ($SourceUrl) { ', source URL filled in' } else { '' }))
    $shipped = @(Get-ChildItem -Recurse -File -Force $stageDir | Where-Object { $_.Extension -in '.exe', '.vst3' })
    $shipped | ForEach-Object { Write-Note ("{0,12:N0}  {1}" -f $_.Length, $_.FullName.Substring($stageDir.Length + 1)) }

    #==================================================================================================================
    if ($SkipPrivacyScan) {
        Write-Step 'Privacy scan of the stage: skipped (-SkipPrivacyScan)'
    } else {
        Write-Step 'Privacy scan of the stage (binaries and docs that ship)'
        foreach ($f in Get-ChildItem -Recurse -File -Force $stageDir) { & $scanFile $f.FullName $f.FullName.Substring($stageDir.Length + 1) }
        & $reportPrivacy
        Write-Note 'Privacy scan clean (binaries, docs and sources).'
    }

    #==================================================================================================================
    if ($signing) {
        Write-Step 'Sign the shipped binaries'
        Invoke-WithPfxPassword {
            foreach ($f in $shipped) {
                Invoke-Native $signScript @($f.FullName) "Signing $($f.Name)"
                Invoke-Native $signtool @('verify', '/pa', '/q', $f.FullName) "Verifying the signature of $($f.Name)"
            }
        }
    }

    #==================================================================================================================
    if ($SkipPluginval) {
        Write-Step 'pluginval: skipped (-SkipPluginval)'
    } else {
        $pluginval = Find-Pluginval
        if (-not $pluginval) {
            Write-Step 'pluginval: skipped (external\tools\pluginval\pluginval.exe not found)'
        } else {
            Write-Step 'pluginval strictness 10 on the staged (shipped) bundles'
            $pvOut = Join-Path $BuildDir 'pluginval'
            New-Item -ItemType Directory -Force $pvOut | Out-Null
            foreach ($b in 'TileRack.vst3', 'TileRack Instrument.vst3') {
                $bundle = Join-Path $stageDir "VST3\$b"
                Write-Note $bundle
                # pluginval is a GUI-subsystem exe: Invoke-Native pipes its output, which also makes PowerShell wait.
                Invoke-Native $pluginval @('--strictness-level', '10', '--validate-in-process', '--timeout-ms', '900000',
                                           '--output-dir', $pvOut, '--validate', $bundle) "pluginval ($b)"
            }
            Write-Note 'pluginval passed.'
        }
    }

    #==================================================================================================================
    New-Item -ItemType Directory -Force $OutDir | Out-Null
    New-Item -ItemType Directory -Force $workDir | Out-Null
    $setupName = "TileRack-$version-Setup-x64.exe"
    $vst3ZipName = "TileRack-$version-VST3-x64.zip"
    $srcZipName = "TileRack-$version-src.zip"
    foreach ($n in $setupName, $vst3ZipName, $srcZipName, 'SHA256SUMS.txt') {
        $p = Join-Path $OutDir $n
        if (Test-Path $p) { Remove-Item -Force $p }
    }
    $artefacts = @()

    #==================================================================================================================
    if (-not $SkipInstaller) {
        Write-Step "Installer ($setupName)"
        $isccArgs = @("/DAppVersion=$version", "/DStageDir=$stageDir", "/DOutputDir=$OutDir")
        if ($SourceUrl) { $isccArgs += "/DSourceUrl=$SourceUrl" }
        if ($signing) {
            # ISCC runs sign.cmd for Setup and the uninstaller and prints that command: it holds no password.
            $isccArgs += @('/DSignTool=tilerack', ('/Stilerack=' + (Get-IsccSignToolCommand $signScript)))
        }
        $isccArgs += (Join-Path $root 'installer\TileRack.iss')
        Invoke-WithPfxPassword { Invoke-Native $iscc $isccArgs 'ISCC' }
        $setup = Join-Path $OutDir $setupName
        if (-not (Test-Path $setup)) { throw "ISCC did not produce $setup" }
        if ($signing) { Invoke-Native $signtool @('verify', '/pa', '/q', $setup) 'Verifying the installer signature' }
        $artefacts += $setup
    }
    if ($signScript -and (Test-Path $signScript)) { Remove-Item -Force $signScript }

    #==================================================================================================================
    Write-Step "VST3 zip ($vst3ZipName)"
    $entries = @()
    $entries += Get-FolderZipEntries (Join-Path $stageDir 'VST3\TileRack.vst3') 'TileRack.vst3'
    $entries += Get-FolderZipEntries (Join-Path $stageDir 'VST3\TileRack Instrument.vst3') 'TileRack Instrument.vst3'
    $entries += Get-FolderZipEntries (Join-Path $stageDir 'docs') ''  | ForEach-Object { $_.Name = $_.Name.TrimStart('/'); $_ }
    $vst3Zip = Join-Path $OutDir $vst3ZipName
    New-ZipArchive -Path $vst3Zip -Entries $entries
    Write-Note "$($entries.Count) files"
    $artefacts += $vst3Zip

    #==================================================================================================================
    Write-Step "Source zip ($srcZipName, verified against the snapshot)"
    $prefix = "TileRack-$version"
    $readmeForZip = $null
    if ($SourceUrl -and $readmeText.Contains($script:ReadmeSourceUrlMarker)) {
        # The full README (screenshots included: docs/images is in the archive) with the source URL filled in.
        $readmeForZip = Join-Path $workDir 'README.md'
        [IO.File]::WriteAllText($readmeForZip, (Set-ReadmeSourceUrl $readmeText $SourceUrl), (New-Object Text.UTF8Encoding($false)))
    }
    $entries = @($srcFiles | ForEach-Object {
        if ($_ -eq 'README.md' -and $readmeForZip) { [pscustomobject] @{ Source = $readmeForZip; Name = "$prefix/$_" } }
        else { [pscustomobject] @{ Source = (Join-Path $root $_); Name = "$prefix/$_"; Sha256 = $srcHashes[$_] } } })
    foreach ($e in $juceEntries) { $entries += [pscustomobject] @{ Source = $e.Source; Name = "$prefix/$($e.Name)"; Sha256 = $e.Sha256 } }

    $info = Join-Path $workDir 'SOURCE_ARCHIVE.txt'
    $infoText = @(
        "TileRack $version - complete corresponding source code",
        '',
        'Copyright (C) 2026 The TileRack authors',
        'TileRack is free software under the GNU Affero General Public License, version 3 or (at your option) any later',
        'version. See LICENSE. Third-party components and their licences: THIRD_PARTY_NOTICES.md.',
        '',
        "Source revision: $revisionText",
        "Built release binaries: TileRack $version for Windows x64",
        $(if ($SourceUrl) { "Published at: $SourceUrl" } else { 'Published next to the release installer.' }),
        '',
        "external/JUCE holds JUCE $juceVersion (used under the GNU AGPLv3): modules/ and extras/Build, the parts the",
        'build needs, so this archive builds without a network connection. JUCE''s examples, documentation and other',
        'extras are left out; they are not needed to build TileRack.',
        '',
        'Build (Windows x64, Visual Studio 2022 or later with the C++ tools, CMake and Ninja):',
        '  cmake -S . -B build\Dist -G Ninja -DCMAKE_BUILD_TYPE=Release -DTILERACK_DEV_TOOLS=OFF -DTILERACK_BUILD_TESTS=OFF',
        '  cmake --build build\Dist',
        'or run tools\release.ps1 in this folder (no git needed: it packs the files on disk). It also builds the installer',
        'when Inno Setup 7, or 6.3 or later, is installed; see docs/RELEASING.md.'
    ) -join "`r`n"
    [IO.File]::WriteAllText($info, $infoText + "`r`n", (New-Object Text.UTF8Encoding($false)))
    $entries += [pscustomobject] @{ Source = $info; Name = "$prefix/SOURCE_ARCHIVE.txt" }

    $srcZip = Join-Path $OutDir $srcZipName
    New-ZipArchive -Path $srcZip -Entries $entries
    Write-Note ("{0} TileRack files + {1} JUCE files, {2:N1} MB; every file matches the snapshot" -f $srcFiles.Count, $juceEntries.Count, ((Get-Item $srcZip).Length / 1MB))
    $artefacts += $srcZip

    #==================================================================================================================
    if ($VerifySource) {
        Write-Step 'Verify the source zip builds (unpacked into build\SourceCheck)'
        $check = Join-Path $root 'build\SourceCheck'
        if (Test-Path $check) { Remove-Item -Recurse -Force $check }
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::ExtractToDirectory($srcZip, $check)
        $srcRoot = Join-Path $check $prefix
        $checkBuild = Join-Path $check 'build'
        Invoke-Native cmake @('-S', $srcRoot, '-B', $checkBuild, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                              '-DTILERACK_DEV_TOOLS=OFF', '-DTILERACK_BUILD_TESTS=OFF', '-DFETCHCONTENT_FULLY_DISCONNECTED=ON') 'Source check: configure'
        Invoke-Native cmake @('--build', $checkBuild, '--parallel') 'Source check: build'
        Assert-BuildOutputs $checkBuild | Out-Null
        Write-Note 'The source zip builds offline.'
    }

    #==================================================================================================================
    Write-Step 'SHA256SUMS.txt'
    $lines = foreach ($a in $artefacts) {
        '{0}  {1}' -f (Get-FileHash -Algorithm SHA256 $a).Hash.ToLowerInvariant(), (Split-Path $a -Leaf)
    }
    $sums = Join-Path $OutDir 'SHA256SUMS.txt'
    [IO.File]::WriteAllText($sums, (($lines -join "`n") + "`n"), (New-Object Text.UTF8Encoding($false)))
    $lines | ForEach-Object { Write-Note $_ }

    #==================================================================================================================
    Write-Step ('Release {0} ready in {1} ({2:N0} min)' -f $version, $OutDir, ((Get-Date) - $started).TotalMinutes)
    foreach ($a in $artefacts + $sums) { Write-Note ("{0,14:N0}  {1}" -f (Get-Item $a).Length, (Split-Path $a -Leaf)) }
    if (-not $signing) { Write-Warn 'UNSIGNED release: SmartScreen will warn about an unknown publisher.' }
    if ($dirty) { Write-Warn 'built from a working tree with uncommitted changes.' }
    if (-not $srcList.FromGit) { Write-Warn 'built from a source tree without git.' }
    if ($SkipBuild) { Write-Warn 'binaries reused (-SkipBuild).' }
    if (-not $isOfficialBuildDir) { Write-Warn "TEST RUN from $BuildDir - not a release." }
    exit 0
}
catch {
    Write-Host ''
    Write-Host "RELEASE FAILED: $($_.Exception.Message)" -ForegroundColor Red
    if ($_.InvocationInfo -and $_.InvocationInfo.ScriptLineNumber) {
        Write-Host "    (at $($_.InvocationInfo.ScriptName):$($_.InvocationInfo.ScriptLineNumber))"
    }
    exit 1
}
finally {
    if ($signScript -and (Test-Path $signScript)) { Remove-Item -Force $signScript -ErrorAction SilentlyContinue }
}
