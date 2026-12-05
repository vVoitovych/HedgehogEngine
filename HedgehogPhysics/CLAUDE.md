# HedgehogPhysics (DLL, namespace `HP`)

Rigid-body physics on Jolt. **No public header names a Jolt type** and only `src/` includes Jolt (boundary rule 5);
Jolt stays behind the forward-declared `JoltState`. Build with `UseJoltDefines()` (see `ThirdParty/CLAUDE.md`). The
engine's `PhysicsSystem` (HedgehogEngine) maps components onto this module; this module knows no ECS.

## World

- `PhysicsWorld::Init(PhysicsWorldDesc)`: gravity (default (0, 0, -9.81): the engine is **Z-up**), `MaxBodies`,
  `CollisionMatrix`, `WorkerThreads` (0 = run Jolt's jobs on the stepping thread). A bad desc is one `[Physics]` error
  and a stopped world. Jolt's process-wide setup is reference-counted, so worlds coexist and stop in any order.
- 16 physics layers; two collide only when **both** matrix rows say so (`ShouldCollide`, `SetCollides` writes both).
  Jolt object layer = `layer * 2 + moving`; non-moving pairs are never tested. Rows are read atomically by Jolt's
  threads, so a matrix set between steps applies whole.
- `Step(dt)`: one collision step; false for a stopped world or a non-positive dt.

## Bodies, characters, constraints

- `BodyHandle` is Jolt's body id (index + sequence), so stale handles stay stale; every call with one does nothing.
- Shapes: Box, Sphere, Capsule (along local **+Z**), HeightField (static). `Scale` is baked into the size (exact on a
  box; a sphere or capsule takes the largest axis, warning when uneven).
- Kinematic bodies move with `MoveKinematic` (they push dynamic bodies); `SetPose` teleports.
- Forces last one step only (Jolt clears them), so a lasting force is added before every step.
- Queries: `CastRay`, `CastShape`, `Overlap` (layer mask bit per layer; sensors skipped unless asked; overlap results
  sorted by user data then handle).
- Characters (`CreateCharacter`, Jolt's `CharacterVirtual` plus a kinematic inner body so rays and sensors see it):
  move only through `MoveCharacter`, never in `Step`.
- Constraints: Fixed, Hinge, Slider, Distance; `DestroyBody` destroys a body's constraints first, `DestroyAllBodies`
  and `Shutdown` destroy characters and constraints before bodies.

## Contacts

Jolt calls its listener on worker threads, so `src/ContactQueue` only appends under a mutex; `Step` turns it into
events afterwards. `DrainContactEvents(out)` (drain after every step) gives Enter/Exit with A and B ordered by user
data and a deterministic overall order, **independent of thread count**. Sleep/wake re-adds are suppressed so a
resting pair does not Exit/Enter; a destroyed body's Exit comes the step after.

Tests: `PhysicsTest`; several tests run the same scene on 0 and 2-4 worker threads and require identical results.
