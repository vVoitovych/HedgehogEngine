# HedgehogRenderer (static lib, namespace `Renderer`)

The Vulkan renderer: views, render graphs, passes, GPU resources. Design is `RENDERING.md`; pass types are in
`src/Graph/Passes/CLAUDE.md`. Namespace is `Renderer` (legacy `HR` in ResourceRegistry: converge when touching it).

## Boundaries

- Never includes the ECS, the engine module or ImGui (boundary rule 2). It reads the engine through HedgehogCommon's
  `IResourceCatalog` and HedgehogExtract's `RenderScene`, both header-only.
- `api/HedgehogRenderer/Renderer.hpp` is the public surface: `RenderFrame`, `SyncResources`, `Cleanup`, views
  (`CreateView`/`UpdateView`/`DestroyView`, `SetCameraTargetOverride`), targets (`DeclareTarget`, `ResizeTarget`,
  `GetTargetTexture`), graph assets and pass types for tools, present mode, timings. `src/` is private.
- ImGui belongs to the Editor: the result view's `Ui` pass hands the editor its colour target through a `UiCallback`;
  the `DeviceReadyCallback` gives the app the device and swapchain format once at construction.

## The frame (`src/Renderer/FrameRenderer`)

Caller order each frame: extract a `RenderScene`, `SyncResources(catalog)`, `RenderFrame(scene)`. `RenderFrame` owns
the whole lifecycle inline: fence wait, resize before acquire, sync UI textures, environment and colour LUT,
particles, the **shared phase** (shadow atlas and particle simulation, once per frame), one graph per view, one
execute, present.

- Views: the editor has three: `scene` (flycam into the `scene` target), `game` (the scene camera redirected to the
  `game` target), `result` (no camera; draws the editor into `main`). A 0x0 target drops its view and its passes.
  Game-mode and Game.exe have the game view only. Views are ordered writer-before-reader; priority breaks ties.
- Culling per view: layer mask and frustum; instances split by material alpha mode (opaque, cutoff, transparent) and
  rigid vs skinned; editor-layer instances go to the overlay. Each view picks each instance's LOD
  (`SelectMeshLod`, screen-size thresholds), so the extracted scene never changes. Transparent lists are sorted back to
  front per view.
- `GraphFrameData` is what passes read: instance lists, materials' draw info, joint palette, light/shadow/environment
  uniforms, UI geometry, debug lines, particle buffers, post-process settings.

## Render graph (`src/Graph/`)

Declaration (`GraphBuilder`, `RGPassBuilder` with versioned handles), compilation (`GraphCompiler`: culling,
topological sort, **barrier derivation**, validation), execution (`RenderGraphRuntime`, `FrameArena`, `ResourcePool`).
Order comes only from the compiler's sort; never hand-order passes or add manual barriers. The compiler also
inserts UAV-to-UAV barriers itself: between two passes using a buffer as UAV, and at the first write of an imported
buffer whose initial state is `UnorderedAccess` (so a frame's compute waits for the last frame's).

- Graphs are data: `assets/Graphs/{scene,game,result}.graph` (schema v2, with `imports` of the shared phase's
  resources), parsed strictly and hot-reloaded with last-known-good fallback (`GraphAssetLibrary`, from disk or, through
  `RegisterMountedDirectory` and `FindOrLoad(reference, files)`, from any mount by virtual path). A camera may name
  any `.graph` file; `GraphReference` normalizes it. `DiagnoseGraph` checks a graph without a GPU (the editor uses it).
- Transients are pooled by descriptor hash; persistent and imported resources carry their last state across frames
  (`ImportBuffer(..., initialState)`, `GetLastFinalState`).
- Every shipped graph has a hand-written C++ twin in RenderGraphTest, compared through `GraphPlanOracle`.

## Resources (`src/ResourceRegistry/`)

Meshes in shared vertex/index buffers (positions, UVs, normals, tangents, joints, weights as separate streams; LOD
index ranges appended after each mesh's own indices), materials as descriptor sets (`MaterialUniform`, std140, 64
bytes, plus five texture slots with neutral defaults), textures cached once per file and encoding
(`FS::MakeAssetKey`). A texture with a packaged `.dds` sibling uploads it compressed; otherwise the image uploads with
GPU-generated mips. Terrain and UI texture sets, fonts, environment cubes (baked once per map per session) live here or
in `src/Environment`.

Fixed budgets (each warns once when exceeded): `MAX_UI_TEXTURE_SETS` 256 (particle textures share the UI sets),
`MAX_UI_FONT_SETS` 64, `MAX_TERRAIN_SETS` 64; per-frame rings in `GraphPassServices` (see `src/Graph/Passes/CLAUDE.md`).

## Profiling

`TimedCommandList` wraps a command list to timestamp every command; per-pass GPU times, the GPU timeline and per-command
timing (off by default, `SetCommandGpuTiming`) feed `--benchmark` and the editor's Profiler. `FrameStats` is what
`--benchmark` reports.

## Verification

No unit tests for GPU code by design. After any renderer, RHI or shader change run, in Debug, `Editor.exe --smoke-test`
and `Editor.exe --game-mode` (both fail on any validation error). A frame-loop or pass change needs before/after
`--benchmark` numbers in Release (`PERFORMANCE.md`). Shaders compile to SPIR-V in the Shaders project's pre-build step
(`ThirdParty/glslc/CompileShaders.bat`).

`RenderGraphTest` (`tests/`) compiles the graph's sources directly (not the static lib), links only HedgehogMath,
FileSystem, Logger, Profiler and yaml-cpp, and fakes the device with `TestRHIDoubles.hpp`; `RecordingCommandList` logs
every command so pass recording is asserted command by command. Pure helpers (uniform packing, culling, LOD
selection, stream packing) are compiled in from `src/` and tested there too.
