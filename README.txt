================================================================================

    Img-Viewer  —  a small, portable SVG viewer for Windows

================================================================================


  ABOUT
  ─────────────────────────────────────────────────────────────────────────────

  Img-Viewer is a lightweight, single-file Windows viewer for SVG images. It was
  built to quickly open an SVG, look at exactly how it renders, and convert it
  to other image formats — handy for reviewing artwork and reporting on subtle
  visual changes.

  It renders with ImageMagick's librsvg engine when the bundled "magick" folder
  is present (full SVG fidelity, including text and CSS), and falls back to a
  built-in nanosvg rasteriser so it can still open files with nothing else
  installed.

  The program is fully self-contained: Img-Viewer.exe is statically linked and
  depends only on standard Windows system libraries — no MinGW runtime, no
  Visual C++ redistributable, no installer. Copy it (and the optional "magick"
  folder) anywhere and run it.


  QUICK START
  ─────────────────────────────────────────────────────────────────────────────

    •  Double-click Img-Viewer.exe, then press "Open" — or drag an .svg / .svgz
       file onto the window.
    •  Or launch from a command line / shortcut with a file:

           Img-Viewer.exe  drawing.svg


  USAGE
  ─────────────────────────────────────────────────────────────────────────────

  Toolbar (buttons wrap onto more rows automatically as the window narrows):

      Open .......... Open an SVG / SVGZ file.
      Reload ........ Re-read the current file from disk (also F5).
      Zoom − ........ Zoom out.
      Zoom + ........ Zoom in.
      Fit ........... Scale the image to fit the window.
      1:1 ........... Show at actual size (100%).
      Bg ............ Cycle the backdrop: None → White → Chequer.
      Convert ▾ ..... Drop-down: convert the file to another format. The new
                      file is written to the current folder (.\) and a pop-up
                      confirms its name and location.
      Save As… ...... Convert and save with a file dialog (PNG, JPEG, WebP,
                      BMP, GIF, TIFF).
      Auto .......... Toggle automatic reload (On by default).
      Exit .......... Close Img-Viewer.

  Mouse:

      Wheel ......... Zoom in / out around the pointer.
      Left-drag ..... Pan the image.

  Keyboard:

      Ctrl + O ...... Open
      F5 ............ Reload
      Ctrl + +  /  Ctrl + −   Zoom in / out
      Ctrl + 0 ...... Actual size (1:1)

  Live auto-reload:

      While "Auto" is on, Img-Viewer watches the open file and re-renders within a
      fraction of a second whenever it changes on disk — edit the SVG in another
      program and watch the result update instantly, keeping your zoom and pan.

  Convert formats:

      PNG · JPG · JPEG · WEBP · GIF · BMP · TIFF · TIF · PSD · TGA · PCX · MIFF
      · PPM · PGM · PBM · PNM · DIB

      Transparency is kept where the format supports it; opaque formats are
      flattened onto white. PSD is included so the result opens directly in
      GIMP (ImageMagick cannot write GIMP's own .xcf).


  THE PORTABLE ImageMagick BUNDLE
  ─────────────────────────────────────────────────────────────────────────────

  High-fidelity rendering and all conversion features use ImageMagick. To make
  the app work "on the go", a slim, portable copy of ImageMagick lives in a
  "magick" folder next to Img-Viewer.exe. To (re)create it from an installed
  ImageMagick:

           pwsh -File add_magick.ps1

  If the "magick" folder is absent, Img-Viewer still opens and displays SVGs using
  the built-in nanosvg fallback; only the Convert / Save-As features are
  disabled.

  Licensing of the bundled components is documented in
  magick\THIRD-PARTY-LICENSES.txt. Img-Viewer only invokes magick.exe as a separate
  process; it does not link ImageMagick's libraries.


  BUILDING
  ─────────────────────────────────────────────────────────────────────────────

  Requirements: MinGW-w64 (g++, windres). Just run:

           makeit.bat

  Build output is written to makeit.log. The result is a static, portable
  Img-Viewer.exe.


  LICENSE
  ─────────────────────────────────────────────────────────────────────────────

  Img-Viewer — Copyleft (ↄ) Nalle Berg, 2026.

  This program is free software: you can redistribute it and/or modify it under
  the terms of the GNU General Public License, version 2 ONLY (GPLv2), as
  published by the Free Software Foundation.

  This program is distributed in the hope that it will be useful, but WITHOUT
  ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
  FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

  Full licence text (GPL version 2, only):

           https://www.gnu.org/licenses/old-licenses/gpl-2.0.html


  CREDITS
  ─────────────────────────────────────────────────────────────────────────────

  •  nanosvg — a simple, header-only SVG parser and rasteriser.
     Mikko Mononen. zlib licence.
     https://github.com/memononen/nanosvg

  •  ImageMagick — SVG rendering (via the librsvg delegate) and format
     conversion. The ImageMagick License (an Apache-2.0 derivative).
     https://imagemagick.org

  •  librsvg and its stack (cairo, GLib, Pango, gdk-pixbuf, libcroco, FriBidi,
     HarfBuzz, FreeType, libraqm, libxml2, lcms2) plus the image-format
     libraries (libpng, libjpeg-turbo, libwebp, libtiff, zlib and others) — the
     engine behind Img-Viewer's rendering and conversion. See
     magick\THIRD-PARTY-LICENSES.txt for the individual licences.

  •  Built with MinGW-w64 (GCC) and the Win32 API + GDI+.


================================================================================
