<#
.SYNOPSIS
Generates MSVC import libraries (obs.lib, obs-frontend-api.lib) from an
installed OBS Studio DLLs using dumpbin + lib.

.DESCRIPTION
OBS Studio ships DLLs but no import libraries. This script is only needed on
developer/CI machines that build the plugin against an installed OBS Studio;
the generated .lib files are not committed to the repository.

.PARAMETER ObsRoot
OBS Studio installation directory (default: C:\Program Files\obs-studio).

.PARAMETER OutDir
Directory that receives obs.lib and obs-frontend-api.lib.

.PARAMETER Arch
Target architecture. Only x64 (64bit) is supported by this project.
#>
[CmdletBinding()]
param(
    [string]$ObsRoot = "C:\Program Files\obs-studio",
    [string]$OutDir = "",
    [ValidateSet("x64")]
    [string]$Arch = "x64",
    [string]$DumpBin = "",
    [string]$LibExe = ""
)

$ErrorActionPreference = "Stop"

if (-not $OutDir) {
    $OutDir = Join-Path $PSScriptRoot "..\obs-plugin\build\obs-sdk\lib"
}

$binDir = Join-Path $ObsRoot "bin\64bit"
if (-not (Test-Path $binDir)) {
    throw "OBS 64-bit binaries not found at $binDir. Pass -ObsRoot pointing to an OBS Studio installation."
}

function Find-MsvcTool([string]$name) {
    $candidates = @()
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $roots = & $vswhere -all -products * -property installationPath 2>$null
        foreach ($root in $roots) {
            $msvcRoot = Join-Path $root "VC\Tools\MSVC"
            if (Test-Path $msvcRoot) {
                $candidates += Get-ChildItem $msvcRoot -Directory |
                    Sort-Object Name -Descending |
                    ForEach-Object { Join-Path $_.FullName "bin\Hostx64\x64\$name" }
            }
        }
    }
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }
    return $null
}

if (-not $DumpBin) { $DumpBin = Find-MsvcTool "dumpbin.exe" }
if (-not $LibExe) { $LibExe = Find-MsvcTool "lib.exe" }
if (-not $DumpBin -or -not (Test-Path $DumpBin)) {
    throw "dumpbin.exe was not found. Run this script from a Visual Studio Developer PowerShell or install the MSVC build tools."
}
if (-not $LibExe -or -not (Test-Path $LibExe)) {
    throw "lib.exe was not found. Run this script from a Visual Studio Developer PowerShell or install the MSVC build tools."
}

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

foreach ($dllName in @("obs.dll", "obs-frontend-api.dll")) {
    $dllPath = Join-Path $binDir $dllName
    if (-not (Test-Path $dllPath)) {
        throw "Missing $dllPath"
    }
    $libBase = [System.IO.Path]::GetFileNameWithoutExtension($dllName)
    $defPath = Join-Path $OutDir "$libBase.def"
    $libPath = Join-Path $OutDir "$libBase.lib"

    $lines = & $DumpBin /nologo /exports $dllPath
    $symbols = New-Object System.Collections.Generic.List[string]
    foreach ($line in $lines) {
        if ($line -match '^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+([A-Za-z_?][A-Za-z0-9_@?$]*)(\s*=\s*\S+)?\s*$') {
            $symbols.Add($Matches[1])
        }
    }
    if ($symbols.Count -lt 10) {
        throw "Could not parse exports from $dllPath (found $($symbols.Count) symbols)"
    }
    $def = @("LIBRARY $dllName", "EXPORTS") + ($symbols | ForEach-Object { "    $_" })
    Set-Content -Path $defPath -Value $def -Encoding Ascii

    & $LibExe /nologo /machine:x64 "/def:$defPath" "/out:$libPath" | Out-Null
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $libPath)) {
        throw "lib.exe failed for $dllName"
    }
    Write-Host "Generated $libPath ($($symbols.Count) exports from $dllPath)"
}
