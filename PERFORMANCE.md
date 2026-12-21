# Performance

## The rule

**No optimization is accepted without a before/after number from the benchmark.**
Run the benchmark on the current branch before the change and after it; a
performance PR must quote both numbers. Changes that don't move the relevant
number get rejected, no matter how clever they look.

## Running the benchmark

```
Binaries\windows-x86_64\Release\Editor.exe --benchmark [frames] [scene.yaml]
```

- Always **Release** — Debug numbers are meaningless and validation layers skew timings.
- Loads `Assets/Scenes/benchmark.yaml` of the sample project, `Projects/FeatureTest` (5×5 grid of DamagedHelmet instances,
  ~364k vertices per geometry pass, one directional light), warms up 120 frames,
  measures 600 (or `[frames]`), then logs a `FrameStats` table and exits. Pass a
  file name under `Assets/Scenes/` (e.g. `Default.yaml`) to measure another scene.
- Don't touch the window while it runs; close other GPU-heavy apps.
- Run it 2–3 times and compare medians; single runs can swing a few percent.

**What the numbers are:** CPU-side timings. Since HE-87 every frame renders
through the render graph: per-pass rows (`Shadow`, `DepthPrepass`, `Forward`,
`Gizmo`, `Ui`) measure each graph pass's command-list *recording* cost (its
barriers plus its closure), summed over the views that ran it, and
`RenderFrame(total)` includes the fence wait, swapchain acquire, queue submit
and present, so it absorbs most GPU-bound waiting. (Entries before HE-87 are the
legacy path: `InitPass`/`PresentPass` held the waiting there.) GPU pass durations need a Tracy capture (below) or future
GPU timestamp queries.

## Deep profiling (Tracy)

Release builds link the [Tracy](https://github.com/wolfpld/tracy) 0.13.1 client
(`TRACY_ENABLE` + `TRACY_ON_DEMAND` — dormant until a server connects;
`TRACY_ONLY_LOCALHOST` — it listens on 127.0.0.1:8086 only, so a shipped Release `Game.exe`
accepts no profiler from another machine). Start the Tracy server GUI on the same machine,
run the Editor (or `Game.exe`), connect (the server finds the client; by hand, use 127.0.0.1,
not `::1`), and you get per-frame zones for
every render pass (`HH_PROFILE_ZONE` in `HedgehogRenderer/src/`) plus frame
marks. Add zones to new code via `Profiler/api/Profiler.hpp`.

## Baseline

### INVALID — 2026-07-15 (HE-68)

The table below measured an **empty scene**: every entity in `benchmark.yaml` had a
`MeshComponent` but no `RenderComponent`, so `RenderSystem` never tracked them and the draw
list was always zero objects, regardless of what the "5×5 grid of DamagedHelmet instances"
description claimed. Every number in it is a no-op frame's cost (mostly `PresentPass`
fence/acquire/present overhead), not a measurement of anything rendering. Do not use it for
before/after comparisons. Kept for history, per HE-68, rather than deleted.

Recorded 2026-07-15, commit branch `architecture_improvement`.
Machine: NVIDIA GeForce RTX 2070, Windows 11, Release x64, default window size.

| Zone             | avg ms | min ms | max ms | p95 ms |
|------------------|-------:|-------:|-------:|-------:|
| InitPass         |  0.152 |  0.007 | 13.103 |  0.779 |
| ShadowmapPass    |  0.040 |  0.009 |  3.530 |  0.078 |
| DepthPrePass     |  0.009 |  0.004 |  0.063 |  0.018 |
| ForwardPass      |  0.012 |  0.005 |  0.095 |  0.024 |
| GuiPass          |  0.035 |  0.011 |  0.202 |  0.078 |
| PresentPass      |  2.002 |  0.218 |  6.287 |  3.607 |
| DrawFrame(total) |  2.263 |  0.260 | 15.796 |  4.069 |
| **Frame(wall)**  | **2.418** | 0.321 | 15.958 |  4.325 |

Average: **413.6 FPS**. Frame budget: **16.6 ms (60 FPS)** — currently ~7× headroom.

### 2026-09-21 (HE-68) — first valid baseline

`benchmark.yaml`'s 25 helmet entities now carry a `RenderComponent` (`Materials\test2.material`,
already authored for `DamagedHelmet`'s texture), so this is the first baseline recorded against
a scene that actually draws something. `--benchmark` reports **draw count = 25** (one `DrawObject`
per helmet, all in a single opaque `DrawNode`).

Recorded 2026-09-21, commit branch `HE-68-repair-benchmark-yaml`, median of 3 runs (600 frames
each, 120-frame warmup — see the raw runs below the table).
Machine: NVIDIA GeForce RTX 2070, Windows 11, Release x64, default window size.

