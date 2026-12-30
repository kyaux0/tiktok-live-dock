<#
.SYNOPSIS
Downloads and verifies the official Node.js LTS runtime bundled with the app.

.DESCRIPTION
TikTok LIVE Dock bundles node.exe so users do not need to install Node.js.
The download is checked against the official SHA-256 manifest from nodejs.org.
The Node.js license is copied next to node.exe and into the payload licenses.
#>
[CmdletBinding()]
param(
    [string]$Version = "22.24.0",
    [string]$OutDir = "",
    [string]$CacheDir = "",
    [string]$ZipPath = ""
)

$ErrorActionPreference = "Stop"
if (-not $CacheDir) { $CacheDir = Join-Path $env:TEMP "tld-node-cache" }
New-Item -ItemType Directory -Force -Path $CacheDir | Out-Null

$zipName = "node-v$Version-win-x64.zip"
if (-not $ZipPath) { $ZipPath = Join-Path $CacheDir $zipName }
if (-not (Test-Path $ZipPath)) {
    $url = "https://nodejs.org/dist/v$Version/$zipName"
    Write-Host "Downloading $url"
    & curl.exe -fL --retry 3 --retry-delay 2 -o $ZipPath $url
    if ($LASTEXITCODE -ne 0) { throw "Failed to download Node.js runtime." }
}

$shasumsPath = Join-Path $CacheDir "SHASUMS256-v$Version.txt"
if (-not (Test-Path $shasumsPath)) {
    & curl.exe -fsSL --retry 3 -o $shasumsPath "https://nodejs.org/dist/v$Version/SHASUMS256.txt"
    if ($LASTEXITCODE -ne 0) { throw "Failed to download Node.js checksums." }
}
$line = Get-Content $shasumsPath | Where-Object { $_ -match ("\*?" + [regex]::Escape($zipName) + "$") } | Select-Object -First 1
if (-not $line) { throw "No checksum entry for $zipName in SHASUMS256.txt" }
$expected = ($line -split '\s+')[0].ToLowerInvariant()
$actual = (Get-FileHash -Algorithm SHA256 -Path $ZipPath).Hash.ToLowerInvariant()
if ($actual -ne $expected) {
    throw "Node.js runtime checksum mismatch. Expected $expected, got $actual"
}
Write-Host "Node.js v$Version archive checksum OK ($actual)"

if (-not $OutDir) {
    $OutDir = Join-Path $env:TEMP "tld-node-extract\node-v$Version-win-x64"
}
$extractRoot = Join-Path $env:TEMP ("tld-node-extract-" + $Version + "-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $extractRoot | Out-Null
try {
    # Use Windows' bundled bsdtar explicitly. On machines with Git for Windows
    # in PATH, plain `tar.exe` may resolve to GNU tar, which treats "C:\..."
    # as a remote host and fails.
    $bsdtar = Join-Path $env:SystemRoot "System32\tar.exe"
    if (-not (Test-Path $bsdtar)) { $bsdtar = "tar.exe" }
    & $bsdtar -xf $ZipPath -C $extractRoot
    if ($LASTEXITCODE -ne 0) { throw "Failed to extract Node.js archive." }
    $inner = Join-Path $extractRoot "node-v$Version-win-x64"
    $nodeExe = Join-Path $inner "node.exe"
    $license = Join-Path $inner "LICENSE"
    if (-not (Test-Path $nodeExe) -or -not (Test-Path $license)) {
        throw "Node.js archive did not contain node.exe and LICENSE."
    }
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
    Copy-Item -Force $nodeExe (Join-Path $OutDir "node.exe")
    Copy-Item -Force $license (Join-Path $OutDir "LICENSE")
    $ver = & (Join-Path $OutDir "node.exe") -v
    if ($LASTEXITCODE -ne 0 -or $ver.Trim() -ne "v$Version") {
        throw "Extracted node.exe failed its version check ($ver)."
    }
    Write-Host "Node.js runtime ready: $OutDir\node.exe ($ver)"
} finally {
    if (Test-Path $extractRoot) { Remove-Item -Recurse -Force $extractRoot }
}
