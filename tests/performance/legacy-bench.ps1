<#
.SYNOPSIS
Measures the legacy Node.js TikTok LIVE Dock server (v3.x) for comparison.

.DESCRIPTION
Copies the legacy project into %TEMP% first; the original project is never
modified. The legacy server has no simulator or offline engine, so this
benchmark measures its idle/standby runtime only (startup, RAM, CPU, I/O,
shutdown). Active event processing is benchmarked for v4 with the built-in
simulator, which legacy does not have.
#>
[CmdletBinding()]
param(
    [string]$LegacyRoot = "",
    [int]$DurationSec = 20,
    [string]$OutFile = "",
    [string]$NodeExe = ""
)

$ErrorActionPreference = "Stop"
$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $OutFile) { $OutFile = Join-Path $scriptDir "results\legacy-idle.json" }
if (-not $LegacyRoot) {
    # The legacy project is a sibling of this repository on the developer machine.
    $repoRoot = Split-Path -Parent (Split-Path -Parent $scriptDir)
    $LegacyRoot = Join-Path (Split-Path -Parent $repoRoot) "tiktok-live-dock-v3.2"
}
if (-not (Test-Path (Join-Path $LegacyRoot "server.js"))) {
    throw "Legacy project not found at $LegacyRoot (expected server.js). Pass -LegacyRoot."
}
if (-not $NodeExe) {
    $bundled = Join-Path $env:TEMP "tld-node-runtime\extract\node-v22.24.0-win-x64\node.exe"
    $NodeExe = if (Test-Path $bundled) { $bundled } else { (Get-Command node.exe).Source }
}
if (-not (Test-Path $NodeExe)) { throw "node.exe not found: $NodeExe" }

$listeners = Get-NetTCPConnection -State Listen -ErrorAction SilentlyContinue | Where-Object { $_.LocalPort -in 3000, 3001 }
if ($listeners) { throw "Ports 3000/3001 are already in use; close whatever is using them before running this benchmark." }