| Zone             | avg ms | min ms | max ms | p95 ms |
|------------------|-------:|-------:|-------:|-------:|
| InitPass         |  0.235 |  0.012 |  7.147 |  0.566 |
| ShadowmapPass    |  0.047 |  0.019 |  0.528 |  0.120 |
| DepthPrePass     |  0.012 |  0.006 |  0.079 |  0.027 |
| ForwardPass      |  0.016 |  0.008 |  0.098 |  0.038 |
| GuiPass          |  0.043 |  0.014 |  1.958 |  0.093 |
| PresentPass      |  3.035 |  0.409 | 14.865 | 10.136 |
| DrawFrame(total) |  3.401 |  0.523 | 15.420 | 10.291 |
| **Frame(wall)**  | **3.619** | 0.677 | 15.894 | 10.497 |

Average: **276.3 FPS**. Frame budget: **16.6 ms (60 FPS)** — currently ~4.6× headroom.

Raw `Frame(wall)` avg across the 3 runs (median row used above): 3.819 ms, **3.619 ms**, 2.683 ms
— run-to-run swing is large relative to the sub-4ms frame cost at this scale (25 instances is
still far below the frame budget), consistent with the doc's own "single runs can swing a few
percent" note, just more visible when the absolute numbers are this small.

### 2026-09-26 (HE-87) — the editor renders through the render graph

The editor now always renders with `Renderer::RenderFrame` (scene view with the Scene
tab visible, plus the result view's UI; the hidden game panel costs nothing). Before =
master's legacy `DrawFrame`, after = this change; runs interleaved, 600 frames each.
The machine was noisier than for the entry above, so compare within this entry only.
`--benchmark` now reports **render instances = 25** for `benchmark.yaml`.

| Scene            | Before, `Frame(wall)` avg ms (runs) | After, `Frame(wall)` avg ms (runs) | Median before → after |
|------------------|-------------------------------------|------------------------------------|----------------------:|
| `benchmark.yaml` | 2.555, 2.345, 2.248                 | 2.670, 2.259, 1.889                | 2.345 → 2.259 |
| `Default.yaml`   | 2.256, 2.035, 2.223, 2.230, 2.217   | 2.415, 2.000, 1.722, 2.212, 1.865, 2.220 | 2.223 → 2.106 |

Two `Default.yaml` runs of the legacy build and one of the new build crashed during
warm-up, right after the scene's Lua script starts: a pre-existing crash, not a
rendering one.

Graph-path per-pass rows (`benchmark.yaml`, one run): `Shadow` 0.051, `DepthPrepass`
0.010, `Forward` 0.015, `Gizmo` 0.000 (nothing selected), `Ui` 0.032,
`RenderFrame(total)` 1.680 ms avg.

### 2026-10-05 (HE-262) — MAX_ENTITIES 512 → 4096, MAX_COMPONENTS 16 → 64

Every registered component type keeps a fixed array of `MAX_ENTITIES` components and every
entity a `MAX_COMPONENTS`-bit signature, so this change costs memory, not frame time. Before =
master at cc688f7, after = this change; Release, 600 frames, 3 runs each, same machine (RTX 2070),
runs not interleaved. `RenderFrame(total)` and `Frame(wall)` are averages per run, in ms.

| Scene            | `RenderFrame(total)` before (runs) | after (runs)         | Median before → after |
|------------------|------------------------------------|----------------------|----------------------:|
| `benchmark.yaml` | 1.943, 1.968, 1.936                | 1.897, 1.941, 1.760  | 1.943 → 1.897 |
| `Default.yaml`   | 1.950, 1.944, 1.947                | 1.879, 1.930, 1.973  | 1.947 → 1.930 |

| Scene            | `Frame(wall)` before (runs) | after (runs)        | Median before → after |
|------------------|-----------------------------|---------------------|----------------------:|
| `benchmark.yaml` | 2.404, 2.407, 2.374         | 2.317, 2.400, 2.152 | 2.404 → 2.317 |
| `Default.yaml`   | 2.285, 2.301, 2.280         | 2.211, 2.304, 2.309 | 2.285 → 2.304 |

No frame-time change beyond run-to-run noise (the per-frame paths never loop over
`MAX_ENTITIES`). Memory and test time do grow:

- `Game.exe --frames 300` peak working set (3 runs): 339.5, 339.6, 340.4 MB → 343.7, 342.8,
  344.0 MB, about **+4 MB** for the engine's 16 component arrays at 4096 entries.
- `Scripts\RunTests.bat Debug` wall time, build already up to date: **29 s → 41 s**. Every
  test that builds an `EngineContext` now allocates the larger arrays, and a few test helpers
  scan every id up to `MAX_ENTITIES`.

### 2026-10-09 (HE-325) — HDR target and tone mapping

Every scene and game view now renders Forward into a transient `R16G16B16A16Float` `hdr`
target and adds a `ToneMap` pass: one fullscreen triangle sampling it into the view's colour
output. That is one more pass, one more full-size render target and one more full-screen read
and write per visible view. Before = master at 583464a, after = this change; Release,
`benchmark.yaml`, 600 frames, 3 runs each, same machine (RTX 2070), same session, not
interleaved. Averages per run, in ms.

| Row                  | Before (runs)       | After (runs)        | Median before → after |
|----------------------|---------------------|---------------------|----------------------:|
| `RenderFrame(total)` | 1.876, 1.921, 1.933 | 2.041, 1.987, 1.991 | 1.921 → 1.991 |
| `Frame(wall)`        | 2.100, 2.152, 2.178 | 2.324, 2.263, 2.263 | 2.152 → 2.263 |

The `ToneMap` pass records in 0.009-0.010 ms of CPU; the rest of the ~0.1 ms is GPU time
showing up in `RenderFrame(total)`'s fence wait (the fastest frames went from 0.49-0.52 to
0.57-0.58 ms of wall time). Well inside the 16.6 ms budget; the cost scales with the views'
pixel counts, not the scene.

