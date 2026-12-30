<#
.SYNOPSIS
Assembles the release payload, portable zip and auto-update zip into dist\.

.DESCRIPTION
Expects previously built release binaries:
  * engine\target\release\tld-engine.exe and tld-updater.exe
  * obs-plugin plugin build containing tiktok-live-dock.dll (-PluginDll)
  * engine\connector-bridge dependencies (npm ci --omit=dev is run here)
  * Node.js runtime obtained with fetch-node-runtime.ps1 (-NodeRuntimeDir)
#>
[CmdletBinding()]
param(
    [string]$Version = "",
    [string]$PluginDll = "",
    [string]$PluginBuildDir = "",
    [string]$NodeRuntimeDir = "",
    [string]$OutDir = "",
    [string]$NodeVersion = "22.24.0",
    [switch]$SkipBridgeInstall
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $Version) { $Version = (Get-Content (Join-Path $repoRoot "VERSION") -Raw).Trim() }
if (-not $OutDir) { $OutDir = Join-Path $repoRoot "dist" }
if (-not $PluginBuildDir) { $PluginBuildDir = Join-Path $repoRoot "obs-plugin\build" }

if (-not $PluginDll) {
    $found = Get-ChildItem -Path (Join-Path $PluginBuildDir "out") -Recurse -Filter "tiktok-live-dock.dll" -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match "Release" } | Select-Object -First 1
    if ($found) { $PluginDll = $found.FullName }
}
if (-not $PluginDll -or -not (Test-Path $PluginDll)) {
    throw "Plugin DLL not found. Build the plugin first or pass -PluginDll."
}

$engineRelease = Join-Path $repoRoot "engine\target\release"
foreach ($name in @("tld-engine.exe", "tld-updater.exe")) {
    if (-not (Test-Path (Join-Path $engineRelease $name))) {
        throw "Missing $name. Run 'cargo build --release --locked' in engine\ first."
    }
}

if (-not $NodeRuntimeDir) { $NodeRuntimeDir = Join-Path $env:TEMP "tld-node-runtime-out" }
if (-not (Test-Path (Join-Path $NodeRuntimeDir "node.exe"))) {
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot "fetch-node-runtime.ps1") `
        -Version $NodeVersion -OutDir $NodeRuntimeDir
    if ($LASTEXITCODE -ne 0) { throw "Could not prepare the bundled Node.js runtime." }
}

$bridgeDir = Join-Path $repoRoot "engine\connector-bridge"
if (-not $SkipBridgeInstall) {
    Write-Host "== Installing production bridge dependencies =="
    Push-Location $bridgeDir
    try {
        & npm ci --omit=dev
        if ($LASTEXITCODE -ne 0) { throw "npm ci --omit=dev failed." }
    } finally { Pop-Location }
}
if (-not (Test-Path (Join-Path $bridgeDir "node_modules\tiktok-live-connector\package.json"))) {
    throw "Bridge production dependencies are missing. Run npm ci --omit=dev in engine\connector-bridge."
}

if (Test-Path $OutDir) { Remove-Item -Recurse -Force $OutDir }
$payload = Join-Path $OutDir "payload"
$pluginDir = Join-Path $payload "obs-plugins\64bit"
$dataDir = Join-Path $payload "plugin-data"
$engineDir = Join-Path $dataDir "engine"
$bridgeOut = Join-Path $engineDir "connector-bridge"
$licensesOut = Join-Path $dataDir "licenses"
$soundsOut = Join-Path $dataDir "sounds"
$nodeOut = Join-Path $engineDir "node"
New-Item -ItemType Directory -Force -Path $pluginDir, $bridgeOut, $licensesOut, $soundsOut, $nodeOut | Out-Null

Copy-Item -Force $PluginDll (Join-Path $pluginDir "tiktok-live-dock.dll")
Copy-Item -Force (Join-Path $engineRelease "tld-engine.exe") (Join-Path $engineDir "tld-engine.exe")
Copy-Item -Force (Join-Path $engineRelease "tld-updater.exe") (Join-Path $engineDir "tld-updater.exe")
Copy-Item -Force (Join-Path $NodeRuntimeDir "node.exe") (Join-Path $nodeOut "node.exe")
Copy-Item -Force (Join-Path $NodeRuntimeDir "LICENSE") (Join-Path $nodeOut "LICENSE")

# Bridge: script, manifests and production node_modules.
Copy-Item -Force (Join-Path $bridgeDir "bridge.mjs") $bridgeOut
Copy-Item -Force (Join-Path $bridgeDir "package.json") $bridgeOut
Copy-Item -Force (Join-Path $bridgeDir "package-lock.json") $bridgeOut
Copy-Item -Recurse -Force (Join-Path $bridgeDir "node_modules") (Join-Path $bridgeOut "node_modules")

Copy-Item -Force (Join-Path $repoRoot "assets\sounds\*.wav") $soundsOut
Copy-Item -Force (Join-Path $repoRoot "LICENSE") (Join-Path $licensesOut "TikTok-LIVE-Dock-ISC.txt")
Copy-Item -Force (Join-Path $repoRoot "THIRD_PARTY_NOTICES.md") (Join-Path $licensesOut "THIRD_PARTY_NOTICES.md")
Copy-Item -Force (Join-Path $bridgeDir "node_modules\tiktok-live-connector\LICENSE") `
    (Join-Path $licensesOut "tiktok-live-connector-AGPL-3.0.txt")
