# Navigation meshes

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [architecture index](index.md) for debugging routes and note-maintenance guidance.

## Ownership and data flow

`AIManager` owns one `NavigationMesh` per agent-radius preset. A navigation mesh
is built from scene geometry collected by
`AI/PathFinding/NavMeshes/NavMeshLoader.cpp`, then exposed to path queries and
`DivideDtCrowd`. Recast configuration is read from the scene's
`NavMeshes/navMeshConfig.ini`; missing or incomplete files use the built-in
defaults.

Threaded builds capture a value-owned `NavSceneSnapshot` on the calling thread
(outside concurrent transform/bounds/scene-graph mutations, with no
`Parallel_For` calls while holding child-container shared locks), then dispatch
geometry transformation, cache validation, and Recast generation onto a
`HIGH_PRIORITY` worker queued with `TaskPriority::DONT_CARE_NO_IDLE` so
main-thread task waits never steal a bake and workers never dereference
`SceneGraphNode` or ECS component pointers. If a build completion or
`navMeshReady` callback fires re-entrantly on the thread currently inside
`AIManager::update()` (for example via a `Parallel_For` idle flush while
`_updateMutex` is held), `AIManager` defers publication until `_updateMutex` is
released at the end of that `update()` call. `Scene::unload()` calls
`AIManager::destroy()` before unloading the scene graph, cancelling and joining
any active builds, pending candidate replacements, and region rebuilds.

Slope-walkable tops of ordinary static geometry are ground; steep faces remain
unwalkable. A zero maximum slope accepts only upward-facing horizontal triangles.
The legacy `fMinSize`, `fMergeSize`, and `fEdgeMaxLength` settings accept integral
decimal values. Missing optional numeric keys retain their defaults silently.

The tiled builder uses RecastNavigation's `DetourTileCache` to retain compressed
heightfield layers for each tile alongside the final Detour mesh. The tile
cache is persisted separately from the `.nm` mesh file. Both caches are valid
only when their format version, generation configuration, and source geometry
hash match.

## Local geometry rebuilds

Call `AIManager`'s region-rebuild request after the scene has published a
geometry edit on the same scene node used to build the mesh and provide its
changed world-space bounds. The request is
processed asynchronously on the high-priority task pool, outside the per-frame
scene update. The affected tile range is aligned to the configured grid and
expanded by Recast's tile border so neighboring links remain valid. Only those
tiles are rasterized and rebuilt; the rest of the compressed layers and Detour
tiles are retained.

crowd updates are suspended while tile data is replaced, using an internal
rebuild gate so the scene's own `pauseUpdate` state is never altered: the
worker sets the gate, waits for any in-flight AI update, rebuilds the tiles,
then refreshes team crowds before updates resume. If a tile commit fails
partway, crowds are refreshed against the current mesh but a full rebuild may
be required. Queued requests for the same
radius and root merge. Destroying the manager or mesh cancels queued requests
and waits for the in-flight one without holding manager locks; their callbacks
are dropped. Do not mutate a
`NavigationMesh` or its tile cache directly while a crowd or query is using it.
If the changed bounds are incorrect or omit changed geometry, the rebuilt
navigation remains incorrect; callers own the accuracy of this input. If the
new geometry no longer fits the original tile grid, the mesh falls back to a
full tiled rebuild.

The contours, poly mesh and detail mesh debug modes require Recast
intermediates. With `bKeepInterResults = true`, cache loading is bypassed and
those intermediates are retained alongside the published tiled mesh for debug
drawing. If the optional intermediate build fails, or the option is disabled,
the modes fall back to drawing the navigation mesh. Keeping intermediates adds
build time and memory, so leave the option disabled for normal use. The tile
grid is limited by Detour's 22 tile-plus-polygon reference bits; oversized
scenes fail the build with an error rather than truncating.

## Geometry capture parallelism

Contract for `NavigationMeshLoader::AddTransformedGeometry` and
`GenerateTerrainTriangles` (used by `Terrain::postBuild`):

- Inputs with more than 32 * 1024 vertices
  (`Config::Navigation::PARALLEL_GEOMETRY_VERTEX_THRESHOLD`,
  `Config::Terrain::PARALLEL_TRIANGLE_VERTEX_THRESHOLD`) run as
  `Parallel_For` on the `HIGH_PRIORITY` pool. Smaller inputs, a null pool, or a
  pool with fewer than two running workers run serially on the caller.
- Output is bit-identical to the serial path: vertices keep input order,
  triangles keep input order after dropping any with an out-of-range index,
  mirrored transforms (negative determinant) swap the last two indices, and
  indices are offset past vertices already in the model.
- Valid triangles are counted per fixed-size partition, converted to prefix
  offsets, and written to disjoint ranges of pre-sized storage, so no worker
  shares a write location. Geometry with no valid triangle returns `false`
  before any resize, leaving the model untouched.
- Terrain triangles are generated per row into pre-sized storage at
  `row * (width - 1) * 2`, giving the same layout as the serial loop.
- Geometry transformation runs via `NavigationMeshLoader::BuildModelData` on
  worker threads during async builds and region rebuilds (`DONT_CARE_NO_IDLE`)
  from a value-owned `NavSceneSnapshot` captured beforehand on the main thread.
  Because `BuildModelData` holds no scene locks and touches no live scene nodes,
  `Parallel_For` pulls partitions atomically across the caller and available
  workers without lock contention. Partition callbacks take no scene locks and
  must not wait on other work. The per-frame path never captures geometry.

## Budgets and limitations

- Steady-state updates add no tile-cache work or per-frame tile-cache
  allocations. Region rasterization and rebuilding run on a worker; crowd
  updates are paused until the completed mesh is safe to use again.
- Recast scratch heightfields are tile-local, sized from the configured tile
  width plus the walkable-radius border. The persistent compressed cache is
  proportional to the generated scene tiles, with at most 32 vertical layers
  per tile.
- Tile slots reserve roughly four layers per grid cell. Rebuilds reject a
  replacement that exceeds the available slots before changing the live mesh;
  increasing tile size or cell size reduces the grid and slot pressure.
- The TileCache compressor is pass-through, so stored layer data is not
  entropy-compressed. This avoids another dependency but uses more memory and
  disk than a real compressor.
- The target remains the framework's 16.66 ms frame budget. No performance
  claim is made for a particular scene until measured with the rendering smoke
  harness; geometry transformation, hashing, cache lookup, and Recast
  generation all run on the background build worker after main-thread snapshot
  capture.
- TileCache supports temporary obstacles, but this integration uses it for
  geometry-backed tile persistence and local geometry rebuilds. Runtime
  obstacles are not exposed as a gameplay API.

## Debugging

Use the navigation-mesh debug draw in `AIManager::debugDraw` to inspect the
published Detour mesh. A failed or stale cache falls back to a full tiled
build; cache load and write failures are reported through the console.

The `Projects/Feature Tests` project starts in `TestNavigation`, a compact
heightfield scene intended for navmesh iteration. Once the scene and terrain
are loaded and a complete scene-graph update has resolved world bounds, it
captures and asynchronously bakes the terrain heightfield plus explicit
scene-graph obstacles, plans a route between inset terrain corners, and draws
both the navmesh and route. Terrain uses its full heightfield geometry when
`Detail__Override` is enabled; static geometry uses its bounding box by
default. The barrier and tree trunks are explicit obstacle nodes. Generated
terrain vegetation remains visual only and is not collected as navmesh
geometry.