### 2026-10-09 (HE-326) — Cook-Torrance PBR shading and the tangent stream

The forward shader now evaluates a GGX specular lobe per light and, for normal-mapped materials,
a tangent basis; every vertex gains a 16-byte tangent stream. Before = master at 6a5a9b1, after =
this change; Release, `benchmark.yaml`, 600 frames, 3 runs each, same machine (RTX 2070), same
session, not interleaved. Averages per run, in ms.

| Row                  | Before (runs)       | After (runs)        | Median before → after |
|----------------------|---------------------|---------------------|----------------------:|
| `RenderFrame(total)` | 1.891, 1.961, 1.904 | 1.930, 1.935, 1.896 | 1.904 → 1.930 |
| `Frame(wall)`        | 2.116, 2.206, 2.152 | 2.193, 2.196, 2.142 | 2.152 → 2.193 |

No change beyond run-to-run noise: `benchmark.yaml`'s materials have no maps, so the normal-map
path is skipped, and its few lights keep the per-pixel cost small. The `Forward` pass records in
0.012-0.014 ms either way.

### 2026-10-09 (HE-328) — PCF sun shadows in the forward pass

Every forward pass now binds the shadow set and, for the sun, picks a cascade and averages 9
comparison taps at the default PCF radius of 1 (2x2-filtered each). Before = master at 7d2024e,
after = this change; Release, 600 frames, 3 runs each, same machine (RTX 2070), same session, not
interleaved. `benchmark.yaml` has no shadow-casting light (only the set binding is new);
`Physics.yaml`'s sun casts. `Frame(wall)` averages per run, in ms.

| Scene            | Before (runs)       | After (runs)        | Median before → after |
|------------------|---------------------|---------------------|----------------------:|
| `benchmark.yaml` | 2.129, 2.155, 2.171 | 2.203, 2.192, 2.212 | 2.155 → 2.203 |
| `Physics.yaml`   | 1.954, 2.032, 2.046 | 2.053, 2.023, 2.036 | 2.032 → 2.036 |

At most about 0.05 ms, near run-to-run noise. The `Shadow` pass records in 0.032-0.040 ms and
`Forward` in 0.014-0.016 ms, as before: the shadow pass already ran every frame.

### 2026-10-09 (HE-331) — Image-based lighting from the scene's environment

Every forward pass now binds the environment (its uniform, the prefiltered radiance cube and the
BRDF table) in set 3 and adds the split-sum specular and SH diffuse per pixel; a scene without an
environment binds a black 1x1 cube. Before = master at c3eefa6, after = this change; Release, 600
frames, 3 runs each, same machine (RTX 2070), same session, not interleaved. The third scene is
`Physics.yaml` with an `EnvironmentComponent` on a procedural 256x128 sky (a check scene, not
committed). `Frame(wall)` averages per run, in ms.

| Scene                   | Before (runs)       | After (runs)        | Median before → after |
|-------------------------|---------------------|---------------------|----------------------:|
| `benchmark.yaml`        | 2.270, 2.222, 2.254 | 2.319, 2.250, 2.249 | 2.254 → 2.250 |
| `Physics.yaml`          | 2.130, 2.198, 2.236 | 2.055, 2.099, 2.104 | 2.198 → 2.099 |
| Physics + environment   | 2.176, 2.063, 2.118 | 2.114, 2.165, 2.098 | 2.118 → 2.114 |

No change beyond run-to-run noise. The environment is baked once per map, at its first frame, on
the main thread: that sky took 179 ms in Release (1.7 s in Debug), logged as
`[Environment] Baked <path> ... in <n> ms.`; the BRDF table (64x64, 256 samples) is computed once
when the renderer starts.

### 2026-10-09 (HE-332) — The skybox

A `Skybox` pass now runs in every scene and game view, between `Forward` and `ToneMap`; it draws one
fullscreen triangle only when the scene has a baked environment that shows its skybox. Before =
master at 130e78b, after = this change; Release, 600 frames, 3 runs each, same machine (RTX 2070),
same session, not interleaved. The third scene is `Physics.yaml` with an `EnvironmentComponent` on
a procedural sky (a check scene, not committed), the only one that draws the sky. `Frame(wall)`
averages per run, in ms.

