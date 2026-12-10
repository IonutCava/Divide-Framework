# 0015: Selection and picking

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

Selection works today through two separate paths:

- Point picks (`Scene::findHoverTarget`, `Source/Scenes/Scene.cpp`) cast one ray
  through `SceneGraph::intersect`. Jolt answers for nodes with an active
  collider; every other node falls back to its sphere and OBB bounds (see
  [Ray queries and picking](../architecture/physics.md#ray-queries-and-picking)).
- Drag selection (`Scene::beginDragSelection`, `Scene::endDragSelection`,
  `ProjectManager::getNodesInScreenRect`) takes the CPU frustum-culled
  `ProjectManager::_recentlyRenderedNodes`, projects each node's bounds centre
  into the rectangle, and casts one line-of-sight ray from that point to the
  eye.

Both paths hard-code the same ignored node types (`s_ignoredNodes` in
`Scene.cpp` and `ProjectManager.cpp`). Both require an enabled
`SelectionComponent` (`Source/ECS/Components/Headers/SelectionComponent.h`)
for a node to be eligible, in the editor and in play alike.

This has several problems:

- One sample per node decides rectangle visibility. A node whose centre is
  hidden but whose silhouette is visible is missed, and a node whose centre
  peeks out behind an occluder is selected. Bounds fallbacks make it worse: a
  large OBB such as the terrain `PhysicsBasin` in `TestPhysics` contains other
  nodes and blocks or swallows their rays.
- Candidates come from the CPU frustum cull only. HiZ occlusion runs later on
  the GPU, so the candidate list includes nodes the user cannot see.
- Editor and gameplay rules are mixed. The editor wants to pick almost
  anything; a game wants only the objects it marked as selectable, with
  its own filters and priorities.
- The result depends on what was rendered last, so it cannot run headless and
  cannot be reproduced from a replay.

The service must serve both the editor and gameplay, for example unit
selection in an RTS or interaction targets in an FPS, without pulling genre
rules into the engine.

## Decision

Everything below is planned. Nothing in this record is implemented yet.
Implementation starts after the editor input-lock fix (PR #206) and the
physics work in PR #174 merge. Type and function names given here are
proposals; the implementing PR fixes them and updates this record.

### One pick service for editor and game

- A shared engine pick service offers two queries: a point pick (one ray from
  a screen position or an explicit world ray) and a rectangle pick (a screen
  rectangle for a given camera). Both return node GUIDs sorted by distance,
  then GUID, like `SceneGraph::intersect` does today.
- Each query takes an eligibility policy and an optional caller filter hook.
  The hook receives a candidate and may reject it or assign a priority. Genre
  rules, such as "own units only" or "prefer units over buildings", live in
  the hook, in game code.
- Scene and editor code stop calling `SceneGraph::intersect` and
  `ProjectManager::getNodesInScreenRect` directly for selection. Those calls
  become implementation details of the service.

### Occlusion

- Occlusion comes from Jolt queries against collision shapes, not from the
  rendered image. The result is deterministic, needs no GPU, and runs in
  headless tests.
- The first mode is **Exact** (visible only), used by both the editor and
  the game. A point pick returns the first eligible hit along the ray. A
  rectangle pick casts rays from the camera to sample points on each
  candidate: the projected bounds centre plus the projected bounds corners
  clipped to the rectangle, capped per candidate. A candidate is selected when
  at least one sample's first hit resolves to it or to its selection root.
- A hit at distance 0 on a body that contains the camera does not occlude, the
  same `inside` rule PR #206 adds to the `CheckPointLoS` lambda in
  `ProjectManager::getNodesInScreenRect`.
- Ineligible types still occlude. Terrain hides what is behind a hill even
  though the editor cannot pick it in the viewport. Water, sky, vegetation,
  and particle emitters do not occlude.
- A **None** mode (everything inside the rectangle, ignoring occlusion) is
  reserved for RTS-style box selection and will be added when a game needs it.

### Selection shapes and the selection layer

- Jolt gets a query-only object layer for selection. Bodies on it never
  collide with anything and are not stepped; they exist only for picking.
  Today's layers are `Layers::NON_MOVING` and `Layers::MOVING` in
  `Source/Physics/Jolt/Jolt.cpp`.
- A node with an active rigid body is picked through its existing body. A
  pickable node without one gets a query-only body on the selection layer.
  Its shape is a convex hull of LOD 0, cooked at frame start and cached the
  same way static submesh colliders are (see
  [Static submesh colliders](../architecture/physics.md#static-submesh-colliders)).
  Nodes whose hull cannot be cooked keep the current bounds fallback.
- Query-only bodies that exist only for editor picking are created only in
  editor builds, the way Godot builds its gizmo collision only in the editor.
- Shape creation and removal follow the frame-phase rule: queue the change
  and apply it at frame start, never inside the scene update.

### Eligibility

- **Game:** only nodes with an enabled `SelectionComponent` are pickable. The
  component becomes game-only. It owns the pick shape choice (Auto reuses the
  rigid body's shape, otherwise a query-only convex hull), a filter mask the
  caller hook can test, and a priority. Hover and selection highlight flags
  stay on the component.
- **Editor:** every 3D node is pickable without a `SelectionComponent`,
  except the types excluded by the viewport pick filter. By default the
  filter excludes `TYPE_TERRAIN`, `TYPE_WATER`, `TYPE_SKY`, `TYPE_VEGETATION`,
  and `TYPE_INFINITEPLANE` (see `SceneNodeType` in
  `Source/Graphs/Headers/SceneNodeFwd.h`). Excluded nodes stay selectable in
  the Solution Explorer (`SolutionExplorerWindow`).
- The viewport pick filter is user-editable from the first version: a popover
  on the scene view toolbar (`SceneViewWindow`) with one check box per node
  type. The choice is saved with the editor settings.
- A per-node "not pickable in viewport" toggle and an editor-only GPU ID pass
  (pixel-exact picking of thin or alpha-tested geometry) are later additions.

### Replays and input

- Picks run on the game thread from routed input. A recorded replay stores
  the resolved selection (the list of GUIDs and the command that used them),
  not the mouse rectangle, so replays survive camera, resolution, and shape
  changes.

## Budgets

Desktop-tier working targets; the implementing PR measures and reports them
through the smoke harness.

- **Frame time:** a point pick costs at most 0.05 ms. A rectangle pick costs
  at most 1.0 ms with 512 candidates and the default per-candidate sample cap
  of 5 rays, and runs once on mouse release, not per frame. Hover picking stays
  one point pick per frame per local player.
- **Memory:** picks reuse caller-owned `PhysicsRayQueryScratch` and retained
  result buffers, so a warmed pick does not allocate. Query-only bodies use one
  body slot and one cooked hull each, counted against `maxBodies` in
  `Configuration::Physics`, and are created only for eligible nodes without a
  rigid body.
- **Counters:** a per-present line with pick count, rays cast, candidates
  tested, selection-layer body count, and pick time, added to the physics
  `[PerfMetrics]` output.

## Consequences

- Rectangle picks become correct for partly hidden nodes, and the terrain
  basin no longer swallows hits, because selection uses real shapes rather
  than bounds wherever a shape exists.
- Editor users can click any visible object without adding a component to
  it; games keep explicit control over what players can select.
- Selection-layer bodies add physics memory in the editor. Game builds pay
  only for nodes the game marked selectable.
- Picking accuracy is bounded by collision shapes. Thin, concave, or
  alpha-tested geometry can pick imprecisely until the GPU ID pass exists.
- Validation scene: `Projects/Feature Tests/Scenes/TestPhysics`, which has
  the overlapping terrain basin, stacked primitives, and nested bodies that
  break today's line-of-sight test.
