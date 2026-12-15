# VantaEngine

VantaEngine is an early-stage native C++23 3D game engine designed for direct control, a small dependency footprint, and fast iteration without a heavyweight editor.

> **Current milestone:** native Direct3D 12 scene renderer with a deterministic procedural forest valley, terrain, cabins, road, creek, vegetation, indexed geometry, depth testing, directional lighting, atmospheric fog, and a free-fly camera. A Direct3D 11 compatibility renderer remains available.

## Scriptable asset workflow

A dependency-free Python SDK now lets project scripts author procedural models.
Windows CI tests the SDK, generates a starter cabin, imports that exact OBJ
through the native C++ importer, and publishes the OBJ/MTL/metadata as a
workflow artifact. See [the Python model workflow](docs/PYTHON_MODEL_WORKFLOW.md)
and the [starter project](projects/starter).

## What runs right now

Launching the engine opens a 1280×720 native window and renders a real-time forest-valley environment: rolling terrain, a winding gravel road with worn center markings and shoulders, a rocky stream, multiple timber cabins with pitched roofs, board siding, windows, doors, porches and chimneys, timber fences, utility poles, fallen logs, angular boulders, undergrowth, and thousands of grass blades. These deterministic scene meshes are generated at startup and merged into a small number of GPU buffers. Geometry is rendered live through Direct3D 12; this is not a prerecorded animation or a UI mock-up.

