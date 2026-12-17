# make_icon.ps1 - build App.ico for Img-Viewer.
# Base: imageres.dll icon 286 (a monitor with a blue screen).
# Overlay: red Comic Sans Bold "SVG" centred in the blue screen.
# Output: App.png (256px master) and App.ico (256/128/64/48/32/16).

$ErrorActionPreference = "Stop"

# --- Locate magick (full install first: the slim bundle has no ICO coder) ---
$magick = @(
    "magick.exe",
    "C:\Program Files\ImageMagick-7.1.2-Q16-HDRI\magick.exe",
    ".\magick\magick.exe"
) | Where-Object { (Get-Command $_ -ErrorAction SilentlyContinue) -or (Test-Path $_) } |
    Select-Object -First 1
if (-not $magick) { Write-Error "ImageMagick (magick.exe) not found."; exit 1 }

# --- Extract the base icon (256px) from imageres.dll ------------------------
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class IconEx {
  [DllImport("user32.dll", CharSet=CharSet.Unicode)]
  public static extern int PrivateExtractIcons(string f, int idx, int cx, int cy, IntPtr[] h, IntPtr[] id, int n, int flags);
  [DllImport("user32.dll")] public static extern bool DestroyIcon(IntPtr h);
}
"@
Add-Type -AssemblyName System.Drawing
$h = New-Object IntPtr[] 1; $id = New-Object IntPtr[] 1
$n = [IconEx]::PrivateExtractIcons("C:\Windows\System32\imageres.dll", 286, 256, 256, $h, $id, 1, 0)
if ($n -le 0 -or $h[0] -eq [IntPtr]::Zero) { Write-Error "Could not extract icon 286."; exit 1 }
$ico = [System.Drawing.Icon]::FromHandle($h[0])
$ico.ToBitmap().Save("$PWD\_base.png", [System.Drawing.Imaging.ImageFormat]::Png)
$ico.Dispose(); [IconEx]::DestroyIcon($h[0]) | Out-Null

# --- Composite the red "SVG" onto the blue screen ---------------------------
$font = if (Test-Path C:\Windows\Fonts\comicbd.ttf) { "C:/Windows/Fonts/comicbd.ttf" }
        else { "C:/Windows/Fonts/comic.ttf" }
& $magick _base.png -font $font -pointsize 56 -gravity center `
    -stroke white -strokewidth 4 -fill "#ee1111" -annotate +36+52 "SVG" `
    -stroke none -fill "#ee1111" -annotate +36+52 "SVG" App.png

# --- Build the multi-size ICO ----------------------------------------------
# This ImageMagick build's ICO coder emits PNG bytes, so assemble a proper ICO
# container by hand from PNG frames (Windows 7+ reads PNG-compressed frames).
$sizes = 256,128,64,48,32,16
$frames = @()
foreach ($s in $sizes) {
    $f = "_i$s.png"
    & $magick App.png -background none -resize "${s}x${s}" $f
    $frames += [pscustomobject]@{ Size = $s; File = $f; Bytes = [IO.File]::ReadAllBytes("$PWD\$f") }
}

$ms = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($ms)
$bw.Write([UInt16]0)                 # reserved
$bw.Write([UInt16]1)                 # type: 1 = icon
$bw.Write([UInt16]$frames.Count)     # image count
$offset = 6 + 16 * $frames.Count
foreach ($fr in $frames) {
    $dim = if ($fr.Size -ge 256) { 0 } else { $fr.Size }
    $bw.Write([Byte]$dim)            # width  (0 = 256)
    $bw.Write([Byte]$dim)            # height (0 = 256)
    $bw.Write([Byte]0)               # palette colours
    $bw.Write([Byte]0)               # reserved
    $bw.Write([UInt16]1)             # colour planes
    $bw.Write([UInt16]32)            # bits per pixel
    $bw.Write([UInt32]$fr.Bytes.Length)
    $bw.Write([UInt32]$offset)
    $offset += $fr.Bytes.Length
}
foreach ($fr in $frames) { $bw.Write($fr.Bytes) }
$bw.Flush()
[IO.File]::WriteAllBytes("$PWD\App.ico", $ms.ToArray())
$bw.Dispose(); $ms.Dispose()
Remove-Item ($frames.File) -ErrorAction SilentlyContinue

Remove-Item _base.png -ErrorAction SilentlyContinue
if (Test-Path App.ico) {
    $b = [IO.File]::ReadAllBytes("$PWD\App.ico")
    $valid = ($b[0] -eq 0 -and $b[1] -eq 0 -and $b[2] -eq 1 -and $b[3] -eq 0)
    $count = $b[4] + ($b[5] -shl 8)
    if ($valid) {
        Write-Host "App.ico created ($count sizes, $($b.Length) bytes)." -ForegroundColor Green
    } else {
        Write-Error "App.ico header is not a valid icon."
        exit 1
    }
} else {
    Write-Error "App.ico was not created."
    exit 1
}
