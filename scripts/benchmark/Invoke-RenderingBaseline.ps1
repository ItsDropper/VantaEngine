[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Executable,
    [ValidateSet("d3d12", "d3d11", "both")]
    [string]$Backend = "both",
    [ValidateRange(1, 3600)]
    [int]$WarmupSeconds = 60,
    [ValidateRange(5, 3600)]
    [int]$MeasureSeconds = 60,
    [ValidateRange(1, 10)]
    [int]$Runs = 3,
    [string]$OutputDirectory = ".\rendering-baseline",
    [string]$PresentMonPath = ""
)

$ErrorActionPreference = "Stop"
if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) { throw "Executable not found: $Executable" }
$Executable = (Resolve-Path -LiteralPath $Executable).Path
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
if ($PresentMonPath) {
    if (-not (Test-Path -LiteralPath $PresentMonPath -PathType Leaf)) { throw "PresentMon executable not found: $PresentMonPath" }
    $PresentMonPath = (Resolve-Path -LiteralPath $PresentMonPath).Path
}
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null

if (-not ("VantaBaseline.NativeMethods" -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
namespace VantaBaseline {
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)]
    public struct POINT { public int X, Y; }
    public static class NativeMethods {
        [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT rect);
        [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hWnd, ref POINT point);
        [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
    }
}
"@
}
Add-Type -AssemblyName System.Drawing

function Get-Median([double[]]$Values) {
    if ($Values.Count -eq 0) { return $null }
    $sorted = @($Values | Sort-Object)
    $middle = [int][Math]::Floor($sorted.Count / 2)
    if (($sorted.Count % 2) -eq 1) { return [double]$sorted[$middle] }
    return ([double]$sorted[$middle - 1] + [double]$sorted[$middle]) / 2.0
}

function Get-Percentile([double[]]$Values, [double]$Percentile) {
    if ($Values.Count -eq 0) { return $null }
    $sorted = @($Values | Sort-Object)
    $index = [int][Math]::Ceiling($Percentile * $sorted.Count) - 1
    $index = [Math]::Max(0, [Math]::Min($sorted.Count - 1, $index))
    return [double]$sorted[$index]
}

function Get-NumericColumn($Rows, [string]$ColumnName) {
    $values = [System.Collections.Generic.List[double]]::new()
    foreach ($row in $Rows) {
        $raw = $row.$ColumnName
        $value = 0.0
        if ($null -ne $raw -and [double]::TryParse([string]$raw,
                [Globalization.NumberStyles]::Float,
                [Globalization.CultureInfo]::InvariantCulture, [ref]$value) -and $value -gt 0) {
            $values.Add($value)
        }
    }
    return $values.ToArray()
}

function Save-WindowPng([System.Diagnostics.Process]$Process, [string]$Path) {
    $Process.Refresh()
    $handle = $Process.MainWindowHandle
    if ($handle -eq [IntPtr]::Zero) { throw "The process has no top-level window to capture." }
    [void][VantaBaseline.NativeMethods]::SetForegroundWindow($handle)
    Start-Sleep -Seconds 2
    $rect = New-Object VantaBaseline.RECT
    if (-not [VantaBaseline.NativeMethods]::GetClientRect($handle, [ref]$rect)) {
        throw "GetClientRect failed for process $($Process.Id)."
    }
    $origin = New-Object VantaBaseline.POINT
    $origin.X = $rect.Left
    $origin.Y = $rect.Top
    if (-not [VantaBaseline.NativeMethods]::ClientToScreen($handle, [ref]$origin)) {
        throw "ClientToScreen failed for process $($Process.Id)."
    }
    $width = $rect.Right - $rect.Left
    $height = $rect.Bottom - $rect.Top
    if ($width -le 0 -or $height -le 0) { throw "Window has invalid dimensions." }
    $bitmap = New-Object System.Drawing.Bitmap($width, $height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.CopyFromScreen($origin.X, $origin.Y, 0, 0, $bitmap.Size)
        $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $bitmap.Dispose()
    }
    return @{ width = $width; height = $height }
}

