# Tests the release tooling helpers in tools\release-common.ps1 (no build, no install, nothing outside build\):
#   - ConvertTo-ShippedReadme: the README that ships has no docs/images references, keeps all other text
#   - New-ZipArchive with snapshot hashes: a file changed after the snapshot stops the zip
#   - Get-ReleaseSourceList: a folder without git (unpacked source archive) lists the files on disk, minus exclusions
#   - Get-ReleaseCacheMismatches: TILERACK_SOURCE_URL / dev tools / build type checks for -SkipBuild
#   - New-SignScript / Get-IsccSignToolCommand: /sm for -MachineStore; the PFX password reaches signtool through
#     TILERACK_PFX_PASSWORD but never appears in sign.cmd or in ISCC's output (a fake signtool records its arguments;
#     needs Inno Setup, skipped without it)
#   - with -Integration: tools\release.ps1 -SkipBuild with a -SourceUrl that build\Dist was not configured with fails
#
#   powershell -ExecutionPolicy Bypass -File tools\test-release-scripts.ps1 [-Integration]
# Exit code = number of failed checks (0 = all passed).
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
[CmdletBinding()]
param([switch] $Integration)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-common.ps1')
$root = $script:RepoRoot

$script:failures = 0
function Test-Check ([bool] $ok, [string] $what) {
    if ($ok) { Write-Host "    PASS  $what" -ForegroundColor Green }
    else     { Write-Host "    FAIL  $what" -ForegroundColor Red; $script:failures++ }
}
function Test-Throws ([scriptblock] $body, [string] $what) {
    $threw = $false
    try { . $body } catch { $threw = $true }
    Test-Check $threw $what
}

