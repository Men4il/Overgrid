param(
    [string]$Version = "2.5",
    [string]$Configuration = "Release",
    [string]$OutputRoot = "dist"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repoRoot = Split-Path -Parent $PSScriptRoot
$distDir = Join-Path $repoRoot $OutputRoot
$portableDir = Join-Path $distDir "GridOverlay"
$sdkOutDir = Join-Path $portableDir "SDK"
$pluginsOutDir = Join-Path $portableDir "SamplePlugins"

function New-ZipFromDirectory {
    param([string]$SourceDir, [string]$ZipPath)
    if (Test-Path $ZipPath) { Remove-Item $ZipPath -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory($SourceDir, $ZipPath)
}

Write-Host "==> Cleaning output directory: $portableDir" -ForegroundColor Cyan
if (Test-Path $portableDir) { Remove-Item $portableDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $portableDir, $sdkOutDir, $pluginsOutDir | Out-Null

Write-Host "==> Publishing GridOverlay (win-x64 self-contained single-file)..." -ForegroundColor Cyan
dotnet publish (Join-Path $repoRoot "src\GridOverlay\GridOverlay.csproj") `
    -c $Configuration `
    -r win-x64 `
    --self-contained true `
    -p:PublishSingleFile=true `
    -p:IncludeNativeLibrariesForSelfExtract=true `
    -p:EnableCompressionInSingleFile=true `
    -p:DebugType=none `
    -o $portableDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "==> Copying Plugin SDK..." -ForegroundColor Cyan
dotnet build (Join-Path $repoRoot "src\GridOverlay.PluginSdk\GridOverlay.PluginSdk.csproj") -c $Configuration
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Copy-Item (Join-Path $repoRoot "src\GridOverlay.PluginSdk\bin\$Configuration\net9.0-windows\GridOverlay.PluginSdk.dll") $sdkOutDir -Force

Write-Host "==> Packaging demo.cyber-rose-theme.goplugin..." -ForegroundColor Cyan
New-ZipFromDirectory `
    -SourceDir (Join-Path $repoRoot "plugins\cyber-rose-theme") `
    -ZipPath (Join-Path $pluginsOutDir "demo.cyber-rose-theme.goplugin")

Write-Host "==> Building and packaging demo.aspect-clock.goplugin..." -ForegroundColor Cyan
$sampleProj = Join-Path $repoRoot "plugins\GridOverlay.SamplePlugin\GridOverlay.SamplePlugin.csproj"
dotnet build $sampleProj -c $Configuration
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$sampleOut = Join-Path $repoRoot "plugins\GridOverlay.SamplePlugin\bin\$Configuration\net9.0-windows"
$sampleStage = Join-Path $env:TEMP ("overgrid_sample_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $sampleStage | Out-Null
try {
    Copy-Item (Join-Path $sampleOut "GridOverlay.SamplePlugin.dll") $sampleStage
    Copy-Item (Join-Path $sampleOut "plugin.json") $sampleStage
    New-ZipFromDirectory -SourceDir $sampleStage -ZipPath (Join-Path $pluginsOutDir "demo.aspect-clock.goplugin")
} finally {
    Remove-Item $sampleStage -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host "==> Building and packaging ytmusic.player.goplugin..." -ForegroundColor Cyan
$ytProj = Join-Path $repoRoot "plugins\GridOverlay.YtMusicPlugin\GridOverlay.YtMusicPlugin.csproj"
dotnet build $ytProj -c $Configuration
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$ytOut = Join-Path $repoRoot "plugins\GridOverlay.YtMusicPlugin\bin\$Configuration\net9.0-windows"
$ytStage = Join-Path $env:TEMP ("overgrid_ytmusic_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $ytStage | Out-Null
try {
    $ytItems = @(
        "GridOverlay.YtMusicPlugin.dll",
        "GridOverlay.YtMusicPlugin.deps.json",
        "GridOverlay.YtMusicPlugin.runtimeconfig.json",
        "plugin.json",
        "Microsoft.Web.WebView2.Core.dll",
        "Microsoft.Web.WebView2.WinForms.dll",
        "Microsoft.Web.WebView2.Wpf.dll"
    )
    foreach ($f in $ytItems) {
        $fp = Join-Path $ytOut $f
        if (Test-Path $fp) { Copy-Item $fp $ytStage }
    }
    $runtimesSrc = Join-Path $ytOut "runtimes"
    if (Test-Path $runtimesSrc) {
        Copy-Item $runtimesSrc (Join-Path $ytStage "runtimes") -Recurse
    }
    New-ZipFromDirectory -SourceDir $ytStage -ZipPath (Join-Path $pluginsOutDir "ytmusic.player.goplugin")
} finally {
    Remove-Item $ytStage -Recurse -Force -ErrorAction SilentlyContinue
}

Copy-Item (Join-Path $repoRoot "README.md") (Join-Path $portableDir "README.txt") -Force

$zipName = "GridOverlay-v$Version-Portable-win-x64.zip"
$zipPath = Join-Path $distDir $zipName
Write-Host "==> Creating portable archive: $zipPath" -ForegroundColor Cyan
New-ZipFromDirectory -SourceDir $portableDir -ZipPath $zipPath

Write-Host "Done! Portable build created at: $zipPath" -ForegroundColor Green
