# add_magick.ps1 - build a slim, portable ImageMagick bundle for Img-Viewer.
#
# Copies only the parts of an installed ImageMagick needed to rasterise SVG
# (via the librsvg delegate) and to convert to the common raster formats, into
# a ".\magick" folder beside Img-Viewer.exe. The app finds it automatically.
#
# Usage:   pwsh -File .\add_magick.ps1
#          pwsh -File .\add_magick.ps1 -Source "C:\Program Files\ImageMagick-7.1.2-Q16-HDRI"

param(
    [string]$Source = "",
    [string]$Dest   = ".\magick"
)

$ErrorActionPreference = "Stop"

function Say($m, $c = "Gray") { Write-Host $m -ForegroundColor $c }

Say "=== Building slim ImageMagick bundle for Img-Viewer ===" Cyan

# --- Locate the source install --------------------------------------------
if (-not $Source) {
    $cmd = Get-Command magick -ErrorAction SilentlyContinue
    if ($cmd) {
        $Source = Split-Path $cmd.Source
    } else {
        $guess = Get-ChildItem "C:\Program Files\ImageMagick-*" -Directory -ErrorAction SilentlyContinue |
                 Select-Object -First 1
        if ($guess) { $Source = $guess.FullName }
    }
}
if (-not $Source -or -not (Test-Path (Join-Path $Source "magick.exe"))) {
    Write-Error "Could not find an ImageMagick install. Pass -Source <folder containing magick.exe>."
    exit 1
}
Say "Source: $Source" Yellow

# --- Fresh destination -----------------------------------------------------
if (Test-Path $Dest) { Remove-Item $Dest -Recurse -Force }
New-Item -ItemType Directory -Path $Dest | Out-Null
New-Item -ItemType Directory -Path (Join-Path $Dest "modules\coders")  | Out-Null
New-Item -ItemType Directory -Path (Join-Path $Dest "modules\filters") | Out-Null

# --- What to keep ----------------------------------------------------------
# Core engine + VC runtime (magick.exe is MSVC-built and needs these).
$coreDll = @(
    "CORE_RL_MagickCore_.dll","CORE_RL_MagickWand_.dll",
    "CORE_RL_zlib_.dll","CORE_RL_zip_.dll","CORE_RL_bzip2_.dll",
    "CORE_RL_lzma_.dll","CORE_RL_brotli_.dll","CORE_RL_lcms_.dll",
    # SVG (librsvg) delegate chain + text
    "CORE_RL_rsvg_.dll","CORE_RL_cairo_.dll","CORE_RL_croco_.dll",
    "CORE_RL_glib_.dll","CORE_RL_pango_.dll","CORE_RL_gdk-pixbuf_.dll",
    "CORE_RL_fribidi_.dll","CORE_RL_harfbuzz_.dll","CORE_RL_freetype_.dll",
    "CORE_RL_raqm_.dll","CORE_RL_xml_.dll",
    # Common raster output formats
    "CORE_RL_png_.dll","CORE_RL_jpeg-turbo_.dll","CORE_RL_webp_.dll",
    "CORE_RL_tiff_.dll"
)
# VC++ runtime that the MSVC-built magick needs (mfc140u.dll deliberately dropped).
$vcDll = @(
    "vcruntime140.dll","vcruntime140_1.dll","vcruntime140_threads.dll",
    "msvcp140.dll","msvcp140_1.dll","msvcp140_2.dll",
    "msvcp140_atomic_wait.dll","msvcp140_codecvt_ids.dll","vcomp140.dll"
)
# Modular coders to keep (SVG in; common formats in/out; PSD for GIMP).
$coders = @(
    "svg","msvg","png","jpeg","webp","tiff","bmp","gif","dib",
    "psd","tga","pcx","miff",
    "mvg","gradient","pnm","xc","null","info","label","caption","text","txt"
)
# Config the engine reads at startup.
$xml = @(
    "colors.xml","configure.xml","delegates.xml","english.xml","locale.xml",
    "log.xml","magic.xml","mime.xml","policy.xml","quantization-table.xml",
    "thresholds.xml","type.xml","type-ghostscript.xml","coder.xml",
    "type-apple.xml","type-dejavu.xml","type-urw-base35.xml","type-windows.xml"
)
$licenses = @("License.txt","NOTICE.txt")

# --- Copy ------------------------------------------------------------------
Copy-Item (Join-Path $Source "magick.exe") $Dest

$copied = 0
foreach ($f in ($coreDll + $vcDll + $xml + $licenses)) {
    $src = Join-Path $Source $f
    if (Test-Path $src) { Copy-Item $src $Dest; $copied++ }
}
Say "Copied $copied core/runtime/config files." Green

