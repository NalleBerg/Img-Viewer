$ErrorActionPreference = "Continue"

function Line($k, $v) { "{0,-14} {1}" -f ($k + ":"), $v }

Write-Host "=== Installed toolchain ==="

$gxx = "C:\mingw64\bin\g++.exe"
if (Test-Path $gxx) {
    Line "g++" ((& $gxx --version 2>&1 | Select-Object -First 1) -join "")
} else {
    Line "g++" "not found at $gxx"
}

$wr = "C:\mingw64\bin\windres.exe"
if (Test-Path $wr) {
    Line "windres" ((& $wr --version 2>&1 | Select-Object -First 1) -join "")
} else {
    $c = Get-Command windres -ErrorAction SilentlyContinue
    if ($c) { Line "windres" ((& $c.Source --version 2>&1 | Select-Object -First 5) -join " ") }
    else    { Line "windres" "not found" }
}

$mgk = ".\magick\magick.exe"
if (Test-Path $mgk) {
    Line "magick" ((& $mgk -version 2>&1 | Select-Object -First 1) -join "")
} else {
    Line "magick" "bundled magick.exe not found"
}

foreach ($t in @("python", "py", "openscad", "pwsh", "git")) {
    $c = Get-Command $t -ErrorAction SilentlyContinue
    if ($c) { Line $t $c.Source } else { Line $t "not found" }
}

Write-Host ""
Write-Host "=== Latest upstream ==="

function Latest($name, $url) {
    try {
        $r = Invoke-RestMethod -Uri $url -Headers @{ "User-Agent" = "Img-Viewer" } -TimeoutSec 20
        Line $name $r.tag_name
    } catch {
        Line $name ("check failed: " + $_.Exception.Message)
    }
}

Latest "imagemagick" "https://api.github.com/repos/ImageMagick/ImageMagick/releases/latest"
Latest "resvg" "https://api.github.com/repos/linebender/resvg/releases/latest"
Latest "mingw-builds" "https://api.github.com/repos/niXman/mingw-builds-binaries/releases/latest"

try {
    $c = Invoke-RestMethod -Uri "https://api.github.com/repos/memononen/nanosvg/commits?per_page=1" -Headers @{ "User-Agent" = "Img-Viewer" } -TimeoutSec 20
    Line "nanosvg" ("last commit " + $c[0].sha.Substring(0, 7) + " on " + $c[0].commit.author.date)
} catch {
    Line "nanosvg" ("check failed: " + $_.Exception.Message)
}

Remove-Item -Force $PSCommandPath -ErrorAction SilentlyContinue