The renderer now includes:
- Indexed triangle geometry with per-face normals and color.
- Procedural broadleaf trees assembled from recursively forked tapered limbs, fine twigs, and pointed individual leaf geometry; conifers use irregular boughs, secondary twigs, and needle blades instead of stacked cone crowns.
- Seeded procedural generation keeps tree structure deterministic while varying branch angles, taper, foliage placement, and seasonal color.
- Performance-conscious foliage wind in the Direct3D 12 scene and shadow passes uses triangle-wave arithmetic rather than per-vertex trigonometric functions.
- Procedural forest density and branch/needle budgets are capped to keep the generated static mesh from ballooning; broadleaf trees retain recursive branching and individual leaf geometry, while conifers keep tiered boughs and needle detail.
- Native glTF 2.0/GLB and OBJ model import paths, with PBR material and external texture handling where supported; imported high-quality assets and generated vegetation can coexist in the same renderer.
- Left-handed perspective and view matrices from the engine's math layer.
- A depth/stencil buffer and depth testing.
- Cook–Torrance microfacet PBR shading using GGX normal distribution, Smith geometry, and Schlick Fresnel.
- A shared submitted-material contract across Direct3D 11 and Direct3D 12 for sRGB base-colour/emissive maps, linear normal and ORM maps (R=AO, G=roughness, B=metallic), emissive factors, normal strength, AO strength, alpha masking/cutoff, single-sided back-face culling, and double-sided normal orientation.
- Alpha-blended materials use back-to-front per-instance sorting, standard source-alpha compositing, and depth testing without depth writes; blended geometry is excluded from opaque shadow maps.
- Per-material base-color, roughness, and metallic factors read from MTL (`Kd`, `Pr`, `Pm`, with `Ns` as a legacy roughness fallback).
- sRGB diffuse texture sampling, deterministic CPU-generated and validated `.ttex` mip-chain packages for imported textures, GPU-generated mip chains for diffuse and linear PBR maps, seamless procedural grass/stone/wood albedo textures with triplanar projection, and ACES-style tone mapping for more physically plausible light response.
- A linear `R16G16B16A16_FLOAT` HDR scene target followed by full-screen ACES tone mapping, display transfer, thresholded 5×5 highlight bloom, and a depth-neighborhood screen-space contact-occlusion approximation. Scene shading remains linear until final composition.
- Temporal anti-aliasing with an eight-sample Halton projection-jitter sequence, depth-based world-position reconstruction, previous-frame view-projection reprojection, ping-pong HDR history, neighborhood clipping, and camera-teleport history rejection. This reduces sub-pixel shimmer, but there are no per-object motion vectors yet, so moving objects can still ghost.
- Analytic hemisphere/environment reflection lighting for PBR materials. This is an environment-lighting approximation, not full HDR environment-map convolution or a split-sum BRDF.
- A dynamic constant buffer for per-frame transforms and light-space transforms.
- Three camera-relative 2048×2048 cascaded directional shadow depth passes for terrain, forest, imported house, and props, with distance-based cascade selection, slope-aware depth bias, and 3×3 PCF filtering.
- Window resize handling and a continuously updated frame loop.
- Procedural 128×128 rolling terrain with gradient-derived normals, altitude/slope biome coloring, and tiled UVs.
- A deterministic conifer forest with varied trunk and crown sizes, layered boughs, exposed buttress roots, bark grooves, ferns, shrubs, angular boulders, fallen timber with branch stubs and cut ends, and merged geometry to limit draw calls.
- A winding gravel access road with shoulders, broken center paint, hundreds of individually varied gravel stones, and a stream with irregular rock banks.
- Multiple timber cabins with individual overlapping roof shingles, horizontal side-wall weatherboards, vertical front siding, pane mullions, door planks and latch, porch boards, stone foundation courses, chimney mortar seams, fascia, and steps.
- Timber fence runs, roadside utility poles, thousands of crossed grass blades, scattered leaf litter and twigs, small wildflowers, and layered world-space shader noise, seamless generated grass/stone/wood texture tiles, triplanar projection on natural surfaces, and procedural roughness breakup and derivative-based micro-bump shading to reduce obvious repetition and give surfaces subtle relief.
- A full-screen sunset sky with a solar glow, per-pixel specular highlights, hemisphere-style sky fill, warm directional lighting, and distance-based atmospheric fog for depth separation.
- A keyboard-controlled free-fly camera for inspecting the scene from different angles.
- Wavefront OBJ/MTL import with positive/negative position indices, UV coordinates, supplied normals, and generated face normals when normals are absent.
- glTF 2.0/GLB static-mesh import with scene-node transforms, indexed triangle primitives, UVs, imported or generated normals, per-primitive submeshes, multiple PBR materials, base-color/normal/occlusion maps, metallic-roughness factors, and the glTF packed G (roughness) / B (metallic) channel convention. Imported normals use the inverse-transpose node transform, mirrored nodes preserve front-face winding, and external image URIs decode percent-encoded paths. Embedded data-URI/GLB images currently return a clear import error.
- MTL diffuse, tangent-space normal, roughness, metallic, and ambient-occlusion map loading through Windows Imaging Component (WIC). Diffuse is decoded as sRGB; numeric data maps remain linear. Missing maps are optional, while referenced maps must decode and upload successfully.
- UV interpolation, linear wrap sampling, sRGB diffuse sampling, and GPU-generated mip chains for diffuse, normal, roughness, metallic, and ambient-occlusion maps. Numeric maps remain in linear space.
- Startup diagnostics for NVIDIA, AMD, and Intel adapter capabilities, including D3D12 and DXR support where available.
- A native Direct3D 12 scene pipeline with flip-model swap chain, per-frame command allocators and constant buffers, explicit resource transitions, GPU fences, resize handling, and a default D3D12 launch path.
- Three 2048×2048 cascaded directional shadow maps with per-cascade depth passes, depth bias, cascade selection and 3×3 percentage-closer filtering. Shadow draws select a distance-appropriate geometry LOD.
- Depth-reprojected temporal anti-aliasing with an eight-sample Halton projection-jitter sequence, ping-pong HDR color/depth history, disocclusion rejection, neighborhood clipping and camera-cut history invalidation. Per-object motion vectors are not implemented yet, so moving geometry can still ghost.
- Imported OBJ/MTL and glTF/GLB static geometry is added to the D3D12 scene with per-submesh base-color, roughness and metallic factors. External base-color, normal, roughness/metallic and ambient-occlusion maps are uploaded to GPU textures with complete mip chains; base color uses sRGB decoding while data maps remain linear. The current sample house uses this path.
- Spatially chunked world geometry with frustum culling and three index-based LOD tiers. Medium/far tiers remove small vegetation triangles to reduce distant geometry cost while keeping a shared vertex buffer.
- D3D12 uses compute passes to classify spatial chunks for the scene and each shadow cascade, then writes indexed-draw arguments and draw/triangle counters directly into device-local UAV buffers. A per-frame hierarchical-Z pyramid is generated from scene depth using max reduction (including odd-sized mip extents); the next frame may conservatively reject stable-camera chunks only when every sampled HZB tile is nearer than the chunk's projected near bound. Camera motion, screen-edge overlap, near-plane intersections, and uncertain coverage disable occlusion rather than risk popping. Each frame owns four argument/counter streams and a depth pyramid; per-frame fences protect constant-buffer writes and readback. `ExecuteIndirect` consumes the GPU-generated count and arguments. The original CPU culling and mapped argument path remains as a fallback when compute-shader or resource initialization fails.
- Vanta Adaptive World: a shared frame-pacing controller gradually adjusts foliage LOD thresholds while preserving maximum world draw distance and using smoothing, a dead band and asymmetric recovery to avoid rapid quality swings. D3D12 feeds completed GPU timestamp measurements into the controller, falls back to CPU frame cadence if profiling is unavailable, and steps near/mid shadow geometry down under sustained GPU pressure. D3D11 continues to use CPU frame cadence. Dynamic shadow-map resolution and material budgets remain future work.
- Cook–Torrance/GGX PBR-style direct/environment lighting, multi-frequency world-space terrain shading, slope/height-based grass/soil/rock blending, linear R16G16B16A16_FLOAT HDR, ACES tone mapping, thresholded bloom, depth-neighborhood contact-occlusion approximation, procedural sky and atmospheric fog. The AO and environment lighting are still approximations rather than production GTAO and prefiltered HDR image-based lighting.
- A small sample house asset under `assets/models/` so the OBJ importer and texture path are exercised on startup. If `stone_house.glb` or `stone_house.gltf` is placed in that directory, the engine prefers it over the OBJ sample.

