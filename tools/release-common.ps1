# Helpers shared by tools\release.ps1 and tools\test-installer.ps1 (dot-source it: . "$PSScriptRoot\release-common.ps1").
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors

$script:RepoRoot = Split-Path $PSScriptRoot -Parent

function Write-Step ([string] $text) {
    Write-Host ''
    Write-Host "==> $text" -ForegroundColor Cyan
}

function Write-Note ([string] $text) { Write-Host "    $text" }

function Write-Warn ([string] $text) { Write-Host "    WARNING: $text" -ForegroundColor Yellow }

# Runs a native program, echoes its output, throws when the exit code is not 0.
# (Local 'Continue': Windows PowerShell 5.1 can turn native stderr into terminating errors under 'Stop'.)
function Invoke-Native {
    param([Parameter(Mandatory)] [string] $Exe, [string[]] $Arguments = @(), [string] $What)
    $ErrorActionPreference = 'Continue'
    & $Exe @Arguments | Out-Host
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        if (-not $What) { $What = Split-Path $Exe -Leaf }
        throw "$What failed (exit code $code)"
    }
}

# The single source of truth for the version: project(TileRack VERSION x.y.z) in CMakeLists.txt.
function Get-TileRackVersion {
    $text = Get-Content -Raw (Join-Path $script:RepoRoot 'CMakeLists.txt')
    $m = [regex]::Match($text, 'project\s*\(\s*TileRack\s+VERSION\s+(\d+\.\d+\.\d+)\b')
    if (-not $m.Success) { throw 'Could not read "project(TileRack VERSION x.y.z ...)" from CMakeLists.txt' }
    return $m.Groups[1].Value
}

