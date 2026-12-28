[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$PresentMon,
    [Parameter(Mandatory)][string]$Baseline,
    [string]$Candidate,
    [string]$ClientRoot,
    [ValidateSet(30,60,120)] [int]$Fps = 60,
    [ValidateSet(0,720,1080)] [int]$Resolution = 720,
    [ValidateRange(1,100)] [int]$Bitrate = 16,
    [switch]$Audio,
    [switch]$Background,
    [ValidateRange(5,60)] [int]$Seconds = 12,
    [ValidateSet(2,3)] [int]$Repeats = 3,
    [ValidateRange(0,600)] [int]$WaitForFocusSeconds = 0,
    [string]$Output = (Join-Path $env:TEMP ('apology-capture-ab-' + (Get-Date -Format yyyyMMdd-HHmmss-fff)))
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\scripts\ClientRoot.ps1"
if (!$ClientRoot) {
    $ClientRoot = Get-ApologyClientRoot
}
$clientExecutables = @(Get-ApologyClientPaths $ClientRoot | ForEach-Object { Join-Path $_ 'Bluestacks.exe' })
$PresentMon = (Resolve-Path -LiteralPath $PresentMon).Path
$Baseline = (Resolve-Path -LiteralPath $Baseline).Path
if ($Candidate) { $Candidate = (Resolve-Path -LiteralPath $Candidate).Path }
if (!(Get-Command nvidia-smi -ErrorAction SilentlyContinue)) { throw 'nvidia-smi is required for NVENC verification.' }

if (!('ApologyCaptureBenchmark.Windows' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
namespace ApologyCaptureBenchmark {
    public static class Windows {
        private delegate bool Visitor(IntPtr handle, IntPtr data);
        [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr root, Visitor visitor, IntPtr data);
        [DllImport("user32.dll")] private static extern bool IsWindowVisible(IntPtr handle);
        [DllImport("user32.dll", CharSet=CharSet.Unicode)] private static extern int GetClassName(IntPtr handle, StringBuilder name, int size);
        [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
        [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr handle, out uint process);
        [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr handle, out Rect rect);
        [StructLayout(LayoutKind.Sequential)] private struct Rect { public int Left, Top, Right, Bottom; }
        public static IntPtr Canvas(IntPtr root) {
            var matches = new List<IntPtr>();
            EnumChildWindows(root, (handle, data) => {
                var name = new StringBuilder(128);
                GetClassName(handle, name, name.Capacity);
                if (String.Equals(name.ToString(), "EtherealCanvas", StringComparison.OrdinalIgnoreCase)
                    && IsWindowVisible(handle) && GetClientRect(handle, out var area)
                    && area.Right > 0 && area.Bottom > 0) matches.Add(handle);
                return true;
            }, IntPtr.Zero);
            if (matches.Count != 1) throw new InvalidOperationException("Expected one visible EtherealCanvas.");
            return matches[0];
        }
        public static string Size(IntPtr handle) {
            if (!GetClientRect(handle, out var area)) throw new InvalidOperationException("Canvas unavailable.");
            return area.Right.ToString() + "x" + area.Bottom.ToString();
        }
    }
}
"@
}
$client = @(Get-Process Bluestacks | Where-Object { $_.MainWindowHandle -and $_.Path -in $clientExecutables })
if ($client.Count -ne 1) { throw 'Expected one active Apology client.' }
$root = $client[0].MainWindowHandle
$canvas = [ApologyCaptureBenchmark.Windows]::Canvas($root)
$size = [ApologyCaptureBenchmark.Windows]::Size($canvas)
$initialForeground = [ApologyCaptureBenchmark.Windows]::GetForegroundWindow()
if ($Background -and $initialForeground -in @($root, $canvas)) {
    throw 'Use the default foreground benchmark when Apology is already focused.'
}
[uint32]$playerId = 0
[ApologyCaptureBenchmark.Windows]::GetWindowThreadProcessId($canvas, [ref]$playerId) | Out-Null
$game = Get-Process -Id $playerId
if ($game.ProcessName -ne 'HD-Player') { throw 'The visible EtherealCanvas does not belong to HD-Player.' }

New-Item -Path $Output -ItemType Directory | Out-Null
$Output = (Resolve-Path -LiteralPath $Output).Path
$workers = @{ old = $Baseline; new = $Candidate }
$cases = if ($Candidate) {
    @('off','old','new','new','old','off','new','off','old')[0..($Repeats * 3 - 1)]
} else { 'off','old','old','off' }
[ordered]@{ GamePid=$playerId; Root=$root.ToInt64(); Canvas=$canvas.ToInt64(); Size=$size;
    Fps=$Fps; Resolution=$Resolution; Bitrate=$Bitrate; Audio=[bool]$Audio; Background=[bool]$Background; Seconds=$Seconds; Order=@($cases);
    Baseline=(Get-FileHash -LiteralPath $Baseline).Hash;
    Candidate=$(if ($Candidate) { (Get-FileHash -LiteralPath $Candidate).Hash }) } |
    ConvertTo-Json | Set-Content -LiteralPath "$Output\run.json" -Encoding UTF8
& nvidia-smi --query-gpu=name,driver_version,pstate,temperature.gpu,clocks.gr,utilization.gpu --format=csv |
    Set-Content -LiteralPath "$Output\nvidia.csv"

function Assert-Scene {
    $foreground = [ApologyCaptureBenchmark.Windows]::GetForegroundWindow()
    if ($Background -and $foreground -ne $initialForeground) {
        throw 'The foreground window changed during the background benchmark.'
    }
    if (!$Background -and $foreground -ne $root -and $foreground -ne $canvas) {
        throw 'Apology lost foreground focus; discard this interval and repeat with the game focused.'
    }
    if ([ApologyCaptureBenchmark.Windows]::Canvas($root) -ne $canvas -or
        [ApologyCaptureBenchmark.Windows]::Size($canvas) -ne $size -or $game.HasExited) {
        throw 'The game canvas changed.'
    }
}

if ($WaitForFocusSeconds -and !$Background) {
    $focusWait = [Diagnostics.Stopwatch]::StartNew()
    while ([ApologyCaptureBenchmark.Windows]::GetForegroundWindow() -notin @($root, $canvas) -and
        $focusWait.Elapsed.TotalSeconds -lt $WaitForFocusSeconds) {
        Start-Sleep -Milliseconds 250
    }
}
Assert-Scene
$measurements = @()
$selectedChain = $null
Write-Output $Output
for ($index = 0; $index -lt $cases.Count; $index++) {
    $case = $cases[$index]
    $base = Join-Path $Output ('{0:00}-{1}' -f $index, $case)
    $worker = $null
    $stop = $null
    try {
        Assert-Scene
        $name = 'Local\ApologyCaptureBenchmark-' + [guid]::NewGuid().ToString('N')
        if ($case -ne 'off') {
            $stop = [Threading.EventWaitHandle]::new($false, [Threading.EventResetMode]::ManualReset, $name)
            $worker = Start-Process -FilePath $workers[$case] -ArgumentList @(
                $root.ToInt64().ToString('x'), $canvas.ToInt64().ToString('x'), $PID,
                $name, $Fps, $Resolution, $Bitrate, [int][bool]$Audio, ('"{0}.mp4"' -f $base)
            ) -PassThru -WindowStyle Hidden -RedirectStandardOutput "$base.out" -RedirectStandardError "$base.err"
            $ready = [Diagnostics.Stopwatch]::StartNew()
            while (!(Select-String -LiteralPath "$base.out" -SimpleMatch 'RECORDING' -Quiet)) {
                if ($worker.HasExited -or $ready.Elapsed.TotalSeconds -gt 12) {
                    throw "Worker did not start. Logs: $base.out and $base.err"
                }
                Start-Sleep -Milliseconds 100
            }
        }
        Start-Sleep -Seconds 3
        Assert-Scene
        $expectedSessions = [int]($case -ne 'off')
        $sessions = [int](& nvidia-smi --query-gpu=encoder.stats.sessionCount --format=csv,noheader,nounits)
        if ($sessions -ne $expectedSessions) { throw "Expected $expectedSessions NVENC sessions, found $sessions." }
        $game.Refresh()
        $startCpu = $game.TotalProcessorTime.TotalSeconds
        $startWorkerCpu = if ($worker) { $worker.TotalProcessorTime.TotalSeconds } else { 0 }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $collector = Start-Process -FilePath $PresentMon -ArgumentList @(
            '--process_id', $playerId, '--v1_metrics', '--timed', $Seconds, '--terminate_after_timed',
            '--no_console_stats', '--no_track_input', '--output_file', ('"{0}.csv"' -f $base),
            '--session_name', "ApologyCaptureBenchmark-$PID"
        ) -WindowStyle Hidden -PassThru -RedirectStandardOutput "$base.pm-out" -RedirectStandardError "$base.pm-err"
        $gpu = while (!$collector.WaitForExit(900)) {
            & nvidia-smi --query-gpu=pstate,temperature.gpu,clocks.gr,utilization.gpu,encoder.stats.averageFps,encoder.stats.sessionCount --format=csv,noheader,nounits
        }
        if ($collector.ExitCode) { throw "PresentMon failed. Logs: $base.pm-err" }
        $unexpected = @($gpu | Where-Object { $_ -notmatch ',\s*'+$expectedSessions+'\s*$' })
        if ($unexpected.Count) { throw "Unexpected GPU telemetry or NVENC session count: $($unexpected[0])" }
        $elapsed = $timer.Elapsed.TotalSeconds
        $game.Refresh()
        if ($worker) {
            $worker.Refresh()
            if ($worker.HasExited) { throw "Recording ended during measurement: $base.out" }
        }
        $gameCpu = ($game.TotalProcessorTime.TotalSeconds - $startCpu) * 100 / ($elapsed * [Environment]::ProcessorCount)
        $workerCpu = if ($worker) {
            ($worker.TotalProcessorTime.TotalSeconds - $startWorkerCpu) * 100 / ($elapsed * [Environment]::ProcessorCount)
        } else { 0 }
        Assert-Scene
        $gpu | Set-Content -LiteralPath "$base.gpu.csv"
    } finally {
        if ($stop) {
            $stop.Set() | Out-Null
            try {
                if ($worker -and !$worker.WaitForExit(15000)) { throw "Worker did not finalize: $base" }
            } finally { $stop.Dispose() }
        }
    }
    if ($worker -and ($worker.ExitCode -or !(Test-Path -LiteralPath "$base.mp4"))) {
        throw "Worker did not finalize a playable output: $base"
    }
    $chains = @(Import-Csv -LiteralPath "$base.csv" | Group-Object SwapChainAddress | Sort-Object Count -Descending)
    if (!$chains) { throw "PresentMon returned no swap chains: $base" }
    if (!$selectedChain) { $selectedChain = $chains[0].Name }
    if ($chains[0].Name -ne $selectedChain) { throw "The dominant swap chain changed: $base" }
    $culture = [Globalization.CultureInfo]::InvariantCulture
    $times = @($chains[0].Group | ForEach-Object { [double]::Parse($_.msBetweenPresents,$culture) } |
        Where-Object { $_ -gt 0 } | Sort-Object)
    if ($times.Count -lt 50) { throw "Insufficient frame intervals: $base" }
    $average = ($times | Measure-Object -Average).Average
    $slowest = $times[($times.Count-[math]::Ceiling($times.Count*0.01))..($times.Count-1)]
    $summary = [pscustomobject]@{
        Case=$case; Frames=$times.Count; SwapChain=$selectedChain; FPS=[math]::Round(1000/$average,2)
        P95ms=[math]::Round($times[[math]::Ceiling($times.Count*0.95)-1],3)
        P99ms=[math]::Round($times[[math]::Ceiling($times.Count*0.99)-1],3)
        OnePercentLow=[math]::Round(1000/($slowest | Measure-Object -Average).Average,2)
        GameCPU=[math]::Round($gameCpu,2); CaptureCPU=[math]::Round($workerCpu,2)
        PresentModes=($chains[0].Group | Group-Object PresentMode | Sort-Object Count -Descending |
            ForEach-Object {"$($_.Name)=$($_.Count)"}) -join '; '
    }
    $measurements += $summary
    $measurements | Export-Csv -LiteralPath "$Output\summary.csv" -NoTypeInformation
    $summary | ConvertTo-Json -Compress
}

