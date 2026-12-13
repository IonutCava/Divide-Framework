# 0018: Vegetation tree LoD

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Status: **planned.** Nothing in this record is implemented yet. The behaviour
contract is in [Tree LoD](../architecture/rendering.md#tree-lod-planned) and
[Card LoDs](../architecture/asset-pipeline.md#card-lods-planned); this record
holds the context, the decisions and the delivery plan.

## Context

### Cost

`DISPLAY/Alpha Tested Shader tree_material` is the largest GPU scope on
`Games/WarScene`. Measured in Release on an RX 9070 XT at 1920x1080 with
`Tools/FrameworkSmokeTest.ps1 -Configuration Release -PerfMode -GpuScopeTimings
-DiagnosticPresents 600`, median of the 64-frame blocks for frames 192 to 576,
Vulkan, MSAA 4, on the reference camera:

| Run | `tree_material` |
|---|---|
| Baseline (`treeVisibility` 500 in `WarScene.xml`) | 4.41 ms |
| `treeVisibility` 300 | 2.71 ms |
| `treeVisibility` 165 | 1.03 ms |
| Baseline with an unlit fragment path | 1.34 ms |

Trees farther than 165 m from the viewer own about 77% of the scope (3.38 ms).
Shading after the alpha test is about 70% of the cost, and both lit and unlit
paths roughly double from MSAA 0 to MSAA 4, so the cost scales with fragment
and quad count, not with vertex work. PR #229 (alpha test before the colour
fetch, removal of the duplicate `birch13mLOD1` object) brings the baseline to
about 3.95 ms; it does not change the distance split. This record assumes
PR #229 has merged: on master before it, `birch_13m.obj` still holds the
duplicate object.

### Tree LoD today

Each tree species of each terrain chunk is a `Mesh` node
(`Trees_chunk_{}_species_{}`, built in `Vegetation.cpp`) whose `SubMesh`
children each draw every instance of that species in the chunk with one
instanced indirect draw:

- `instanceCullVegetation.glsl` (`CULL_TREES`) frustum- and distance-culls the
  instances of each (chunk, species) range, one workgroup per range, and
  compacts them into `Tree_draw_data`; the occlusion variant (`OCCLUSION_PASS`)
  recompacts them in place. The visible count goes to `Tree_visible_counts`,
  one element per (chunk, species), and
  `RenderPassExecutor::patchInstanceCounts` copies it into the indirect command.
- The cull shader writes `data.z = 2` for instances past a third of the
  visibility distance and `1` otherwise. `tree.glsl` only uses that value to
  stop wind sway (`TREE_WIND_ANIMATED`), and `Vegetation.cpp` uses the same
  third of the visibility distance to decide which point and spot shadows to
  refresh; it never picks geometry.
- Each node picks one mesh LoD for all of its instances through
  `RenderingComponent`, from the distance between the viewer and the centre of
  the node's box (`SceneNodeRenderState::useBoundsCenterForLoD` defaults to
  true), against the scene's `lodThresholds` (15, 45, 85 and 165 m in
  `WarScene.xml`) after the per-stage adjustment in
  `SceneRenderState::lodThresholds` (reflection and refraction skip LoD 0,
  shadows triple the distances). `Quadtree::build` cuts the terrain into 8 x 8
  chunks, about 256 m across on WarScene, so the box centre is rarely within
  15 m and a mesh with two levels draws its coarser one almost everywhere. The
  grass node already measures from the box's nearest point instead
  (`useBoundsCenterForLoD(false)` in `Vegetation`'s constructor).

The meshes have almost nothing to pick from. Triangle counts per LoD, read from
the WarScene geometry cache (`Cache/Geometry/*.DVDGeom`):

| Mesh | Submesh | LoD 0 | Coarsest | Levels |
|---|---|---|---|---|
| `tree_mango_01.fbx` | trunk | 1796 | 1346 (75%) | 2 |
| `tree_mango_01.fbx` | leaves | 1659 | 1395 (84%) | 2 |
| `tree_mango_02.fbx` | trunk | 968 | 968 | 1 |
| `tree_mango_02.fbx` | leaves | 3328 | 2708 (81%) | 2 |
| `birch_13m.obj` | leaves, trunk, branches | 552, 1265, 14 | same | 1 |

`DVDConverter` builds LoDs with `meshopt_simplifyWithAttributes`:

- It skips submeshes under `g_minIndexCountForAutoLoD` (4096) indices, which
  covers every birch submesh.
- It passes `meshopt_SimplifyLockBorder`. Every edge of an isolated leaf card is
  a border, so the simplifier cannot remove a card; the 16 to 19% it removes
  comes from connected patches in the leaf submeshes.
- It keeps a level only when it removes at least `kMinLoDReduction` (5%) more
  than the previous one, within `kLoDTargetError` (1% of the mesh extent), so no
  third or fourth level survives.

A tree 400 m away therefore still submits 1,400 to 2,700 leaf triangles that are
each far smaller than a pixel. With MSAA 4 every such triangle still costs a
2x2 quad of fragment shading.

Per-tree LoD selection on its own would not lower the cost: with the existing
meshes it only moves the nearest trees back to their finer level. The saving
has to come from coarser far geometry, so that is delivered first, with a
selection rule that never makes a near tree coarse.

## Decision

Two pieces, delivered in this order. A measurement gate runs before either.

### 0. Measure the ceiling first

Before any card LoD code, a throwaway branch (never merged) measures:

- the saving when every tree node whose box's nearest point is past 90 m draws
  only the first half, then the first quarter, of each leaf submesh's index
  range (no scaling), on Vulkan MSAA 4 with the setup above;
- the card histogram (triangles per connected component after a position-only
  weld) of every submesh of `tree_mango_01.fbx`, `tree_mango_02.fbx` and
  `birch_13m.obj`.

Both the gate and the budgets run at two eyes: the scene's default eye
(`WarScene.xml`) and a second eye near the centre of a chunk, set with
`-CameraScript`. With nearest-point selection the chunk holding the viewer and
its neighbours stay at LoD 0, so the saving depends on where the eye sits in its
chunk.

The results are written into this record, and the card parameters below
(`maxCardTriangles`, the ratios, the first distance) are fixed from them. If
the quarter-range run saves less than 0.5 ms, card LoDs stop here and a
follow-up decision covers far-tree impostors instead.

#### Gate results (2026-12-13)

Release, Vulkan, MSAA 4, RX 9070 XT, 1920x1080, PR #229 merged with master at
`0fb1819684`; `tree_material` median of the 64-frame blocks for frames 192 to
576, runs back to back. Leaf submeshes were recognised as alpha-tested tree
submeshes, which also caught the birch bark.

| Eye | Thinned from | Baseline | Half | Quarter |
|---|---|---|---|---|
| Default (785, 65, 190), 17 m from a chunk edge | 90 m | 4.26 ms | 2.97 ms (-1.29) | 2.43 ms (-1.83) |
| Chunk centre (896, 65, 128) | 90 m | 4.57 ms | 3.11 ms (-1.46) | 2.53 ms (-2.03) |
| Default | 165 m | 4.25 ms | 2.96 ms (-1.29) | 2.44 ms (-1.81) |
| Default | 330 m | 4.24 ms | | 4.08 ms (-0.17) |

Repeated runs agree within 0.02 ms. At the default eye no chunk's nearest
point lies between 90 and 165 m, so both distances thin the same nodes, and
nearly all of the cost sits in chunks whose nearest point is under 330 m.

Frozen Debug captures (`-FreezeSimulation -CaptureRange 120-122`) at the
default eye, compared with `Tools/SmokeFrameDiff.ps1` (threshold 8) against a
baseline run:

| Run | Pixels changed |
|---|---|
| Second baseline (noise floor) | 0.08% |
| Half from 165 m | 0.74% |
| Quarter from 90 m or 165 m | 1.43% |
| Quarter from 330 m | 0.03% |

Every change is in canopies past 165 m (plus birch bark). At 165 m the thinning
is visible: distant crowns turn sparse and birch trunks show through.

Card histogram, LoD 0 leaf submeshes:

| Submesh | Triangles | Components | In components of at most 8 / 16 / 32 triangles |
|---|---|---|---|
| `birch_13m.obj` leaves | 552 | 276 two-triangle quads | 100% / 100% / 100% |
| `tree_mango_01.fbx` leaves | 1659 | 185 | 68% / 78% / 96% |
| `tree_mango_02.fbx` leaves | 3328 | 365 | 60% / 74% / 100% |

- Mango leaves are sprigs of up to 32 triangles, so the WarScene sidecars use
  `maxCardTriangles="32"`.
- No two cards share a centroid within 5% of their size, so the assets have no
  crossed quads. Merging components whose triangles intersect chains each
  canopy into one group (leaves pass through each other), so cards are plain
  components and nothing is merged.
- The median card is about 0.8 m on the 9.8 m birch and 1.6 to 1.8 m on the 10
  to 13 m mangos (`treeMesh` scales in the terrain descriptor), which reaches
  6 pixels at the authored field of view at about 165 m for birch and 330 to
  350 m for mango.

Truncating the index range drops coverage as well as triangles, so these
figures do not show what card LoDs, which keep the canopy's area, would save.

#### Card LoD prototype results (2026-12-13)

A second throwaway step built the card LoDs of piece 1 in the importer (plain
position-weld components of at most 32 triangles, ratios 0.5, 0.25 and 0.125,
area-preserving scale capped at 3, appended vertices, bounds over every level)
for the three leaf submeshes, with no sidecars, tests or editor work. The
import log reported 100% card coverage on every level; the scale reached 1.24,
1.66 and 2.24 on birch and at most 1.76 on mango, and LoD 3 kept 13 to 22% of
the leaf triangles. The three tree caches grew by 343 KB in total. Same setup
as the gate:

| Eye | Selection | `tree_material` | Change |
|---|---|---|---|
| Default | baseline (today's meshes, box centre) | 4.25 to 4.26 ms | |
| Default | card LoDs, nearest point, from 165, 250, 330 m | 3.79 to 3.85 ms | -0.41 to -0.47 |
| Default | card LoDs, nearest point, from 330, 400, 450 m | 4.66 ms | +0.40 |
| Default | card LoDs, box centre, scene `lodThresholds` | 2.15 ms | **-2.11** |
| Chunk centre | baseline | 4.56 ms | |
| Chunk centre | card LoDs, nearest point, from 165 m | 4.68 ms | +0.12 |
| Chunk centre | card LoDs, nearest point, from 330 m | 4.91 ms | +0.35 |

Frozen Debug captures at the default eye, against a baseline (noise floor
0.08%):

- Box-centre selection changes 14.4% of pixels. Far canopies keep their
  density, with rounder crowns that merge a little; trees near the viewer in
  chunks whose centre is far also drop to LoD 3 and turn visibly clumpy.
- Nearest-point selection from 165 m changes 3.9%. Far canopies look almost
  unchanged, and most of the difference is near trees moving from today's
  simplifier level back to LoD 0.

Conclusions:

- Area-preserving cards remove most of the cost without thinning the canopy:
  quad and triangle overhead, not covered area, dominates the scope.
- Selection per tree node cannot deliver it. Nearest-point selection keeps
  whole 256 m chunks at LoD 0 and gives back today's simplifier saving near the
  viewer; box-centre selection makes near trees coarse. Only per-tree selection
  keeps near trees fine while far trees go coarse, so piece 2 is required, and
  the WarScene sidecars ship with it.
- The static captures show no visible thinning from 165 m, so the first
  distance comes from the camera-track popping test, not from the card pixel
  size alone (see Popping limit).

#### Per-tree LoD prototype results (2026-12-13)

A third throwaway step selected levels per tree on top of the card LoD caches.
Each `Trees_chunk_{}_species_{}` node got three copies (`..._lod_{}`), every
copy locked to its level (`lockLoD`). The cull shader picked a band per tree
from its horizontal distance, with a hash dither of +-10% at each edge, and
compacted each band into its own fixed slice of `Tree_draw_data`, with its own
count element (`setInstanceCountSource`). Reflection and refraction started at
band 1 and shadows tripled the distances, as piece 2 specifies. Same setup as
the gate:

| Eye | Run | `tree_material` | Change | GPU frame |
|---|---|---|---|---|
| Default | baseline | 4.26 ms | | 11.80 ms |
| Default | bands from 90, 165, 250 m | 2.56 to 2.57 ms | **-1.70** | 9.78 to 9.88 ms |
| Default | bands from 165, 250, 330 m | 3.03 ms | -1.23 | |
| Default | bands from 90 m on today's meshes | 4.26 ms | 0.00 | 11.94 ms |
| Chunk centre | baseline | 4.57 ms | | |
| Chunk centre | bands from 90 m | 3.19 ms | **-1.38** | |
| Chunk centre | bands from 165 m | 3.67 ms | -0.90 | |
| Chunk centre | bands from 90 m on today's meshes | 4.60 ms | +0.03 | |

The band copies cost nothing measurable on the GPU (the runs on today's
meshes), and on today's meshes per-tree selection saves nothing either: the
simplifier leaves the leaf cards almost whole. CPU stage time rose by 1.2 to
1.5 ms (`cpuStageMS`, 4.10 to 5.55 ms at the default eye), because each copy
was a whole `Mesh` node, trunks included, and the render bins grew from 467 to
641 items.

Frozen Debug captures, compared with a run where every tree uses LoD 0 (all
distances 100 km), which is the image the levels approximate. The noise floor
between two such runs is 0.01%:

| Run | Pixels changed |
|---|---|
| Baseline (box centre, today's meshes) | 1.5% |
| Bands from 165 m, today's meshes | 0.19% |
| Bands from 165 m, card LoDs | 2.2% |
| Bands from 90 m, card LoDs | 4.1% |
| LoD 0 only, card LoD caches | 2.4% (see below) |

With card LoDs, every changed pixel lies beyond the first band edge: trees in
band 0 match the reference exactly. Far canopies keep their density with no
holes, and read slightly fuller and lumpier, more so from 90 m.

The last row is a defect of the prototype, not of the levels. Growing the
submesh bounds over the enlarged cards also grew the height that
`VegetationTreeHeight()` derives from them, which `tree.glsl` receives in
`data.w` and scales wind sway by. LoD 0 trees therefore swayed differently. Piece
1 keeps LoD 0's height (see Import).

Conclusions:

- Per-tree bands with card LoDs meet the piece 2 budget on the GPU from 90 m:
  at least 1.0 ms lower at both eyes. From 165 m they miss it at the chunk
  centre (-0.90 ms), so the first distance trades directly against the popping
  limit, and the camera-track test decides it.
- The CPU cost of extra nodes is the risk. Piece 2 splits only card submeshes,
  so trunks keep one node, but the +0.2 ms CPU budget has to be measured in
  PR-1 (the per-node cost) before PR-3 commits to band nodes.
- A fixed slice per band works and costs nothing on the GPU. The cost is
  memory: `Tree_draw_data` grows by one instance region per band.

### 1. Card LoDs

**Selection.** The prototype shows that this selection alone does not lower the
cost (see the results above). It stays the rule for submeshes without card
levels, such as trunks, which keep one node per (chunk, species) under piece 2.

- **Tree nodes measure from the nearest point.** Vegetation sets
  `useBoundsCenterForLoD(false)` on every tree node, as it already does on the
  grass node. Every tree in a node is at least that far from the viewer, so a
  coarser level never reaches a tree nearer than its distance.
- **Distances are vegetation data.** The terrain descriptor's `<vegetation>`
  element gains `treeLoDDistances` (metres, three increasing values, default
  from the measurement gate). `RenderingComponent` gains optional LoD
  distances, beside `lockLoD`, that replace the scene's `lodThresholds` for its
  node; vegetation sets them on its tree nodes. They live on the component, not
  on `SceneNodeRenderState`, because that state belongs to the shared `SubMesh`
  resource, and a hand-placed copy of the same model must keep the scene's
  distances. Both LoD sites honour them: `RenderingComponent`'s package LoD and
  the LoD check in `SceneGraphNode`'s range culling. The per-stage adjustment in
  `SceneRenderState::lodThresholds` applies to them unchanged, so reflection,
  refraction and shadows keep today's policy. Each vegetation node shows the
  distances in the editor and applies edits at runtime, like the camera-push
  settings; `ReadVegetationTuning()` and `ClampVegetationTuning()` validate them.
- **One LoD scale for every node.** All LoD distances, the scene's and the
  trees', are multiplied by `lodDistanceScale`, a new rendering setting in
  `Configuration` (default 1, the per-tier knob), so lower tiers scale without
  editing a shared terrain descriptor. Outside the shadow stage they are also
  multiplied by `tan(authoredFov / 2) / tan(fov / 2)`, where `fov` is the
  player camera's field of view (the camera `RenderingComponent` already
  measures LoD from) and `authoredFov` is the field of view the scene authors
  for that camera (`<FoV>` in the scene XML, 77.8 on WarScene). Both are the
  horizontal value `Configuration` stores. A zoomed camera then keeps finer
  levels further out, and at the authored field of view and the default
  setting nothing changes in any scene. Shadows skip the field-of-view term:
  their LoD does not depend on zoom, and `ShadowStaticCacheKey` does not track
  it.
- **Cached passes follow edits.** Changing `treeLoDDistances` or
  `lodDistanceScale` invalidates the static shadow layers and World AO, which
  are otherwise keyed on visibility distances and a snapped eye
  (`ShadowStaticCacheKey` in `ShadowPassState.h`). Between edits, cached layers
  lag the live LoD by at most one snapped eye cell, as every other node's LoD
  already does.

- **`tree.glsl` keeps the node's LoD.** Today it overwrites `VAR._LoDLevel`
  with the cull shader's wind flag (`data.z`). The flag moves to its own
  variable, so the LoD the debug view and the shaders see is the partition the
  node drew.

**Import (card LoDs).** The importer gains a LoD path for meshes built from
separate alpha-tested cards (foliage, but also hair cards or debris), opted
into per asset.

- **Opt-in lives in the import sidecar.** `<model>.import.xml` gains an optional
  element. Rotation and scale already default when absent; the change is that a
  sidecar without them keeps the plain geometry cache name and skips
  `NormalizeScene`, so it imports exactly as no sidecar does. Existing sidecars
  keep byte-identical cache names. A hash of the card settings joins the cache
  name.

  ```xml
  <import version="1">
      <cardLoD materials="tree_mango_leaves_mat" ratios="0.5 0.25 0.125" maxCardTriangles="32" maxCardScale="3" structureMinIndices="0"/>
  </import>
  ```

  WarScene gets sidecars for `tree_mango_01.fbx`, `tree_mango_02.fbx` and
  `birch_13m.obj`, with values from the measurement gate.
- **Cards are found on positions, not on welded vertices.** The importer welds
  on position, normal, tangent, texture coordinates and weights, so a separate
  position-only pass builds the connected components of a listed submesh. A
  component with at most `maxCardTriangles` triangles is a card; the rest is
  structure. Components are not merged: merging by box overlap or by triangle
  intersection chains a whole canopy into one component (see the gate
  results), and the shipped assets have no crossed quads. An asset with
  crossed quads thins each quad on its own.
- **Selection is nested and deterministic.** Cards are ranked once by area
  times a factor from a hash of their quantised centroid (0.5 to 1), so thinning
  is spatially even and favours large cards. LoD `k` keeps the first
  `ceil(ratio_k x cardCount)` cards, so every coarser level is a subset of the
  finer one.
- **Coverage is preserved by area, not by count.** Let `A0` be the summed card
  area of LoD 0 and `Ak` that of the cards LoD `k` keeps. Each kept card is
  scaled about its centroid by `min(sqrt(A0 / Ak), maxCardScale)`, so the
  level's card area equals `A0` until the cap is reached and is
  `Ak x maxCardScale^2` after it. Ratios and cap are chosen together so the
  cap is not reached on the shipped assets; the importer logs the achieved
  coverage per level. Scaled cards need their own vertices: LoD `k` appends
  copies of its kept cards' vertices with scaled positions and unchanged
  normals, tangents and texture coordinates. All levels still share one
  `VertexBuffer` and its partitions.
- **Bounds cover every level.** Submesh `_minPos` and `_maxPos` come from
  Assimp's box over the original vertices; with card LoDs they are recomputed
  over every level's vertices, so the tree cull radius derived from them in
  `Vegetation.cpp` still encloses enlarged cards.
- **LoD 0 renders as before.** The tree height (`VegetationTreeHeight()`,
  passed to `tree.glsl` in `data.w` to scale wind sway) comes from LoD 0's
  vertices, not from the bounds over every level: the prototype grew it with
  the bounds and changed 2.4% of pixels with no level change. The importer
  keeps LoD 0's box beside the bounds over every level, and `Vegetation.cpp`
  reads the height from it.
- **Structure keeps the simplifier.** The structure of a listed submesh, and
  every other submesh of an opted-in asset (trunks), uses
  `meshopt_simplifyWithAttributes` as today, but with `structureMinIndices`
  replacing `g_minIndexCountForAutoLoD` and the card ratios as targets.
- **Missing cards are visible, not silent.** The importer logs card and
  structure counts per opted-in submesh, and warns once when a listed submesh
  yields no cards (for example leaves welded to twigs).
- Assets without the element import exactly as today.

### 2. Per-tree LoD bands

Selection per node makes every tree of a node use the level of its nearest
point, so the chunk containing the viewer and its neighbours stay at LoD 0 out
to their far edges, and the prototype measured no gain from card LoDs that way.
Piece 2 selects per tree and carries the saving.

- **The viewer decides per tree.** The cull shader assigns band `b`, the number
  of scaled `treeLoDDistances` not greater than the tree's horizontal distance
  to `VegetationRangeEye()`, clamped to the species' LoD count minus one. The
  cull uniforms carry the per-stage adjustment (reflection and refraction start
  at band 1, shadows triple the distances), so each stage keeps today's policy.
  Within `treeLoDTransition x distance` of a band edge (`treeLoDTransition`,
  default 0.1, beside the distances) the band is dithered by a hash of the
  instance position, rising linearly across the transition width. The result
  is deterministic for a camera position, needs no per-frame state, and never
  writes an instance twice.
- **Compaction is bucketed and ordered.** Today a round takes its slots from
  `atomicAdd`, which does not keep order. Both variants replace it with a rank:
  each 64-wide round (`WORK_GROUP_SIZE`) builds a survivor mask per band and
  takes each survivor's slot from the band's running total plus the `bitCount`
  of the lower mask bits. The non-occlusion variant sweeps the range twice:
  first to count per band and take a prefix sum, then to write each band
  contiguously from the range's start. The occlusion variant compacts the whole
  range in place with the same rank, so bands stay contiguous and in band
  order, and rewrites the band starts from the per-band survivor counts. The
  instance region keeps its size.
- **Bucket headers live in the bound buffer.** `Tree_draw_data`, which
  `RenderingComponent` already binds per draw, gains a header of one
  `(start, count)` pair per bucket: `MAX_LOD_LEVELS` band buckets plus one
  whole-range bucket per (chunk, species), written by the cull shader. The
  header fills the first whole `VegetationData` elements (48 bytes each) of
  the buffer, so every `treeBase` in `Vegetation.cpp` shifts by that many
  elements and the buffer grows by the header alone. The header is written in
  the same dispatches as the instances, and the buffer range the draws lock
  covers it. A node's instance data offset is its bucket index; `tree.glsl`
  reads the pair, offsets into the instance region, and collapses any instance
  at or past the count, so a draw whose instance count was not patched cannot
  read the next bucket. No new binding.
- **Counts are per bucket.** `Tree_visible_counts` grows from one element per
  (chunk, species) to one per bucket, and each node points its indirect count
  at its own bucket through `RenderingComponent::setInstanceCountSource`, so a
  band draw runs only its band's instances. `RenderPassExecutor` and the count
  patch do not change. `baseInstance` already carries the indirection index
  (`INDIRECT_DATA_IDX` in `nodeBufferedInput.cmn`), so it cannot carry a band
  offset.
- **Only card submeshes split.** The `Trees_chunk_{}_species_{}` `Mesh` node
  stays. A submesh whose levels came from the card path gets one child per band
  (`..._lod_{}`), each locking its LoD (`RenderingComponent::lockLoD`) and
  reading its band bucket. Every other submesh (trunks, branches) keeps one node
  that reads the whole-range bucket with today's nearest-point LoD, since its
  levels differ far less. On WarScene that adds three nodes per leaf submesh.
- **Range culling is generic.** `RenderingComponent`'s range is one pair
  tested in every stage: the maximum against the box's nearest point and the
  existing minimum (`setMinRenderRange`) against the same point. Band nodes need
  a minimum against the farthest point instead, since the viewer's own chunk
  holds trees of every band, so `RenderingComponent` gains that second minimum
  beside the existing one, whose meaning does not change. A band node's range
  is the union of its band across the stage adjustments (from the band's near
  edge to three times its far edge, for shadows), widened by the transition
  width, so no stage loses trees; in a stage where the band is empty, its
  bucket count is zero. The viewer's chunk can overlap every band; farther
  chunks overlap one or two.
- **Wind has its own distance.** `<vegetation>` gains `treeWindDistance`
  (default a third of `treeVisibility`, today's value). The cull shader keeps
  writing the wind flag from it, and `Vegetation.cpp` uses it for point and
  spot shadow refresh, so sway no longer depends on the band or on how many
  levels a species has.
- The debug view tints each band node by its band; selecting a band node in the
  editor highlights only that band's trees, and the set changes as the viewer
  moves.

### Popping limit (both pieces)

Along a camera track across the LoD distances, the masked per-frame image
difference (`Tools/SmokeFrameDiff.ps1`) at a frame where trees change level
stays within twice the median difference of the surrounding frames. The
distance at which the median card of a level is 6 pixels tall at the authored
field of view and 1080 lines (about 165 m for birch and 330 m for mango) is the
starting value for the search, not a floor: the static captures already
accept 165 m for both.

### Rejected alternatives

- **Card LoDs selected per tree node.** Measured: nearest-point selection
  saves at most 0.47 ms and costs up to 0.40 ms more at other distances or
  eyes; box-centre selection saves 2.11 ms but makes trees next to the viewer
  coarse.
- **Per-tree selection without card LoDs.** Measured: with the existing meshes
  it saves nothing (4.26 ms either way), since the simplifier leaves the leaf
  cards almost whole.
- **Several commands on one node, each with its own count and instance
  offset.** `glResources.cpp` forbids multi-draw with instancing,
  `retrieveDrawCommands` applies one LoD range to every command of a package,
  and the only per-command field the shaders see, `baseInstance`, is taken.
- **A fixed sub-range per band.** The per-tree prototype used it, and it costs
  nothing measurable on the GPU, but it multiplies `Tree_draw_data` by the band
  count. The bucket header keeps the instance region at one copy.
- **Spatial sub-ranges with nearest-point LoD.** Splitting each chunk's range
  into quadrants costs about as many nodes as per-tree bands and needs no shader
  work, but still changes LoD for a whole cell at once.
- **Smaller vegetation chunks.** More nodes and draws everywhere, and a chunk
  still mixes distances.
- **Cross-fading two LoDs with `alphaTestFade`.** It writes transition instances
  twice, which needs headroom in the instance buffers and an overflow rule. It
  stays available as a follow-up if captures show popping at band edges.
- **Impostors first.** Larger change (baking, atlas memory, lighting and shadow
  consistency). It is the next step if the measurement gate or the budgets
  below fail.
- **Mesh shaders.** Not available on every Vulkan 1.4 device.

## Budgets

Reference: WarScene, Release, RX 9070 XT, 1920x1080, the measurement setup
above, at both gate eyes, against master after PR #229.

**Piece 1 (card LoDs in the importer):** no runtime change on its own, since
WarScene's sidecars ship with piece 2. Card LoD vertices and indices stay under
1 MB of VRAM for WarScene's trees (the prototype added 343 KB of cache).

**Pieces 1 and 2 together (per-tree bands with WarScene's sidecars):**

| Item | Budget |
|---|---|
| `tree_material`, Vulkan MSAA 4 | **at least 1.0 ms lower** at both eyes, target 2.5 ms (the box-centre prototype reached 2.15 ms) |
| `tree_material`, OpenGL MSAA 4 and Vulkan MSAA 0 | lower than master; report the figures |
| Shadow, reflection and refraction scopes with tree draws | not higher than master |
| Tree cull and occlusion compute (`Cull Vegetation`, `Occlude Vegetation` scopes) | at most +0.05 ms GPU across all stages |
| CPU frame time (whole frame, all stages) | at most +0.2 ms |
| CPU memory for band nodes | at most 8 MB, from the per-node size measured in PR-1; report the node count |
| VRAM | instance region unchanged; bucket headers 64 chunks x 4 species x 5 buckets x 8 B = 10 KB, counts 5 KB |

If the two pieces together save less than 0.5 ms on Vulkan MSAA 4, a follow-up
decision covers far-tree impostors.

## Verification

- **Unit tests** (Catch2, `Source/UnitTests`):
  - card extraction: position-only components and `maxCardTriangles`; nested selection (`LoD k+1` is a subset of
    `LoD k`); determinism; card area equal to LoD 0 within 1% below the cap and
    `Ak x maxCardScale^2` at it; bounds enclosing every level's vertices;
  - sidecar parsing: a sidecar with only `<cardLoD>` produces the same geometry
    and cache name as no sidecar; card settings change the cache name;
    existing sidecars keep their cache names;
  - LoD selection with per-node distances at both LoD sites, the per-stage
    adjustment and the LoD scale, including the field-of-view term, its absence
    in the shadow stage and identity at the authored field of view;
  - piece 2: band selection as a C++ function shared in meaning with the GLSL
    (exact edges, the transition ramp, clamping to the species' LoD count, the
    same answer for the same position), the ordered rank, bucket index and
    header math, the union range, and a coverage guard that every band of every
    card submesh has a node;
    `TerrainTests.cpp` covers the new vegetation values.
- **Inspection:**
  - `MaterialDebugFlag::LOD_LEVELS`, a new debug view that tints every node by
    its LoD level, usable from the editor and the smoke harness's
    `-MaterialDebugView`. `RenderPassExecutor` writes the LoD the node's
    package selected into the transform data; today it writes
    `getLoDLevel(RenderStage::DISPLAY)`, which is the lock level. `tree.glsl`
    stops overwriting it with the wind flag (see piece 1);
  - tree node counts per LoD level, and the per-node CPU size, in the
    `[PerfMetrics]` log, readable by the smoke harness; piece 2 adds per-band
    visible tree counts.
- **Performance:** back-to-back Release A/B runs (baseline, change, baseline,
  change) on Vulkan and OpenGL at MSAA 4 and 0, reading the scopes above.
- **Visuals:** frozen captures (`-FreezeSimulation -CaptureRange`) near (under
  40 m), mid and far, compared within a stated tolerance on canopy density and
  silhouette, plus a scripted camera track (`-CameraScript`) across the LoD
  distances with `-CaptureEvery`, checked against the popping limit. Error is
  measured against a run with every tree at LoD 0 (all tree LoD distances set
  far beyond visibility), not against the baseline, whose near trees are
  already simplified. With the card sidecars, that all-LoD 0 run matches the
  same run without them within the noise floor (LoD 0 renders as before).
- **Smoke:** Debug Vulkan WarScene smoke with no validation messages, and
  OpenGL.

## Delivery

1. **Measurement gate, card LoD and per-tree prototypes:** throwaway, never
   merged; results recorded here.
2. **PR-1 (utility):** `MaterialDebugFlag::LOD_LEVELS` with the selected LoD in
   the transform data, the wind flag moved off `VAR._LoDLevel` in `tree.glsl`,
   and the LoD and node-size counters.
3. **PR-2:** piece 1's importer side — card LoDs, sidecar parsing, the unit
   tests and a geometry cache version bump. No WarScene sidecars yet, so no
   runtime change.
4. **PR-3:** piece 2 with piece 1's selection — per-tree bands, nearest-point
   selection for the other submeshes, `treeLoDDistances`, the LoD scale,
   cached-pass invalidation, `treeWindDistance`, and the three WarScene
   sidecars. The budget above applies here.
5. **Follow-up, only if needed:** cross-fade at band edges or far-tree
   impostors, each with its own decision.

## Consequences

- Piece 1 adds no nodes or draws; tree nodes without card levels measure LoD
  like the grass node.
- Every node's LoD distances scale with `lodDistanceScale` and, outside
  shadows, with the camera's field of view against the scene's authored one;
  at the defaults nothing changes.
- Piece 2 adds three nodes per leaf submesh per chunk, up to four
  draws per leaf submesh in the viewer's chunk, and one header read per vertex
  in `tree.glsl`.
- `rendering.md` (vegetation culling) and `asset-pipeline.md` describe the
  implemented behaviour in the same PRs, and this record moves to implemented.
