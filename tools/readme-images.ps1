# Turns demo-script screenshots (tools\demo.ps1) into README images under docs\images\.
#
# A demo screenshot is the whole Standalone window: 1 px frame, the title bar and the "Audio input is muted" banner
# above the editor. This script cuts out the editor (bottom-aligned, size -Editor), hides the Standalone window's
# resize grip in the bottom-right corner, optionally blanks rectangles (-Redact, e.g. a path that shows a user name),
# optionally crops to a part of the editor (-Crop), scales down to at most -MaxWidth and writes a PNG.
#
#   powershell -ExecutionPolicy Bypass -File tools\readme-images.ps1 -Source build\demo-output\readme-tiled\tiled-dwindle.png -Name tiled-dwindle
#   ... -Crop '200,80,1200,760' -MaxWidth 1200          (x,y,w,h in editor coordinates)
#   ... -Redact '50,40,400,14;60,300,100,20'            (x,y,w,h in editor coordinates, ';' between rectangles;
#                                                        each is filled with the colour just left of it)
#   ... -Source build\Release\test-output\wiring-diamond-hover.png -Name wiring -Snapshot -MaxWidth 1400
#                                                       (-Snapshot: a panel rendered by the tests, taken as it is)
#   powershell -ExecutionPolicy Bypass -File tools\readme-images.ps1 -Icon      (docs\images\icon.png, 256 px, from resources\icons\TileRack-1024.png)
#
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
param(
    [string] $Source,
    [string] $Name,
    [string] $Editor = '1600x900',
    [string] $Crop,
    [string] $Redact,
    [int] $MaxWidth = 1600,
    [switch] $Snapshot,
    [switch] $Icon
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$root = Split-Path $PSScriptRoot -Parent
$outDir = Join-Path $root 'docs\images'
New-Item -ItemType Directory -Force $outDir | Out-Null

function Save-Scaled([System.Drawing.Bitmap] $bmp, [int] $width, [string] $path) {
    if ($bmp.Width -le $width) { $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png); return }
    $height = [int][Math]::Round($bmp.Height * $width / $bmp.Width)
    $scaled = New-Object System.Drawing.Bitmap $width, $height, ([System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $g = [System.Drawing.Graphics]::FromImage($scaled)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $attr = New-Object System.Drawing.Imaging.ImageAttributes
    $attr.SetWrapMode([System.Drawing.Drawing2D.WrapMode]::TileFlipXY)   # no dark fringe at the edges
    $g.DrawImage($bmp, (New-Object System.Drawing.Rectangle 0, 0, $width, $height), 0, 0, $bmp.Width, $bmp.Height,
                 [System.Drawing.GraphicsUnit]::Pixel, $attr)
    $g.Dispose()
    $scaled.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $scaled.Dispose()
}

if ($Icon) {
    $src = [System.Drawing.Bitmap]::new((Join-Path $root 'resources\icons\TileRack-1024.png'))
    $out = Join-Path $outDir 'icon.png'
    $iconBmp = New-Object System.Drawing.Bitmap 256, 256, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($iconBmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.DrawImage($src, 0, 0, 256, 256)
    $g.Dispose()
    $iconBmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
    $iconBmp.Dispose(); $src.Dispose()
    Write-Host ("{0}  256x256  {1:N0} KB" -f $out, ((Get-Item $out).Length / 1KB))
    return
}

if (-not $Source -or -not $Name) { throw 'Use -Source <png> -Name <name> (or -Icon).' }

if ($Snapshot) {
    $shot = [System.Drawing.Bitmap]::new((Resolve-Path $Source).Path)
    $out = Join-Path $outDir ($Name + '.png')
    Save-Scaled $shot $MaxWidth $out
    $shot.Dispose()
    Write-Host ("{0}  {1:N0} KB" -f $out, ((Get-Item $out).Length / 1KB))
    return
}

$ew, $eh = $Editor -split 'x' | ForEach-Object { [int]$_ }

$shot = [System.Drawing.Bitmap]::new((Resolve-Path $Source).Path)
if ($shot.Width -lt $ew -or $shot.Height -lt $eh) { throw "Screenshot $($shot.Width)x$($shot.Height) is smaller than the editor $Editor" }

# The editor sits at the bottom of the window, centred horizontally, inside a 1 px frame (if the shot has one).
$frameX = [int](($shot.Width - $ew) / 2)
$frameBottom = if ($shot.Width -gt $ew) { $frameX } else { 0 }
$editorRect = New-Object System.Drawing.Rectangle $frameX, ($shot.Height - $frameBottom - $eh), $ew, $eh
$ed = $shot.Clone($editorRect, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$shot.Dispose()

$g = [System.Drawing.Graphics]::FromImage($ed)

# The Standalone window's resize grip is drawn over the editor's bottom-right corner (in the outer gap): cover it
# with the 18x18 block right next to it.
$grip = 18
$g.DrawImage($ed.Clone((New-Object System.Drawing.Rectangle ($ew - 2 * $grip), ($eh - $grip), $grip, $grip), $ed.PixelFormat),
             ($ew - $grip), ($eh - $grip))

foreach ($r in @($Redact -split ';' | Where-Object { $_.Trim() })) {
    $x, $y, $w, $h = $r -split ',' | ForEach-Object { [int]$_.Trim() }
    $colour = $ed.GetPixel([Math]::Max(0, $x - 2), $y + [int]($h / 2))
    $brush = New-Object System.Drawing.SolidBrush $colour
    $g.FillRectangle($brush, $x, $y, $w, $h)
    $brush.Dispose()
}
$g.Dispose()

if ($Crop) {
    $c = @($Crop -split ',' | ForEach-Object { [int]$_.Trim() })
    if ($c.Count -ne 4) { throw '-Crop takes x,y,w,h' }
    $part = $ed.Clone((New-Object System.Drawing.Rectangle $c[0], $c[1], $c[2], $c[3]), $ed.PixelFormat)
    $ed.Dispose()
    $ed = $part
}

$out = Join-Path $outDir ($Name + '.png')
Save-Scaled $ed $MaxWidth $out
$ed.Dispose()

$final = [System.Drawing.Image]::FromFile($out)
Write-Host ("{0}  {1}x{2}  {3:N0} KB" -f $out, $final.Width, $final.Height, ((Get-Item $out).Length / 1KB))
$final.Dispose()
$total = (Get-ChildItem $outDir -File | Measure-Object Length -Sum).Sum
Write-Host ("docs\images total: {0:N2} MB" -f ($total / 1MB))
