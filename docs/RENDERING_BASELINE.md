# Rendering Baseline Protocol

This document defines the first repeatable visual/performance baseline for VantaEngine. It is intentionally a measurement protocol, not a claim that hosted CI can benchmark a player's GPU.

## What already exists

- The procedural forest-valley sample is generated deterministically and is the normal runtime scene.
- The default camera starts at position `(3.4, 2.6, -5.5)`, yaw `-0.554` radians and pitch `-0.360` radians.
- The executable supports D3D12 by default and `--backend=d3d11` for the compatibility backend.
- D3D12 has timestamp queries for three shadow cascades, scene rendering, temporal resolve, post-processing and total measured GPU work. It accumulates and reports averages after completed samples.
- D3D12 exposes `ReadbackPresentedFrame`; D3D11 currently has no equivalent public presented-frame readback or GPU timestamp profiler.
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
- D3D12 per-pass GPU timestamp averages from the engine log.
- Draw/triangle counts and Hi-Z rejection counters where emitted.
- Any device-removal, validation, shader-compilation or resource warnings.

Use frame-time distributions rather than a single peak FPS number. Keep CPU frame cadence, GPU execution time and presentation wait time as separate measurements. D3D12 timestamp queries exclude CPU work and presentation waits.

For each metric, retain all three run results and report the median across runs. Do not discard a slow run unless a documented external interruption invalidated it.

## Visual captures

Capture the same view at the same resolution before and after each rendering change. Save the original PNG without rescaling or recompression. Use a lossless image-difference tool for pixel comparisons, but review the images side by side as well: temporal effects, foliage animation and small camera differences can make raw pixel diffs noisy.

For now, D3D12 provides the renderer's presented-frame readback API. D3D11 screenshots must be captured externally from the same fixed window and labeled as external captures. Do not claim cross-backend pixel parity until equivalent capture paths and output color-space handling are verified.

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

- No automated deterministic camera-preset/benchmark mode in the runtime.
- No equivalent D3D11 GPU timestamp profiler.
- No unified machine-readable runtime benchmark report containing frame-time percentiles, system/adapter metadata and per-pass timings.
- No automated runtime screenshot artifact in CI. The existing CI screenshot is for the editor, not the renderer.
- The current runtime's animated scene elements mean that fixed camera and fixed seed do not make every pixel temporally identical. A future benchmark mode should freeze simulation time and define an explicit frame boundary before claiming deterministic image regression tests.

These are explicit follow-up items. Until they are implemented and tested on Windows hardware, this protocol is a disciplined manual baseline, not a fully automated benchmark harness.
