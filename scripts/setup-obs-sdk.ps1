<#
.SYNOPSIS
Prepares OBS Studio headers and MSVC import libraries for building the plugin.

.DESCRIPTION
OBS Studio ships DLLs but no headers or import libraries on Windows.
This script:
  1. Finds the installed OBS version (or uses -SourceRef).
  2. Downloads the matching OBS source archive from GitHub (or reuses -SourceDir).
  3. Copies the public headers into <OutDir>\src.
  4. Generates obs.lib and obs-frontend-api.lib into <OutDir>\lib with
     scripts\gen-obs-import-libs.ps1.

The resulting folders are picked up automatically by obs-plugin\CMakeLists.txt
when OutDir is obs-plugin\build\obs-sdk (the default).
#>
[CmdletBinding()]
param(
    [string]$ObsRoot = "C:\Program Files\obs-studio",
    [string]$OutDir = "",
    [string]$SourceRef = "",
    [string]$SourceDir = "",
    [string]$CacheDir = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

if (-not $OutDir) {
    $OutDir = Join-Path $repoRoot "obs-plugin\build\obs-sdk"
}
if (-not $CacheDir) {
    $CacheDir = Join-Path $env:TEMP "tld-obs-sdk-cache"
}
New-Item -ItemType Directory -Force -Path $OutDir, $CacheDir | Out-Null

$obsExe = Join-Path $ObsRoot "bin\64bit\obs64.exe"
if (-not (Test-Path $obsExe)) {
    throw "OBS Studio was not found at $ObsRoot. Pass -ObsRoot pointing to the OBS installation folder."
}
if (-not $SourceRef) {
    $SourceRef = (Get-Item $obsExe).VersionInfo.ProductVersion.Split(' ')[0]
}
Write-Host "Using OBS source ref: $SourceRef"

$srcOut = Join-Path $OutDir "src"
if ($SourceDir) {
    $extracted = $SourceDir
} else {
    $archiveName = "obs-studio-$SourceRef.zip"
    $archivePath = Join-Path $CacheDir $archiveName
    if (-not (Test-Path $archivePath)) {
        $url = "https://github.com/obsproject/obs-studio/archive/refs/tags/$SourceRef.zip"
        Write-Host "Downloading $url"
        & curl.exe -fL --retry 3 -o $archivePath $url
        if ($LASTEXITCODE -ne 0) { throw "Failed to download OBS source archive." }
    }
    $extractRoot = Join-Path $CacheDir ("src-" + ($SourceRef -replace '[^0-9A-Za-z._-]', '_'))
    if (-not (Test-Path (Join-Path $extractRoot "libobs\obs.h"))) {
        if (Test-Path $extractRoot) { Remove-Item -Recurse -Force $extractRoot }
        New-Item -ItemType Directory -Force -Path $extractRoot | Out-Null
        Write-Host "Extracting OBS source headers..."
        & tar.exe -xf $archivePath -C $extractRoot
        if ($LASTEXITCODE -ne 0) { throw "Failed to extract $archivePath" }
    }
    $candidate = Get-ChildItem -Path $extractRoot -Directory | Where-Object {
        Test-Path (Join-Path $_.FullName "libobs\obs.h")
    } | Select-Object -First 1
    if (-not $candidate) { throw "OBS source archive did not contain libobs\obs.h" }
    $extracted = $candidate.FullName
}

if (-not (Test-Path (Join-Path $extracted "libobs\obs.h"))) {
    throw "SourceDir does not contain libobs\obs.h: $extracted"
}
if (-not (Test-Path (Join-Path $extracted "frontend\api\obs-frontend-api.h"))) {
    throw "SourceDir does not contain frontend\api\obs-frontend-api.h: $extracted"
}

if (Test-Path $srcOut) { Remove-Item -Recurse -Force $srcOut }
New-Item -ItemType Directory -Force -Path $srcOut | Out-Null
Copy-Item -Recurse -Force (Join-Path $extracted "libobs") (Join-Path $srcOut "libobs")
New-Item -ItemType Directory -Force -Path (Join-Path $srcOut "frontend\api") | Out-Null
Copy-Item -Force (Join-Path $extracted "frontend\api\obs-frontend-api.h") (Join-Path $srcOut "frontend\api\obs-frontend-api.h")

$libOut = Join-Path $OutDir "lib"
$genScript = Join-Path $repoRoot "scripts\gen-obs-import-libs.ps1"
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $genScript -ObsRoot $ObsRoot -OutDir $libOut
if ($LASTEXITCODE -ne 0) { throw "Import library generation failed." }

Write-Host ""
Write-Host "OBS SDK ready."
Write-Host "  OBS_SDK_DIR=$srcOut"
Write-Host "  OBS_LIB_DIR=$libOut"
