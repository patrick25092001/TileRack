# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The TileRack authors
#
# Draws the TileRack icon (a dark rounded square with dwindle-tiled windows; the focused one carries the cyan -> green
# gradient border of the default config) and writes:
#   resources/icons/TileRack-1024.png   master image (also the Standalone's ICON_BIG)
#   resources/icons/TileRack-64.png     simplified small variant (the Standalone's ICON_SMALL, crisp at 16..48 px)
#   resources/icons/TileRack.ico        multi-size Windows icon (16..256) for the installer / shortcuts
#
#   powershell -ExecutionPolicy Bypass -File tools\make-icons.ps1
#
# Every size is drawn natively (not downscaled), sizes up to 48 px with the simplified three-tile layout.
param(
    [string] $OutDir
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$root = Split-Path $PSScriptRoot -Parent
if (-not $OutDir) { $OutDir = Join-Path $root 'resources\icons' }
New-Item -ItemType Directory -Force $OutDir | Out-Null

# Default theme colours (Source/cfg/DefaultConfig.cpp).
$cyan     = [System.Drawing.Color]::FromArgb(255, 0x33, 0xcc, 0xff)
$green    = [System.Drawing.Color]::FromArgb(255, 0x00, 0xff, 0x99)
$bgTop    = [System.Drawing.Color]::FromArgb(255, 0x24, 0x24, 0x38)
$bgBottom = [System.Drawing.Color]::FromArgb(255, 0x11, 0x11, 0x1b)
$rim      = [System.Drawing.Color]::FromArgb(255, 0x3a, 0x3c, 0x52)
$tileFill = [System.Drawing.Color]::FromArgb(255, 0x1e, 0x1e, 0x2e)
$tileEdge = [System.Drawing.Color]::FromArgb(255, 0x6c, 0x70, 0x86)
$focusTop = [System.Drawing.Color]::FromArgb(255, 0x16, 0x2c, 0x3c)
$focusBot = [System.Drawing.Color]::FromArgb(255, 0x12, 0x2a, 0x2a)

function New-RoundedPath([single] $x, [single] $y, [single] $w, [single] $h, [single] $r) {
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $r = [Math]::Max([single] 0.01, [Math]::Min($r, [Math]::Min($w, $h) / 2))
    $d = 2 * $r
    $p.AddArc($x, $y, $d, $d, 180, 90)
    $p.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $p.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $p.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $p.CloseFigure()
    return $p
}

# A tile: filled rounded rect with a border drawn fully inside its bounds.
function Draw-Tile($g, [single] $x, [single] $y, [single] $w, [single] $h, [single] $r, [single] $bw, [bool] $focused) {
    $fillPath = New-RoundedPath $x $y $w $h $r
    if ($focused) {
        $fill = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
            (New-Object System.Drawing.RectangleF($x, $y, $w, $h)), $focusTop, $focusBot, [single] 45)
    } else {
        $fill = New-Object System.Drawing.SolidBrush($tileFill)
    }
    $g.FillPath($fill, $fillPath)
    $fill.Dispose(); $fillPath.Dispose()

    $half = $bw / 2
    $borderPath = New-RoundedPath ($x + $half) ($y + $half) ($w - $bw) ($h - $bw) ([Math]::Max([single] 0.5, $r - $half))
    if ($focused) {
        $brush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
            (New-Object System.Drawing.RectangleF($x, $y, $w, $h)), $cyan, $green, [single] 45)
        $pen = New-Object System.Drawing.Pen($brush, $bw)
    } else {
        $brush = $null
        $pen = New-Object System.Drawing.Pen($tileEdge, $bw)
    }
    $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
    $g.DrawPath($pen, $borderPath)
    $pen.Dispose(); $borderPath.Dispose()
    if ($brush) { $brush.Dispose() }
}