$srcCoders = Join-Path $Source "modules\coders"
$cc = 0
foreach ($c in $coders) {
    $src = Join-Path $srcCoders ("IM_MOD_RL_{0}_.dll" -f $c)
    if (Test-Path $src) { Copy-Item $src (Join-Path $Dest "modules\coders"); $cc++ }
}
Say "Copied $cc coder modules." Green

# --- Third-party license notice -------------------------------------------
$thirdParty = @"
Img-Viewer bundles a slim copy of ImageMagick to rasterise and convert SVG files.
Img-Viewer itself only *invokes* magick.exe as a separate process; it does not link
these libraries.

ImageMagick
  License: the ImageMagick License (an Apache-2.0 derivative).
  See License.txt and NOTICE.txt in this folder. Source: https://imagemagick.org

Bundled delegate libraries (each under its own license, redistributed as
separate, replaceable DLLs):

  librsvg (CORE_RL_rsvg_)        LGPL-2.1+   https://gitlab.gnome.org/GNOME/librsvg
  cairo   (CORE_RL_cairo_)       LGPL-2.1 / MPL-1.1  https://www.cairographics.org
  GLib    (CORE_RL_glib_)        LGPL-2.1+   https://gitlab.gnome.org/GNOME/glib
  Pango   (CORE_RL_pango_)       LGPL-2.1+   https://gitlab.gnome.org/GNOME/pango
  gdk-pixbuf (CORE_RL_gdk-pixbuf_) LGPL-2.1+ https://gitlab.gnome.org/GNOME/gdk-pixbuf
  libcroco (CORE_RL_croco_)      LGPL-2.1+   https://gitlab.gnome.org/Archive/libcroco
  FriBidi (CORE_RL_fribidi_)     LGPL-2.1+   https://github.com/fribidi/fribidi
  HarfBuzz (CORE_RL_harfbuzz_)   MIT         https://harfbuzz.github.io
  FreeType (CORE_RL_freetype_)   FTL / GPLv2 https://freetype.org
  libraqm (CORE_RL_raqm_)        MIT         https://github.com/HOST-Oman/libraqm
  libxml2 (CORE_RL_xml_)         MIT         https://gitlab.gnome.org/GNOME/libxml2
  lcms2   (CORE_RL_lcms_)        MIT         https://littlecms.com
  libpng  (CORE_RL_png_)         libpng      http://www.libpng.org
  libjpeg-turbo (CORE_RL_jpeg-turbo_) BSD/IJG https://libjpeg-turbo.org
  libwebp (CORE_RL_webp_)        BSD         https://developers.google.com/speed/webp
  libtiff (CORE_RL_tiff_)        libtiff/BSD http://www.libtiff.org
  zlib/zip/bzip2/lzma/brotli     permissive  (compression support)

Microsoft Visual C++ Runtime (vcruntime140*.dll, msvcp140*.dll, vcomp140.dll)
  Redistributable under Microsoft's Visual C++ redistributable terms; required
  by the MSVC-built magick.exe.
"@
Set-Content -Path (Join-Path $Dest "THIRD-PARTY-LICENSES.txt") -Value $thirdParty -Encoding utf8

# --- Smoke test the bundle -------------------------------------------------
Say "Testing the bundle..." Yellow
$env:MAGICK_HOME               = (Resolve-Path $Dest).Path
$env:MAGICK_CONFIGURE_PATH     = (Resolve-Path $Dest).Path
$env:MAGICK_CODER_MODULE_PATH  = (Join-Path (Resolve-Path $Dest).Path "modules\coders")
$env:MAGICK_FILTER_MODULE_PATH = (Join-Path (Resolve-Path $Dest).Path "modules\filters")

$testSvg = Join-Path $Dest "_selftest.svg"
$testPng = Join-Path $Dest "_selftest.png"
@'
<svg xmlns="http://www.w3.org/2000/svg" width="220" height="90">
  <rect width="220" height="90" fill="#4b8"/>
  <circle cx="45" cy="45" r="28" fill="#e33"/>
  <text x="90" y="54" font-family="Arial" font-size="26" fill="white">Img-Viewer</text>
</svg>
'@ | Set-Content $testSvg -Encoding utf8

& (Join-Path $Dest "magick.exe") $testSvg -background none $testPng 2>&1 | Out-Null
if (Test-Path $testPng) {
    $info = & (Join-Path $Dest "magick.exe") identify $testPng 2>&1
    Say "OK - bundle renders SVG (incl. text): $info" Green
    Remove-Item $testSvg, $testPng -Force
} else {
    Write-Error "Bundle self-test FAILED - the slim set is missing a dependency."
    exit 1
}

$size = "{0:N1} MB" -f ((Get-ChildItem $Dest -Recurse -File | Measure-Object Length -Sum).Sum / 1MB)
Say "=== Done. Slim bundle at '$Dest' ($size) ===" Cyan
