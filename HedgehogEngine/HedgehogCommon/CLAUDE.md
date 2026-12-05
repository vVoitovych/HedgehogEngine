# HedgehogCommon (DLL, namespace `HedgehogEngine`)

The contract between the engine and the renderer, so the renderer never links the engine.

- Shared renderer constants (`MAX_FRAMES_IN_FLIGHT`, `MAX_LIGHTS_COUNT`, ...) and `Camera` (the editor flycam math:
  `Pan`, `Dolly`).
- `IResourceCatalog`: what the renderer may ask of the engine's resources (meshes as `MeshView`, materials as
  `MaterialView`, fonts, terrains, particle effects; versions and dirty flags). The engine's `ResourceCatalog`
  implements it; its overrides are not exported, so call them through the interface. Add new renderer-facing data
  here as views, with default bodies.
- `api/EngineRenderAssets.hpp`: where the renderer's own assets live (`ENGINE_GRAPH_DIRECTORY`, shader paths,
  `SHIPPED_GRAPHS`) and `PASS_TYPE_SHADERS`: the shaders each pass type draws with. The engine's asset dependency
  followers read it so a graph's closure packages its shaders: **a new pass type or shader must be listed here**, or
  the packaged game lacks it. `PARTICLE_COMPUTE_SHADERS` likewise.
- `MaterialAlphaMode` and the material and alpha fields carried to the renderer.

No tests of its own; exercised by RenderGraphTest and HedgehogEngineTest.
