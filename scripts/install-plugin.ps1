<#
.SYNOPSIS
Installs the built TikTok LIVE Dock payload into OBS Studio (developer / test helper).

.DESCRIPTION
For normal use, run the NSIS installer. This script is useful for development and
for installing into a copied OBS folder for testing.

Two layouts are supported:
  * Production layout (default): plugin DLL in <ObsRoot>\obs-plugins\64bit and
    backend data in %ProgramData%\obs-studio\plugins\tiktok-live-dock.
    This requires an elevated PowerShell session.
  * Portable layout (-Portable): backend data lives in
    <ObsRoot>\obs-plugins\64bit\tiktok-live-dock, so no ProgramData access is
    needed. The plugin resolves this relative layout automatically.

The original payload in -PayloadDir is never modified.
#>
[CmdletBinding()]
param(
    [string]$ObsRoot = "",
    [string]$PayloadDir = "",
    [string]$PluginDataDir = "",
    [switch]$Portable,
    [switch]$NoRunningCheck
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

function Test-Admin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Find-ObsRoot {
    $keys = @(
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio",
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\OBS Studio"
    )
    foreach ($key in $keys) {
        if (Test-Path $key) {
            $props = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
            if ($props.DisplayIcon) {
                $icon = $props.DisplayIcon.Trim('"')
                if ($icon -match "(?i)^(.+?)\\bin\\64bit\\obs64\.exe$") { return $Matches[1] }
            }
            if ($props.UninstallString) {
                $uninstall = $props.UninstallString.Trim('"')
                if (Test-Path $uninstall) { return (Split-Path -Parent $uninstall) }
            }
        }
    }
    $default = Join-Path $env:ProgramFiles "obs-studio"
    if (Test-Path (Join-Path $default "bin\64bit\obs64.exe")) { return $default }
    return ""
}

if (-not $ObsRoot) { $ObsRoot = Find-ObsRoot }
if (-not $ObsRoot) { throw "OBS Studio was not found. Pass -ObsRoot <OBS installation folder>." }
$ObsRoot = (Resolve-Path $ObsRoot).Path
if (-not (Test-Path (Join-Path $ObsRoot "obs-plugins\64bit"))) {
    throw "Not an OBS Studio folder (missing obs-plugins\64bit): $ObsRoot"
}
if (-not $NoRunningCheck -and (Get-Process -Name "obs64" -ErrorAction SilentlyContinue)) {
    throw "OBS Studio is running. Close OBS, then run this script again."
}

if (-not $PayloadDir) { $PayloadDir = Join-Path $repoRoot "dist\payload" }
if (-not (Test-Path (Join-Path $PayloadDir "plugin-data\engine\tld-engine.exe"))) {
    throw "Payload not found at $PayloadDir. Run scripts\package.ps1 first."
}
$PayloadDir = (Resolve-Path $PayloadDir).Path

if (-not $PluginDataDir) {
    if ($Portable) {
        $PluginDataDir = Join-Path $ObsRoot "obs-plugins\64bit\tiktok-live-dock"
    } else {
        $PluginDataDir = Join-Path $env:ProgramData "obs-studio\plugins\tiktok-live-dock"
    }
}
$fullPluginData = [System.IO.Path]::GetFullPath($PluginDataDir)

if (-not $Portable -and -not (Test-Admin)) {
    $programDataRoot = [System.IO.Path]::GetFullPath((Join-Path $env:ProgramData "obs-studio\plugins"))
    if ($fullPluginData.StartsWith($programDataRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "The production layout writes to ProgramData. Run PowerShell as Administrator, use -Portable, or use the NSIS installer."
    }
}
if (-not $Portable -and -not (Test-Admin) -and -not (Test-Path (Join-Path $ObsRoot "obs-plugins\64bit\tiktok-live-dock\engine\tld-engine.exe"))) {
    # Program Files usually needs elevation to replace the DLL; give a precise error.
    try {
        $probe = Join-Path $ObsRoot ("obs-plugins\64bit\.tld-probe-" + $PID)
        [System.IO.File]::WriteAllText($probe, "probe")
        Remove-Item -Force $probe
    } catch {
        throw "No write access to $ObsRoot\obs-plugins\64bit. Run PowerShell as Administrator or use -Portable with a writable OBS copy."
    }
}

# Stop an engine that belongs to this installation, if any (e.g. reinstall).
try {
    Get-CimInstance Win32_Process -Filter "Name='tld-engine.exe'" -ErrorAction Stop | ForEach-Object {
        if ($_.ExecutablePath -and $_.ExecutablePath.StartsWith($fullPluginData, [System.StringComparison]::OrdinalIgnoreCase)) {
            Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
        }
    }
} catch { }

if (Test-Path $fullPluginData) {
    $leaf = Split-Path -Leaf $fullPluginData
    if ($leaf -ne "tiktok-live-dock" -and -not (Test-Path (Join-Path $fullPluginData "install.json"))) {
        throw "Refusing to replace unexpected plugin data folder: $fullPluginData"
    }
    Remove-Item -Recurse -Force $fullPluginData
}
New-Item -ItemType Directory -Force -Path $fullPluginData | Out-Null
Copy-Item -Recurse -Force (Join-Path $PayloadDir "plugin-data\*") $fullPluginData

$dllDest = Join-Path $ObsRoot "obs-plugins\64bit\tiktok-live-dock.dll"
Copy-Item -Force (Join-Path $PayloadDir "obs-plugins\64bit\tiktok-live-dock.dll") $dllDest

$info = [ordered]@{
    version = (Get-Content (Join-Path $fullPluginData "version") -Raw).Trim()
    obsRoot = $ObsRoot
    pluginDataDir = $fullPluginData
    mode = $(if ($Portable) { "portable" } else { "programdata" })
    installedAt = (Get-Date).ToUniversalTime().ToString("o")
}
$info | ConvertTo-Json | Set-Content -Path (Join-Path $fullPluginData "install.json") -Encoding UTF8

Write-Host "TikTok LIVE Dock installed."
Write-Host "  Plugin DLL: $dllDest"
Write-Host "  Backend:    $fullPluginData"
Write-Host "  Layout:     $(if ($Portable) { 'portable (inside OBS plugins folder)' } else { 'ProgramData (production)' })"
Write-Host "Open OBS Studio and use View > Docks > TikTok LIVE."
