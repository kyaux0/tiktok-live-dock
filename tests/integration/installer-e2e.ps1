<#
.SYNOPSIS
End-to-end installer, bundled runtime, and quick-uninstall tests (no admin needed).

.DESCRIPTION
Uses the NSIS test build (compiled with /DTLD_TEST_INSTALL) and copied OBS folder
under %TEMP%, so the real OBS installation and ProgramData are never touched.
#>
[CmdletBinding()]
param(
    [string]$SetupExe = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $SetupExe) {
    $SetupExe = Get-ChildItem (Join-Path $repoRoot "dist\test") -Filter "*-test-setup.exe" |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $SetupExe -or -not (Test-Path $SetupExe)) {
    throw "Test setup executable not found. Run scripts\build-installer.ps1 first."
}
$payload = Join-Path $repoRoot "dist\payload"
if (-not (Test-Path (Join-Path $payload "plugin-data\engine\tld-engine.exe"))) {
    throw "Payload not found at $payload. Run scripts\package.ps1 first."
}

$root = Join-Path $env:TEMP ("tld-installer-e2e-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $root | Out-Null

function New-FakeObs([string]$obsRoot) {
    New-Item -ItemType Directory -Force -Path (Join-Path $obsRoot "bin\64bit"), (Join-Path $obsRoot "obs-plugins\64bit") | Out-Null
    # The installer only checks that obs64.exe exists; it is not executed in silent mode.
    Set-Content -Path (Join-Path $obsRoot "bin\64bit\obs64.exe") -Value "test stub" -Encoding Ascii
}

function Wait-Until([scriptblock]$Condition, [int]$TimeoutSeconds = 15) {
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        if (& $Condition) { return $true }
        Start-Sleep -Milliseconds 200
    }
    return $false
}