## Game input actions

The runtime exposes a platform-neutral action map above the low-level keyboard/mouse state. Bind multiple physical inputs to one named action; aggregate press/release edges remain correct when switching between alternate bindings.

```cpp
vanta::InputState input;
vanta::InputActionMap actions;
actions.BindKey("move_forward", 'W');
actions.BindKey("move_forward", VK_UP);
actions.BindKey("jump", VK_SPACE);
actions.BindMouseButton("aim", 1);

// Once per frame, after platform events have been polled:
actions.Evaluate(input);
if (actions.State("jump").pressed)
{
    // Start a jump.
}
if (actions.State("move_forward").down)
{
    // Apply movement for this simulation step.
}
```

Use `ActionNames()` and `Bindings(name)` to populate a controls/rebinding screen; both return owning copies, so UI code does not retain references into mutable binding storage. `Unbind()` and `ClearBindings()` take effect on the next `Evaluate()`, which emits a release edge if the action had been held.

`InputState` also exposes per-frame vertical and horizontal mouse-wheel deltas in native Windows wheel units (120 per detent). `BeginFrame()` clears transient edges, motion, and wheel deltas while preserving held keys/buttons. Focus loss releases held inputs and clears motion deltas.

## Camera controls

The camera is controllable while the VantaEngine window is focused:

- **W / A / S / D** — move horizontally relative to the camera direction.
- **Q / E** — move down / up.
- **Arrow keys** — look around.
- **Hold right mouse button + move mouse** — mouse-look.
- **Escape** — exit.

Camera movement and look input are applied by a fixed 60 Hz simulation clock, independent of render frequency. The clock bounds catch-up work after stalls, drops excess whole simulation steps rather than freezing rendering, and preserves the fractional remainder for smooth scheduling. The camera uses the engine math layer to build a view matrix each frame.

## Architecture

- core: runtime entry point, logging, fixed-step simulation clock, camera controller, hierarchical scene, validated transforms, generation-safe entities and immutable snapshots
- math: Vec3, Vec4, Quaternion, Mat4
- platform: Win32 window/event lifecycle, edge-triggered keyboard and mouse input, vertical/horizontal wheel deltas, focus-loss recovery, and configurable action bindings
- physics: generation-safe AABB collider lifecycle, filtered shape-overlap queries, deterministic sweep-and-prune broadphase pairs with trigger tagging, enter/stay/exit event tracking, and nearest-hit raycasts
- assets: backend-independent CPU model/material types, OBJ and glTF/GLB importers, validated canonical-path asset cache, and WIC image decoding; GPU upload and lifetime remain backend responsibilities
- world: deterministic procedural forest-valley sample geometry, kept outside the renderer implementation
- renderer: Direct3D 12 backend (default) and Direct3D 11 compatibility backend; API-specific shaders, GPU resources, command submission, depth and temporal-history targets

