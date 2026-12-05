# HedgehogExtract (static lib, namespace `HX`)

Reads the ECS **read-only** and produces the immutable per-frame `RenderScene` every view consumes (RENDERING.md
section 3.1). The renderer never sees the ECS; this module is the only bridge. Links ECS, HedgehogEngine, HedgehogMath,
HedgehogUI, HedgehogNavigation.

`SceneExtractor` methods, called by the Editor and `GameRuntime` each frame, in this order:
`Extract` (instances, lights, cameras), `ExtractUi`, `ExtractEnvironment`, `ExtractPostProcess`, `ExtractTerrains`,
`ExtractParticles`; editor-only debug: `ExtractPhysicsDebug`, `ExtractNavigationDebug`, `ExtractParticleShapes`.

- `RenderScene::Clear` keeps every vector's storage, so re-extraction allocates nothing once grown. Keep new fields
  that way.
- Instances carry `SourceId` (the entity), layer, world bounds (`MeshBoundsCache`, unit cube fallback) and `Lod` (0
  here; the renderer sets it per view). Instances on the editor layer are for the Scene view only.
- Skinned instances: palettes appended to one flat `JointMatrices` at `PaletteOffset`; world bounds are the bind-pose
  bounds grown by `SKINNED_BOUNDS_MARGIN` (exact animated bounds are not computed).
- UI (`src/SceneExtractorUi.cpp`): enabled canvases by (`SortOrder`, entity), each laid out over the whole target;
  elements in hierarchy order, parents first. Hidden elements, editor-layer elements, children without a rect and
  nested canvases emit nothing with their subtrees. Text is baked at `FontSize * canvas scale` pixels so it stays
  crisp. Texture and font slots are numbered in first-use order; `UI_FONT_TEXTURE` marks a font slot.
- `DebugLines` is a generic list of world-space vertex pairs (RGBA8 picked in sRGB); the renderer does not know their
  source. Collider wireframes are shaped exactly as the physics bodies are (same scale rules).
- `CameraMath` (shared view/projection/pick-ray math) and `ScenePicker` (editor picking against the `RenderScene`
  only).
- `api/UiDrawList.hpp` is here (not in HedgehogUI) so the renderer can read UI header-only.

Tests: `HedgehogExtractTest` (links FileSystem); extraction, zero-allocation re-extraction, picking.
