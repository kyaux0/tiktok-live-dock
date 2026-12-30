<#
.SYNOPSIS
Compiles the NSIS installer from dist\payload.

.DESCRIPTION
Produces:
  dist\tiktok-live-dock-<version>-win64-setup.exe  (production installer)
  dist\test\tiktok-live-dock-<version>-test-setup.exe  (non-admin test build)

Pass -SkipTestBuild to build only the production installer.
Set MAKENSIS or -MakeNsis to point to makensis.exe if it is not on PATH.
#>
[CmdletBinding()]
param(
    [string]$Version = "",
    [string]$PayloadDir = "",
    [string]$OutDir = "",
    [string]$MakeNsis = "",
    [switch]$SkipTestBuild,
    [switch]$TestOnly
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
if (-not $Version) { $Version = (Get-Content (Join-Path $repoRoot "VERSION") -Raw).Trim() }
if (-not $PayloadDir) { $PayloadDir = Join-Path $repoRoot "dist\payload" }
if (-not $OutDir) { $OutDir = Join-Path $repoRoot "dist" }
if (-not (Test-Path (Join-Path $PayloadDir "plugin-data\engine\tld-engine.exe"))) {
    throw "Payload not found at $PayloadDir. Run scripts\package.ps1 first."
}
$PayloadDir = (Resolve-Path $PayloadDir).Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (-not $MakeNsis) { $MakeNsis = $env:MAKENSIS }
if (-not $MakeNsis) {
    foreach ($candidate in @(
        (Join-Path ${env:ProgramFiles(x86)} "NSIS\makensis.exe"),
        (Join-Path $env:ProgramFiles "NSIS\makensis.exe"),
        (Join-Path $env:LOCALAPPDATA "tauri\NSIS\makensis.exe")
    )) {
        if ($candidate -and (Test-Path $candidate)) { $MakeNsis = $candidate; break }
    }
}
if (-not $MakeNsis) { $MakeNsis = "makensis.exe" }

$nsi = Join-Path $repoRoot "installer\tiktok-live-dock.nsi"
$icon = Join-Path $repoRoot "assets\icons\tiktok-live-dock.ico"
$setup = Join-Path $OutDir ("tiktok-live-dock-" + $Version + "-win64-setup.exe")

if (-not $TestOnly) {
    Write-Host "== Building production installer =="
    & $MakeNsis /V2 "/DVERSION=$Version" "/DPAYLOAD=$PayloadDir" "/DOUTFILE=$setup" "/DICON=$icon" $nsi
    if ($LASTEXITCODE -ne 0) { throw "makensis failed for the production installer." }
    Write-Host "Installer created: $setup"

    # package.ps1 writes hashes for the two zip archives before this script runs.
    # Add the setup executable so SHA256SUMS.txt covers every release asset.
    $sums = Join-Path $OutDir "SHA256SUMS.txt"
    if (Test-Path $sums) {
        $setupName = Split-Path -Leaf $setup
        $existingPattern = [regex]::Escape($setupName) + '$'
        $lines = @(Get-Content $sums | ForEach-Object { [string]$_ } |
            Where-Object { $_.Trim() -ne "" -and $_ -notmatch $existingPattern })
        $setupHash = (Get-FileHash -Algorithm SHA256 -Path $setup).Hash.ToLowerInvariant()
        $lines += "$setupHash  $setupName"
        Set-Content -Path $sums -Value $lines -Encoding Ascii
    }
}

if (-not $SkipTestBuild) {
    $testDir = Join-Path $OutDir "test"
    New-Item -ItemType Directory -Force -Path $testDir | Out-Null
    $testSetup = Join-Path $testDir ("tiktok-live-dock-" + $Version + "-test-setup.exe")
    Write-Host "== Building non-admin test installer =="
    & $MakeNsis /V2 "/DTLD_TEST_INSTALL" "/DVERSION=$Version" "/DPAYLOAD=$PayloadDir" "/DOUTFILE=$testSetup" "/DICON=$icon" $nsi
    if ($LASTEXITCODE -ne 0) { throw "makensis failed for the test installer." }
    Write-Host "Test installer created: $testSetup"
}