$root = Join-Path $env:TEMP ("tld-legacy-bench-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $root | Out-Null
$appDir = Join-Path $root "app"
Copy-Item -Recurse -Force $LegacyRoot $appDir
# Do not benchmark or keep any pre-existing generated folders from the source copy.
foreach ($dir in @("node_modules", "sounds\custom")) {
    $p = Join-Path $appDir $dir
    if (Test-Path $p) { Remove-Item -Recurse -Force $p }
}

function Sample-Process([int]$ProcessId) {
    $p = Get-Process -Id $ProcessId
    $c = Get-CimInstance Win32_Process -Filter "ProcessId=$ProcessId"
    [pscustomobject]@{
        workingSet    = [int64]$p.WorkingSet64
        privateBytes  = [int64]$p.PrivateMemorySize64
        peakWorkingSet = [int64]$p.PeakWorkingSet64
        cpuSec        = [double]$p.TotalProcessorTime.TotalSeconds
        threads       = [int]$p.Threads.Count
        handles       = [int]$p.HandleCount
        readBytes     = if ($null -ne $c.ReadTransferCount) { [int64]$c.ReadTransferCount } else { 0 }
        writeBytes    = if ($null -ne $c.WriteTransferCount) { [int64]$c.WriteTransferCount } else { 0 }
    }
}
$mb = { param($b) [math]::Round($b / 1MB, 2) }
$round = { param($v, $d = 2) [math]::Round([double]$v, $d) }

$result = $null
$proc = $null
$failed = $false
try {
    Write-Host "[legacy-bench] installing legacy dependencies in temp copy..."
    Push-Location $appDir
    try {
        $npmLog = Join-Path $root "npm-install.log"
        & npm.cmd install --no-audit --no-fund --loglevel=error *> $npmLog
        if ($LASTEXITCODE -ne 0) { throw "npm install failed in the temporary legacy copy: $(Get-Content $npmLog -Raw -ErrorAction SilentlyContinue)" }
    } finally { Pop-Location }
    Write-Host "[legacy-bench] starting legacy server..."

    $outLog = Join-Path $root "stdout.log"
    $errLog = Join-Path $root "stderr.log"
    $env:NO_COLOR = "1"
    $t0 = Get-Date
    $proc = Start-Process -FilePath $NodeExe -ArgumentList "server.js" -WorkingDirectory $appDir `
        -RedirectStandardOutput $outLog -RedirectStandardError $errLog -PassThru -WindowStyle Hidden

    # Wait for the HTTP dashboard to accept connections.
    $ready = $false
    $deadline = (Get-Date).AddSeconds(25)
    while ((Get-Date) -lt $deadline) {
        if ($proc.HasExited) { throw "Legacy server exited during startup with code $($proc.ExitCode). $(Get-Content $errLog -Raw -ErrorAction SilentlyContinue)" }
        try {
            $client = New-Object System.Net.Sockets.TcpClient
            $client.Connect("127.0.0.1", 3000)
            $client.Close()
            $ready = $true
            break
        } catch { Start-Sleep -Milliseconds 100 }
    }
    if (-not $ready) { throw "Legacy HTTP server did not start listening on port 3000 within 25 seconds." }
    $startupMs = ((Get-Date) - $t0).TotalMilliseconds
    Write-Host "[legacy-bench] HTTP ready after $([math]::Round($startupMs, 0)) ms; settling 4 s..."

    $httpOk = $false
    try {
        $resp = Invoke-WebRequest -Uri "http://127.0.0.1:3000/" -UseBasicParsing -TimeoutSec 5
        $httpOk = ($resp.StatusCode -eq 200)
    } catch { }

    Start-Sleep -Milliseconds 4000
    Write-Host "[legacy-bench] sampling for $DurationSec s..."
    $pre = Sample-Process $proc.Id
    $preWall = Get-Date
    $memorySamples = @([pscustomobject]@{ tSec = 0; workingSetMb = (& $mb $pre.workingSet); privateMb = (& $mb $pre.privateBytes) })
    for ($i = 1; $i -le [math]::Floor($DurationSec / 5); $i++) {
        Start-Sleep -Seconds 5
        if ($i * 5 -lt $DurationSec) {
            $s = Sample-Process $proc.Id
            $memorySamples += [pscustomobject]@{
                tSec = $i * 5
                workingSetMb = (& $mb $s.workingSet)
                privateMb = (& $mb $s.privateBytes)
                cpuSec = (& $round $s.cpuSec 3)
            }
        }
    }
    $remaining = $DurationSec - ((Get-Date) - $preWall).TotalSeconds
    if ($remaining -gt 0) { Start-Sleep -Milliseconds ([int]($remaining * 1000)) }
    $wallSec = ((Get-Date) - $preWall).TotalSeconds
    $post = Sample-Process $proc.Id
    $logicalCpus = [Environment]::ProcessorCount

    # Shutdown measurement: terminate the legacy server the only supported way
    # in a script (it has no shutdown IPC/endpoint), then time process exit.
    Write-Host "[legacy-bench] stopping legacy server..."
    $stopWatch = [System.Diagnostics.Stopwatch]::StartNew()
    Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
    # Do not call Process.WaitForExit here: with redirected streams on
    # Windows PowerShell 5.1 it can block even after the child has exited.
    $stopDeadline = (Get-Date).AddSeconds(8)
    while ((Get-Date) -lt $stopDeadline) {
        if (-not (Get-Process -Id $proc.Id -ErrorAction SilentlyContinue)) { break }
        Start-Sleep -Milliseconds 40
    }
    $shutdownMs = $stopWatch.Elapsed.TotalMilliseconds
    Write-Host "[legacy-bench] server stopped in $([math]::Round($shutdownMs, 0)) ms"

    $logTail = @()
    if (Test-Path $outLog) {
        $fs = [System.IO.File]::Open($outLog, 'Open', 'Read', 'ReadWrite')
        try {
            $sr = New-Object System.IO.StreamReader($fs)
            $all = $sr.ReadToEnd()
            $sr.Close()
            if ($all.Length -gt 4000) { $all = $all.Substring($all.Length - 4000) }
            $logTail = @($all -split "`r?`n" | Where-Object { $_ -ne "" } | Select-Object -Last 12)
        } finally { $fs.Close() }
    }

    $cpuDelta = $post.cpuSec - $pre.cpuSec
    $result = [ordered]@{
        benchmark = "legacy-node-server"
        mode = "idle/standby"
        timestampUtc = (Get-Date).ToUniversalTime().ToString("o")
        legacyVersion = "1.0.0 (package.json; legacy v3.x source)"
        node = (& $NodeExe -v)
        host = [ordered]@{
            logicalCpus = $logicalCpus
            node = (& $NodeExe -v)
        }
        startupToHttpReadyMs = (& $round $startupMs 1)
        measuredDurationSec = (& $round $wallSec 2)
        httpDashboardOk = $httpOk
        shutdownMs = (& $round $shutdownMs 1)
        process = [ordered]@{
            workingSetMb = (& $mb $post.workingSet)
            privateMb = (& $mb $post.privateBytes)
            peakWorkingSetMb = (& $mb $post.peakWorkingSet)
            workingSetDeltaMb = (& $mb ($post.workingSet - $pre.workingSet))
            privateDeltaMb = (& $mb ($post.privateBytes - $pre.privateBytes))
            threads = $post.threads
            handles = $post.handles
            cpuSeconds = (& $round $cpuDelta 3)
            cpuPercentOneCore = (& $round (($cpuDelta / $wallSec) * 100) 2)
            cpuPercentOfAllCores = (& $round (($cpuDelta / $wallSec / $logicalCpus) * 100) 2)
            readMb = (& $mb ($post.readBytes - $pre.readBytes))
            writeMb = (& $mb ($post.writeBytes - $pre.writeBytes))
            memorySamples = $memorySamples
        }
        notes = "Legacy server copied to a temp folder and started with the bundled Node 22.24.0 runtime. It uses its stored username 'username' and reconnects on its own schedule; no live session was active. The legacy browser docks render in OBS CEF and their memory is not included here (measured separately as the legacy OBS/CEF overhead is not available without a legacy OBS setup)."
        logTail = $logTail
    }
} catch {
    $failed = $true
    Write-Host "FAIL legacy-bench: $($_.Exception.Message)"
} finally {
    if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue }
    if (Test-Path $root) { Remove-Item -Recurse -Force $root -ErrorAction SilentlyContinue }
    Remove-Item Env:NO_COLOR -ErrorAction SilentlyContinue
}

Write-Host "[legacy-bench] done (failed=$failed)"
if ($result) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutFile) | Out-Null
    $json = $result | ConvertTo-Json -Depth 8
    Set-Content -Path $OutFile -Value $json -Encoding UTF8
    Write-Output $json
    Write-Host "Wrote $OutFile"
}
if ($failed) { exit 1 }
exit 0
