<#
.SYNOPSIS
Measures incremental OBS memory/CPU with the native plugin loaded, and verifies
that the current plugin DLL loads and connects to its engine inside OBS.

.DESCRIPTION
Runs against a portable copy of OBS in %TEMP% (never the real installation):
  1. Copies OBS to a temp baseline folder with the TikTok plugin removed.
  2. Installs the current payload into the portable OBS copy.
  3. Starts both builds idle (no monitoring), samples obs64.exe and tld-engine.exe.
  4. Verifies the OBS log shows 5 registered docks and the engine log shows an
     authenticated IPC client, then closes OBS and confirms the engine exits.
#>
[CmdletBinding()]
param(
    [string]$ObsRoot = (Join-Path $env:TEMP "tld-obs-test\obs-studio"),
    [string]$PayloadDir = "",
    [int]$DurationSec = 15,
    [int]$Repeats = 2,
    [string]$OutFile = ""
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent (Split-Path -Parent $scriptDir)
if (-not $PayloadDir) { $PayloadDir = Join-Path $repoRoot "dist\payload" }
if (-not $OutFile) { $OutFile = Join-Path $scriptDir "results\obs.json" }
if (-not (Test-Path (Join-Path $ObsRoot "bin\64bit\obs64.exe"))) { throw "Portable OBS copy not found at $ObsRoot (expected bin\64bit\obs64.exe)." }
if (-not (Test-Path (Join-Path $PayloadDir "plugin-data\engine\tld-engine.exe"))) { throw "Payload not found at $PayloadDir. Run scripts\package.ps1 first." }
if (Get-Process -Name "obs64" -ErrorAction SilentlyContinue) { throw "OBS Studio is already running. Close it before running this benchmark." }
if (Get-Process -Name "tld-engine" -ErrorAction SilentlyContinue) { throw "A tld-engine.exe process is already running. Stop it before running this benchmark." }

$ObsRoot = (Resolve-Path $ObsRoot).Path
$PayloadDir = (Resolve-Path $PayloadDir).Path
$workRoot = Join-Path $env:TEMP ("tld-obs-bench-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $workRoot | Out-Null

function Sample-Process([int]$ProcessId) {
    $p = Get-Process -Id $ProcessId -ErrorAction Stop
    $c = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId"
    [pscustomobject]@{
        workingSet     = [int64]$p.WorkingSet64
        privateBytes   = [int64]$p.PrivateMemorySize64
        peakWorkingSet = [int64]$p.PeakWorkingSet64
        cpuSec         = [double]$p.TotalProcessorTime.TotalSeconds
        threads        = [int]$p.Threads.Count
        handles        = [int]$p.HandleCount
        readBytes      = if ($null -ne $c.ReadTransferCount) { [int64]$c.ReadTransferCount } else { 0 }
        writeBytes     = if ($null -ne $c.WriteTransferCount) { [int64]$c.WriteTransferCount } else { 0 }
    }
}
function Find-EngineProcess([string]$DataDir) {
    $needle = $DataDir.ToLowerInvariant().Replace('\', '/')
    $all = @(Get-CimInstance Win32_Process -Filter "Name='tld-engine.exe'" -ErrorAction SilentlyContinue)
    $match = $all | Where-Object {
        $_.CommandLine -and $_.CommandLine.ToLowerInvariant().Replace('\', '/').Contains($needle)
    } | Select-Object -First 1
    if (-not $match -and $all.Count -eq 1) { $match = $all[0] }
    return $match
}
function Get-LatestLog([string]$ObsRootPath) {
    $dir = Join-Path $ObsRootPath "config\obs-studio\logs"
    if (-not (Test-Path $dir)) { return $null }
    Get-ChildItem $dir -Filter "*.txt" | Sort-Object LastWriteTime -Descending | Select-Object -First 1
}
function New-DataDir([string]$Name) {
    $dir = Join-Path $workRoot "data-$Name"
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $config = [ordered]@{
        schema = 1
        username = ""
        connectorMode = "live"
        autoReconnect = $true
        logLevel = "info"
        updates = [ordered]@{ autoCheck = $false; notify = $false; channel = "stable"; manifestBaseUrl = "https://github.com/kyaux0/tiktok-live-dock" }
    }
    # UTF-8 without BOM: the engine's JSON parser (serde_json) rejects a BOM.
    $json = $config | ConvertTo-Json -Depth 4
    [System.IO.File]::WriteAllText((Join-Path $dir "config.json"), $json, (New-Object System.Text.UTF8Encoding($false)))
    return $dir
}
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class TldWinClose {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumWindowsProc cb, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int cmd);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
    public static int PostCloseToProcess(uint target) {
        int count = 0;
        EnumWindows((hWnd, lParam) => {
            uint pid;
            GetWindowThreadProcessId(hWnd, out pid);
            if (pid == target) { PostMessage(hWnd, 0x0010, IntPtr.Zero, IntPtr.Zero); count++; }
            return true;
        }, IntPtr.Zero);
        return count;
    }
}
"@
function Stop-BenchObs($Proc) {
    # Close the real OBS main window (WM_CLOSE) so OBS removes its crash sentinel
    # and runs its normal shutdown path. Fall back to PostMessage if needed.
    $method = "CloseMainWindow"
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $closed = $false
    try { $Proc.Refresh(); $closed = $Proc.CloseMainWindow() } catch { }
    if (-not $closed) {
        $method = "WM_CLOSE (posted)"
        try { [void][TldWinClose]::PostCloseToProcess([uint32]$Proc.Id) } catch { }
    }
    $exited = $false
    $deadline = (Get-Date).AddSeconds(12)
    while ((Get-Date) -lt $deadline) {
        if (-not (Get-Process -Id $Proc.Id -ErrorAction SilentlyContinue)) { $exited = $true; break }
        Start-Sleep -Milliseconds 100
    }
    if (-not $exited) {
        $method = "graceful close timed out -> Stop-Process"
        Stop-Process -Id $Proc.Id -Force -ErrorAction SilentlyContinue
        $deadline = (Get-Date).AddSeconds(5)
        while ((Get-Date) -lt $deadline -and (Get-Process -Id $Proc.Id -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 100 }
    }
    return [pscustomobject]@{ method = $method; ms = [math]::Round($sw.Elapsed.TotalMilliseconds, 1) }
}

$round = { param($v, $d = 2) [math]::Round([double]$v, $d) }
$mb = { param($b) [math]::Round($b / 1MB, 2) }

function Measure-ObsRun {
    param(
        [string]$ObsRootPath,
        [string]$Label,
        [string]$DataDir,
        [bool]$ExpectPlugin
    )
    $startedAt = Get-Date
    $env:TLD_DATA_DIR = $DataDir
    $env:TLD_BACKGROUND = "1"
    # A previous forced stop leaves OBS's crash sentinel, which opens a safe-mode
    # dialog and blocks headless startup. Benchmark launches are independent.
    $sentinel = Join-Path $ObsRootPath "config\obs-studio\.sentinel"
    if (Test-Path $sentinel) { Remove-Item -Recurse -Force $sentinel -ErrorAction SilentlyContinue }
    # OBS log filenames use the launch minute, so a previous run can leave a
    # file whose timestamp looks current. Track pre-existing logs and only
    # accept a log file created by this launch.
    $logDir = Join-Path $ObsRootPath "config\obs-studio\logs"
    $preExistingLogs = @{}
    if (Test-Path $logDir) {
        Get-ChildItem -Path $logDir -Filter "*.txt" -ErrorAction SilentlyContinue | ForEach-Object { $preExistingLogs[$_.FullName] = $true }
    }
    $exe = Join-Path $ObsRootPath "bin\64bit\obs64.exe"
    $proc = Start-Process -FilePath $exe -ArgumentList "--portable", "--disable-updater", "--disable-shutdown-check" `
        -WorkingDirectory (Split-Path -Parent $exe) -PassThru
    $obsStart = Get-Date
    $startupToDocksMs = $null
    $registered = $false
    $deadline = $obsStart.AddSeconds(45)
    $lastLog = $null
    while ((Get-Date) -lt $deadline) {
        if ($proc.HasExited) { throw "OBS ($Label) exited during startup with code $($proc.ExitCode)." }
        $log = Get-LatestLog $ObsRootPath
        if ($log -and -not $preExistingLogs.ContainsKey($log.FullName)) {
            $lastLog = $log
            $text = Get-Content $log.FullName -Raw -ErrorAction SilentlyContinue
            if ($ExpectPlugin) {
                if ($text -match "Registered \d+ docks") {
                    $registered = $true
                    $startupToDocksMs = [math]::Round(((Get-Date) - $obsStart).TotalMilliseconds, 1)
                    break
                }
            } elseif ($text -match "(?i)All scene collections loaded|Loaded modules|Loaded scenes:") {
                break
            }
        }
        Start-Sleep -Milliseconds 200
    }
    if ($ExpectPlugin -and -not $registered) { throw "OBS ($Label) did not register TikTok LIVE docks within 45 seconds. Log: $($lastLog.FullName)" }
    # Minimize the visible window to the taskbar so the benchmark is unobtrusive
    # while still giving OBS a normal main window that can receive WM_CLOSE.
    # Both baseline and plugin must actually be iconic: an unminimized baseline
    # renders its preview and uses more CPU/RAM, which would corrupt the delta.
    Start-Sleep -Milliseconds 900
    $minimized = $false
    for ($attempt = 0; $attempt -lt 25; $attempt++) {
        try {
            $proc.Refresh()
            $hwnd = $proc.MainWindowHandle
            if ($hwnd -ne 0) {
                [void][TldWinClose]::ShowWindow($hwnd, 6)
                Start-Sleep -Milliseconds 200
                $proc.Refresh()
                if ([TldWinClose]::IsIconic($hwnd)) { $minimized = $true; break }
            }
        } catch { }
        Start-Sleep -Milliseconds 200
    }

    # Let startup settle; for plugin runs also wait for the engine child to be spawned.
    Start-Sleep -Seconds 8
    $engineInfo = $null
    if ($ExpectPlugin) {
        $deadline = (Get-Date).AddSeconds(15)
        while ((Get-Date) -lt $deadline) {
            $engineInfo = Find-EngineProcess $DataDir
            if ($engineInfo) { break }
            Start-Sleep -Milliseconds 250
        }
        if (-not $engineInfo) { throw "OBS ($Label) loaded the plugin but tld-engine.exe did not start for data dir $DataDir." }
    }

    $obsPre = Sample-Process $proc.Id
    $engPre = if ($engineInfo) { Sample-Process ([int]$engineInfo.ProcessId) } else { $null }
    $preWall = Get-Date
    $obsSamples = @([pscustomobject]@{ tSec = 0; obsWorkingSetMb = (& $mb $obsPre.workingSet); obsPrivateMb = (& $mb $obsPre.privateBytes) })
    $engSamples = @()
    if ($engPre) { $engSamples += [pscustomobject]@{ tSec = 0; engineWorkingSetMb = (& $mb $engPre.workingSet); enginePrivateMb = (& $mb $engPre.privateBytes) } }
    for ($i = 1; $i -le [math]::Floor($DurationSec / 5); $i++) {
        Start-Sleep -Seconds 5
        if ($i * 5 -lt $DurationSec) {
            $o = Sample-Process $proc.Id
            $obsSamples += [pscustomobject]@{ tSec = $i * 5; obsWorkingSetMb = (& $mb $o.workingSet); obsPrivateMb = (& $mb $o.privateBytes); obsCpuSec = (& $round $o.cpuSec 3) }
            if ($engineInfo) {
                $e = Sample-Process ([int]$engineInfo.ProcessId)
                $engSamples += [pscustomobject]@{ tSec = $i * 5; engineWorkingSetMb = (& $mb $e.workingSet); enginePrivateMb = (& $mb $e.privateBytes); engineCpuSec = (& $round $e.cpuSec 3) }
            }
        }
    }
    $elapsed = ((Get-Date) - $preWall).TotalSeconds
    if ($elapsed -lt $DurationSec) { Start-Sleep -Milliseconds ([int](($DurationSec - $elapsed) * 1000)) }
    $wallSec = ((Get-Date) - $preWall).TotalSeconds
    $obsPost = Sample-Process $proc.Id
    $engPost = if ($engineInfo) { Sample-Process ([int]$engineInfo.ProcessId) } else { $null }

    $logPath = if ($lastLog) { $lastLog.FullName } else { $null }
    $logText = if ($logPath -and (Test-Path $logPath)) { Get-Content $logPath -Raw -ErrorAction SilentlyContinue } else { "" }
    $pluginLines = @()
    if ($logText) { $pluginLines = @([regex]::Matches($logText, "(?m)^.*\[tiktok-live-dock\].*$") | ForEach-Object { $_.Value.Trim() }) }
    $pluginTimeoutCount = @($pluginLines | Where-Object { $_ -match "Timed out connecting to the engine" }).Count
    $dockCount = $null
    if ($logText -match "Registered (\d+) docks") { $dockCount = [int]$Matches[1] }

    # Engine log summary (data dir is isolated per run).
    $engineLog = Get-ChildItem (Join-Path $DataDir "logs") -Filter "engine.log*" -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending | Select-Object -First 1
    $engineLogLines = @()
    # Cast to plain [string]: Windows PowerShell 5.1 attaches provider
    # NoteProperties (PSPath/PSDrive/PSProvider objects) to Get-Content strings,
    # which would bloat JSON and slow ConvertTo-Json massively.
    if ($engineLog) { $engineLogLines = @(Get-Content $engineLog.FullName -Tail 30 -ErrorAction SilentlyContinue | ForEach-Object { [string]$_ }) }
    $ipcConnected = @($engineLogLines | Where-Object { $_ -match "IPC client connected" }).Count -gt 0

    if ($ExpectPlugin) {
        if (-not $registered) { throw "OBS ($Label): docks were not registered." }
        if ($dockCount -ne 5) { throw "OBS ($Label): expected 5 registered docks, log reported $dockCount." }
        if (-not $ipcConnected) {
            throw "OBS ($Label): engine never logged an IPC client connection. Engine log: $($engineLog.FullName)`n$($engineLogLines -join "`n")"
        }
    }

    $stop = Stop-BenchObs $proc
    $engineExitMs = $null
    if ($engineInfo) {
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $deadline = (Get-Date).AddSeconds(12)
        while ((Get-Date) -lt $deadline -and (Get-Process -Id ([int]$engineInfo.ProcessId) -ErrorAction SilentlyContinue)) { Start-Sleep -Milliseconds 100 }
        $engineExitMs = [math]::Round($sw.Elapsed.TotalMilliseconds, 1)
        if (Get-Process -Id ([int]$engineInfo.ProcessId) -ErrorAction SilentlyContinue) {
            Stop-Process -Id ([int]$engineInfo.ProcessId) -Force -ErrorAction SilentlyContinue
            $engineExitMs = $null
        }
    }
    Remove-Item Env:TLD_DATA_DIR -ErrorAction SilentlyContinue

    $logicalCpus = [Environment]::ProcessorCount
    $obsCpuDelta = $obsPost.cpuSec - $obsPre.cpuSec
    $obsResult = [ordered]@{
        label = $Label
        minimized = $minimized
        startupToDocksMs = $startupToDocksMs
        measuredDurationSec = (& $round $wallSec 2)
        obs = [ordered]@{
            workingSetMb = (& $mb $obsPost.workingSet)
            privateMb = (& $mb $obsPost.privateBytes)
            peakWorkingSetMb = (& $mb $obsPost.peakWorkingSet)
            workingSetDeltaMb = (& $mb ($obsPost.workingSet - $obsPre.workingSet))
            privateDeltaMb = (& $mb ($obsPost.privateBytes - $obsPre.privateBytes))
            cpuSeconds = (& $round $obsCpuDelta 3)
            cpuPercentOneCore = (& $round (($obsCpuDelta / $wallSec) * 100) 2)
            cpuPercentOfAllCores = (& $round (($obsCpuDelta / $wallSec / $logicalCpus) * 100) 2)
            readMb = (& $mb ($obsPost.readBytes - $obsPre.readBytes))
            writeMb = (& $mb ($obsPost.writeBytes - $obsPre.writeBytes))
            memorySamples = $obsSamples
        }
        shutdownMs = $stop.ms
        shutdownMethod = $stop.method
        obsLog = $logPath
        pluginDockCount = $dockCount
        pluginLines = $pluginLines
        pluginTimeoutCount = $pluginTimeoutCount
    }
    if ($engPost) {
        $engCpuDelta = $engPost.cpuSec - $engPre.cpuSec
        $obsResult.engine = [ordered]@{
            pid = [int]$engineInfo.ProcessId
            workingSetMb = (& $mb $engPost.workingSet)
            privateMb = (& $mb $engPost.privateBytes)
            peakWorkingSetMb = (& $mb $engPost.peakWorkingSet)
            workingSetDeltaMb = (& $mb ($engPost.workingSet - $engPre.workingSet))
            privateDeltaMb = (& $mb ($engPost.privateBytes - $engPre.privateBytes))
            cpuSeconds = (& $round $engCpuDelta 3)
            cpuPercentOneCore = (& $round (($engCpuDelta / $wallSec) * 100) 2)
            cpuPercentOfAllCores = (& $round (($engCpuDelta / $wallSec / $logicalCpus) * 100) 2)
            readMb = (& $mb ($engPost.readBytes - $engPre.readBytes))
            writeMb = (& $mb ($engPost.writeBytes - $engPre.writeBytes))
            memorySamples = $engSamples
        }
        $obsResult.engineExitAfterObsCloseMs = $engineExitMs
        $obsResult.engineLogTail = $engineLogLines
        $obsResult.ipcConnected = $ipcConnected
    }
    return $obsResult
}

$result = $null
$resultWritten = $false
$failed = $false
$baselineRoot = Join-Path $workRoot "obs-baseline"
try {
    Write-Host "[obs-bench] installing current payload into portable OBS copy..."
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $repoRoot "scripts\install-plugin.ps1") `
        -ObsRoot $ObsRoot -PayloadDir $PayloadDir -Portable -NoRunningCheck | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "install-plugin.ps1 failed." }

    # Avoid an interactive exit-confirmation dialog in the copied test config.
    $userIni = Join-Path $ObsRoot "config\obs-studio\user.ini"
    if (Test-Path $userIni) {
        $iniText = [System.IO.File]::ReadAllText($userIni)
        if ($iniText -match "ConfirmOnExit=true") {
            [System.IO.File]::WriteAllText($userIni, ($iniText -replace "ConfirmOnExit=true", "ConfirmOnExit=false"), (New-Object System.Text.UTF8Encoding($false)))
        }
    }
    $sentinelRoot = Join-Path $ObsRoot "config\obs-studio\.sentinel"
    if (Test-Path $sentinelRoot) { Remove-Item -Recurse -Force $sentinelRoot -ErrorAction SilentlyContinue }

    Write-Host "[obs-bench] copying OBS for the plugin-free baseline..."
    $null = robocopy $ObsRoot $baselineRoot /E /XD "tiktok-live-dock" "logs" /XF "tiktok-live-dock.dll" /NFL /NDL /NJH /NJS /NP /MT:8
    if ($LASTEXITCODE -ge 8) { throw "robocopy baseline failed with code $LASTEXITCODE." }
    if (Test-Path (Join-Path $baselineRoot "obs-plugins\64bit\tiktok-live-dock.dll")) { throw "Baseline copy still contains the plugin DLL." }

    $baselineRuns = @()
    $pluginRuns = @()
    $cycleDeltas = @()
    for ($cycle = 1; $cycle -le $Repeats; $cycle++) {
        # Alternate the order so warm disk/OS caches do not bias one side.
        $order = if ($cycle % 2 -eq 1) { @("baseline", "plugin") } else { @("plugin", "baseline") }
        $bRun = $null
        $pRun = $null
        foreach ($kind in $order) {
            if ($kind -eq "baseline") {
                Write-Host "[obs-bench] cycle ${cycle}/${Repeats}: baseline OBS (no TikTok plugin)..."
                $bRun = Measure-ObsRun -ObsRootPath $baselineRoot -Label "baseline-$cycle" -DataDir (New-DataDir "baseline-$cycle") -ExpectPlugin $false
                if (Get-Process -Name "obs64" -ErrorAction SilentlyContinue) { throw "Baseline OBS did not exit." }
                $baselineRuns += $bRun
            } else {
                Write-Host "[obs-bench] cycle ${cycle}/${Repeats}: OBS with TikTok LIVE Dock loaded..."
                $pRun = Measure-ObsRun -ObsRootPath $ObsRoot -Label "with-plugin-$cycle" -DataDir (New-DataDir "plugin-$cycle") -ExpectPlugin $true
                $pluginRuns += $pRun
            }
        }
        $cycleDeltas += [ordered]@{
            cycle = $cycle
            order = ($order -join " then ")
            obsWorkingSetDeltaMb = (& $round ($pRun.obs.workingSetMb - $bRun.obs.workingSetMb) 2)
            obsPrivateDeltaMb = (& $round ($pRun.obs.privateMb - $bRun.obs.privateMb) 2)
            engineWorkingSetMb = (& $round $pRun.engine.workingSetMb 2)
            enginePrivateMb = (& $round $pRun.engine.privateMb 2)
            combinedWorkingSetDeltaMb = (& $round (($pRun.obs.workingSetMb - $bRun.obs.workingSetMb) + $pRun.engine.workingSetMb) 2)
            combinedPrivateDeltaMb = (& $round (($pRun.obs.privateMb - $bRun.obs.privateMb) + $pRun.engine.privateMb) 2)
        }
    }

    function Get-Average([double[]]$Values) {
        if (-not $Values -or $Values.Count -eq 0) { return 0.0 }
        return ($Values | Measure-Object -Average).Average
    }
    $avgBaseWs = Get-Average @($baselineRuns | ForEach-Object { $_.obs.workingSetMb })
    $avgBasePriv = Get-Average @($baselineRuns | ForEach-Object { $_.obs.privateMb })
    $avgPlgWs = Get-Average @($pluginRuns | ForEach-Object { $_.obs.workingSetMb })
    $avgPlgPriv = Get-Average @($pluginRuns | ForEach-Object { $_.obs.privateMb })
    $avgEngWs = Get-Average @($pluginRuns | ForEach-Object { $_.engine.workingSetMb })
    $avgEngPriv = Get-Average @($pluginRuns | ForEach-Object { $_.engine.privateMb })
    $avgBaseCpu = Get-Average @($baselineRuns | ForEach-Object { $_.obs.cpuPercentOneCore })
    $avgPlgCpu = Get-Average @($pluginRuns | ForEach-Object { $_.obs.cpuPercentOneCore })
    $avgEngCpu = Get-Average @($pluginRuns | ForEach-Object { $_.engine.cpuPercentOneCore })
    $obsWsDelta = $avgPlgWs - $avgBaseWs
    $obsPrivDelta = $avgPlgPriv - $avgBasePriv

    $result = [ordered]@{
        benchmark = "obs-native-plugin"
        timestampUtc = (Get-Date).ToUniversalTime().ToString("o")
        obsRootCopy = $ObsRoot
        hostLogicalCpus = [Environment]::ProcessorCount
        durationSec = $DurationSec
        repeats = $Repeats
        runs = [ordered]@{ baseline = $baselineRuns; withPlugin = $pluginRuns }
        averages = [ordered]@{
            baselineObsWorkingSetMb = (& $round $avgBaseWs 2)
            baselineObsPrivateMb = (& $round $avgBasePriv 2)
            baselineObsCpuPercentOneCore = (& $round $avgBaseCpu 2)
            pluginObsWorkingSetMb = (& $round $avgPlgWs 2)
            pluginObsPrivateMb = (& $round $avgPlgPriv 2)
            pluginObsCpuPercentOneCore = (& $round $avgPlgCpu 2)
            engineWorkingSetMb = (& $round $avgEngWs 2)
            enginePrivateMb = (& $round $avgEngPriv 2)
            engineCpuPercentOneCore = (& $round $avgEngCpu 2)
        }
        perCycle = $cycleDeltas
        incremental = [ordered]@{
            obsWorkingSetDeltaMb = (& $round $obsWsDelta 2)
            obsPrivateDeltaMb = (& $round $obsPrivDelta 2)
            engineWorkingSetMb = (& $round $avgEngWs 2)
            enginePrivateMb = (& $round $avgEngPriv 2)
            combinedWorkingSetDeltaMb = (& $round ($obsWsDelta + $avgEngWs) 2)
            combinedPrivateDeltaMb = (& $round ($obsPrivDelta + $avgEngPriv) 2)
        }
        notes = "Portable OBS copy, same config/profile, idle (no monitoring, update checks disabled), alternating baseline/plugin runs. Incremental averages = (OBS with plugin - baseline OBS) + tld-engine. Working set includes shared pages and is noisy; private bytes are a better plugin-only indicator. The Node connector is not started while idle."
    }
    Write-Host "[obs-bench] measurements complete; writing result JSON..."
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutFile) | Out-Null
    $json = $result | ConvertTo-Json -Depth 6
    [System.IO.File]::WriteAllText($OutFile, $json, (New-Object System.Text.UTF8Encoding($false)))
    $resultWritten = $true
    Write-Host "[obs-bench] result written to $OutFile"
} catch {
    $failed = $true
    Write-Host "FAIL obs-bench: $($_.Exception.Message)"
} finally {
    Write-Host "[obs-bench] cleaning up temporary files..."
    Get-Process -Name "obs64" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Get-CimInstance Win32_Process -Filter "Name='tld-engine.exe'" -ErrorAction SilentlyContinue | ForEach-Object {
        if ($_.CommandLine -and $_.CommandLine.Contains($workRoot)) { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    }
    Remove-Item Env:TLD_DATA_DIR -ErrorAction SilentlyContinue
    if (Test-Path $workRoot) { Remove-Item -Recurse -Force $workRoot -ErrorAction SilentlyContinue }
    Write-Host "[obs-bench] cleanup done"
}

if ($result -and $resultWritten) {
    Write-Host ("Incremental combined RAM: working set {0} MB, private {1} MB" -f $result.incremental.combinedWorkingSetDeltaMb, $result.incremental.combinedPrivateDeltaMb)
}
if ($failed) { exit 1 }