Copy-Item -Force (Join-Path $nodeOut "LICENSE") (Join-Path $licensesOut "Node.js-LICENSE.txt")
Copy-Item -Force (Join-Path $repoRoot "assets\icons\tiktok-live-dock.ico") $dataDir
Set-Content -Path (Join-Path $dataDir "version") -Value "$Version" -Encoding Ascii

# Additional dependency license files, when shipped by their packages.
$extraLicenses = @(
    @{ Name = "tiktok-live-connector"; File = "LICENSE"; Out = "tiktok-live-connector-AGPL-3.0.txt" },
    @{ Name = "ws"; File = "LICENSE"; Out = "ws-LICENSE.txt" },
    @{ Name = "protobufjs"; File = "LICENSE"; Out = "protobufjs-LICENSE.txt" }
)
foreach ($item in $extraLicenses) {
    $src = Join-Path $bridgeDir ("node_modules\" + $item.Name + "\" + $item.File)
    if (Test-Path $src) {
        Copy-Item -Force $src (Join-Path $licensesOut $item.Out)
    }
}

# Collect license/notice files from every installed production npm package
# into licenses/npm/<package>/. Some packages ship no license file; those are
# called out in THIRD_PARTY_NOTICES.md and docs/LICENSING.md.
$npmLicenses = Join-Path $licensesOut "npm"
New-Item -ItemType Directory -Force -Path $npmLicenses | Out-Null
$nodeModules = Join-Path $bridgeDir "node_modules"
$npmPackageDirs = @()
Get-ChildItem -Path $nodeModules -Directory -ErrorAction SilentlyContinue | ForEach-Object {
    if ($_.Name -eq ".bin") { return }
    if ($_.Name.StartsWith("@")) {
        Get-ChildItem -Path $_.FullName -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            $npmPackageDirs += [pscustomobject]@{ Name = ($_.Parent.Name + "-" + $_.Name); Path = $_.FullName }
        }
    } else {
        $npmPackageDirs += [pscustomobject]@{ Name = $_.Name; Path = $_.FullName }
    }
}
$npmLicensesCopied = 0
foreach ($pkg in $npmPackageDirs) {
    $dest = Join-Path $npmLicenses $pkg.Name
    Get-ChildItem -Path $pkg.Path -File -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -match "^(LICEN[CS]E|COPYING|NOTICE)"
    } | ForEach-Object {
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        Copy-Item -Force $_.FullName (Join-Path $dest $_.Name)
        $npmLicensesCopied++
    }
}
Write-Host "Collected $npmLicensesCopied npm license/notice files from $($npmPackageDirs.Count) packages."

