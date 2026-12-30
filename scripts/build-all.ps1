<#
.SYNOPSIS
Builds the Rust engine, connector bridge and native OBS plugin, and runs tests.

.DESCRIPTION
Requirements:
  * Rust stable (cargo/rustc)
  * Node.js 20+ and npm (for the bridge and tests)
  * CMake 3.22+, Visual Studio 2022 C++ build tools
  * Qt 6.8.x msvc2022_64 (-QtRoot)
  * OBS headers + import libraries (-ObsSdkDir and -ObsLibDir; see setup-obs-sdk.ps1)

Pass -QtRoot (or set QT_ROOT) to the Qt kit that matches the OBS Qt major/minor ABI.
#>
[CmdletBinding()]
param(
    [string]$QtRoot = "",
    [string]$ObsSdkDir = "",
    [string]$ObsLibDir = "",
    [string]$BuildDir = "",
    [switch]$SkipPlugin,
    [switch]$SkipTests,
    [switch]$SkipBridgeInstall
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

function Invoke-Checked {
    param([string]$Label, [scriptblock]$Block)
    Write-Host ""
    Write-Host "== $Label =="
    & $Block
    if ($LASTEXITCODE -ne 0) {
        throw "$Label failed with exit code $LASTEXITCODE"
    }
}

Write-Host "== Version consistency =="
& python (Join-Path $PSScriptRoot "check_versions.py")
if ($LASTEXITCODE -ne 0) { throw "Version consistency check failed." }

$engineDir = Join-Path $repoRoot "engine"
$bridgeDir = Join-Path $engineDir "connector-bridge"

Push-Location $engineDir
try {
    Invoke-Checked "Rust formatting check" { cargo fmt --all -- --check }
    Invoke-Checked "Rust release build" { cargo build --release --locked }
    if (-not $SkipTests) {
        Invoke-Checked "Rust workspace tests" { cargo test --workspace --locked }
    }
} finally { Pop-Location }

Push-Location $bridgeDir
try {
    if (-not $SkipBridgeInstall) {
        if ($SkipTests) {
            Invoke-Checked "Bridge dependency install" { npm ci --omit=dev }
        } else {
            Invoke-Checked "Bridge dependency install" { npm ci }
        }
    }
    if (-not $SkipTests) {
        Invoke-Checked "Connector bridge tests" { npm test }
    }
} finally { Pop-Location }

if ($SkipPlugin) {
    Write-Host ""
    Write-Host "Plugin build skipped (-SkipPlugin)."
    exit 0
}

if (-not $QtRoot) { $QtRoot = $env:QT_ROOT }
if (-not $ObsSdkDir) { $ObsSdkDir = $env:OBS_SDK_DIR }
if (-not $ObsLibDir) { $ObsLibDir = $env:OBS_LIB_DIR }
if (-not $BuildDir) { $BuildDir = Join-Path $repoRoot "obs-plugin\build" }
if (-not $ObsSdkDir) { $ObsSdkDir = Join-Path $BuildDir "obs-sdk\src" }
if (-not $ObsLibDir) { $ObsLibDir = Join-Path $BuildDir "obs-sdk\lib" }

if (-not $QtRoot) { throw "QtRoot is required. Pass -QtRoot <Qt 6.8.x msvc2022_64> or set QT_ROOT." }
if (-not (Test-Path $QtRoot)) { throw "QtRoot does not exist: $QtRoot" }
if (-not (Test-Path (Join-Path $ObsSdkDir "libobs\obs.h"))) {
    throw "OBS SDK headers not found at $ObsSdkDir. Run scripts\setup-obs-sdk.ps1 first."
}
if (-not (Test-Path (Join-Path $ObsLibDir "obs.lib"))) {
    throw "OBS import libraries not found at $ObsLibDir. Run scripts\setup-obs-sdk.ps1 first."
}

Invoke-Checked "Configure OBS plugin" {
    cmake -S (Join-Path $repoRoot "obs-plugin") -B $BuildDir -G "Visual Studio 17 2022" -A x64 `
        "-DCMAKE_PREFIX_PATH=$QtRoot" "-DOBS_SDK_DIR=$ObsSdkDir" "-DOBS_LIB_DIR=$ObsLibDir" `
        "-DTLD_BUILD_TESTS=ON"
}
Invoke-Checked "Build OBS plugin" { cmake --build $BuildDir --config Release --parallel }
if (-not $SkipTests) {
    Invoke-Checked "Qt plugin tests" { ctest --test-dir $BuildDir -C Release --output-on-failure }
}

$dll = Get-ChildItem -Path (Join-Path $BuildDir "out") -Recurse -Filter "tiktok-live-dock.dll" |
    Where-Object { $_.FullName -match "Release" } | Select-Object -First 1
if (-not $dll) { throw "Build finished but tiktok-live-dock.dll was not found under $BuildDir\out." }
Write-Host ""
Write-Host "Build complete."
Write-Host "  Plugin: $($dll.FullName)"
Write-Host "  Engine: $(Join-Path $engineDir 'target\release\tld-engine.exe')"
