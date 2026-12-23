param(
    [string]$Version = "3.0",
    [string]$OutputRoot = "dist"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repoRoot "build-release"
$distDir = Join-Path $repoRoot $OutputRoot
$portableDir = Join-Path $distDir "GridOverlay-Native"
$sdkOutDir = Join-Path $portableDir "SDK"
$pluginsOutDir = Join-Path $portableDir "SamplePlugins"

$vcvars = "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
$cmake = "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$ninja = "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

function New-ZipFromDirectory {
    param([string]$SourceDir, [string]$ZipPath)
    if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory($SourceDir, $ZipPath)
}

Write-Host "==> Building Overgrid v$Version (C++23 + DirectComposition + Direct2D)..." -ForegroundColor Cyan
cmd.exe /c "`"$vcvars`" && `"$cmake`" -S `"$repoRoot`" -B `"$buildDir`" -G Ninja -DCMAKE_MAKE_PROGRAM=`"$ninja`" -DCMAKE_BUILD_TYPE=Release && `"$cmake`" --build `"$buildDir`" --parallel"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "==> Staging portable directory: $portableDir" -ForegroundColor Cyan
if (Test-Path $portableDir) { Remove-Item $portableDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $portableDir, $sdkOutDir, $pluginsOutDir | Out-Null

Copy-Item (Join-Path $buildDir "GridOverlay.exe") $portableDir -Force
Copy-Item (Join-Path $repoRoot "sdk\overgrid_plugin_sdk.h") $sdkOutDir -Force

# 1. Zero-Code Theme Pack
Write-Host "==> Packaging demo.cyber-rose-theme.goplugin..." -ForegroundColor Cyan
New-ZipFromDirectory `
    -SourceDir (Join-Path $repoRoot "plugins\cyber-rose-theme") `
    -ZipPath (Join-Path $pluginsOutDir "demo.cyber-rose-theme.goplugin")

# 2. Native Aspect Clock plugin
Write-Host "==> Packaging demo.aspect-clock.goplugin..." -ForegroundColor Cyan
$stage1 = Join-Path $env:TEMP ("og_native_clock_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $stage1 | Out-Null
try {
    Copy-Item (Join-Path $buildDir "overgrid_aspect_clock.dll") $stage1
    Copy-Item (Join-Path $repoRoot "plugins\aspect_clock\plugin.json") $stage1
    New-ZipFromDirectory -SourceDir $stage1 -ZipPath (Join-Path $pluginsOutDir "demo.aspect-clock.goplugin")
} finally {
    Remove-Item $stage1 -Recurse -Force -ErrorAction SilentlyContinue
}

# 3. Native YtMusic Lite plugin
Write-Host "==> Packaging ytmusic.lite.goplugin..." -ForegroundColor Cyan
$stage2 = Join-Path $env:TEMP ("og_native_ytm_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $stage2 | Out-Null
try {
    Copy-Item (Join-Path $buildDir "overgrid_ytmusic_lite.dll") $stage2
    Copy-Item (Join-Path $repoRoot "plugins\ytmusic_lite\plugin.json") $stage2
    New-ZipFromDirectory -SourceDir $stage2 -ZipPath (Join-Path $pluginsOutDir "ytmusic.lite.goplugin")
} finally {
    Remove-Item $stage2 -Recurse -Force -ErrorAction SilentlyContinue
}

Copy-Item (Join-Path $repoRoot "README.md") (Join-Path $portableDir "README.txt") -Force

$zipName = "GridOverlay-v$Version-Native-win-x64.zip"
$zipPath = Join-Path $distDir $zipName
Write-Host "==> Creating portable archive: $zipPath" -ForegroundColor Cyan
New-ZipFromDirectory -SourceDir $portableDir -ZipPath $zipPath

$sizeKB = [math]::Round((Get-Item $zipPath).Length / 1KB, 1)
Write-Host "Done! Portable Native v$Version archive created: $zipPath ($sizeKB KB)" -ForegroundColor Green