The current renderer still constructs and renders the built-in sample scene during backend initialization. A public game-owned render-scene submission API is not yet available, so the engine is not yet a drop-in runtime for a separate game repository.
- tests: GPU-independent runtime and math tests

## Renderer-independent scene submission contract

`vanta/renderer/SceneSubmission.hpp` defines the game-facing CPU contract for immutable mesh and material resources, generation-checked handles, visible instances, per-instance world matrices, and frame snapshots. It has no Direct3D types, window handles, or backend dependencies.

- Create meshes from validated indexed triangle data and scalar PBR materials (base colour, roughness, metallic). Texture paths are rejected until texture-backed game materials are implemented.
- Create instances that reference live mesh/material handles; update transforms, visibility, or resource assignments without exposing backend objects.
- Destroying a referenced mesh or material is rejected until its instances are removed.
- A built `SceneFrame` owns shared references to the immutable CPU resources, so destroying a handle cannot invalidate a frame already handed to a renderer.
- Scene mutation and frame construction are single-threaded. A completed frame snapshot may be retained by a renderer while the game builds a later frame.

Both renderer classes expose `Render(const renderer::SceneFrame&)`. This path renders the submitted game-owned scene instead of the built-in procedural valley, while retaining the backend's sky and post-processing. Mesh vertices are validated and transformed to world space with inverse-transpose normal handling, then submitted in both the visible pass and every cascaded shadow pass.

- D3D11 uploads a frame's flattened vertex/index data into dynamic write-discard buffers and uses the immediate-context resource lifetime rules.
- D3D12 uploads into per-frame upload-heap buffers. A frame slot is not reused or released until its fence has completed.
- The frame supplies view/projection matrices, camera position, elapsed time, and a monotonically increasing frame number.
- `Render(SceneFrame)` returns success/failure. `IsDeviceLost()` distinguishes device removal; callers should destroy and recreate the renderer and its window resources before resuming.
- Resize does not invalidate submitted CPU resources or the per-frame upload buffers.

This first public path intentionally supports scalar base colour, roughness, and metallic values. Non-empty material texture paths are rejected rather than silently ignored. Geometry is currently flattened and uploaded each frame; persistent per-mesh GPU caches and texture-backed game materials remain future work. Scene mutation and frame construction are single-threaded.

### External-scene sample

The executable includes a separate sample that uses only the public submission API. It creates a game-owned cube and ground mesh, owns their materials and transforms, and calls `Render(SceneFrame)`:

```powershell
.\build\bin\VantaEngine.exe --scene-submission-sample
.\build\bin\VantaEngine.exe --scene-submission-sample --backend=d3d11
```

The normal launch continues to run the engine's procedural valley sample. The scene-submission sample deliberately suppresses that valley so an external game can own the rendered scene.

## Meshlet and cluster hierarchy foundation

The renderer-independent asset pipeline can partition indexed triangle meshes into bounded meshlets with local byte-sized primitive indices, conservative bounding spheres, and normal cones. A second preprocessing step builds a deterministic spatial hierarchy over those meshlets. Internal nodes reference bounded child ranges; leaves reference the original meshlet payload through a permutation array. Parent spheres conservatively enclose their children, allowing a future GPU traversal to reject whole groups before testing individual meshlets.

The submitted-scene geometry builder now generates meshlet draw ranges and the GPU-layout hierarchy alongside the conventional indexed geometry. Meshlet indices are rebased into the packed scene vertex buffer; hierarchy node ranges, child-node references, leaf meshlet references, and per-geometry roots are rebased into scene-wide arrays. The persistent geometry cache retains these arrays when only instance transforms or visibility change, and appending a new mesh/material resource rebases all hierarchy references without rebuilding existing geometry. Multi-level and multi-batch rebasing is covered by the Windows test suite.