# Inno Setup 7 compiles the same script as 6 (installer\TileRack.iss checks the version where they differ).
function Find-Iscc {
    $candidates = @(Join-Path $script:RepoRoot 'external\tools\innosetup\ISCC.exe')
    foreach ($v in '7', '6') {
        $candidates += @(
            (Join-Path $env:LOCALAPPDATA "Programs\Inno Setup $v\ISCC.exe"),
            (Join-Path $env:ProgramFiles "Inno Setup $v\ISCC.exe"),
            (Join-Path ${env:ProgramFiles(x86)} "Inno Setup $v\ISCC.exe"))
    }
    foreach ($c in $candidates) { if ($c -and (Test-Path $c)) { return $c } }
    $cmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

function Find-Git {
    $portable = Join-Path $script:RepoRoot 'external\tools\mingit\cmd\git.exe'
    if (Test-Path $portable) { return $portable }
    $cmd = Get-Command git.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

function Find-Pluginval {
    $p = Join-Path $script:RepoRoot 'external\tools\pluginval\pluginval.exe'
    if (Test-Path $p) { return $p }
    return $null
}

# Loads the MSVC x64 environment plus the CMake/Ninja that ship with Visual Studio (same as build.ps1).
function Enter-MsvcShell {
    if ($script:MsvcEntered) { return }
    $env:PATH = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer;$env:PATH"
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio Installer (vswhere.exe) not found.' }
    $vs = & $vswhere -products * -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'Visual Studio C++ build tools not found.' }
    Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
    $env:PATH = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;$env:PATH"
    $script:MsvcEntered = $true
}

# Where a CMake build dir puts the shipped binaries (single-config Ninja, Release).
function Get-BuildOutputs ([string] $BuildDir) {
    [pscustomobject] @{
        FxBundle         = Join-Path $BuildDir 'TileRack_artefacts\Release\VST3\TileRack.vst3'
        InstrumentBundle = Join-Path $BuildDir 'TileRackInstrument_artefacts\Release\VST3\TileRack Instrument.vst3'
        StandaloneDir    = Join-Path $BuildDir 'TileRack_artefacts\Release\Standalone'
    }
}

function Assert-BuildOutputs ([string] $BuildDir) {
    $o = Get-BuildOutputs $BuildDir
    $required = @(
        (Join-Path $o.FxBundle 'Contents\x86_64-win\TileRack.vst3'),
        (Join-Path $o.FxBundle 'Contents\x86_64-win\TileRackScanner.exe'),
        (Join-Path $o.InstrumentBundle 'Contents\x86_64-win\TileRack Instrument.vst3'),
        (Join-Path $o.InstrumentBundle 'Contents\x86_64-win\TileRackScanner.exe'),
        (Join-Path $o.StandaloneDir 'TileRack.exe'),
        (Join-Path $o.StandaloneDir 'TileRackScanner.exe'))
    foreach ($r in $required) { if (-not (Test-Path $r)) { throw "Build output missing: $r" } }
    return $o
}

#======================================================================================================================
# README.md marks where the source URL goes with this marker; filled in when the release knows a source URL.
$script:ReadmeSourceUrlMarker = '<!-- source-url -->'

function Set-ReadmeSourceUrl ([string] $Text, [string] $SourceUrl) {
    if (-not $SourceUrl) { return $Text }
    return $Text.Replace($script:ReadmeSourceUrlMarker, "The source code is also published at <$SourceUrl>.")
}

# The README that ships next to the binaries (installer, VST3 zip). The screenshots under docs/images are not installed,
# so their image lines go (markdown ![..](docs/images/..) and <img src="docs/images/..">, plus an italic caption
# paragraph right after an image); the source archive and the repository keep the full README. Throws if a
# docs/images reference survives.
function ConvertTo-ShippedReadme ([string] $Text, [string] $SourceUrl = '') {
    $nl = if ($Text.Contains("`r`n")) { "`r`n" } else { "`n" }
    $lines = @($Text -split '\r?\n')
    $imgRx = '!\[[^\]]*\]\(docs/images/[^)]*\)|<img\s[^>]*src\s*=\s*"docs/images/[^"]*"[^>]*>'
    $out = New-Object System.Collections.Generic.List[string]
    $i = 0
    while ($i -lt $lines.Count) {
        $line = $lines[$i]
        $stripped = [regex]::Replace($line, $imgRx, '')
        $stripped = [regex]::Replace($stripped, '\[\s*\]\([^)]*\)', '')     # a link left empty by a removed image
        if ($stripped -cne $line -and $stripped.Trim() -eq '') {
            # An image-only line: drop it, and an italic caption paragraph (*text*, not a list or bold) after it.
            $i++
            $j = $i
            while ($j -lt $lines.Count -and $lines[$j].Trim() -eq '') { $j++ }
            if ($j -lt $lines.Count -and $lines[$j] -match '^\*[^\s*]') {
                while ($j -lt $lines.Count -and $lines[$j].Trim() -ne '') { $j++ }
                $i = $j
            }
            continue
        }
        $out.Add($stripped)
        $i++
    }
    $result = $out -join $nl
    $result = [regex]::Replace($result, '(\r?\n)(\s*\r?\n){2,}', $nl + $nl)   # no runs of blank lines
    $result = $result.TrimStart("`r", "`n")
    $result = Set-ReadmeSourceUrl $result $SourceUrl
    if ($result.Contains('docs/images/')) { throw 'The shipped README still references docs/images (an image the README transform did not recognise).' }
    return $result
}

# What in a build dir's CMakeCache.txt does not fit a release: dev tools must be OFF, the build type Release, and
# TILERACK_SOURCE_URL (compiled into the About text and the plugin metadata) must be this release's -SourceUrl.
function Get-ReleaseCacheMismatches ([string] $CacheText, [string] $SourceUrl) {
    $checks = @(@{ Name = 'TILERACK_DEV_TOOLS'; Want = 'OFF'; Missing = '(not set)' },
                @{ Name = 'CMAKE_BUILD_TYPE';   Want = 'Release'; Missing = '(not set)' },
                @{ Name = 'TILERACK_SOURCE_URL'; Want = "$SourceUrl".Trim(); Missing = '' })
    foreach ($check in $checks) {
        $m = [regex]::Match($CacheText, "(?m)^$($check.Name):\w+=(.*)$")
        $have = if ($m.Success) { $m.Groups[1].Value.Trim() } else { $check.Missing }
        if ($have -cne $check.Want) { "$($check.Name) is '$have' (this release needs '$($check.Want)')" }
    }
}

# Builds the folder layout installer\TileRack.iss expects:
#   <Stage>\VST3\TileRack.vst3, <Stage>\VST3\TileRack Instrument.vst3, <Stage>\app\{TileRack,TileRackScanner}.exe,
#   <Stage>\docs\{LICENSE,THIRD_PARTY_NOTICES.md,README.md}
# The staged README.md is ConvertTo-ShippedReadme of -ReadmeText (default: the repository README.md).
# -AllowPlaceholderDocs (installer tests only) writes stand-ins for docs that do not exist yet.
function New-InstallerStage {
    param([Parameter(Mandatory)] [string] $BuildDir, [Parameter(Mandatory)] [string] $StageDir,
          [string] $ReadmeText = $null, [string] $SourceUrl = '', [switch] $AllowPlaceholderDocs)

    $o = Assert-BuildOutputs $BuildDir
    if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
    $vst3 = New-Item -ItemType Directory -Force (Join-Path $StageDir 'VST3')
    $app  = New-Item -ItemType Directory -Force (Join-Path $StageDir 'app')
    $docs = New-Item -ItemType Directory -Force (Join-Path $StageDir 'docs')

    Copy-Item -Recurse -Force $o.FxBundle       (Join-Path $vst3.FullName 'TileRack.vst3')
    Copy-Item -Recurse -Force $o.InstrumentBundle (Join-Path $vst3.FullName 'TileRack Instrument.vst3')
    Copy-Item (Join-Path $o.StandaloneDir 'TileRack.exe')        $app.FullName
    Copy-Item (Join-Path $o.StandaloneDir 'TileRackScanner.exe') $app.FullName

    foreach ($d in 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'README.md') {
        $src = Join-Path $script:RepoRoot $d
        if ($d -eq 'README.md' -and ($ReadmeText -or (Test-Path $src))) {
            if (-not $ReadmeText) { $ReadmeText = [IO.File]::ReadAllText($src) }
            [IO.File]::WriteAllText((Join-Path $docs.FullName $d), (ConvertTo-ShippedReadme $ReadmeText $SourceUrl),
                                    (New-Object Text.UTF8Encoding($false)))
        }
        elseif (Test-Path $src) { Copy-Item $src $docs.FullName }
        elseif ($AllowPlaceholderDocs) {
            Write-Warn "$d does not exist yet: staging a placeholder (test only)"
            Set-Content -Encoding ascii -Path (Join-Path $docs.FullName $d) -Value "Placeholder for $d (installer test)."
        }
        else { throw "$d is missing at the repository root." }
    }

    # Nothing but the shipped files: no import libraries, PDBs or other link by-products inside the bundles.
    $junk = Get-ChildItem -Recurse -File -Force $StageDir | Where-Object { $_.Extension -in '.pdb', '.lib', '.exp', '.ilk' }
    if ($junk) { throw "Unexpected build by-products in the stage folder: $($junk.FullName -join ', ')" }
}

# rel path (with '\') -> SHA256, for every file under $Dir.
function Get-FileHashMap ([string] $Dir) {
    $map = @{}
    if (-not (Test-Path $Dir)) { return $map }
    $base = (Resolve-Path $Dir).Path.TrimEnd('\') + '\'
    foreach ($f in Get-ChildItem -Recurse -File -Force $Dir) {
        $map[$f.FullName.Substring($base.Length)] = (Get-FileHash -Algorithm SHA256 $f.FullName).Hash
    }
    return $map
}

function Get-Sha256Hex ([byte[]] $Bytes) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { return ([BitConverter]::ToString($sha.ComputeHash($Bytes)) -replace '-', '') }
    finally { $sha.Dispose() }
}

# Writes a zip with forward-slash entry names (Compress-Archive in Windows PowerShell 5.1 writes backslashes).
# $Entries: objects with .Source (file path) and .Name (entry name inside the zip), optionally .Sha256: then the file is
# read once, hashed and written from those same bytes, and the zip is refused (deleted, exception naming the files)
# when any file no longer has that hash - so the zip holds exactly the snapshot it was given.
function New-ZipArchive {
    param([Parameter(Mandatory)] [string] $Path, [Parameter(Mandatory)] [object[]] $Entries)
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    if (Test-Path $Path) { Remove-Item -Force $Path }
    $seen = @{}
    $changed = New-Object System.Collections.Generic.List[string]
    $stream = [IO.File]::Open($Path, [IO.FileMode]::CreateNew)
    try {
        $zip = New-Object IO.Compression.ZipArchive($stream, [IO.Compression.ZipArchiveMode]::Create)
        try {
            foreach ($e in ($Entries | Sort-Object Name)) {
                $name = $e.Name -replace '\\', '/'
                if ($seen.ContainsKey($name)) { throw "Duplicate zip entry: $name" }
                $seen[$name] = $true
                $want = if ($e.PSObject.Properties['Sha256']) { $e.Sha256 } else { $null }
                if (-not $want) {
                    [void] [IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                        $zip, $e.Source, $name, [IO.Compression.CompressionLevel]::Optimal)
                    continue
                }
                if (-not (Test-Path -LiteralPath $e.Source)) { $changed.Add("$name (deleted)"); continue }
                $bytes = [IO.File]::ReadAllBytes($e.Source)
                if ((Get-Sha256Hex $bytes) -ne $want) { $changed.Add($name); continue }
                $entry = $zip.CreateEntry($name, [IO.Compression.CompressionLevel]::Optimal)
                $entry.LastWriteTime = [DateTimeOffset] (Get-Item -LiteralPath $e.Source).LastWriteTime
                $w = $entry.Open()
                try { $w.Write($bytes, 0, $bytes.Length) } finally { $w.Dispose() }
            }
        }
        finally { $zip.Dispose() }
    }
    finally { $stream.Dispose() }
    if ($changed.Count -gt 0) {
        Remove-Item -Force $Path
        throw ("$($changed.Count) file(s) changed since the source snapshot was taken (before the build), so the " +
               "binaries may not match them; re-run the release once nobody edits the tree: " + ($changed -join ', '))
    }
}

#======================================================================================================================
# Public e-mail addresses (tools/public-emails.txt): addresses the authors chose to publish. They are neither privacy
# needles for the shipped files nor a reason for the git-history warning.

function Get-PublicEmails ([string] $ListFile = (Join-Path $PSScriptRoot 'public-emails.txt')) {
    if (-not (Test-Path $ListFile)) { return @() }
    return @(Get-Content $ListFile | ForEach-Object { ($_ -replace '#.*$', '').Trim() } | Where-Object { $_ })
}

function Test-PublicEmail ([string] $Address, [string[]] $Public) {
    $a = "$Address".Trim()
    if (-not $a) { return $false }
    return [bool]($Public | Where-Object { $_ -ieq $a })
}

#======================================================================================================================
# Source snapshot (tools\release.ps1): what goes into the source zip, taken before the build.

# True when $Root is the top folder of a git work tree (not merely somewhere inside another repository).
function Test-GitWorkTree ([string] $Git, [string] $Root) {
    if (-not $Git) { return $false }
    $ErrorActionPreference = 'Continue'
    $top = @(& $Git -C $Root rev-parse --show-toplevel 2>$null)
    if ($LASTEXITCODE -ne 0 -or $top.Count -eq 0 -or -not "$($top[0])".Trim()) { return $false }
    $a = [IO.Path]::GetFullPath(("$($top[0])".Trim() -replace '/', '\')).TrimEnd('\')
    $b = [IO.Path]::GetFullPath($Root).TrimEnd('\')
    return ($a -ieq $b)
}

# Paths (relative, '/') that never go into the source zip from the TileRack tree: internal progress notes, build
# output, release output, external/ (JUCE is added separately; the portable tools are not source) and the archive's
# own generated SOURCE_ARCHIVE.txt.
function Test-ExcludedSourcePath ([string] $Rel) {
    return ($Rel -like 'docs/progress/*' -or $Rel -like 'external/*' -or $Rel -like 'dist/*' -or $Rel -like 'build/*' -or
            $Rel -eq 'SOURCE_ARCHIVE.txt')
}

# The files on disk under $Root (for an unpacked source archive, which has no git): everything except the paths above,
# .git, editor/IDE folders and what .gitignore lists (test-output/, *.user).
function Get-DiskSourceFiles ([string] $Root) {
    $base = [IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
    $skipTop = @('.git', 'build', 'dist', 'external', '.vs', '.claude', 'test-output')
    $files = New-Object System.Collections.Generic.List[string]
    foreach ($item in Get-ChildItem -Force $Root) {
        if ($item.PSIsContainer) {
            if ($skipTop -contains $item.Name) { continue }
            foreach ($f in Get-ChildItem -Recurse -File -Force $item.FullName) { $files.Add(($f.FullName.Substring($base.Length) -replace '\\', '/')) }
        } else { $files.Add($item.Name) }
    }
    return @($files | Where-Object { -not (Test-ExcludedSourcePath $_) -and $_ -notlike '*.user' -and
                                     $_ -notlike '*/test-output/*' -and $_ -notlike '*/.git/*' } | Sort-Object -Unique)
}

# The TileRack file list for the source zip: git ls-files -co --exclude-standard in a git work tree, the files on
# disk otherwise. Returns FromGit, Files (relative, '/'), Missing (tracked but deleted), Commit, Status (git status).
function Get-ReleaseSourceList ([string] $Root, [string] $Git) {
    $r = [pscustomobject] @{ FromGit = $false; Files = @(); Missing = @(); Commit = ''; Status = @() }
    if (Test-GitWorkTree $Git $Root) {
        $r.FromGit = $true
        $prevEnc = [Console]::OutputEncoding
        $prevEap = $ErrorActionPreference
        try {
            [Console]::OutputEncoding = [Text.Encoding]::UTF8
            $ErrorActionPreference = 'Continue'
            $c = @(& $Git -C $Root rev-parse --verify --quiet HEAD)
            $r.Commit = if ($LASTEXITCODE -eq 0 -and $c.Count -gt 0) { "$($c[0])".Trim() } else { '' }
            $r.Status = @(& $Git -C $Root status --porcelain)
            if ($LASTEXITCODE -ne 0) { throw 'git status failed' }
            $raw = (& $Git -C $Root -c core.quotepath=off ls-files -co --exclude-standard -z) -join ''
            if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed' }
        }
        finally { $ErrorActionPreference = $prevEap; [Console]::OutputEncoding = $prevEnc }
        $all = @($raw -split "`0" | Where-Object { $_ } | Sort-Object -Unique | Where-Object { -not (Test-ExcludedSourcePath $_) })
        $r.Missing = @($all | Where-Object { -not (Test-Path -LiteralPath (Join-Path $Root $_)) })
        $r.Files = @($all | Where-Object { $r.Missing -notcontains $_ })
    } else {
        $r.Files = Get-DiskSourceFiles $Root
    }
    return $r
}

# rel path ('/') -> SHA-256 (hex, upper case) for each file under $Root.
function Get-SourceHashes ([string] $Root, [string[]] $Files) {
    $map = @{}
    foreach ($f in $Files) { $map[$f] = Get-Sha256Hex ([IO.File]::ReadAllBytes((Join-Path $Root $f))) }
    return $map
}

#======================================================================================================================
# Code signing (tools\release.ps1). Writes <Dir>\sign.cmd: signs the files given as arguments with signtool. A PFX
# password is neither in that file nor on any command line ISCC prints: sign.cmd reads it from the
# TILERACK_PFX_PASSWORD environment variable when it runs (signtool's own process command line still holds it while
# it runs - import the certificate and use a thumbprint to avoid that).
function New-SignScript {
    param([Parameter(Mandatory)] [string] $SignTool, [Parameter(Mandatory)] [string] $Dir,
          [string] $CertThumbprint = '', [switch] $MachineStore, [string] $PfxPath = '', [switch] $UsePfxPassword,
          [string] $TimestampUrl = '')
    $bad = '["%^&|<>]'
    if ($SignTool -match $bad) { throw "signtool path has characters sign.cmd cannot quote: $SignTool" }
    $a = @('sign', '/fd', 'sha256')
    if ($TimestampUrl) {
        if ($TimestampUrl -notmatch '^https?://[^\s"%^&|<>]+$') { throw "Invalid -TimestampUrl: $TimestampUrl" }
        $a += @('/tr', $TimestampUrl, '/td', 'sha256')
    }
    $a += @('/d', 'TileRack')
    if ($CertThumbprint) {
        $thumb = $CertThumbprint -replace '\s', ''
        if ($thumb -notmatch '^[0-9A-Fa-f]{40}$') { throw "-CertThumbprint must be the 40 hex digits of the SHA-1 thumbprint: $CertThumbprint" }
        $a += @('/sha1', $thumb)
        if ($MachineStore) { $a += '/sm' }
    } elseif ($PfxPath) {
        if ($PfxPath -match $bad) { throw "PFX path has characters sign.cmd cannot quote: $PfxPath" }
        $a += @('/f', "`"$PfxPath`"")
        if ($UsePfxPassword) { $a += @('/p', '"%TILERACK_PFX_PASSWORD%"') }
    } else { throw 'New-SignScript: give -CertThumbprint or -PfxPath' }
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $path = Join-Path $Dir 'sign.cmd'
    $text = "@echo off`r`nrem Generated by tools\release.ps1 - signs the files given as arguments.`r`n" +
            "`"$SignTool`" " + ($a -join ' ') + " %*`r`nexit /b %ERRORLEVEL%`r`n"
    $oem = [Text.Encoding]::GetEncoding([Globalization.CultureInfo]::CurrentCulture.TextInfo.OEMCodePage)
    [IO.File]::WriteAllText($path, $text, $oem)
    return $path
}

# The ISCC /S<name>=<command> value that runs sign.cmd ($q = quote, $f = the quoted file; '$' itself is '$$').
function Get-IsccSignToolCommand ([string] $SignScript) {
    $cmdExe = if ($env:ComSpec) { $env:ComSpec } else { Join-Path $env:SystemRoot 'System32\cmd.exe' }
    return ('$q' + ($cmdExe -replace '\$', '$$$$') + '$q /d /c $q$q' + ($SignScript -replace '\$', '$$$$') + '$q $f$q')
}

# Every entry for a folder, under $Prefix in the zip.
function Get-FolderZipEntries ([string] $Dir, [string] $Prefix) {
    $base = (Resolve-Path $Dir).Path.TrimEnd('\') + '\'
    foreach ($f in Get-ChildItem -Recurse -File -Force $Dir) {
        [pscustomobject] @{ Source = $f.FullName; Name = $Prefix + '/' + ($f.FullName.Substring($base.Length) -replace '\\', '/') }
    }
}
