# 0040 · Environment-aware vegetation placement

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

[Vegetation placement](../../Source/Environment/Vegetation/Vegetation.cpp) keeps a candidate where a painted map is
set and the slope is under a fixed limit. Species, grass billboard and size come from random draws and the map's
value. Forest edges therefore follow the paint exactly, species mix evenly, and grass ignores the trees above it,
the water beside it and the roads through it. Grass also shrinks with slope by a fixed amount, which bares sloping
ground however dense the paint is.

## Decision

Placement by rules is opt-in per terrain through a `<placement>` element in the terrain descriptor's `<vegetation>`
node. A terrain without the element places vegetation as before and keeps its caches.

**Authority.** Three inputs decide what grows at a point, in this order:

1. Exclusion maps are absolute. Nothing grows where one is set, and no rule, hint or noise can override it. Ground
   below the declared water level counts as excluded. An exclusion source is an image and a channel mask, so an
   authored mask and a terrain blend layer use the same element. Tree trunks keep clear of excluded ground; crowns
   may overhang it.
2. Environment suitability, computed from rules.
3. The painted maps, read as intent: the tree and grass maps and the terrain's forest mask. The forest's edge may
   leave the mask's paint by no more than the fade the terrain declares for it.

**Environment fields.** A field is a low-resolution scalar map over the terrain. The terrain owns the
[fields derived from its heightfield](../../Source/Environment/Terrain/Headers/TerrainFields.h): height, slope,
hollow (ridge against hollow), wetness and distance to water. Water is a level declared in the descriptor, because
the terrain loads before any scene water node exists and a cached placement cannot depend on a node the editor can
move. Vegetation owns the fields that depend on its own data: forest density, signed distance to the forest edge
and canopy cover from the placed trees. The forest comes from a painted mask: placement softens its edge, lets it
wander and opens clearings, and trees thin out across it. The forest edge is fixed before trees are placed and
canopy after, so trees read the edge and grass reads both. Hollow, and the broad hollow that wetness reads, fade to
level at the terrain's border, where the ground they would be measured against is unknown.

Fields are transient. They are built during load, only when a chunk has no placement cache to load, and freed when
placement ends. Every chunk's trees are placed before any chunk's grass, so the canopy is whole when grass reads
it. The [field size](../../Source/EngineConfig.h) is an engine constant; smoothing distances are descriptor data,
in metres.

**Rules are data.** A [rule](../../Source/Environment/Vegetation/Headers/VegetationPlacementRules.h) lists
responses: a field name, a trapezoid over the field's value and a weight. Responses multiply. Placement evaluates a
rule into one suitability map and never tests a species name, mesh name or asset path. Grass density and grass size
are rules, and so is the habitat of each grass billboard and clutter card, which weighs it against the others at a
point. Each fixed slope rule holds until the terrain lists a response in its place: density responses replace
the fixed slope limit and size responses replace the fixed slope shrink. Rules only remove or resize what the
painted maps and the terrain's density setting place, so a denser meadow comes from that setting and the rules
decide where it thins.

Rules are read leniently. A name nothing reads, a repeated element or a response without a bound is logged and
ignored, so a typing mistake leaves a default or a fixed rule in place and never changes placement silently.

**Determinism.** Every pattern point of a chunk owns its random draws, and each rule draws from a stream of its own
for that point. No choice depends on chunk order, thread count or how many candidates were rejected before it, and
tuning one rule never moves what another rule or another point drew.

**Cost.** All of it runs at load on the task pool. Nothing is added to a frame.

**Validation.** A terrain keeps a [census](../../Source/Environment/Vegetation/Headers/VegetationCensus.h) of what it
placed: trees by mesh and grass clumps by billboard layer, counted over a coarse grid when placement ends. The placed
instances are released once they are on the GPU, so the census is what smoke runs, validation scenes and editor
views read. The [placement fixture](../../Source/Scenes/TestPlacement/Headers/TestPlacement.h) gives each rule a
region of its [terrain](../../Assets/Terrain/placementfixture/descriptor.xml) and reports every region where the
census contradicts the rule.

**Planned.** This record governs work that lands in stages. Still to come: habitat and size rules per tree mesh, a
forest edge that follows them, tree spacing by crown radius, the coverage tint following placed density, and editor
views and regeneration. Trees are to stand on a world lattice with hashed priorities, so each chunk can repeat the
spacing test for a halo of its neighbours and chunks agree at their seams without sharing results.

## Consequences

Placement caches of a terrain that opts in gain the rules in their identity, and the bytes of every exclusion map
and of the forest mask. Grass whose rules read the canopy stands where the trees let it, so its caches carry the
trees' identity and a tree edit regenerates that grass.

Suitability is as coarse as a field texel, so rule-driven edges are soft at that scale, and a crown narrower than a
texel shades only its share of one. Exclusion is sampled per candidate at the map's own resolution and stays sharp.
A trunk keeps its clearance from every excluded texel, so a map one texel wide still parts the trees. A feature
narrower than a field texel still excludes vegetation but does not form a forest edge. The rules' images are held
only while vegetation is placed.

A terrain that lists a grass density response takes responsibility for slope: the fixed slope limit no longer
applies to it. If none of its density responses reads the slope, its grass grows on cliffs.

The coverage tint must follow the density placement produced, not the painted maps, or thinned ground under canopy
stays tinted as grass.

The grass buffers take their size from the clumps placement produced, with the chunks packed end to end, so a
denser setting costs memory only where grass grows.

The declared water level can disagree with a water node placed in a scene. Wetness from a hydrology solve,
sun-facing slopes and rules edited as curves in the editor are left for later records.

Rejected alternatives:

- Per-species code paths: every new species or scene would edit shared placement code.
- Reading scene water nodes: they are unknown at terrain load, movable at runtime and absent from cache identity.
- Exact minimum-distance sampling per chunk: it needs neighbours' results, which serialises chunks or leaves seams.
- One sequential random stream per chunk: a rule change that rejects one candidate reshuffles every later one.
- Fields cached on disk: they rebuild in a fraction of a cold placement and are not needed when placement caches
  are warm.
- A no-vegetation flag on terrain material layers: it duplicates the exclusion element and gives blend weights no
  threshold.
- Density from suitability alone for a fuller meadow: rules can only thin, and the fixed slope shrink would still
  bare sloping ground.

See the [placement rule tests](../../Source/UnitTests/Test-Engine/VegetationPlacementRulesTests.cpp), the
[exclusion tests](../../Source/UnitTests/Test-Engine/VegetationExclusionTests.cpp), the
[forest tests](../../Source/UnitTests/Test-Engine/VegetationForestTests.cpp), the
[census tests](../../Source/UnitTests/Test-Engine/VegetationCensusTests.cpp) and the
[field tests](../../Source/UnitTests/Test-Engine/ScalarFieldTests.cpp).