# Portable zip includes everything, ready to run.
$portableStage = Join-Path $OutDir "portable-stage"
Copy-Item -Recurse -Force $payload $portableStage
Copy-Item -Force (Join-Path $repoRoot "THIRD_PARTY_NOTICES.md") $portableStage
Set-Content -Path (Join-Path $portableStage "README.txt") -Encoding Ascii -Value @"
TikTok LIVE Dock $Version - portable files

OBS plugin:  obs-plugins\64bit\tiktok-live-dock.dll
Backend:     plugin-data\engine\tld-engine.exe
Bundled runtime: plugin-data\engine\node\node.exe

Run scripts\install-plugin.ps1 from the repository, or use the NSIS installer,
for a supported installation. A portable (non-admin) install into a copy of
OBS uses:
  scripts\install-plugin.ps1 -ObsRoot <obs folder> -Portable
The plugin then lives under <obs folder>\obs-plugins\64bit\tiktok-live-dock.
"@
$portableZip = Join-Path $OutDir ("tiktok-live-dock-" + $Version + "-win64-portable.zip")
& python (Join-Path $PSScriptRoot "make_zip.py") --root $portableStage --out $portableZip
if ($LASTEXITCODE -ne 0) { throw "Portable zip creation failed." }
Remove-Item -Recurse -Force $portableStage

# Auto-update package: only files the updater allow-list accepts. Node runtime,
# node_modules and the updater executable are intentionally installed/updated
# by the full installer, not by the in-app updater.
$updateStage = Join-Path $OutDir "update-stage"
$updatePlugin = Join-Path $updateStage "obs-plugins\64bit"
$updateData = Join-Path $updateStage "plugin-data"
New-Item -ItemType Directory -Force -Path $updatePlugin, (Join-Path $updateData "engine\connector-bridge"), (Join-Path $updateData "licenses"), (Join-Path $updateData "sounds") | Out-Null
Copy-Item -Force $PluginDll (Join-Path $updatePlugin "tiktok-live-dock.dll")
Copy-Item -Force (Join-Path $engineRelease "tld-engine.exe") (Join-Path $updateData "engine\tld-engine.exe")
Copy-Item -Force (Join-Path $bridgeDir "bridge.mjs") (Join-Path $updateData "engine\connector-bridge\bridge.mjs")
Copy-Item -Force (Join-Path $bridgeDir "package.json") (Join-Path $updateData "engine\connector-bridge\package.json")
Copy-Item -Force (Join-Path $bridgeDir "package-lock.json") (Join-Path $updateData "engine\connector-bridge\package-lock.json")
Copy-Item -Force (Join-Path $repoRoot "assets\sounds\*.wav") (Join-Path $updateData "sounds")
Copy-Item -Recurse -Force (Join-Path $licensesOut "*") (Join-Path $updateData "licenses")
Set-Content -Path (Join-Path $updateData "version") -Value "$Version" -Encoding Ascii
$updateZip = Join-Path $OutDir ("tiktok-live-dock-" + $Version + "-win64-update.zip")
& python (Join-Path $PSScriptRoot "make_zip.py") --root $updateStage --out $updateZip
if ($LASTEXITCODE -ne 0) { throw "Update zip creation failed." }
Remove-Item -Recurse -Force $updateStage

# Checksums for local verification; release workflow signs the manifest that
# carries these digests.
$checksumLines = @()
foreach ($artifact in @($portableZip, $updateZip)) {
    $hash = (Get-FileHash -Algorithm SHA256 -Path $artifact).Hash.ToLowerInvariant()
    $checksumLines += "$hash  $([System.IO.Path]::GetFileName($artifact))"
}
Set-Content -Path (Join-Path $OutDir "SHA256SUMS.txt") -Value $checksumLines -Encoding Ascii

$sizeMb = [math]::Round(((Get-ChildItem -Recurse -File $payload | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Host ""
Write-Host "Payload assembled: $payload ($sizeMb MB)"
Write-Host "Portable zip: $portableZip"
Write-Host "Update zip:   $updateZip"