$work = Join-Path $root ('build\release-script-tests\run-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
New-Item -ItemType Directory -Force $work | Out-Null

try {
    #==================================================================================================================
    Write-Step 'Get-PublicEmails / Test-PublicEmail'
    $listFile = Join-Path $work 'public-emails.txt'
    [IO.File]::WriteAllText($listFile, "# comment line`n  Someone.Public@Example.org   # trailing comment`n`nsecond@example.net`n")
    $pub = Get-PublicEmails $listFile
    Test-Check ($pub.Count -eq 2) "two addresses read, comments and blank lines skipped (got $($pub.Count))"
    Test-Check (Test-PublicEmail 'someone.public@example.org' $pub) 'listed address matches case-insensitively'
    Test-Check (Test-PublicEmail '  second@example.net ' $pub) 'surrounding spaces ignored'
    Test-Check (-not (Test-PublicEmail 'private@example.com' $pub)) 'an unlisted address is not public'
    Test-Check (-not (Test-PublicEmail '' $pub)) 'empty address is not public'
    Test-Check ((Get-PublicEmails (Join-Path $work 'missing.txt')).Count -eq 0) 'missing list file = no public addresses'
    # The repository's own list must parse and contain only addresses (the release scan relies on it).
    $repoList = @(Get-PublicEmails)
    Test-Check (@($repoList | Where-Object { $_ -notmatch '^[^@\s]+@[^@\s]+\.[^@\s]+$' }).Count -eq 0) "tools/public-emails.txt holds only e-mail addresses ($($repoList.Count))"

    #==================================================================================================================
    Write-Step 'ConvertTo-ShippedReadme'
    $readme = [IO.File]::ReadAllText((Join-Path $root 'README.md'))
    $shipped = ConvertTo-ShippedReadme $readme
    Test-Check (-not $shipped.Contains('docs/images/')) 'repository README: no docs/images reference left'
    Test-Check ($shipped.StartsWith('# TileRack')) 'starts with the title (the icon line before it is gone)'
    Test-Check ($shipped.Contains($script:ReadmeSourceUrlMarker)) 'source-url marker kept without -SourceUrl'
    Test-Check (-not [regex]::IsMatch($shipped, '\n[ \t]*\n[ \t]*\n')) 'no runs of blank lines'
    # Every line of the original that is not an image or an image caption is still there, in order.
    $imgLine = '^\s*(!\[[^\]]*\]\(docs/images/[^)]*\)|<img\s[^>]*src="docs/images/[^"]*"[^>]*>)\s*$'
    $origLines = @($readme -split '\r?\n' | Where-Object { $_.Trim() -and $_ -notmatch $imgLine })
    $outLines = @($shipped -split '\r?\n' | Where-Object { $_.Trim() })
    $k = 0; $lost = @()
    foreach ($l in $origLines) {
        $at = [Array]::IndexOf($outLines, $l, $k)
        if ($at -lt 0) { $lost += $l } else { $k = $at + 1 }
    }
    # Only image captions may go: italic paragraphs (*...*) that directly follow an image-only paragraph.
    $caption = @{}
    $paras = @([regex]::Split($readme, '\r?\n\s*\r?\n'))
    $captionParas = 0
    for ($p = 1; $p -lt $paras.Count; $p++) {
        if ($paras[$p].TrimStart() -match '^\*[^\s*]' -and $paras[$p - 1].Trim() -match $imgLine) {
            $captionParas++
            foreach ($l in $paras[$p] -split '\r?\n') { $caption[$l] = $true }
        }
    }
    $textLost = @($lost | Where-Object { -not $caption.ContainsKey($_) })
    Test-Check ($textLost.Count -eq 0) "no text lost apart from the $captionParas image captions$(if ($textLost) { ': ' + ($textLost[0..([Math]::Min(2, $textLost.Count - 1))] -join ' | ') })"
    $imageCount = @($readme -split '\r?\n' | Where-Object { $_ -match $imgLine }).Count
    Test-Check ($captionParas -le $imageCount -and $imageCount -ge 1) "at most one caption per image ($captionParas captions, $imageCount images)"

    $withUrl = ConvertTo-ShippedReadme $readme 'https://example.org/tilerack'
    Test-Check ($withUrl.Contains('The source code is also published at <https://example.org/tilerack>.') -and
                -not $withUrl.Contains($script:ReadmeSourceUrlMarker)) '-SourceUrl fills in the marker'

    $sample = "Intro`n`n![A](docs/images/a.png)`n`n*Caption of A,`nsecond line.*`n`nText with ![inline](docs/images/b.png) image.`n`n" +
              "[![Linked](docs/images/c.png)](docs/images/c.png)`n`n* a list item`n`n<img src=`"docs/images/d.png`" width=`"9`">`n`n**Bold** stays`n"
    $s = ConvertTo-ShippedReadme $sample
    Test-Check (-not $s.Contains('docs/images/')) 'sample: inline, linked and <img> images removed'
    Test-Check (-not $s.Contains('Caption of A')) 'sample: italic caption after an image removed'
    Test-Check ($s.Contains('* a list item') -and $s.Contains('**Bold** stays') -and $s.Contains('Text with  image.')) 'sample: list item, bold paragraph and surrounding text kept'
    Test-Throws { ConvertTo-ShippedReadme "See ![x][ref]`n`n[ref]: docs/images/x.png`n" | Out-Null } 'an unrecognised docs/images reference throws'
    $crlf = ConvertTo-ShippedReadme "A`r`n`r`n![x](docs/images/x.png)`r`n`r`nB`r`n"
    Test-Check ($crlf -eq "A`r`n`r`nB`r`n") 'CRLF text keeps CRLF line endings'

    #==================================================================================================================
    Write-Step 'New-ZipArchive with snapshot hashes'
    $zdir = Join-Path $work 'zip'
    New-Item -ItemType Directory -Force $zdir | Out-Null
    $f1 = Join-Path $zdir 'one.txt'; $f2 = Join-Path $zdir 'two.txt'
    [IO.File]::WriteAllText($f1, 'one'); [IO.File]::WriteAllText($f2, 'two')
    $snap = Get-SourceHashes $zdir @('one.txt', 'two.txt')
    $entries = @([pscustomobject] @{ Source = $f1; Name = 'x/one.txt'; Sha256 = $snap['one.txt'] },
                 [pscustomobject] @{ Source = $f2; Name = 'x/two.txt'; Sha256 = $snap['two.txt'] })
    $zip = Join-Path $zdir 'ok.zip'
    New-ZipArchive -Path $zip -Entries $entries
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $names = @($z.Entries | ForEach-Object { $_.FullName })
        $r = New-Object IO.StreamReader($z.GetEntry('x/two.txt').Open()); $two = $r.ReadToEnd(); $r.Dispose()
    } finally { $z.Dispose() }
    Test-Check (($names -join ',') -eq 'x/one.txt,x/two.txt' -and $two -eq 'two') 'unchanged files: zip written with the snapshot content'
    [IO.File]::WriteAllText($f2, 'two, edited after the snapshot')
    $bad = Join-Path $zdir 'bad.zip'
    $msg = ''
    try { New-ZipArchive -Path $bad -Entries $entries } catch { $msg = $_.Exception.Message }
    Test-Check ($msg -like '*x/two.txt*') "a file changed after the snapshot stops the zip, naming it ($msg)"
    Test-Check (-not (Test-Path $bad)) 'the refused zip is deleted'
    Remove-Item -Force $f2
    $msg = ''
    try { New-ZipArchive -Path $bad -Entries $entries } catch { $msg = $_.Exception.Message }
    Test-Check ($msg -like '*x/two.txt (deleted)*') 'a file deleted after the snapshot stops the zip'

    #==================================================================================================================
    Write-Step 'Get-ReleaseSourceList without git (unpacked source archive)'
    $tree = Join-Path $work 'archive-tree'
    foreach ($rel in 'CMakeLists.txt', 'SOURCE_ARCHIVE.txt', 'Source/a.cpp', 'docs/SPEC.md', 'docs/progress/notes.md',
                     'build/Dist/junk.obj', 'dist/old.zip', 'external/JUCE/CMakeLists.txt', 'Tests/test-output/x.wav',
                     'my.vcxproj.user', '.vs/state.bin') {
        $p = Join-Path $tree $rel
        New-Item -ItemType Directory -Force (Split-Path $p -Parent) | Out-Null
        [IO.File]::WriteAllText($p, $rel)
    }
    $git = Find-Git
    $list = Get-ReleaseSourceList $tree $git
    Test-Check (-not $list.FromGit) 'not a git work tree'
    Test-Check ((@($list.Files) -join ',') -eq 'CMakeLists.txt,docs/SPEC.md,Source/a.cpp') "files on disk minus exclusions ($(@($list.Files) -join ', '))"
    if ($git) {
        Test-Check (Test-GitWorkTree $git $root) 'the repository root is a git work tree'
        Test-Check (-not (Test-GitWorkTree $git (Join-Path $root 'Source'))) 'a sub folder of the repository is not its own work tree'
    } else { Write-Note 'git not found: work-tree checks skipped' }

    #==================================================================================================================
    Write-Step 'Get-ReleaseCacheMismatches'
    $cacheOk = "CMAKE_BUILD_TYPE:STRING=Release`nTILERACK_DEV_TOOLS:BOOL=OFF`nTILERACK_SOURCE_URL:STRING=`n"
    Test-Check (@(Get-ReleaseCacheMismatches $cacheOk '').Count -eq 0) 'release cache, no URL: fits'
    $mm = @(Get-ReleaseCacheMismatches $cacheOk 'https://example.org/tilerack')
    Test-Check ($mm.Count -eq 1 -and $mm[0] -like 'TILERACK_SOURCE_URL*') '-SourceUrl given, cache has none: mismatch'
    $cacheUrl = $cacheOk.Replace('TILERACK_SOURCE_URL:STRING=', 'TILERACK_SOURCE_URL:STRING=https://example.org/tilerack')
    Test-Check (@(Get-ReleaseCacheMismatches $cacheUrl 'https://example.org/tilerack').Count -eq 0) 'same URL: fits'
    Test-Check (@(Get-ReleaseCacheMismatches $cacheUrl '').Count -eq 1) 'cache has a URL, release has none: mismatch'
    Test-Check (@(Get-ReleaseCacheMismatches "CMAKE_BUILD_TYPE:STRING=Release`nTILERACK_DEV_TOOLS:BOOL=ON`n" '').Count -eq 1) 'dev tools ON: mismatch (missing URL entry counts as empty)'

    #==================================================================================================================
    Write-Step 'New-SignScript / Get-IsccSignToolCommand'
    $signDir = Join-Path $work 'sign'
    $thumb = 'AB' * 20
    $s1 = [IO.File]::ReadAllText((New-SignScript -SignTool 'C:\sdk\signtool.exe' -Dir $signDir -CertThumbprint $thumb -TimestampUrl 'http://ts.example.org'))
    Test-Check ($s1.Contains("/sha1 $thumb") -and -not $s1.Contains('/sm')) 'thumbprint: CurrentUser store (no /sm)'
    $s2 = [IO.File]::ReadAllText((New-SignScript -SignTool 'C:\sdk\signtool.exe' -Dir $signDir -CertThumbprint $thumb -MachineStore))
    Test-Check ($s2.Contains("/sha1 $thumb /sm")) '-MachineStore adds /sm'
    Test-Throws { New-SignScript -SignTool 'C:\sdk\signtool.exe' -Dir $signDir -CertThumbprint 'xyz' | Out-Null } 'an invalid thumbprint throws'
    Test-Throws { New-SignScript -SignTool 'C:\sdk\signtool.exe' -Dir $signDir -PfxPath 'C:\a%b.pfx' | Out-Null } 'a PFX path cmd cannot quote throws'
    $s3 = [IO.File]::ReadAllText((New-SignScript -SignTool 'C:\sdk\signtool.exe' -Dir $signDir -PfxPath 'C:\certs\my cert.pfx' -UsePfxPassword))
    Test-Check ($s3.Contains('/f "C:\certs\my cert.pfx" /p "%TILERACK_PFX_PASSWORD%"')) 'PFX: password read from TILERACK_PFX_PASSWORD'
    $ic = Get-IsccSignToolCommand 'C:\a$b\sign.cmd'
    Test-Check ($ic -like '$q*cmd.exe$q /d /c $q$qC:\a$$b\sign.cmd$q $f$q') "ISCC command quotes sign.cmd and escapes '$' ($ic)"

    $iscc = Find-Iscc
    if (-not $iscc) {
        Write-Note 'Inno Setup not found: ISCC password-echo test skipped'
    } else {
        # A fake signtool that records its arguments, a tiny installer script, and a password ISCC must never print.
        $fakeDir = Join-Path $work 'fake signtool'
        New-Item -ItemType Directory -Force $fakeDir | Out-Null
        $fake = Join-Path $fakeDir 'fakesign.cmd'
        [IO.File]::WriteAllText($fake, "@echo off`r`n>>`"%~dp0args.txt`" echo %*`r`nexit /b 0`r`n", [Text.Encoding]::ASCII)
        $pfx = Join-Path $work 'dummy.pfx'
        [IO.File]::WriteAllText($pfx, 'not a real certificate')
        $secret = 'Pw-' + [Guid]::NewGuid().ToString('N').Substring(0, 12) + '&x'
        $signCmd = New-SignScript -SignTool $fake -Dir $signDir -PfxPath $pfx -UsePfxPassword
        Test-Check (-not ([IO.File]::ReadAllText($signCmd)).Contains($secret)) 'sign.cmd does not contain the password'
        $iss = Join-Path $work 'tiny.iss'
        [IO.File]::WriteAllText($iss, (@(
            '[Setup]', 'AppName=SignTest', 'AppVersion=1.0', 'DefaultDirName={tmp}\SignTest', 'PrivilegesRequired=lowest',
            "OutputDir=$work\tiny-out", 'OutputBaseFilename=signtest', 'SignTool=tilerack', 'SignedUninstaller=yes',
            'Uninstallable=yes', '[Files]', "Source: `"$pfx`"; DestDir: `"{app}`"") -join "`r`n"))
        $prev = $env:TILERACK_PFX_PASSWORD
        try {
            $env:TILERACK_PFX_PASSWORD = $secret
            $ErrorActionPreference = 'Continue'
            $out = @(& $iscc "/Stilerack=$(Get-IsccSignToolCommand $signCmd)" $iss 2>&1 | ForEach-Object { "$_" })
            $code = $LASTEXITCODE
        }
        finally { $env:TILERACK_PFX_PASSWORD = $prev; $ErrorActionPreference = 'Stop' }
        $text = $out -join "`n"
        # The fake signtool signs nothing, so ISCC (which checks for a signature afterwards) stops after the first file:
        # what matters is that sign.cmd itself succeeded.
        Test-Check ($code -eq 0 -or ($code -eq 2 -and $text -match 'Sign Tool command returned an exit code of 0, but the file does not have a digital signature')) `
            "ISCC ran sign.cmd successfully (exit $code; the fake signtool leaves the file unsigned)"
        Test-Check ($text -match 'Running Sign Tool') 'ISCC ran the sign tool (and printed its command)'
        Test-Check (-not $text.Contains($secret)) 'ISCC output does not contain the password'
        $argsFile = Join-Path $fakeDir 'args.txt'
        $recorded = if (Test-Path $argsFile) { [IO.File]::ReadAllText($argsFile) } else { '' }
        Test-Check ($recorded.Contains("/p `"$secret`"")) 'signtool received the password from the environment variable'
        Test-Check ($recorded.Contains("/f `"$pfx`"") -and [regex]::IsMatch($recorded, '\.(exe|e32|e64|tmp)"?\s*$', 'Multiline')) 'signtool received the PFX path and the file to sign'
        Test-Check ($null -eq $env:TILERACK_PFX_PASSWORD -or $env:TILERACK_PFX_PASSWORD -eq $prev) 'TILERACK_PFX_PASSWORD restored'
    }

    #==================================================================================================================
    if ($Integration) {
        Write-Step 'Integration: release.ps1 -SkipBuild with a -SourceUrl build\Dist was not configured with'
        $cache = Join-Path $root 'build\Dist\CMakeCache.txt'
        if (-not (Test-Path $cache)) { Write-Note 'build\Dist not configured: skipped' }
        else {
            $have = [regex]::Match((Get-Content -Raw $cache), '(?m)^TILERACK_SOURCE_URL:\w+=(.*)$').Groups[1].Value.Trim()
            $other = if ($have -eq 'https://example.org/mismatch') { 'https://example.org/mismatch2' } else { 'https://example.org/mismatch' }
            $log = Join-Path $work 'release-mismatch.log'
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'release.ps1') -SkipBuild -SkipTests `
                -SkipPluginval -SkipInstaller -SkipPrivacyScan -SourceUrl $other -OutDir (Join-Path $work 'out') *> $log
            $code = $LASTEXITCODE
            $logText = [IO.File]::ReadAllText($log)
            Test-Check ($code -ne 0 -and $logText -match 'TILERACK_SOURCE_URL is') "release.ps1 refuses (exit $code, names TILERACK_SOURCE_URL)"
            Test-Check (-not (Test-Path (Join-Path $work 'out'))) 'nothing was written to -OutDir'
        }
    }

    Write-Host ''
    if ($script:failures -eq 0) { Write-Host 'RELEASE SCRIPT TESTS PASSED' -ForegroundColor Green; Remove-Item -Recurse -Force $work }
    else { Write-Host "RELEASE SCRIPT TESTS: $($script:failures) check(s) FAILED (files kept in $work)" -ForegroundColor Red }
    exit $script:failures
}
catch {
    Write-Host ''
    Write-Host "RELEASE SCRIPT TEST ERROR: $($_.Exception.Message) (line $($_.InvocationInfo.ScriptLineNumber))" -ForegroundColor Red
    exit 100
}