| Scene                   | Before (runs)       | After (runs)        | Median before → after |
|-------------------------|---------------------|---------------------|----------------------:|
| `benchmark.yaml`        | 2.192, 2.185, 2.377 | 2.173, 2.199, 2.205 | 2.192 → 2.199 |
| `Physics.yaml`          | 2.058, 2.052, 2.120 | 2.040, 2.086, 2.080 | 2.058 → 2.080 |
| Physics + environment   | 2.121, 2.158, 2.226 | 2.067, 2.071, 2.112 | 2.158 → 2.071 |

No change beyond run-to-run noise; the `Skybox` pass records in 0.007 ms with the sky drawn.

### 2026-10-09 (HE-336) — baseline after the PBR epic

The end of the PBR rendering epic (HE-319): HDR with ACES tone mapping, Cook-Torrance shading,
PCF sun shadows, image-based lighting and the skybox. `benchmark.yaml`'s 25 helmets now draw with
their imported material (`DamagedHelmet_Material_MR.material`: all five maps, emissive) instead of
`test2.material` (base colour only), and `Pbr.yaml` is the new scene that uses every feature at
once (ten spheres, the helmet, a shadowing sun, a 1K `.hdr` environment and its skybox). Release,
600 frames after a 120-frame warmup, 3 runs each, same machine (NVIDIA GeForce RTX 2070, Windows
11), same session, default window size. Average and p95 per run, in ms.

| Scene | `Frame(wall)` avg (runs) | `Frame(wall)` p95 (runs) | `RenderFrame(total)` avg (runs) |
|---|---|---|---|
| `benchmark.yaml`, `test2.material` (before) | 2.092, 2.093, 2.204 | 2.931, 2.797, 3.565 | 1.879, 1.889, 1.985 |
| `benchmark.yaml`, imported material (after) | 2.249, 2.154, 2.156 | 3.498, 2.933, 3.595 | 1.998, 1.915, 1.921 |
| `Pbr.yaml` | 2.010, 1.957, 1.979 | 2.994, 2.840, 2.553 | 1.826, 1.776, 1.797 |

Medians: `benchmark.yaml` 2.093 → 2.156 ms (all five maps sampled and the emissive added, about
+0.06 ms, near run-to-run noise) and `Pbr.yaml` 1.979 ms, about 505 FPS: **about 8× headroom
under the 16.6 ms budget**. Per-pass recording on `Pbr.yaml` (avg): Shadow 0.034, DepthPrepass
0.008, Forward 0.017, Skybox 0.006, ToneMap 0.006, Ui 0.024 ms; the rest of `RenderFrame(total)`
is the fence wait, acquire, submit and present. The environment's first-frame bake is not in
these numbers (the warmup absorbs it): 1.8 s in Debug for the 1024x512 sky at face 256.

### 2026-10-10 (HE-346) — the ForwardTransparent pass

A blended pass after the Skybox in every view graph. Neither shipped benchmark scene has a
Transparent material, so the pass records nothing; the depth prepass and forward shaders also gained
alpha cutoff since HE-344. Release, 600 frames after a 120-frame warmup, 3 runs each, same session,
`Frame(wall)` avg in ms.

| Scene | master (before) | HE-346 (after) |
|---|---|---|
| `benchmark.yaml` | 2.162, 2.216, 2.212 | 2.257, 2.152, 2.154 |
| `Pbr.yaml` | 2.027, 2.053, 2.143 | 2.052, 2.100, 2.159 |

Medians 2.212 → 2.154 and 2.053 → 2.100 ms: no change beyond run-to-run noise; `ForwardTransparent`
records in 0.000 ms when it has nothing to draw.

### 2026-10-10 (HE-353) — the selection outline

The Scene view's selection is outlined by two passes (`SelectionMask`, `SelectionOutline`) in place
of the Gizmo pass's bounds box. The benchmark selects nothing, so both record in 0.001 ms; Release,
`benchmark.yaml`, 600 frames, `Frame(wall)` avg 2.235, 2.211 and 2.209 ms (within run-to-run noise
of the HE-346 numbers). With a selection the Scene view adds one mesh draw into an R8 mask and one
fullscreen pass of 25 mask taps; the Game view never runs either.

### 2026-10-10 (HE-359) — the animator's blend stack

Animators blend through a stack of up to four clips found by index, in place of two clips found
by name every frame. `benchmark.yaml` has no animator, so it was measured on `Animated.yaml`
(two animated strips), Release, 600 frames, `Frame(wall)` avg: before 2.098, 2.061 and 1.998 ms;
after 1.999, 2.025 and 2.136 ms. The same within run-to-run noise.

### 2026-10-10 (HE-361) — animator controllers

Every animator now asks whether it has a controller (an empty-string check for those without).
On `Animated.yaml` (two animators without a controller), Release, 600 frames, `Frame(wall)`
avg 2.076, 2.032 and 2.047 ms, against HE-359's 1.999, 2.025 and 2.136 ms (the animation system
is unchanged on master since then): the same within noise. A controller adds one state machine
step per frame per animator.

### 2026-10-24 (HE-381) — GPU time per render-graph pass

