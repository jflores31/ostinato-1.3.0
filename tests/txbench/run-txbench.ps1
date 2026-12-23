# Measures the TX of a drone on the Npcap loopback adapter with txbenchtool
# (OST-400, docs/next/TX_BASELINE_REPORT.md). Windows PowerShell 5.1.
#
#   run-txbench.ps1 -DroneDir <folder with drone.exe and drone.ini> `
#                   -Tool <txbenchtool.exe> -Label <text> `
#                   [-Port 7878] [-Runs 3] [-Scenarios <names>] [-NoDroneLogs]
#
# It starts ONE drone (drone.exe -d -p <Port>) with the drone.ini of -DroneDir,
# calls txbenchtool once per scenario and run, adds the CPU seconds and the
# peak memory of drone (resident and committed, since drone started) to each
# JSON line, and stops the drone it started (by its
# process id, also if something fails). Before it starts anything it checks the
# drone.ini: RpcServer/Address is 127.0.0.1 and PortList/Include is the loopback
# adapter only (tests/txbench/drone.ini is the template). It never writes in
# -DroneDir: the only folder it writes is out/txbench/results of this repository.
#
# -d turns the log of drone on, which is what the baseline of OST-400 asked for;
# the log costs time in the build of the packet list. -NoDroneLogs leaves it out.
#
# It sends real traffic through the loopback adapter: run it only with approval.
param(
    [Parameter(Mandatory = $true)][string]$DroneDir,
    [Parameter(Mandatory = $true)][string]$Tool,
    [Parameter(Mandatory = $true)][string]$Label,
    [int]$Port = 7878,
    [int]$Runs = 3,
    [string[]]$Scenarios = @('single-topspeed', 'single-10k', 'interleaved-1000', 'sequential-10000'),
    [switch]$NoDroneLogs
)

$ErrorActionPreference = 'Stop'

$knownScenarios = @('single-topspeed', 'single-10k', 'interleaved-1000', 'sequential-10000')
# The only names the Include of the drone.ini may have
$loopbackNames = @('Adapter for loopback traffic capture', '\Device\NPF_Loopback')

function Get-IniValue([string[]]$Lines, [string]$Section, [string]$Key) {
    # The values of Key in Section (every one, in order)
    $current = ''
    $found = @()
    foreach ($line in $Lines) {
        $text = $line.Trim()
        if ($text -match '^\[(.+)\]$') {
            $current = $Matches[1]
        }
        elseif ($current -eq $Section -and $text -match '^([^=;#]+)=(.*)$' -and $Matches[1].Trim() -eq $Key) {
            $found += $Matches[2].Trim().Trim('"')
        }
    }
    return , $found
}

# ---- Checks: nothing is started or written until all of them pass
if ($Label -notmatch '^[A-Za-z0-9._-]+$') { throw "-Label may only have letters, digits, '.', '_' and '-'" }
if ($Port -lt 1 -or $Port -gt 65535) { throw '-Port is 1 to 65535' }
if ($Runs -lt 1) { throw '-Runs is 1 or more' }
foreach ($s in $Scenarios) {
    if ($knownScenarios -notcontains $s) { throw "unknown scenario '$s' (known: $($knownScenarios -join ', '))" }
}

$droneExe = Join-Path $DroneDir 'drone.exe'
$droneIni = Join-Path $DroneDir 'drone.ini'
if (-not (Test-Path -LiteralPath $droneExe -PathType Leaf)) { throw "no drone.exe in $DroneDir" }
if (-not (Test-Path -LiteralPath $Tool -PathType Leaf)) { throw "no txbenchtool at $Tool" }
if (-not (Test-Path -LiteralPath $droneIni -PathType Leaf)) {
    throw "no drone.ini in ${DroneDir}: without it drone would use every port (copy tests/txbench/drone.ini there first)"
}

