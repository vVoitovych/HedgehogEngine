# ECS (DLL, namespace `ECS`)

Entity Component System: EntityManager, ComponentManager, SystemManager behind one `ECS` coordinator. The ECS keeps
no play state and checks nothing about it: the engine (`EngineContext`) owns play mode, the clock and snapshots and
decides when each event is due; the ECS only dispatches.

## Limits (`api/Entity.hpp`)

`MAX_ENTITIES` 4096, `MAX_COMPONENTS` 64. Every registered component type keeps a fixed `std::array` of
`MAX_ENTITIES` components on the heap, and every entity a `MAX_COMPONENTS`-bit signature, so raising either costs
memory (`PERFORMANCE.md`). Iterate the dense component arrays, not the index maps.

## Entities and components

- `IsAlive(e)`, `GetGeneration(e)` (bumped on destroy, so a stale id+generation is detectable); destroying twice asserts.
  `GetEntityCount()` counts live entities.
- `SetComponentRemovedCallback<T>(fn(Entity, T&))`: one per type (a new one replaces, empty clears;
  `GetComponentRemovedCallback<T>()` lets a system chain and later restore it). It fires before the data goes, from
  `RemoveComponent<T>` and `DestroyEntity`. `DestroyEntity` runs every array's callback before removing any component
  and releases the id last, so a callback sees all the entity's components and `IsAlive` is still true.
- `SetSystemSignature<T>` backfills live entities that already match.

## Systems

- `RegisterSystem<T>(args...)` forwards constructor args; systems keep registration order. `OnRegister(ECS&)` runs
  right after registration (`GetSystem<T>` already finds it). `OnUnregister(ECS&)` runs on every system, last first,
  when the ECS gives them up (`~ECS` or move-assigning over it), before any component storage goes.
- `UnregisterSystem<T>()` (`[[nodiscard]]`) calls `OnUnregister`, removes it from phases, events and signatures; the
  type may be registered again. It returns false, changing nothing, when not registered or while `IsDispatching()`:
  remove systems between frames.
- `~ECS` destroys systems before component storage, so a system may clear its removal callback in its destructor.
  The ECS is movable, not copyable.
- Play-mode events (no-ops unless overridden): `OnPlayStart`, `OnPlayPause`, `OnPlayResume`, `OnPlayStop` (reverse
  order), `OnFixedUpdate`, `OnPostFixedUpdate`, `OnUpdate`. `RunFixedUpdate(dt)` calls every system's
  `OnFixedUpdate`, then every system's `OnPostFixedUpdate`: so each fixed step is gameplay, then the post hook
  (physics steps there, so a force a script adds in `OnFixedUpdate` applies in the same step).

## Phases

`GetPhase()` (`api/SystemPhase.hpp`: `Input`, `Simulation`, `Animation`, `Transform`, `Late`, `Sync`, in frame order;
default `Late`, read once at registration) and `OnFrame(ECS&, const ECS::FrameContext&)`. `ECS::FrameContext` is
plain data the caller fills (`DeltaTime`, `ScaledDeltaTime`, `FixedDeltaTime`, `FixedSteps`, `Mode`). Always write
it qualified: `HedgehogEngine::FrameContext` is a different type (camera matrices).

`RunPhase(Simulation)` while `Mode` is Playing runs `FixedSteps` fixed updates and one `RunUpdate(ScaledDeltaTime)`
over every system, then `OnFrame` of the phase's systems in registration order. Other phases run `OnFrame` in every
mode. A system registered during a pass waits for the next. `RunPhases(first, last, ctx)` is inclusive.

## Services (`api/ServiceRegistry.hpp`)

`GetServices()`: shared objects keyed by type so systems find them in `OnRegister` instead of taking constructor
arguments. `Register<T>(T&)` (a second asserts), `Unregister<T>`, `Find<T>` (nullptr), `Get<T>` (asserts), `Has<T>`.
Non-owning: whoever registers keeps the object alive. Kept across `Init`.

## Tests

`ECSTest`: lifecycle, storage integrity, signatures, callbacks, generations, phases, services, unregistering, and the
limits themselves.
