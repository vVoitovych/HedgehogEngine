# Engine components and systems

Headers in `api/ECS/components` and `api/ECS/systems`; sources here. Every system is an `ECS::System` in a phase,
registered by `EngineContext`, finding its services in `OnRegister`. Runtime-only component fields are never written
to scenes. Systems that act only in Play (audio, physics, particles, nav agents, animation advance) are restored to the
pre-Play state by Stop's snapshot restore.

## Transform and hierarchy

`TransformComponent` stores local Position, Euler degrees and Scale; `ObjMatrix` is computed. Changes are announced
with `TransformChangedEvent`; `TransformSystem` and `HierarchySystem` (Transform phase) apply them that frame and
ignore events for entities that died since. Anything that writes a transform outside these systems must publish the
event.

## Rendering components

Mesh, Render (layer, material), Light (one casting light at a time, `LightSystem::SetShadowCasting`), Camera (graph
name, target, priority), Environment (first enabled by entity id wins; exposure lives here so Scene and Game views
match), PostProcess (first enabled wins), Terrain (`.terrain` file; `TerrainSystem` lists it as a procedural mesh
`terrain:<resolution>:<key>`; height edits rebuild that mesh in place and bump its version).

## Animation (`AnimationSystem`, Animation phase)

Plays clips or an animator controller (`.animctrl`) on a skinned mesh. Advances only while Playing; Edit shows the bind
pose or `PreviewTime`. Clip switches crossfade through the blend stack; a non-looping clip publishes
`AnimationFinishedEvent` once per play-through. Controllers are cached per file and hot-reloaded; a broken controller
or a state clip the mesh lacks is logged once and `Clip` plays instead. IK goals are applied after evaluation. Root
motion moves the entity (or, with a character controller, becomes its walk on the next fixed steps). Scratch poses are
members, so steady state allocates nothing.

## Physics (`PhysicsSystem`, Simulation phase)

- Bodies come from `ColliderComponent` (+ optional `RigidBodyComponent`; none or Static = static body). One body per
  entity, keyed with the entity generation it was made for. The world starts lazily on the first collider/character/
  terrain in Play, from `engine_settings.yaml`'s `physics:`.
- Each fixed step runs in `OnPostFixedUpdate` (after every system's `OnFixedUpdate`, scripts included): sync bodies with
  entities, move kinematic bodies to their transforms and teleport others whose local transform gameplay changed, step,
  write awake dynamic bodies back with `TransformChangedEvent`, then publish contact events (dropping Enters for dead
  entities). Stop publishes no Exit.
- **World pose is composed from components** (root-first T * Rx * Ry * Rz * S), not the possibly stale `ObjMatrix`;
  write-back goes through the parent's inverse. Non-uniformly scaled ancestors make rotation approximate (one warning).
- Characters (`CharacterControllerComponent`), joints (`JointComponent`, `EntityRef` connection; none = world) and
  terrain height fields follow the same make/destroy rules. Edits during Play need `RebuildBody`/`RebuildJoint`.
- Queries by entity: `Raycast`, shape casts, overlaps (triggers skipped in casts).

## Audio (`AudioSystem`, Late)

Plays only in Play: `PlayOnStart` sources start on Play, scene load and save load; Pause/Resume hold sounds; Stop
stops all. Listener: the first active `AudioListenerComponent`, else the highest-priority camera. `Bus` mirrors
`HA::AudioBus` by value (`static_assert`ed); `Stream` uses `PlayStream`.

## UI (`UiSystem`, Input phase)

Lays canvases out as extraction does and handles pointer, navigation and submit while Playing; clicks publish
`UiButtonClickedEvent` after button states are written. While the pointer is over UI, pointer-bound Game actions are
consumed, so gameplay does not see clicks on buttons.

## Particles (`ParticleSystem`, Late)

Resolves `.particle` effects (hot-reloaded), advances emitter clocks in Play (and for the one editor preview
instance in Edit), and lists per-emitter spawn counts with a deterministic seed in `GetFrameEmitters()`. The GPU does
the simulation. The `.particle` format: strict parser, byte-identical writer (`api/Particles/ParticleEffectFile.hpp`).

## Navigation (`NavigationSystem` Late, `NavAgentSystem` Simulation)

`NavMeshComponent` names a `.navmesh` (binary: magic `HNAV`, version, build settings, Detour data); the first enabled
one loads and hot-reloads. `GatherNavigationGeometry` builds bake input from static colliders, terrains and optionally
render meshes, Z-up. Agents walk in `OnFixedUpdate` (Play only), replan when 1 m off their path, and publish
`NavAgentArrivedEvent` once; with a character controller they drive its velocity. **Agents must be top-level
entities** (local position is taken as world position).

## Scripts

`ScriptComponent`: `ScriptPath`, `Properties` (ordered, typed: Number, Bool, Vector3, Color, String, EntityRef,
AssetRef). Serialized by `RegisterScriptComponentSerializer`; reads the legacy `ScriptParams` too (Default.yaml keeps
that format as the fixture).