$iniLines = Get-Content -LiteralPath $droneIni
$addresses = Get-IniValue $iniLines 'RpcServer' 'Address'
if ($addresses.Count -ne 1 -or $addresses[0] -ne '127.0.0.1') {
    throw 'drone.ini: RpcServer/Address must be exactly 127.0.0.1'
}
$includes = Get-IniValue $iniLines 'PortList' 'Include'
if ($includes.Count -ne 1) { throw 'drone.ini: PortList/Include must be set once' }
$patterns = @($includes[0] -split ',' | ForEach-Object { $_.Trim().Trim('"') })
if ($patterns.Count -ne 1 -or $loopbackNames -cnotcontains $patterns[0]) {
    throw "drone.ini: PortList/Include must be only the loopback adapter ($($loopbackNames -join ' or '))"
}

if (Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue) {
    throw "something already listens on port ${Port}: it would not be the drone of this run"
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$resultsDir = Join-Path $repoRoot 'out\txbench\results'
New-Item -ItemType Directory -Force -Path $resultsDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$resultFile = Join-Path $resultsDir "$Label-$stamp.jsonl"
$droneOut = Join-Path $resultsDir "$Label-$stamp-drone-out.log"
$droneErr = Join-Path $resultsDir "$Label-$stamp-drone-err.log"
$runFile = Join-Path $resultsDir "$Label-$stamp-run.tmp"

$droneArgs = @()
if (-not $NoDroneLogs) { $droneArgs += '-d' }
$droneArgs += @('-p', "$Port")

$drone = $null
$exitCode = 0
try {
    $drone = Start-Process -FilePath $droneExe -ArgumentList $droneArgs -WorkingDirectory $DroneDir `
        -RedirectStandardOutput $droneOut -RedirectStandardError $droneErr -WindowStyle Hidden -PassThru
    Write-Host "drone started, pid $($drone.Id); waiting for 127.0.0.1:$Port"

    $listening = $false
    for ($i = 0; $i -lt 360 -and -not $listening; $i++) {
        if ($drone.HasExited) { throw "drone exited with code $($drone.ExitCode); see $droneErr" }
        $listening = [bool](Get-NetTCPConnection -State Listen -LocalPort $Port -OwningProcess $drone.Id -ErrorAction SilentlyContinue)
        if (-not $listening) { Start-Sleep -Milliseconds 250 }
    }
    if (-not $listening) { throw "drone does not listen on port $Port after 90 s; see $droneErr" }

    $utf8 = New-Object System.Text.UTF8Encoding($false)
    foreach ($scenario in $Scenarios) {
        for ($run = 1; $run -le $Runs; $run++) {
            if (Test-Path -LiteralPath $runFile) { Remove-Item -LiteralPath $runFile }
            $drone.Refresh()
            $cpuBefore = $drone.TotalProcessorTime.TotalSeconds

            Write-Host "scenario $scenario, run $run of $Runs"
            & $Tool --drone "127.0.0.1:$Port" --scenario $scenario --label $Label --run $run --json $runFile
            $toolExit = $LASTEXITCODE

            $drone.Refresh()
            $cpuSeconds = $drone.TotalProcessorTime.TotalSeconds - $cpuBefore
            $peakBytes = $drone.PeakWorkingSet64
            $peakCommit = $drone.PeakPagedMemorySize64
            if ($toolExit -ne 0) { throw "txbenchtool exited with code $toolExit ($scenario, run $run)" }

            $row = (Get-Content -LiteralPath $runFile -Raw) | ConvertFrom-Json
            $row | Add-Member -NotePropertyName drone_cpu_seconds -NotePropertyValue $cpuSeconds
            $row | Add-Member -NotePropertyName drone_peak_working_set_bytes -NotePropertyValue $peakBytes
            $row | Add-Member -NotePropertyName drone_peak_commit_bytes -NotePropertyValue $peakCommit
            [System.IO.File]::AppendAllText($resultFile, (($row | ConvertTo-Json -Compress) + "`n"), $utf8)
        }
    }
    Write-Host "results: $resultFile"
}
catch {
    Write-Host "FAILED: $($_.Exception.Message)"
    $exitCode = 1
}
finally {
    # Only the drone this script started
    if ($null -ne $drone) {
        if (-not $drone.HasExited) { Stop-Process -Id $drone.Id -Force }
        $null = $drone.WaitForExit(10000)
    }
    if (Test-Path -LiteralPath $runFile) { Remove-Item -LiteralPath $runFile }
}
exit $exitCode
