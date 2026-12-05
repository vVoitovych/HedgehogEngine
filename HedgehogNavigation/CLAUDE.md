# HedgehogNavigation (DLL, namespace `HN`)

Navigation meshes and paths on Recast & Detour. Only `src/` includes Recast or Detour (boundary rule 6); no public
header names their types. Linked by HedgehogEngine and HedgehogExtract; `HedgehogNavigation.dll` ships with the game.

- `src/RecastAxes.hpp` is the **one place** the engine's Z-up meets Recast's Y-up: `ToRecast`/`FromRecast` swap y and
  z, and `ToRecastTriangle` reverses the winding the mirror flips. Geometry handed in is Z-up, counterclockwise from
  above.
- `api/NavigationTypes.hpp`: `NavMeshBuildSettings` (Recast's config in world units), `NavMeshGeometry`.
- `api/NavMeshBake.hpp`: `BakeNavMesh(geometry, settings)` runs Recast's single-tile pipeline and returns Detour tile
  data. Bad input is refused before Recast runs, with one message; the same input always bakes the same bytes.
  `DescribeNavMesh` reads polygons and islands back.
- `api/NavMesh.hpp`: `NavMesh` owns `dtNavMesh` + `dtNavMeshQuery` (movable, not copyable). `FindPath` (Complete,
  Partial, None), `SamplePosition`, `Raycast`, `GetDebugEdges`. The node pool and scratch arrays are made at `Load`,
  so a query allocates nothing once its output vector has grown.
- The `.navmesh` file format, scene geometry gathering, `NavigationSystem` and nav agents live in HedgehogEngine.

Tests: `NavigationTest`; `tests/test_geometry.hpp` builds floors, walls, ramps (shared with ScriptingTest); a counting
`operator new` checks queries.
