# Rendering Baseline Protocol

This document defines the first repeatable visual/performance baseline for VantaEngine. It is intentionally a measurement protocol, not a claim that hosted CI can benchmark a player's GPU.

## What already exists

- The procedural forest-valley sample is generated deterministically and is the normal runtime scene.
- The default camera starts at position `(3.4, 2.6, -5.5)`, yaw `-0.554` radians and pitch `-0.360` radians.
- The executable supports D3D12 by default and `--backend=d3d11` for the compatibility backend.
- D3D12 has timestamp queries for three shadow cascades, scene rendering, temporal resolve, post-processing and total measured GPU work. It accumulates and reports averages after completed samples.
- Both D3D11 and D3D12 expose presented-frame readback APIs. Both backends emit GPU timestamps: D3D12 per pass, D3D11 whole-frame.
- The manual Performance Baseline GitHub workflow records build metadata and runs tests. It is not a GPU benchmark.

These differences matter: do not compare a D3D12 GPU timestamp against D3D11 CPU frame cadence and call them equivalent measurements.

## Baseline scene

Use the built-in procedural forest valley for the first engine baseline. It exercises terrain, forest chunks, imported sample house, cascaded shadows, HDR, temporal resolve, post-processing and the GPU-driven D3D12 chunk path in one representative frame.

Keep the separate `--scene-submission-sample` as a small API smoke test only. Its cube-and-ground scene is not representative enough for performance comparisons.

## Capture configuration

Record the following for every run:

| Field | Required value |
| --- | --- |
| Commit | Full Git SHA |
| Build | Release, MSVC x64 |
| Backend | D3D12 or D3D11, reported separately |
| Resolution | 1280×720 for the initial reference run |
| Window mode | Windowed; do not resize during a run |
| Scene | Built-in procedural forest valley |
| Camera | Start position `(3.4, 2.6, -5.5)`, yaw `-0.554`, pitch `-0.360`; do not move |
| VSync | Record on/off and keep identical between comparisons |
| GPU | Exact adapter name |
| Driver | Exact driver version |
| OS | Windows version/build |
| Warm-up | 60 seconds |
| Measurement | 3 runs of 60 seconds each |

Use the same machine, power mode, display configuration, background workload and driver for before/after comparisons. Close overlays and capture tools that materially affect frame pacing. Do not compare results from different machines as if they were a controlled A/B test.

## Measurements

For each run, record:

- Average FPS and median frame time.
- 1% low FPS, or the 99th-percentile frame time. State which one is used.
- CPU process utilization and total CPU utilization.
- GPU utilization and GPU clock/power state if available.
- Dedicated and shared GPU memory, plus system RAM.
- D3D12 per-pass GPU timestamp averages and D3D11 whole-frame GPU timestamp averages from the engine log.
- Draw/triangle counts and Hi-Z rejection counters where emitted.
- Any device-removal, validation, shader-compilation or resource warnings.

Use frame-time distributions rather than a single peak FPS number. Keep CPU frame cadence, GPU execution time and presentation wait time as separate measurements. D3D12 timestamp queries exclude CPU work and presentation waits.

For each metric, retain all three run results and report the median across runs. Do not discard a slow run unless a documented external interruption invalidated it.

## Visual captures

Capture the same view at the same resolution before and after each rendering change. Save the original PNG without rescaling or recompression. Use a lossless image-difference tool for pixel comparisons, but review the images side by side as well: temporal effects, foliage animation and small camera differences can make raw pixel diffs noisy.

Both backends expose presented-frame readback APIs. The local PowerShell runner currently captures the client area externally; use the renderer readback APIs when building a future in-engine capture harness. Do not claim cross-backend pixel parity until output color-space handling is verified.

## Change acceptance

A rendering change is accepted only when all of the following are true:

1. Release build and CTest pass.
2. Both supported backends still launch, unless the change is explicitly backend-specific.
3. No new D3D debug-layer or device-removal errors are introduced.
4. The fixed-view visual capture has no unexplained regression.
5. Performance is measured with the same configuration and repeated runs.
6. The change improves a stated target or fixes a demonstrated correctness defect. If it does neither, do not keep it merely because it adds complexity.

Change one major rendering variable per commit. Keep the baseline artifacts and raw logs with the commit being evaluated.

## Known Phase 0 gaps

- No automated benchmark frame-count/exit mode; benchmark runs are stopped by the capture runner.
- D3D11 currently reports whole-frame GPU time only, not pass-level timings.
- The JSON report records system/adapter metadata and the latest GPU timing average, but it does not yet include frame-time percentiles, 1% lows, GPU utilization/clocks/power/VRAM, or the complete GPU timing time series.
- No automated runtime screenshot artifact in CI. The existing CI screenshot is for the editor, not the renderer.
- Benchmark mode freezes the camera and simulation clock. TAA history and its frame-indexed jitter still evolve, so a screenshot taken after a wall-clock warm-up is not yet a frame-exact deterministic image-regression capture.

These are explicit follow-up items. Until they are implemented and tested on Windows hardware, this protocol is a disciplined manual baseline, not a fully automated benchmark harness.


## Local capture runner

The script at scripts/benchmark/Invoke-RenderingBaseline.ps1 automates local runs and collects a basic artifact bundle. Run it from Windows PowerShell 5.1 on the machine being measured:

~~~powershell
.\scripts\benchmark\Invoke-RenderingBaseline.ps1 -Executable .\build\bin\VantaEngine.exe -Backend both -WarmupSeconds 60 -MeasureSeconds 60 -Runs 3 -PresentMonPath C:\Tools\PresentMon.exe -OutputDirectory .\artifacts\rendering-baseline
~~~

The runner launches each backend separately with --benchmark, which locks the startup camera and freezes simulation time. It captures the client area as PNG after warm-up, samples process CPU and memory once per second, and writes baseline-report.json plus raw engine logs. It records the executable SHA-256, OS/build, CPU, visible display adapters and driver versions. The actual captured window dimensions are included in each run.

PresentMon is optional and is not bundled. Supply the path to a PresentMon 2.x console executable with -PresentMonPath to capture per-frame CSV data for the engine process. The report uses MsBetweenDisplayChange for displayed-frame time percentiles and the slowest-one-percent displayed FPS metric, MsBetweenPresents for present cadence, MsBetweenAppStart for CPU frame cadence, and MsGPUTime for PresentMon's per-frame GPU timing when that column is available. The engine's own D3D12 per-pass or D3D11 whole-frame timing remains a separate measurement source.

Keep the application window unobstructed and do not interact with it during a run. The runner closes the application after each measurement. It does not change display resolution, VSync, power settings, graphics settings or the engine camera. Configure those manually and record deviations before comparing runs.

### Runner limitations

This is an artifact collector, not yet a complete performance benchmark:

- Without -PresentMonPath, frame-time percentiles and 1% lows are null. PresentMon is an optional external tool.
- It does not collect GPU utilization, clocks, power or dedicated-memory usage.
- TAA history and frame-indexed projection jitter continue to evolve; screenshots are stable-view captures, not frame-exact image-regression goldens.
- The JSON stores the latest completed GPU timing average found in each engine log, not the full time series. Raw logs remain the source of truth.
- The script has not been executed on Windows in this change. Validate it on the target PC before treating its artifacts as a trusted baseline.

The JSON uses null for unavailable GPU timing or frame-time percentile data. Never replace missing measurements with estimates or infer GPU time from process CPU utilization.