Every frame now writes a GPU timestamp before the first pass and after each one (and, since HE-380,
at the command list's start and end), and reads the frame slot's previous ones back after its
fence. Release, `benchmark.yaml`, 600 frames on the RTX 2070, `RenderFrame(total)` CPU avg: before
(HE-378, HE-380) 1.737 and 1.693 ms; after 1.797, 1.760, 1.736 and 1.749 ms, `Frame(wall)` 2.168,
2.114, 2.070 and 2.089 ms against 2.094 and 2.055: within run-to-run noise. The GPU column the
report now has (`gpu avg ms`):

| Pass | GPU avg ms |
|------|------------|
| RenderFrame(total) | 0.404 |
| Shadow | 0.241 |
| DepthPrepass | 0.032 |
| Forward | 0.066 |
| Skybox | 0.001 |
| ForwardTransparent | 0.001 |
| ToneMap | 0.013 |
| SelectionMask | 0.001 |
| SelectionOutline | 0.001 |
| Gizmo | 0.001 |
| Ui | 0.041 |

The shadow atlas is most of the GPU frame; the frame is far below the 16.6 ms budget on both sides.

### 2026-10-24 (HE-379) — CPU profiling zones across the frame

The frame now opens about 150 `HH_PROFILE_ZONE`s (the frame, input, `UpdateContext`, every ECS phase,
fixed step and system hook, scripts, physics, extraction, sync, the render-graph passes); with the
profiler off, as here, each is one call and a check. Release, `benchmark.yaml`, 600 frames,
`Frame(wall)` avg: before (HE-381) 2.168, 2.114, 2.070 and 2.089 ms; after 2.079, 2.264 and 2.131 ms
(`RenderFrame(total)` 1.689, 1.856 and 1.762 ms against 1.797, 1.760, 1.736 and 1.749): within
run-to-run noise.

### 2026-10-30 (HE-389) � per-command GPU timing, off

The render graph can now record its passes through a `TimedCommandList` that writes a timestamp
after every draw, barrier, copy, blit and mipmap generation (`Renderer::SetCommandGpuTiming`). Off,
as here and by default, a frame records exactly the commands it did and only clears a list. Release,
`benchmark.yaml`, 600 frames, `Frame(wall)` avg 2.064, 1.852 and 1.835 ms (`RenderFrame(total)`
1.476, 1.368 and 1.368 ms), at or below the HE-379 runs above.

### 2026-11-16 (HE-441) — after the particle epic

Since this entry `--benchmark` enters Play after loading its scene and stops before teardown, so
particles spawn and animators and scripts run, as in a game; `benchmark.yaml` (25 static helmets
and a sun) renders exactly as before. Release, 600 frames on the RTX 2070, runs interleaved with a
build of the commit before the epic (HE-421) on the same machine and day:

| `benchmark.yaml` | Frame(wall) avg ms | RenderFrame(total) avg ms | GPU avg ms |
|------------------|--------------------|---------------------------|------------|
| Before the epic | 2.526, 2.616, 2.568 | 2.109, 2.216, 2.174 | 0.753, 0.774, 0.813 |
| After | 2.672, 2.630, 2.646 | 2.262, 2.253, 2.226 | 0.824, 0.822, 0.800 |

About 0.08 ms more per frame on average, the size of the spread between runs; the scene has no
particle system, so no particle pass records anything. (The GPU ran warmer than in the HE-389 runs
above: both rows are up alike.)

`ParticlesBenchmark.yaml`: one alpha-blended cloud of 100,000 particles (a sphere of radius 3,
100,000 a second living 1 s, `Particles/Benchmark.particle`) seen by the game camera. Two runs:

| Pass | CPU avg ms | GPU avg ms |
|------|------------|------------|
| RenderFrame(total) | 4.462, 4.443 | 2.964, 2.953 |
| ParticleSimulate | 0.024, 0.025 | 0.145, 0.140 |
| Particles sort | 0.132, 0.131 | 0.713, 0.718 |
| Particles | 0.007, 0.007 | 2.005, 1.994 |
| Frame(wall) | 4.800, 4.784 | |

Within the 16.6 ms budget. Drawing is most of it: 100,000 overlapping alpha billboards are
fill-bound. The bitonic sort of their 131,072-entry list (153 dispatches) comes next; a dispatch
sized by the alive count and a shared-memory local sort would cut it.

`Particles.yaml` (fire, smoke and sparks) measured while it plays (the HE-432 and HE-434 numbers in
CLAUDE.md were taken in Edit mode, with no particle alive): `RenderFrame(total)` 2.007 ms,
`Frame(wall)` 2.381 ms; ParticleSimulate 0.026 / 0.021 ms (CPU / GPU), the sort 0.031 / 0.059,
Particles 0.010 / 0.014, the collision depth copy 0.004 / 0.009.

### 2026-11-20 (HE-473) — loading a scene in the background

The frame that swaps `Pbr.yaml` in during Play, through `EngineContext::RequestSceneLoad` and one
`UpdateContext` (the engine alone, no renderer: so neither path counts the textures' decode or the
sky's bake, which the renderer does at the next `RenderFrame` from the file, or, after an async load,
from the prefetch store). Release, three runs each, a fresh engine per run:

| Request | Swap frame ms |
|---------|---------------|
| Synchronous | 172.3, 174.6, 175.3 |
| Asynchronous | 4.3, 4.8, 6.3 |

The background job took 182 to 501 ms (the first run cold) to parse the scene and decode its meshes,
textures and environment; the swap itself, deserializing the parsed document, 1 ms.

### 2026-11-20 (HE-504) - FXAA

`benchmark.yaml`, Release, `--benchmark 600`, two runs each. Before is master without the pass; on
is the default (no `PostProcessComponent`, so FXAA on); off is the same scene with a component whose
`AntiAliasing` is `None`, the pass passing the image through.

| Row | Before | FXAA on | FXAA off |
|-----|--------|---------|----------|
| Fxaa CPU ms | | 0.005, 0.006 | 0.005, 0.005 |
| Fxaa GPU ms | | 0.046, 0.045 | 0.013, 0.013 |
| RenderFrame(total) GPU ms | 0.403, 0.403 | 0.449, 0.447 | 0.415, 0.418 |
| Frame(wall) | 2.360, 2.421 | 2.411, 2.416 | 2.245, 2.242 |

The pass adds about 0.045 ms of GPU time on, 0.013 off; the wall times are within the run-to-run spread.

### 2026-11-20 (HE-505) - an ambient occlusion binding in the forward lighting set

`benchmark.yaml`, Release, `--benchmark 600`, two runs. Every view binds the 1x1 white texture.

| Row | Before (HE-504's FXAA on) | After |
|-----|---------------------------|-------|
| RenderFrame(total) GPU ms | 0.449, 0.447 | 0.451, 0.447 |
| Forward CPU / GPU ms | | 0.015 / 0.066, 0.017 / 0.066 |
| Frame(wall) | 2.411, 2.416 | 2.442, 2.418 |

Within noise.

### 2026-11-20 (HE-506) - SSAO

`benchmark.yaml`, Release, `--benchmark 600`, two runs each: off is the default (no component, so
the blur only clears `ao`), on a copy with a `PostProcessComponent` whose `SsaoEnabled` is true.

| Row | SSAO off | SSAO on |
|-----|----------|---------|
| Ssao CPU / GPU ms | 0.002 / 0.001, 0.002 / 0.001 | 0.010 / 0.025, 0.011 / 0.026 |
| Ssao blur CPU / GPU ms | 0.009 / 0.004, 0.009 / 0.004 | 0.005 / 0.016, 0.006 / 0.016 |
| RenderFrame(total) GPU ms | 0.454, 0.456 | 0.492, 0.493 |
| Frame(wall) | 2.274, 2.363 | 2.451, 2.440 |

Under the 1 ms GPU target: 0.04 ms on, at half the view's size.

### 2026-11-21 (HE-507) - bloom

`benchmark.yaml`, Release, `--benchmark 600`, two runs each: off is the default (no component, so
only the final pass clears `bloom`), on a copy with a `PostProcessComponent` whose `BloomEnabled` is
true. GPU ms of the chain is the sum of its eleven rows (five downsamples, four upsamples and the
final pass).

| Row | Bloom off | Bloom on |
|-----|-----------|----------|
| Bloom chain GPU ms | 0.012, 0.012 | 0.055, 0.057 |
| Bloom down 0 CPU / GPU ms | 0.001 / 0.001 | 0.006 / 0.011, 0.006 / 0.012 |
| ToneMap GPU ms | 0.014, 0.014 | 0.013, 0.013 |
| RenderFrame(total) GPU ms | 0.469, 0.469 | 0.511, 0.513 |
| Frame(wall) | 2.204, 2.415 | 2.300, 2.364 |

### 2026-11-21 (HE-508) - colour grading LUT

`benchmark.yaml`, Release, `--benchmark 600`, two runs each: no LUT (the default), and a copy with a
`PostProcessComponent` naming `Textures/Luts/Warm.png`.

| Row | No LUT | Warm.png |
|-----|--------|----------|
| ToneMap CPU / GPU ms | 0.007 / 0.014, 0.007 / 0.014 | 0.009 / 0.016, 0.007 / 0.016 |
| RenderFrame(total) GPU ms | 0.470, 0.470 | 0.472, 0.471 |
| Frame(wall) | 2.327, 2.314 | 2.263, 2.333 |

### 2026-11-21 (HE-515) - mesh levels of detail generated at load

Release, `benchmark.yaml`, before is master at HE-514 built in a worktree. Every pass still draws LOD 0;
the cost is generation at load (DamagedHelmet 10 ms) and the levels in the index buffer (the helmet's
11586 triangles, 139 KB).

| | Before | After |
|--|--------|-------|
| Start, load and one frame (`--game-mode 1`, 3 runs) | 3071, 2280, 2400 ms | 2409, 2310, 2450 ms |
| `RenderFrame(total)` GPU ms (`--benchmark`, 2 runs) | 0.467, 0.469 | 0.470, 0.469 |
| `Frame(wall)` ms | 2.476, 2.524 | 2.425, 2.474 |

Both within the run-to-run spread.

### 2026-11-21 (HE-516) - each view picks its instances' levels of detail

Release, `--benchmark 600`. Before is this commit with `FORCE_LOD0` (`ViewCulling.hpp`) set, so every
pass draws LOD 0; after picks a level per instance and view by screen size. `Lods.yaml` is 400
DamagedHelmets in 20 rows receding from the camera; the shadow casters pick their level from the
shadow view's camera, so the four cascades draw the far rows simplified too.

| Row (CPU / GPU ms) | Lods.yaml, LOD 0 | Lods.yaml, LODs | benchmark.yaml, LOD 0 | benchmark.yaml, LODs |
|--------------------|------------------|-----------------|-----------------------|----------------------|
| Shadow | 0.126 / 3.018 | 0.129 / 1.300 | 0.037 / 0.242 | 0.037 / 0.235 |
| DepthPrepass | 0.013 / 0.092 | 0.013 / 0.050 | 0.008 / 0.032 | 0.008 / 0.031 |
| Forward | 0.019 / 0.161 | 0.017 / 0.122 | 0.015 / 0.067 | 0.014 / 0.066 |
| RenderFrame(total) | 3.804 / 3.408 | 1.988 / 1.608 | 2.111 / 0.471 | 2.075 / 0.462 |
| Frame(wall) | 5.387 (185.6 FPS) | 3.523 (283.9 FPS) | 2.540 | 2.489 |

The levels halve `Lods.yaml`'s GPU frame, most of it in the shadow cascades; `benchmark.yaml`'s 5 x 5
grid, close to the camera, stays within the run-to-run spread.

### 2026-11-21 (HE-522) - compressed textures in a package

Release. `Textures.yaml` (the DamagedHelmet close up, five spheres over the terrain layers' and the
Viking room's colour maps, the Hills terrain, no post-processing) in the dev tree, where every texture
is an image, and in `Build\FeatureTest` (`PackageGame.bat`), where every one has its DDS sibling.
Texture memory is `Renderer::Cleanup`'s log; load is `--game-mode 1 Textures.yaml` start to exit,
three runs; the frame is `--benchmark 600 Textures.yaml`, two runs.

| | Dev tree (images) | Package (BC7, BC5) |
|--|-------------------|--------------------|
| Textures (compressed) | 10 (0) | 10 (10) |
| Texture memory | 113.3 MB | 28.3 MB (25 %) |
| Start, load and one frame | 3363, 2587, 2538 ms | 2371, 2409, 2385 ms |
| `RenderFrame(total)` GPU ms | 0.186, 0.186 | 0.181, 0.184 |
| `Frame(wall)` ms | 2.269, 2.321 | 2.315, 2.142 |

A quarter of the memory and no GPU mip generation at load, about 0.2 s off the warm runs; the frame
is within the run-to-run spread (the scene is light). Window captures of both at the sample's camera
differ by 0.29 per channel on average, 0.13 % of pixels by more than 8, with no visible block or
normal-map artefact on the helmet.

### 2026-11-21 (HE-520) - encoding textures for the cook

Release, CookerTest's timing case, three runs: DamagedHelmet's 2048 x 2048 albedo with its 12 mips to BC7
sRGB at `BC7_MAX_PARTITIONS` 64 and `BC7_UBER_LEVEL` 0, block rows in parallel, in 578, 580 and 571 ms
(2633 ms in Debug). The ticket's limit was 3 s, with 2 s the point to lower the quality, so the encoder
keeps bc7enc's default partitions.

### 2026-11-21 (HE-519) - compressed texture siblings

Release, `benchmark.yaml`, `--benchmark 600`, two runs, no DDS siblings in the tree (each texture costs one
existence check at its first load): `RenderFrame(total)` GPU 0.467 and 0.466 ms, `Frame(wall)` 2.350 and
2.355 ms, against HE-509's 0.469 / 0.471 and 2.409 / 2.452: no change.

### 2026-11-21 (HE-509) - the post-processing epic (HE-449)

Release, `--benchmark 600`, two runs each. Before is the commit before the epic (1ee7c239, HE-502's
merge, built in a worktree); default is `benchmark.yaml` as it ships (no component: FXAA on, the
rest recording only their clears); everything on is a copy of it with a `PostProcessComponent` turning
SSAO, bloom and the `Warm.png` grade on; and `PostProcess.yaml` is the epic's sample. Bloom's GPU time
is its eleven passes summed.

| Row (CPU / GPU ms) | Before | Default | Everything on | PostProcess.yaml |
|--------------------|--------|---------|---------------|------------------|
| Ssao | | 0.002 / 0.001 | 0.011 / 0.025 | 0.010 / 0.014 |
| Ssao blur | | 0.010 / 0.004 | 0.006 / 0.016 | 0.006 / 0.015 |
| Bloom (11 passes, GPU) | | 0.012 | 0.056 | 0.053 |
| ToneMap | 0.009 / 0.013 | 0.008 / 0.014 | 0.007 / 0.015 | 0.006 / 0.015 |
| Fxaa | | 0.005 / 0.046 | 0.005 / 0.045 | 0.004 / 0.027 |
| RenderFrame(total) GPU ms | 0.402, 0.403 | 0.469, 0.471 | 0.547, 0.547 | 0.254, 0.251 |
| Frame(wall) | 2.386, 2.414 | 2.409, 2.452 | 2.595, 2.585 | 2.332, 2.313 |

The epic adds 0.07 ms of GPU time to the default frame (FXAA most of it) and 0.15 ms with
everything on; the wall frame stays near 2.5 ms, far inside the 16.6 ms budget.

### 2026-12-20 (HE-567) - packed and loose load times

The cost of an encrypted, signed `Game.hpak` (epic HE-543) against loose files, measured on the
packaged game rather than the editor. Machine: Intel Core Ultra 9 275HX, 32 GB, NVIDIA GeForce RTX
5070 Ti, SK hynix NVMe SSD, Windows 11 Home build 26300, display at 2560 wide and 60 Hz (240 Hz
possible). Commit `2b246755` (branch `archive/HE-566-embed-keys`, stacked on HE-572), Release binaries.

Method: FeatureTest packaged twice from the same binaries into a folder outside OneDrive, 51 MB packed
and 52 MB loose:

```
Cooker.exe --project Projects\FeatureTest --out <dir>\packed --package --all-scenes --binaries <bin>
Cooker.exe --project Projects\FeatureTest --out <dir>\loose --package --all-scenes --no-pack --binaries <bin>
```

`<bin>` is `Binaries\windows-x86_64\Release`. A PowerShell script then ran each package's own
`Game.exe` from its folder: `Start-Process -PassThru -WorkingDirectory <package> -RedirectStandardOutput`,
timed with a `Stopwatch` from start to exit (window, Vulkan device, the startup scene `Default.yaml`,
the frames, teardown), with the process's `PeakWorkingSet64` read every 20 ms until it exited. Each
batch ran `--frames 1` six times per package, alternating packed and loose, then `--frames 600` three
times each for the average FPS `Game.exe` logs (frames after the first over their time). Two batches;
the second after fixing the script to read exit codes (every run there exited 0). Run 1 is each
batch's first run. It is not a cold start: the packages had just been written, so the files were in
the OS cache, and flushing that needs administrator rights.

`--frames 1`, ms / peak working set MB:

| Batch | Package | 1 | 2 | 3 | 4 | 5 | 6 | Mean ms of 2-6 |
|-------|---------|---|---|---|---|---|---|----------------|
| 1 | packed | 1625 / 398.2 | 1350 / 396.4 | 1333 / 396.5 | 1333 / 398.4 | 1449 / 397.1 | 1350 / 395.9 | 1363 |
| 1 | loose | 1910 / 393.2 | 1330 / 392.5 | 1329 / 393.1 | 1329 / 392.5 | 1330 / 392.6 | 1295 / 392.6 | 1322.6 |
| 2 | packed | 1395 / 396.0 | 1352 / 396.9 | 1317 / 397.1 | 1315 / 398.2 | 1320 / 398.2 | 1296 / 396.8 | 1320 |
| 2 | loose | 1370 / 391.6 | 1429 / 391.7 | 1299 / 393.3 | 1290 / 392.3 | 1295 / 392.0 | 1247 / 391.9 | 1312 |

`--frames 600`, average FPS / wall ms / peak working set MB:

| Batch | Package | 1 | 2 | 3 |
|-------|---------|---|---|---|
| 1 | packed | 60.3 / 11330 / 397.9 | 65.2 / 10595 / 399.3 | 65.8 / 10509 / 398.4 |
| 1 | loose | 60.5 / 11309 / 391.1 | 64.5 / 10681 / 391.0 | 60.6 / 11322 / 392.6 |
| 2 | packed | 63.6 / 10781 / 398.5 | 65.1 / 10579 / 396.4 | 61.2 / 11187 / 396.1 |
| 2 | loose | 63.8 / 10740 / 393.2 | 62.1 / 11012 / 392.0 | 62.0 / 11027 / 391.6 |

A packed start is 0.6% (batch 2) to 3.1% (batch 1) slower in the mean of runs 2-6, 8-40 ms of a 1.3 s
start. That is inside the 10% the epic allowed, so there is no follow-up ticket. The first runs
disagree in both directions (one loose first run took 1910 ms), so they are noise of that order. A packed
game peaks about 5 MB higher (396-399 MB against 391-393 MB); the archive's decrypted table and chunk
buffers are the likely cause, not measured further.

The FPS runs do not separate the two: FeatureTest has `vsync: true`, the display ran at 60 Hz, and both
ranges (packed 60.3-65.8, loose 60.5-64.5) overlap. Why some runs average above 60 is not explained
here (perhaps frames presented before the swapchain throttles); it is the same for both. These runs
decrypt only at load: the startup scene streams no audio and loads no other scene. Streamed audio
and later scene loads from `Game.hpak` decrypt chunks while playing, and were not measured.

When a change intentionally alters performance, re-run the benchmark and update
this table (keep the old row set; add a dated entry below it so history accumulates).