function Get-SystemMetadata {
    $cpu = Get-CimInstance Win32_Processor | Select-Object -First 1
    $gpu = @(Get-CimInstance Win32_VideoController | ForEach-Object {
        @{ name = $_.Name; driverVersion = $_.DriverVersion }
    })
    $os = Get-CimInstance Win32_OperatingSystem
    return @{
        os = "$($os.Caption) ($($os.Version), build $($os.BuildNumber))"
        cpu = $cpu.Name
        logicalProcessors = [Environment]::ProcessorCount
        gpus = $gpu
        totalPhysicalMemoryBytes = [int64]$os.TotalVisibleMemorySize * 1024
    }
}

$backends = if ($Backend -eq "both") { @("d3d12", "d3d11") } else { @($Backend) }
$metadata = Get-SystemMetadata
$results = [System.Collections.Generic.List[object]]::new()

foreach ($backendName in $backends) {
    for ($run = 1; $run -le $Runs; $run++) {
        $stem = "$backendName-run-$run"
        $stdoutPath = Join-Path $OutputDirectory "$stem.stdout.log"
        $stderrPath = Join-Path $OutputDirectory "$stem.stderr.log"
        $screenshotPath = Join-Path $OutputDirectory "$stem.png"
        $arguments = @("--backend=$backendName", "--benchmark")
        $process = Start-Process -FilePath $Executable -ArgumentList $arguments -PassThru -WindowStyle Normal -RedirectStandardOutput $stdoutPath -RedirectStandardError $stderrPath

        try {
            $deadline = (Get-Date).AddSeconds($WarmupSeconds)
            while ((Get-Date) -lt $deadline) {
                if ($process.HasExited) { throw "VantaEngine exited during warm-up (code $($process.ExitCode))." }
                Start-Sleep -Milliseconds 250
                $process.Refresh()
            }

            $capture = Save-WindowPng -Process $process -Path $screenshotPath
            $presentMonProcess = $null
            $presentMonCsvPath = $null
            $presentMonStdoutPath = $null
            $presentMonStderrPath = $null
            if ($PresentMonPath) {
                $presentMonCsvPath = Join-Path $OutputDirectory "$stem.presentmon.csv"
                $presentMonStdoutPath = Join-Path $OutputDirectory "$stem.presentmon.stdout.log"
                $presentMonStderrPath = Join-Path $OutputDirectory "$stem.presentmon.stderr.log"
                $presentMonArguments = '--process_id {0} --output_file "{1}" --timed {2} --terminate_after_timed --no_console_stats --v2_metrics' -f $process.Id, $presentMonCsvPath, $MeasureSeconds
                $presentMonProcess = Start-Process -FilePath $PresentMonPath -ArgumentList $presentMonArguments -PassThru -WindowStyle Hidden -RedirectStandardOutput $presentMonStdoutPath -RedirectStandardError $presentMonStderrPath
            }
            $samples = [System.Collections.Generic.List[object]]::new()
            $previousCpu = (Get-Process -Id $process.Id).CPU
            $previousTime = [DateTime]::UtcNow
            $measureDeadline = (Get-Date).AddSeconds($MeasureSeconds)

            while ((Get-Date) -lt $measureDeadline) {
                Start-Sleep -Seconds 1
                if ($process.HasExited) { throw "VantaEngine exited during measurement (code $($process.ExitCode))." }
                $current = Get-Process -Id $process.Id
                $now = [DateTime]::UtcNow
                $elapsed = ($now - $previousTime).TotalSeconds
                $cpuDelta = [Math]::Max(0.0, [double]$current.CPU - [double]$previousCpu)
                $cpuPercent = if ($elapsed -gt 0) { 100.0 * $cpuDelta / $elapsed / [Environment]::ProcessorCount } else { 0.0 }
                $samples.Add(@{
                    timestampUtc = $now.ToString("o")
                    processCpuPercent = [Math]::Round($cpuPercent, 2)
                    workingSetBytes = [int64]$current.WorkingSet64
                    privateBytes = [int64]$current.PrivateMemorySize64
                })
                $previousCpu = $current.CPU
                $previousTime = $now
            }

            if ($presentMonProcess -ne $null) {
                if (-not $presentMonProcess.WaitForExit(15000)) {
                    $presentMonProcess.Kill()
                    throw "PresentMon did not finish its timed capture."
                }
                if ($presentMonProcess.ExitCode -ne 0) {
                    throw "PresentMon exited with code $($presentMonProcess.ExitCode). See $presentMonStderrPath."
                }
            }

            $frameTimeStats = $null
            $cpuFrameCadence = $null
            $presentCadence = $null
            $presentMonGpuTiming = $null
            if ($presentMonCsvPath -and (Test-Path -LiteralPath $presentMonCsvPath -PathType Leaf)) {
                $frameRows = @(Import-Csv -LiteralPath $presentMonCsvPath)
                $displayIntervals = @(Get-NumericColumn $frameRows "MsBetweenDisplayChange")
                if ($displayIntervals.Count -gt 0) {
                    $slowestCount = [Math]::Max(1, [int][Math]::Ceiling($displayIntervals.Count * 0.01))
                    $slowestIntervals = @($displayIntervals | Sort-Object -Descending | Select-Object -First $slowestCount)
                    $slowestAverage = ($slowestIntervals | Measure-Object -Average).Average
                    $frameTimeStats = @{
                        sourceMetric = "MsBetweenDisplayChange"
                        frameCount = $displayIntervals.Count
                        averageMs = [Math]::Round((($displayIntervals | Measure-Object -Average).Average), 4)
                        medianMs = [Math]::Round((Get-Median $displayIntervals), 4)
                        p95Ms = [Math]::Round((Get-Percentile $displayIntervals 0.95), 4)
                        p99Ms = [Math]::Round((Get-Percentile $displayIntervals 0.99), 4)
                        onePercentLowFps = [Math]::Round((1000.0 / $slowestAverage), 2)
                    }
                }
                $presentIntervals = @(Get-NumericColumn $frameRows "MsBetweenPresents")
                if ($presentIntervals.Count -gt 0) {
                    $presentCadence = @{
                        sourceMetric = "MsBetweenPresents"
                        frameCount = $presentIntervals.Count
                        averageMs = [Math]::Round((($presentIntervals | Measure-Object -Average).Average), 4)
                        p95Ms = [Math]::Round((Get-Percentile $presentIntervals 0.95), 4)
                    }
                }
                $appIntervals = @(Get-NumericColumn $frameRows "MsBetweenAppStart")
                if ($appIntervals.Count -gt 0) {
                    $cpuFrameCadence = @{
                        sourceMetric = "MsBetweenAppStart"
                        frameCount = $appIntervals.Count
                        averageMs = [Math]::Round((($appIntervals | Measure-Object -Average).Average), 4)
                        p95Ms = [Math]::Round((Get-Percentile $appIntervals 0.95), 4)
                    }
                }
                $gpuTimes = @(Get-NumericColumn $frameRows "MsGPUTime")
                if ($gpuTimes.Count -gt 0) {
                    $presentMonGpuTiming = @{
                        sourceMetric = "MsGPUTime"
                        frameCount = $gpuTimes.Count
                        averageMs = [Math]::Round((($gpuTimes | Measure-Object -Average).Average), 4)
                        p95Ms = [Math]::Round((Get-Percentile $gpuTimes 0.95), 4)
                    }
                }
            }

            [void]$process.CloseMainWindow()
            if (-not $process.WaitForExit(5000)) {
                $process.Kill()
                $process.WaitForExit()
            }
            $logText = (Get-Content -LiteralPath $stdoutPath -Raw -ErrorAction SilentlyContinue) + "`n" +
                (Get-Content -LiteralPath $stderrPath -Raw -ErrorAction SilentlyContinue)
            $gpuTiming = $null
            if ($backendName -eq "d3d11") {
                $matches = [regex]::Matches($logText, 'D3D11 GPU ms \(avg (?<frames>\d+) frames\): total (?<total>[0-9]+\.[0-9]+)')
                if ($matches.Count -gt 0) {
                    $last = $matches[$matches.Count - 1]
                    $gpuTiming = @{
                        backend = "d3d11"
                        averagingFrames = [int]$last.Groups["frames"].Value
                        totalMs = [double]$last.Groups["total"].Value
                        timingWindowsLogged = $matches.Count
                    }
                }
            } else {
                $pattern = 'D3D12 GPU ms \(avg (?<frames>\d+) frames\): shadow\[near (?<near>[0-9]+\.[0-9]+), mid (?<mid>[0-9]+\.[0-9]+), far (?<far>[0-9]+\.[0-9]+)\] \| scene (?<scene>[0-9]+\.[0-9]+) \| temporal (?<temporal>[0-9]+\.[0-9]+) \| post (?<post>[0-9]+\.[0-9]+) \| total (?<total>[0-9]+\.[0-9]+)'
                $matches = [regex]::Matches($logText, $pattern)
                if ($matches.Count -gt 0) {
                    $last = $matches[$matches.Count - 1]
                    $gpuTiming = @{
                        backend = "d3d12"
                        averagingFrames = [int]$last.Groups["frames"].Value
                        shadowNearMs = [double]$last.Groups["near"].Value
                        shadowMidMs = [double]$last.Groups["mid"].Value
                        shadowFarMs = [double]$last.Groups["far"].Value
                        sceneMs = [double]$last.Groups["scene"].Value
                        temporalMs = [double]$last.Groups["temporal"].Value
                        postProcessMs = [double]$last.Groups["post"].Value
                        totalMs = [double]$last.Groups["total"].Value
                        timingWindowsLogged = $matches.Count
                    }
                }
            }

            $cpuValues = @($samples | ForEach-Object { [double]$_.processCpuPercent })
            $workingSetValues = @($samples | ForEach-Object { [double]$_.workingSetBytes })
            $privateValues = @($samples | ForEach-Object { [double]$_.privateBytes })
            $results.Add(@{
                backend = $backendName
                run = $run
                warmupSeconds = $WarmupSeconds
                measurementSeconds = $MeasureSeconds
                screenshot = [IO.Path]::GetFileName($screenshotPath)
                screenshotWidth = $capture.width
                screenshotHeight = $capture.height
                stdoutLog = [IO.Path]::GetFileName($stdoutPath)
                stderrLog = [IO.Path]::GetFileName($stderrPath)
                sampleCount = $samples.Count
                averageProcessCpuPercent = [Math]::Round((($cpuValues | Measure-Object -Average).Average), 2)
                medianProcessCpuPercent = [Math]::Round((Get-Median $cpuValues), 2)
                averageWorkingSetBytes = [int64](($workingSetValues | Measure-Object -Average).Average)
                peakWorkingSetBytes = [int64](($workingSetValues | Measure-Object -Maximum).Maximum)
                averagePrivateBytes = [int64](($privateValues | Measure-Object -Average).Average)
                samples = @($samples)
                gpuTiming = $gpuTiming
                presentMonGpuTiming = $presentMonGpuTiming
                frameTimeStats = $frameTimeStats
                presentCadence = $presentCadence
                cpuFrameCadence = $cpuFrameCadence
                presentMonCsv = if ($presentMonCsvPath) { [IO.Path]::GetFileName($presentMonCsvPath) } else { $null }
                note = if ($PresentMonPath) { "PresentMon v2 metrics included when the CSV contains valid rows." } else { "Pass -PresentMonPath to collect frame-time percentiles and PresentMon GPU timing." }
            })
        } finally {
            if ($presentMonProcess -ne $null) {
                if (-not $presentMonProcess.HasExited) { $presentMonProcess.Kill(); $presentMonProcess.WaitForExit() }
                $presentMonProcess.Dispose()
            }
            if (-not $process.HasExited) {
                [void]$process.CloseMainWindow()
                if (-not $process.WaitForExit(5000)) { $process.Kill(); $process.WaitForExit() }
            }
            $process.Dispose()
        }
    }
}

$report = @{
    schemaVersion = 1
    capturedAtUtc = [DateTime]::UtcNow.ToString("o")
    executable = $Executable
    executableSha256 = (Get-FileHash -LiteralPath $Executable -Algorithm SHA256).Hash
    configuration = @{
        backendSelection = $Backend
        resolutionTarget = "1280x720; actual client dimensions are recorded per screenshot"
        scene = "Built-in procedural forest valley"
        camera = "Default startup camera; do not interact with the window during warm-up or measurement"
        vsync = "Use the engine default; record any local changes separately"
        warmupSeconds = $WarmupSeconds
        measurementSeconds = $MeasureSeconds
        runsPerBackend = $Runs
        presentMonEnabled = [bool]$PresentMonPath
        presentMonVersion = if ($PresentMonPath) { (Get-Item -LiteralPath $PresentMonPath).VersionInfo.FileVersion } else { $null }
    }
    system = $metadata
    runs = @($results)
}
$reportPath = Join-Path $OutputDirectory "baseline-report.json"
$report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $reportPath -Encoding UTF8
Write-Host "Baseline artifacts written to $OutputDirectory"
Write-Host "Report: $reportPath"
