# Engine pass types

Each pass type is one `.hpp`/`.cpp` pair exposing `Get<Name>PassType()`: its slots, parameters and build function.
`EnginePassTypes` registers them. Graphs (`assets/Graphs/*.graph`) wire them by slot.

## Adding a pass type

1. The pair here, registered in `EnginePassTypes`.
2. Its shaders under `assets/Shaders`, `.shader`/`.pl`/`.vdes` files under `assets/Pipelines` etc., and an
   `EnginePipeline`/`EngineComputePipeline` entry built in `src/GraphPasses/GraphPassServices`.
3. **List its shaders in HedgehogCommon's `PASS_TYPE_SHADERS`**, or a packaged game will not ship them.
4. Wire it into the graphs that need it and update their C++ twins in RenderGraphTest.
5. A recording test with the `RecordingCommandList` (it records nothing without its inputs: test that too), then
   `--smoke-test`, `--game-mode` and `--benchmark` before/after.

## Rules every pass follows

- A pass records **nothing** when its inputs are absent (no frame context, no instances, effect off), and the frame
  costs what it did before. Several passes keep an "off" path that only clears or passes through, so the graph stays
  static.
- Bind descriptor sets once per pipeline layout; double-sided materials switch to a `CullMode::None` twin through
  `PassCommon`'s `SidedPipeline` only when the material asks for it.
- Rigid and skinned instances use different pipeline layouts (skinned has a palette set and 68-byte push constants),
  so every set is rebound after switching.
- Mesh draws go through `PassCommon::DrawMeshLod(cmd, mesh, instance.Lod)`; the selection mask draws LOD 0.
- Forward tests `less_or_equal` against the prepass depth, so every `DepthPrepass` and `GraphForward` vertex shader
  computes the position with the same expressions (world first, skinned `(model * SkinMatrix) * position`, then
  `viewProj`) and declares `invariant gl_Position`.
  A different order rounds differently and leaves holes in the surface.
- Name steps with `GpuScope` (literal names) so the Profiler and RenderDoc show them.
- Sampled transients come from `IGraphPassServices::AllocateSampledTexture` (a per-frame ring, written at hand-out).
  Post-process passes share `PostProcess.pl` and 32 bytes of push constants.
- The per-frame rings are fixed-size: `SAMPLED_TEXTURES_PER_FRAME` (64) is shared by every sampled transient of every
  view (three views with SSAO and bloom fit), `FORWARD_UNIFORMS_PER_FRAME` allows two per view (Forward and
  ForwardTransparent). A new sampling pass or view can exhaust them: check the count.
- Particles: at most `MAX_PARTICLES_TOTAL` (2^20) particles and `MAX_PARTICLE_SLOTS` (1024) emitter instances. An Alpha
  emitter's bitonic sort costs log2(n)(log2(n) + 1) / 2 dispatches per view over its whole slot.
- Overlays (UI, outline, gizmos) are drawn after tone mapping and FXAA, so they are never tone mapped or filtered.

## The passes, in frame order

Shared phase: **Shadow** (cascaded sun atlas; casters by `ShadowCasterMask`, not the view's layers; cutoff casters
alpha-tested, transparent ones cast nothing), **ParticleSimulate** (compute: reset, emit, simulate, sub-emitters,
finish; never culled).

Per view: **DepthPrepass** (opaque then cutoff, rigid then skinned) → **Ssao** (half-res, then a depth-aware blur;
off clears to white) → **Forward** (PBR, sun shadows via set 3, IBL, SSAO; terrain after opaque) → **Skybox** (at the
far plane where nothing drew) → **ForwardTransparent** (back to front, back faces then front faces for double-sided)
→ **Particles** (sort, then indirect billboards; the shadow view's pass also copies depth for particle collisions) →
**Bloom** (5-level down/up chain; off clears) → **ToneMap** (exposure, bloom add, ACES fit, colour LUT) → **Fxaa** →
scene view: **SelectionMask** → **SelectionOutline** → **Gizmo** (debug lines); game view: **GameUi**. Result view:
**Ui** (the editor's ImGui).

HDR target is `R16G16B16A16Float`; ToneMap writes a transient LDR target that FXAA resolves into the view's
`R16G16B16A16Unorm` output. Shadow sampling settings come from `engine_settings.yaml` through `ShadowSampling`.
