<#
.SYNOPSIS
Quickly and cleanly removes TikTok LIVE Dock from OBS Studio.

.DESCRIPTION
Use this for development and testing, or to remove the plugin without the
Windows installer. It:
  1. Refuses to run while OBS is open (OBS is never force-closed).
  2. Stops the engine process that belongs to this installation.
  3. Removes tiktok-live-dock.dll from the OBS plugins folder.
  4. Removes the installed backend folder (ProgramData or portable layout).
  5. Removes Add/Remove Programs registration, when present.
  6. Optionally removes saved settings/history in %LOCALAPPDATA%\TikTokLIVEDock
     when -RemoveUserData is passed.

The OBS root is auto-detected. Pass -ObsRoot to target a copied/test OBS folder.
Layout is auto-detected (portable folder under OBS, otherwise ProgramData), or
pass -PluginDataDir explicitly.
#>
[CmdletBinding()]
param(
    [string]$ObsRoot = "",
    [string]$PluginDataDir = "",
    [switch]$RemoveUserData,
    [switch]$KeepRegistry,
    [switch]$KeepPluginData
)

$ErrorActionPreference = "Stop"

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

function Assert-SafePluginDataPath {
    param([string]$Path, [string]$RootObs)
    if (-not $Path) { throw "Plugin data path is empty." }
    $full = [System.IO.Path]::GetFullPath($Path).TrimEnd('\')
    $root = [System.IO.Path]::GetPathRoot($full).TrimEnd('\')
    if ($full -eq $root) { throw "Refusing to remove a drive root: $full" }
    if ($RootObs -and $full.Equals([System.IO.Path]::GetFullPath($RootObs).TrimEnd('\'), [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to remove the OBS folder itself: $full"
    }
    $leaf = Split-Path -Leaf $full
    $hasMarker = (Test-Path (Join-Path $full "install.json")) -or
                 (Test-Path (Join-Path $full "engine\tld-engine.exe")) -or
                 (Test-Path (Join-Path $full "uninstall.exe"))
    if ($leaf -ne "tiktok-live-dock" -and -not $hasMarker) {
        throw "Refusing to remove unexpected folder (no TikTok LIVE Dock marker): $full"
    }
    return $full
}

if (Get-Process -Name "obs64" -ErrorAction SilentlyContinue) {
    Write-Error "OBS Studio is still running. Close OBS, then run this uninstall script again. OBS was not closed for you."
    exit 1
}

if (-not $ObsRoot) { $ObsRoot = Find-ObsRoot }
if ($ObsRoot) {
    $ObsRoot = [System.IO.Path]::GetFullPath($ObsRoot).TrimEnd('\')
} else {
    $ObsRoot = ""
}

$portableCandidate = if ($ObsRoot) { Join-Path $ObsRoot "obs-plugins\64bit\tiktok-live-dock" } else { "" }
$programDataCandidate = Join-Path $env:ProgramData "obs-studio\plugins\tiktok-live-dock"

$resolvedData = ""
if ($PluginDataDir) {
    $resolvedData = $PluginDataDir
} elseif ($portableCandidate -and (Test-Path (Join-Path $portableCandidate "engine\tld-engine.exe"))) {
    $resolvedData = $portableCandidate
} elseif (Test-Path $programDataCandidate) {
    $resolvedData = $programDataCandidate
} elseif ($portableCandidate -and (Test-Path $portableCandidate)) {
    $resolvedData = $portableCandidate
}

if ($resolvedData) {
    $resolvedData = Assert-SafePluginDataPath -Path $resolvedData -RootObs $ObsRoot
}

# 1. Stop only engine processes that belong to this plugin-data folder.
if ($resolvedData) {
    try {
        Get-CimInstance Win32_Process -Filter "Name='tld-engine.exe'" -ErrorAction Stop | ForEach-Object {
            if ($_.ExecutablePath -and $_.ExecutablePath.StartsWith($resolvedData, [System.StringComparison]::OrdinalIgnoreCase)) {
                Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
            }
        }
        # Also stop a bridge node.exe whose command line points into this install.
        Get-CimInstance Win32_Process -Filter "Name='node.exe'" -ErrorAction Stop | ForEach-Object {
            if ($_.CommandLine -and $_.CommandLine.IndexOf($resolvedData, [System.StringComparison]::OrdinalIgnoreCase) -ge 0) {
                Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
            }
        }
    } catch { }
}

$removed = @()

# 2. Remove the plugin DLL.
if ($ObsRoot) {
    $dll = Join-Path $ObsRoot "obs-plugins\64bit\tiktok-live-dock.dll"
    if (Test-Path $dll) {
        Remove-Item -Force $dll
        $removed += $dll
    }
}

# 3. Remove installed backend files.
if ($resolvedData -and -not $KeepPluginData -and (Test-Path $resolvedData)) {
    if (-not (Test-Admin)) {
        $programDataRoot = [System.IO.Path]::GetFullPath((Join-Path $env:ProgramData "obs-studio\plugins"))
        if ($resolvedData.StartsWith($programDataRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
            throw "Removing the ProgramData installation requires Administrator PowerShell. Re-run from an elevated prompt."
        }
    }
    Remove-Item -Recurse -Force $resolvedData
    $removed += $resolvedData
}

# 4. Remove Add/Remove Programs registration (NSIS installer creates these).
if (-not $KeepRegistry) {
    $regKeys = @(
        "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock",
        "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock",
        "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\TikTokLIVEDock"
    )
    foreach ($key in $regKeys) {
        if (Test-Path $key) {
            try { Remove-Item -Recurse -Force $key; $removed += $key } catch { }
        }
    }
}

# 5. Optional user data removal.
if ($RemoveUserData) {
    $userData = Join-Path $env:LOCALAPPDATA "TikTokLIVEDock"
    if (Test-Path $userData) {
        Remove-Item -Recurse -Force $userData
        $removed += $userData
    }
}

if ($removed.Count -eq 0) {
    Write-Host "TikTok LIVE Dock was not found in OBS or ProgramData. Nothing to remove."
} else {
    Write-Host "TikTok LIVE Dock removed:"
    foreach ($item in $removed) { Write-Host "  - $item" }
}
if (-not $RemoveUserData -and (Test-Path (Join-Path $env:LOCALAPPDATA "TikTokLIVEDock"))) {
    Write-Host "Saved settings/history remain in $env:LOCALAPPDATA\TikTokLIVEDock (use -RemoveUserData to delete them)."
}
