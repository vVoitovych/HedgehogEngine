# HedgehogEngine (DLL, namespace `HedgehogEngine`)

The engine module: `EngineContext`, components and systems, scenes, prefabs, saves, resources. Components and systems
are detailed in `src/ECS/CLAUDE.md`; read it before touching any of them. Tests live in `tests/` (HedgehogEngineTest,
removed from the DLL's own files with `removefiles`).

**No Lua here** (boundary rule 3): the engine neither links nor includes Lua, sol2 or HedgehogScripting.
`ScriptComponent` is pure data; HedgehogScripting's `ScriptSystem` runs it. Loading a scene runs no script code.

## EngineContext: the frame

`EngineContext` builds no window, so everything below is testable headless. It owns, in declaration order that
matters, the `HA::AudioEngine` and `HP::PhysicsWorld` (declared **before** the ECS so they outlive sounds and bodies),
then the ECS.

- `UpdateContext(aspect, dt)`: input-actions reload, the editor camera, then `RunPhases(Simulation, Sync)` through
  the private `BeginFrame(dt)`, which builds the one `ECS::FrameContext` for the frame and advances the fixed-step
  clock **once**. Never call `UpdatePlayMode` and `UpdateContext` in the same frame (the clock would advance twice).
- Phase order: Input (`UiSystem`, run separately by `UpdateGameInput`), Simulation (fixed steps, `OnUpdate`, then
  the save and scene request systems), Animation, Transform (`TransformSystem` then `HierarchySystem`), Late (lights,
  audio, particles, navigation), Sync (`MeshSystem`, `RenderSystem`, `TerrainSystem` load what they listed).
  A script's change in `OnUpdate` is therefore visible the same frame.
- `UpdatePlayMode(dt)` and `UpdateAnimation(dt)` run single phases for tests.

## Play mode

`PlayState` Edit/Playing/Paused lives in `EngineContext`, not the ECS. `Play()` captures a `SceneSnapshot`, resets the
clock and sends `NotifyPlayStart`; `Stop()` sends `NotifyPlayStop` (reverse order) and **restores the snapshot**, so
anything spawned, edited or loaded in Play is undone. A call in the wrong state returns false and sends nothing.
`Time/FixedStepClock`: 1/60 s steps, at most 8 substeps (excess dropped), `TimeScale`, a tolerance so 1/30 s is
exactly two steps. Game input and action state reset on Play, Pause and Stop: nothing outside Play sees an action.

## Services and events

`RegisterServices` puts `EventBus`, `FS::FileSystemManager`, `HA::AudioEngine`, `ResourceCatalog`, `GameInputFrame`,
`ApplicationRequests`, then `Settings`, `SaveGameManager` and `ComponentTypeRegistry` in the ECS service registry
before or as systems need them. Systems find services in `OnRegister` and do nothing without them (a bare test ECS).
`~EngineContext` unregisters what dies before the ECS.

`EventBus` (`api/Events/EventBus.hpp`): one channel per event struct, synchronous, subscription order. Subscribing or
unsubscribing inside a handler is safe (pending list; skipped and erased after the outermost publish). Engine events
live in `api/Events/*.hpp` (transform, physics, animation, UI, scene, save, navigation).

`ApplicationRequests` (`api/App/`): `QuitRequested` and `Cursor` (set by scripts, cleared by Play and Stop) and
`IsEditor` (set once by the editor). The host acts on them after the frame.

## Components registry

`RegisterEngineComponents` (`src/Context/EngineComponents.cpp`) registers all 26 component types through
EcsSerialization's `ComponentTypeRegistry`, **in the order serializers write a scene** (changing the order changes
every saved scene). Each has key, display name, category, sort order, icon. Transform, Hierarchy and PrefabInstance
are neither addable nor removable (23 addable). A new component: add it to this table; the editor's Add Component
menu, inspector and the Lua `getComponent(key)` API pick it up with no other change.

## Resources

`ResourceCatalog` (implements HedgehogCommon's `IResourceCatalog`): mesh, material, texture, font, terrain and
particle effect containers. Every container keys files by `FS::MakeAssetKey`, so any spelling of a path loads once;
components keep their own text so scenes save as written. A file that fails to load is logged once and not retried
until its write time changes. Hot reload polls at most once a second (`ReloadChanged(now)`, `now` a parameter for tests).

- Materials (`api/Containers/MaterialData.hpp`, `MaterialSerializer.hpp`): glTF metallic-roughness plus alpha mode
  (Opaque, Cutoff, Transparent), cutoff, double-sided. Every key is optional on read; a bad value keeps its default
  with one warning naming file and key. `WriteText` writes every key in a fixed order.
- Model material import (`api/Assets/ModelMaterialImport.hpp`, glTF and FBX): writes `<stem>_<name>.material` beside
  the file and **never overwrites an existing one**, so user edits survive re-import. Names that would share a file,
  case ignored, are numbered in the file's order. An FBX's embedded images are written beside it first, under the same
  rule.
- Meshes keep skeleton, clips, tangents, joints, weights and LOD index lists for the renderer.
- Engine default content is `engine://Content/...` (`MeshSystem::sDefaultMeshPath`, the cells texture);
  `GetEngineRuntimeAssets()` lists everything the runtime loads whatever the scene, for the Cooker.

## Scenes, saves, prefabs, requests

- `SceneManager`: load and save, `CaptureSnapshot`/`RestoreSnapshot` (restore replaces the whole tree with entities
  under their captured ids), `LoadSceneFromDocument`. `LoadScene` takes a virtual path (anything holding `://`,
  folded like an asset key) without a disk round trip, so a scene with no file on disk loads, or a disk path under a
  mount. `GetScenePath()` is the folded virtual path the scene was loaded by: a disk path takes its longest mount, a
  virtual path keeps its own (`project://Assets/...` stays so). The runtime and scene requests load by virtual path.
- Save games (`api/Save/SaveGameManager.hpp`): sections registered by other modules (`RegisterSection`), so the engine
  never depends on what is above it. `RequestSave`/`RequestLoad` are processed at the **end of the frame's gameplay**
  (`SaveRequestSystem`), saves first then the last load, so a load never runs under a script. Migrations run on the
  save's copy before the world is touched.
- Scene requests: `RequestSceneLoad(path, async)` switches at the end of the frame; the last request wins, and the
  later of a scene request and a save load wins. Async loads parse and prefetch on a `BackgroundWorker` and swap on a
  later frame, never touching the ECS off-thread; a later request, Stop or unregistering cancels it.
- Prefabs (`api/Prefab/PrefabManager.hpp`): `CreatePrefab`, `Instantiate` (cached per path, re-read on write time),
  `LinkInstance`, `Revert`, `Apply` (writes to the prefab file and reaches instances that do not override the value).
  Nested prefabs and cycles: see EcsSerialization.
- `api/Async/BackgroundWorker.hpp`: one `std::jthread`, jobs in order, `Stop` skips queued jobs and cancels the
  running one through its stop token.

## Testing

`HedgehogEngineTest` links the engine DLL and most modules beneath it (see `tests/Build-HedgehogEngineTest.lua`), and
compiles HedgehogRuntime's `FrameLimiter.cpp` directly. It cannot use HedgehogScripting's `LogCapture`; it captures logs through a
`Logger` sink. Drive frames with `UpdateContext(…, 1/60)` or the single-phase entry points.