$failed = $false
try {
    # ---- 1. NSIS test installer: silent install + silent uninstall ----------
    $obs1 = Join-Path $root "nsis-obs"
    $data1 = Join-Path $root "nsis-plugin-data"
    New-FakeObs $obs1
    $env:TLD_TEST_OBS_DIR = $obs1
    $env:TLD_TEST_PLUGIN_DATA_DIR = $data1

    $install = Start-Process -FilePath $SetupExe -ArgumentList "/S" -PassThru -Wait
    if ($install.ExitCode -ne 0) { throw "NSIS test installer exited with code $($install.ExitCode)" }
    if (-not (Test-Path (Join-Path $obs1 "obs-plugins\64bit\tiktok-live-dock.dll"))) { throw "NSIS installer did not copy the plugin DLL." }
    foreach ($rel in @(
        "engine\tld-engine.exe", "engine\tld-updater.exe", "engine\node\node.exe",
        "engine\connector-bridge\bridge.mjs", "engine\connector-bridge\node_modules\tiktok-live-connector\package.json",
        "sounds\chime.wav", "licenses\THIRD_PARTY_NOTICES.md", "uninstall.exe", "install-info.ini", "version"
    )) {
        if (-not (Test-Path (Join-Path $data1 $rel))) { throw "NSIS installer did not install $rel" }
    }
    $ini = Get-Content (Join-Path $data1 "install-info.ini") -Raw
    if ($ini -notmatch [regex]::Escape($obs1)) { throw "install-info.ini does not record the OBS root." }

    $uninstaller = Join-Path $data1 "uninstall.exe"
    $uninstall = Start-Process -FilePath $uninstaller -ArgumentList "/S" -PassThru -Wait
    if (-not (Wait-Until { -not (Test-Path $data1) } 15)) {
        throw "NSIS uninstaller did not remove the plugin data folder."
    }
    if (Test-Path (Join-Path $obs1 "obs-plugins\64bit\tiktok-live-dock.dll")) {
        throw "NSIS uninstaller did not remove the plugin DLL."
    }
    Write-Host "PASS NSIS test installer: silent install and silent uninstall"

    # ---- 2. PowerShell install/uninstall scripts + bundled runtime ----------
    $obs2 = Join-Path $root "script-obs"
    New-FakeObs $obs2
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $repoRoot "scripts\install-plugin.ps1") `
        -ObsRoot $obs2 -PayloadDir $payload -Portable -NoRunningCheck
    if ($LASTEXITCODE -ne 0) { throw "install-plugin.ps1 failed." }
    $portableData = Join-Path $obs2 "obs-plugins\64bit\tiktok-live-dock"
    if (-not (Test-Path (Join-Path $obs2 "obs-plugins\64bit\tiktok-live-dock.dll"))) { throw "Portable install did not copy the DLL." }
    if (-not (Test-Path (Join-Path $portableData "install.json"))) { throw "Portable install did not write install.json." }

    # Bundled node.exe + production node_modules actually load the connector.
    $nodeExe = Join-Path $portableData "engine\node\node.exe"
    $nodeVersion = & $nodeExe -v
    if ($LASTEXITCODE -ne 0 -or $nodeVersion -notmatch "^v22\.") { throw "Bundled node.exe failed: $nodeVersion" }
    Push-Location (Join-Path $portableData "engine\connector-bridge")
    try {
        $probe = & $nodeExe --input-type=module -e "import('tiktok-live-connector').then(m => { if (typeof m.TikTokLiveConnection !== 'function') process.exit(1); console.log('connector-loaded'); })"
        if ($LASTEXITCODE -ne 0 -or ($probe -join "`n") -notmatch "connector-loaded") {
            throw "Bundled Node runtime could not load tiktok-live-connector: $probe"
        }
    } finally { Pop-Location }

    # Engine and updater binaries start and report their versions.
    $engineOut = & (Join-Path $portableData "engine\tld-engine.exe") --version
    if ($LASTEXITCODE -ne 0 -or ($engineOut -join "`n") -notmatch "4\.0\.0") { throw "Installed engine --version failed: $engineOut" }
    $updaterOut = & (Join-Path $portableData "engine\tld-updater.exe") --version
    if ($LASTEXITCODE -ne 0 -or ($updaterOut -join "`n") -notmatch "tld-updater 4\.0\.0") { throw "Installed updater --version failed: $updaterOut" }

    # Quick uninstaller, with a temporary LOCALAPPDATA so user-data removal is safe.
    $oldLocal = $env:LOCALAPPDATA
    $fakeLocal = Join-Path $root "localappdata"
    $fakeUserData = Join-Path $fakeLocal "TikTokLIVEDock"
    New-Item -ItemType Directory -Force -Path $fakeUserData | Out-Null
    Set-Content -Path (Join-Path $fakeUserData "config.json") -Value "{}"
    try {
        $env:LOCALAPPDATA = $fakeLocal
        & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $repoRoot "scripts\uninstall-plugin.ps1") `
            -ObsRoot $obs2 -RemoveUserData
        if ($LASTEXITCODE -ne 0) { throw "uninstall-plugin.ps1 failed." }
    } finally { $env:LOCALAPPDATA = $oldLocal }

    if (Test-Path (Join-Path $obs2 "obs-plugins\64bit\tiktok-live-dock.dll")) { throw "Quick uninstall did not remove the DLL." }
    if (Test-Path $portableData) { throw "Quick uninstall did not remove the portable plugin-data folder." }
    if (Test-Path $fakeUserData) { throw "Quick uninstall -RemoveUserData did not remove user data." }
    Write-Host "PASS quick install/uninstall scripts + bundled Node/connector/engine/updater checks"
} catch {
    $failed = $true
    Write-Host "FAIL installer-e2e: $($_.Exception.Message)"
} finally {
    Remove-Item Env:TLD_TEST_OBS_DIR -ErrorAction SilentlyContinue
    Remove-Item Env:TLD_TEST_PLUGIN_DATA_DIR -ErrorAction SilentlyContinue
    if (Test-Path $root) { Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue }
}
if ($failed) { exit 1 }