This is still preprocessing and upload-ready data, not active GPU traversal: the current renderer does not upload or traverse this hierarchy, select geometric LODs from it, or render through a mesh-shader path. Existing D3D12 chunk culling and Hi-Z occlusion remain the active GPU-driven path; the external submitted-scene path still uses its existing indexed draw and instance-stream contracts. The hierarchy work deliberately leaves those stream capacities and layouts unchanged.

## Math conventions

The math layer is header-only and has no Windows or graphics API dependencies.

- Vec3 supports arithmetic, dot/cross products, and safe normalization.
- Quaternion supports axis-angle creation, normalization, conjugation, multiplication, and vector rotation.
- Mat4 uses column-major storage, column vectors, and matrix-times-vector transforms. Translation occupies column 3.
- LookAtLH is a left-handed view matrix where +Z is forward.
- Perspective is left-handed and maps normalized depth to Direct3D's [0, 1] range.
- Matrix composition T * R * S * point applies scale, then rotation, then translation.

## Rendering baseline

See [the rendering baseline protocol](docs/RENDERING_BASELINE.md) for the fixed scene, camera, capture settings, measurement rules and current instrumentation gaps.

## Requirements

- Windows 10/11 x64
- Visual Studio with MSVC x64 C++ tools
- Visual Studio CMake/Ninja components, or CMake 3.25+ and Ninja on PATH
- PowerShell 5.1+

No third-party runtime dependencies: the engine uses Win32, Direct3D 11/12, DXGI, and the Windows SDK shader compiler.

## Build, test, run

From the repository root:

    git pull origin main
    .\scripts\build.ps1 -Test -Run

This builds the engine, runs CTest, then opens VantaEngine using Direct3D 12 by default. Pass `-Backend D3D11` to launch the compatibility renderer. Press Escape or close the window to exit.

Other commands:

    .\scripts\build.ps1
    .\scripts\build.ps1 -Configuration Release
    .\scripts\build.ps1 -Test
    .\scripts\build.ps1 -Clean -Test
    .\scripts\build.ps1 -Test -Run -Backend D3D11

The clean option removes only generated output in build/.

## Tests, performance diagnostics, and CI

CTest runs without creating a window or requiring a GPU. It covers frame-time clamping, fixed-step simulation accumulation and overload handling, keyboard/mouse input transitions and focus-loss recovery, collider lifecycle, filtered overlap and raycast edge cases, scene hierarchy/reparenting and transform propagation, camera movement, math, model import and asset-cache lifecycle/validation, deterministic procedural-world invariants, and the adaptive world-detail controller. The adaptive controller has deterministic timing-input tests for overload response, recovery, invalid samples, and its quality bounds.

GitHub Actions builds and tests Debug and Release on Windows. The manual **Performance Baseline** workflow repeats the Release build/tests and uploads a small build-metadata artifact (compiler configuration, executable size, commit, and test result). This catches build/test regressions; it is deliberately **not** presented as an FPS benchmark because hosted CI does not run the same GPU, driver, resolution, or scene as a player's PC.

### How to compare renderer performance without fooling yourself

1. Use the same Release build, backend, resolution, window mode, camera position/direction, and scene. Let shader/driver caches warm up first.
2. Capture several 30–60 second runs, then compare median FPS and 1% low (or frame-time percentiles), not a single peak number. Keep VSync state identical.
3. Record GPU utilization, CPU utilization, VRAM/RAM use, and whether the GPU is near full load. Compare D3D12 and D3D11 separately.
4. Change one rendering variable per commit. Keep screenshots from the same camera and compare for visual regressions before accepting a speedup.
5. If FPS does not improve, revert the optimization rather than stacking more blind changes. CPU frame cadence is not GPU timing; GPU timestamp queries and per-pass timing are still needed to identify the actual bottleneck.

The D3D12 backend reports GPU timestamp averages for each shadow cascade, scene rendering, temporal resolve, post-processing, and total measured GPU work every 120 completed frames. It also reports draw, triangle, and Hi-Z-rejected chunk counts read back from the GPU-generated indirect streams, plus the number of frames where temporal occlusion was eligible. Hi-Z occlusion is deliberately disabled during camera motion above a small stability threshold to avoid temporal popping. Conservative light-frustum culling skips shadow chunks whose bounding spheres cannot intersect a cascade's clip volume; it does not lower shadow-map resolution or shader quality. These timings exclude CPU-side work and presentation waits; use them alongside FPS and CPU/GPU utilization. CI cannot measure the player's actual GPU frame time, and no FPS improvement should be inferred from a successful compile or unit test. VS Code tasks provide build/test shortcuts; F5 launches under the MSVC debugger when the C/C++ extension is installed.