function New-IconBitmap([int] $size) {
    $bmp = New-Object System.Drawing.Bitmap($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $s = [single] $size
    $small = $size -le 64

    # Background: rounded square (fills more of the canvas at small sizes, where every pixel counts).
    $m  = if ($small) { $s * 0.02 } else { $s * 0.04 }
    $bgR = $s * 0.2
    $bgPath = New-RoundedPath $m $m ($s - 2 * $m) ($s - 2 * $m) $bgR
    $bgBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush(
        (New-Object System.Drawing.RectangleF($m, $m, ($s - 2 * $m), ($s - 2 * $m))), $bgTop, $bgBottom, [single] 90)
    $g.FillPath($bgBrush, $bgPath)
    $bgBrush.Dispose()
    if (-not $small) {
        $rimPen = New-Object System.Drawing.Pen($rim, [single] ($s * 0.006))
        $g.DrawPath($rimPen, $bgPath)
        $rimPen.Dispose()
    }
    $bgPath.Dispose()

    # Dwindle tiles: the focused window on the left, the right half split top / bottom (and the bottom split again
    # at larger sizes).
    $inset  = if ($small) { $s * 0.19 } else { $s * 0.16 }
    $gap    = if ($small) { [Math]::Max([single] 1.0, $s * 0.075) } else { $s * 0.045 }
    $radius = if ($small) { $s * 0.07 } else { $s * 0.045 }
    $focusW = if ($small) { [Math]::Max([single] 1.4, $s * 0.075) } else { $s * 0.028 }
    $edgeW  = if ($small) { [Math]::Max([single] 1.0, $s * 0.05) } else { $s * 0.014 }

    $x0 = $inset; $y0 = $inset; $span = $s - 2 * $inset
    $half = ($span - $gap) / 2
    $rx = $x0 + $half + $gap

    Draw-Tile $g $rx $y0 $half $half $radius $edgeW $false
    if ($small) {
        Draw-Tile $g $rx ($y0 + $half + $gap) $half $half $radius $edgeW $false
    } else {
        $q = ($half - $gap) / 2
        Draw-Tile $g $rx ($y0 + $half + $gap) $q $half $radius $edgeW $false
        Draw-Tile $g ($rx + $q + $gap) ($y0 + $half + $gap) $q $half $radius $edgeW $false
    }
    Draw-Tile $g $x0 $y0 $half $span $radius $focusW $true

    $g.Dispose()
    return $bmp
}

function Get-PngBytes($bmp) {
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    return , $ms.ToArray()
}

# Classic ICO entry: BITMAPINFOHEADER + bottom-up 32 bpp BGRA + 1 bpp AND mask (all zero: alpha decides).
function Get-DibBytes($bmp) {
    $w = $bmp.Width; $h = $bmp.Height
    $rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
    $data = $bmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
                          [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $stride = $data.Stride
    $pixels = New-Object byte[] ($stride * $h)
    [System.Runtime.InteropServices.Marshal]::Copy($data.Scan0, $pixels, 0, $pixels.Length)
    $bmp.UnlockBits($data)

    $maskStride = [int] ([Math]::Floor(($w + 31) / 32) * 4)
    $ms = New-Object System.IO.MemoryStream
    $bw = New-Object System.IO.BinaryWriter($ms)
    $bw.Write([uint32] 40); $bw.Write([int32] $w); $bw.Write([int32] ($h * 2))
    $bw.Write([uint16] 1); $bw.Write([uint16] 32); $bw.Write([uint32] 0)
    $bw.Write([uint32] ($w * $h * 4 + $maskStride * $h))
    $bw.Write([int32] 0); $bw.Write([int32] 0); $bw.Write([uint32] 0); $bw.Write([uint32] 0)
    for ($row = $h - 1; $row -ge 0; $row--) { $bw.Write($pixels, $row * $stride, $w * 4) }
    $bw.Write((New-Object byte[] ($maskStride * $h)))
    $bw.Flush()
    return , $ms.ToArray()
}

# Master PNG + small PNG
$master = New-IconBitmap 1024
$master.Save((Join-Path $OutDir 'TileRack-1024.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$master.Dispose()
$smallBmp = New-IconBitmap 64
$smallBmp.Save((Join-Path $OutDir 'TileRack-64.png'), [System.Drawing.Imaging.ImageFormat]::Png)
$smallBmp.Dispose()

# ICO: 256 as PNG (Vista+ format), the rest as DIBs (understood by every consumer, including resource compilers).
$sizes = @(16, 20, 24, 32, 40, 48, 64, 96, 128, 256)
$entries = foreach ($size in $sizes) {
    $bmp = New-IconBitmap $size
    $bytes = if ($size -ge 256) { Get-PngBytes $bmp } else { Get-DibBytes $bmp }
    $bmp.Dispose()
    [pscustomobject] @{ Size = $size; Bytes = $bytes }
}

$ico = New-Object System.IO.MemoryStream
$w = New-Object System.IO.BinaryWriter($ico)
$w.Write([uint16] 0); $w.Write([uint16] 1); $w.Write([uint16] $entries.Count)
$offset = 6 + 16 * $entries.Count
foreach ($e in $entries) {
    $dim = if ($e.Size -ge 256) { 0 } else { $e.Size }
    $w.Write([byte] $dim); $w.Write([byte] $dim); $w.Write([byte] 0); $w.Write([byte] 0)
    $w.Write([uint16] 1); $w.Write([uint16] 32)
    $w.Write([uint32] $e.Bytes.Length); $w.Write([uint32] $offset)
    $offset += $e.Bytes.Length
}
foreach ($e in $entries) { $w.Write($e.Bytes) }
$w.Flush()
[System.IO.File]::WriteAllBytes((Join-Path $OutDir 'TileRack.ico'), $ico.ToArray())

Get-ChildItem $OutDir | Format-Table Name, Length