## Current limitations

- Windows backend only. D3D12 now has cascaded shadows, imported PBR material maps, temporal reprojection AA, and chunked frustum/LOD rendering, but this is still an engine prototype rather than a GTA-scale production renderer.
- The procedural valley is still handcrafted prototype geometry, not photogrammetry-quality content. Spatial LOD reduces small distant vegetation triangles, but there is no world streaming, foliage animation, occlusion-query system, baked lighting, or large-world partitioning yet.
- D3D12's contact occlusion and analytic environment lighting remain approximations; they do not replace production GTAO, prefiltered HDR image-based lighting, or ray-traced effects. Temporal AA has no per-object motion vectors, so animated objects may ghost.
- D3D12 does not yet use DXR/path tracing, per-object motion vectors, object-level occlusion queries, world streaming, or a render graph. Scene and shadow chunk visibility plus indexed indirect arguments are generated by a compute shader; a previous-frame Hi-Z pyramid provides conservative scene occlusion when the camera is nearly stationary. The CPU path remains available as an initialization fallback. Static scene vertex/index buffers and GPU culling metadata live in device-local default heaps and are populated through one-time staging uploads.
- NVIDIA DLSS is **not integrated yet**. DLSS needs NVIDIA Streamline (or the supported DLSS SDK path), motion vectors, depth, render-resolution management, and a compatible D3D12 render pipeline. Capability detection alone does not enable DLSS.
- Mouse-look and keyboard input are available through the window input state. The current scene subsystem provides hierarchical entities, validated position/rotation/scale transforms, cycle-safe reparenting with optional world-transform preservation when the resulting local matrix is representable as TRS, active-state inheritance, generation-safe entity handles and owning snapshots. The renderer-independent CPU scene-submission contract now provides immutable mesh/material resources, generation-checked handles, visibility, per-instance transforms, and owning frame snapshots. Scene mutation and snapshot construction are single-threaded; GPU upload and draw submission are not yet connected to either backend. The current physics subsystem provides validated AABB colliders, lifecycle-safe handles, layer/trigger filtering, sphere, vertical-capsule and AABB overlap queries, deterministic sweep-and-prune broadphase pair generation, enter/stay/exit contact and trigger event tracking, and nearest-hit raycasts. It does not yet provide rigid-body integration, capsule character controllers, continuous collision response, or a contact solver. The model asset store currently caches validated CPU-side model data; it does not yet own GPU mesh/texture resources or submit scene entities to either renderer. Audio, scripting, and game packaging are also not present.

## Roadmap

1. Native runtime and automated workflow. Implemented.
2. 3D math foundation. Implemented.
3. Perspective camera, depth buffer, and transform-aware indexed mesh rendering. Implemented.
4. Keyboard input and controllable free-fly camera. Implemented.
5. OBJ mesh import and textured diffuse materials. Implemented as an initial pipeline.
6. glTF 2.0 import, multi-material meshes, authored asset packs, mip-chain generation, and environment IBL.
7. Direct3D 12 scene pipeline, cascaded shadows, imported PBR maps, HDR post-processing and temporal AA. Next: motion vectors, production AO/IBL, and DXR acceleration structures.
8. NVIDIA Streamline/DLSS integration after temporal jitter, motion vectors, depth, and render-resolution control are available.
9. Cascaded PCF directional shadows in D3D12. Implemented; stabilize cascades and profile filtering.
10. D3D12 HDR tone mapping, bloom, contact AO and reprojection TAA implemented; add motion vectors and improve disocclusion handling.
11. Replace procedural placeholder assets with authored glTF environment kits and full PBR texture sets; add mouse-look, collision, and playable character movement.


## Engine architecture and build targets

The build separates the code into three independently consumable layers:

- `VantaEngine::Core` contains CPU-side scene, physics, input-action, world and
  asset systems. It has no Win32 or Direct3D link dependencies.
- `VantaEngine::AssetPipeline` contains texture processing and Windows-backed
  image/file adapters. It depends on Core but has no graphics API dependency.
- `VantaEngine::Renderer` owns D3D11/D3D12, GPU resource and submission code,
  and renderer-side geometry processing. It depends on Core and AssetPipeline,
  never the other way around.
- `VantaEngine::Runtime` is the current Win32 application composition layer:
  windowing, frame loop and selected renderer. The `VantaEngine` executable is
  the sample application built on this target.

The editor is a separate application workstream under `editor/`, not a runtime
mode. Its dependency and ownership rules are documented in
[`editor/ARCHITECTURE.md`](editor/ARCHITECTURE.md). No empty editor executable
is created before project, scene-authoring and viewport workflows exist.

This split is an architectural boundary, not a claim that all runtime systems
are platform-independent yet: the current application and both graphics
backends remain Windows-only.

### Reusable CMake runtime target

The Windows runtime is also built as the `VantaEngine::Runtime` static-library target. A separate CMake project can include this repository and link the target:

```cmake
add_subdirectory(external/VantaEngine)
target_link_libraries(MyGame PRIVATE VantaEngine::Runtime)
```

The target exports the engine include directory, C++23 requirement, and Direct3D/Win32 link dependencies. The `VantaEngine` executable is now a separate sample/entry-point target that links the same runtime library.

**Integration boundary:** this build target is reusable, but the current renderer still constructs its procedural valley internally. The public renderer entry points still accept the sample camera parameters rather than a game-owned scene. Linking the runtime does not yet provide arbitrary game-scene submission; that requires the scene/resource submission path to be implemented in both graphics backends.

The CPU hierarchy can also be converted into a fixed 48-byte, 16-byte-aligned GPU node record (`GpuMeshletHierarchyNode`). Child and leaf ranges remain in separate 32-bit index buffers; conversion validates bounds, ranges, parent relationships and root reachability before the data is eligible for upload. This is a serialization contract, not yet a live D3D12 traversal or draw path.


## DirectX Raytracing foundation

The D3D12 runtime now contains a real DXR acceleration-structure builder
(`D3D12RaytracingScene`). It queries the device's DXR tier, builds triangle BLAS
resources from GPU vertex/index buffers, builds a TLAS from caller-provided
instances, and retains the result, scratch, and instance-upload resources needed
by command execution. The builder deliberately uses a separate API and resource
ownership from the raster renderer's existing instance streams.

This is the acceleration-structure foundation only: the current scene renderer
does not yet dispatch a ray-tracing pipeline or present path-traced output.
Path tracing still requires DXR state-object/shader-table creation, ray-generation,
miss and hit shaders, material/lighting bindings, accumulation, and denoising.
DLSS 5 is not integrated; its SDK is not publicly available to independent
developers at this time.


## NVIDIA RTX technology support

VantaEngine uses Direct3D 12 as its current Windows renderer. NVIDIA support is
being added through native graphics APIs and optional NVIDIA SDKs; detecting a
capability is deliberately not reported as an integrated rendering feature.

### Hardware/API capability detection

The selected D3D12 adapter is now queried and logged for:

- DXR hardware ray-tracing tier.
- Variable Rate Shading tier.
- Mesh Shader tier.
- Sampler Feedback tier.
- Highest reported shader model (queried through Shader Model 6.9 down to 6.0).

The renderer reports these capabilities for the adapter it actually selected.
The standalone capability query can also enumerate hardware adapters and
prefers an NVIDIA adapter for its NVIDIA-focused report. The renderer's
selection policy is unchanged.

### Integration status

| Technology | Current status |
| --- | --- |
| DXR acceleration structures (BLAS/TLAS) | Renderer now builds persistent BLAS/TLAS for its static world geometry on DXR-capable adapters; imported submitted-scene geometry is not yet included |
| DXR path tracing | Not yet implemented; acceleration structures are built but no DXR state object, ray-generation pipeline, path accumulation or denoiser is active |
| DLSS Super Resolution / DLAA | Optional Streamline SDK initialization and adapter support detection implemented; render-resource tagging/evaluation not yet wired |
| DLSS Ray Reconstruction | Optional Streamline plugin loading and adapter support detection implemented; requires a real ray-traced signal and evaluation path |
| DLSS Frame Generation / Multi Frame Generation | Optional Streamline plugin loading and adapter support detection implemented; frame-generation inputs/evaluation not yet wired |
| NVIDIA Reflex | Optional Streamline integration sets Low Latency mode and emits render-submit/present markers when supported |
| NVIDIA NRD | Not integrated; the current Streamline SDK no longer exposes NRD as a feature; evaluate standalone denoising SDKs for the path tracer |
| RTXDI / ReSTIR | Not integrated; requires GPU light sampling, reservoirs and temporal/spatial reuse |
| RTX Path Tracing (RTXPT) | DXR BLAS/TLAS construction exists; no path-tracing ray pipeline or RTXPT code has been integrated |
| RTXMU | Not integrated; evaluate after acceleration-structure lifetime and allocation strategy are established |
| RTX Neural Shaders / Neural Texture Compression | Not integrated; separate SDK and asset/runtime pipeline required |
| RTX Mega Geometry / Opacity Micromaps / Shader Execution Reordering | Not integrated; requires DXR 1.2 / Shader Model 6.9 support and feature-specific data paths |
| Nsight / Aftermath diagnostics | Optional Streamline Nsight Perf plugin is loaded/queried when present; D3D12 timestamps and debug-layer validation exist; Aftermath crash dumps remain unintegrated |

NVIDIA's current public integration route for DLSS and Reflex is Streamline.
DLSS 4.5 includes Super Resolution, Ray Reconstruction, Frame Generation,
Multi Frame Generation and DLAA. DLSS 5 is not represented by a compatibility
flag or substitute effect; it will only be added through an official SDK and
supported developer integration path.

The capability report is a hardware/API inventory only. A feature becomes
"integrated" only after its real SDK or API path is implemented, validated,
and exercised in the renderer.


### Enabling the optional NVIDIA Streamline integration

Download and unpack an official NVIDIA Streamline SDK release, then configure
VantaEngine with:

```powershell
cmake -S . -B build -DVANTA_ENABLE_STREAMLINE=ON -DVANTA_STREAMLINE_SDK_ROOT="C:/SDKs/Streamline"
cmake --build build --config Release
```

The build uses Streamline's interface target and runtime DLL-copy target, while
loading `sl.interposer.dll` dynamically. Before loading it, VantaEngine checks
its Windows Authenticode signature. DXGI factory and D3D12 device creation are
routed through the interposer only after successful initialization; otherwise
the native D3D12 path remains available.

When Streamline is active, VantaEngine requests DLSS Super Resolution, DLSS
Frame Generation, DLSS Ray Reconstruction, Reflex, PC Latency markers, NVIDIA Image Scaling and the optional Nsight Perf plugin. It attaches the selected D3D12 device, checks each
feature against that adapter, enables Reflex Low Latency when supported, and
emits render-submit/present markers. The current renderer does not yet provide
DLSS/NIS input-resource tags or call their evaluation functions, so those
upscaling and generation features are not advertised as active rendering
features.


### Enabling NVIDIA Nsight Aftermath

Install the official Nsight Aftermath SDK and configure:

```powershell
cmake -S . -B build-aftermath -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DVANTA_ENABLE_AFTERMATH=ON -DVANTA_AFTERMATH_SDK_ROOT="C:/SDKs/NsightAftermath"
cmake --build build-aftermath --parallel
ctest --test-dir build-aftermath --output-on-failure
```

The expected SDK layout is `include/`, `lib/x64/GFSDK_AFTERMATH_Lib.x64.lib`,
and `lib/x64/GFSDK_AFTERMATH_Lib.x64.dll` (or the corresponding ARM64 names).
The runtime DLL is copied beside the engine executable. Crash dumps are written
to `%LOCALAPPDATA%/VantaEngine/CrashDumps` as `.nv-gpudmp` files for inspection
with Nsight Graphics. Aftermath must be initialized before D3D12 device creation;
its build also disables the D3D12 debug layer because the SDK's D3D12 interception
is not compatible with that validation layer.

The renderer emits named `Vanta.Shadows`, `Vanta.Scene`,
`Vanta.TemporalResolve` and `Vanta.PostProcess` command-list events. These
are available to GPU profilers and can be included in Aftermath crash timelines.
