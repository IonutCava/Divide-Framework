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
   below the declared water level counts as excluded, except for undergrowth whose rule says how deep it can stand, such
   as reeds. An exclusion source is an image and a channel mask, so an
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

Rock is a field too, read from paint and not from the heights: slope alone cannot tell a grassed bank from a bare
cliff. The descriptor names the images and channels that paint it, so the engine knows no terrain material. They are
shares of the ground and add up. Rock is no exclusion: rules decide how grass or trees thin out as it takes over.

Fields are transient. They are built during load, only when a chunk has no placement cache to load, and freed when
placement ends. Every chunk's trees are placed before any chunk's grass, so the canopy is whole when grass reads
it. The [field size](../../Source/EngineConfig.h) is an engine constant; smoothing distances are descriptor data,
in metres.

**Rules are data.** A [rule](../../Source/Environment/Vegetation/Headers/VegetationPlacementRules.h) lists
responses: a field name, a trapezoid over the field's value and a weight. Responses multiply. Placement evaluates a
rule into one suitability map and never tests a species name, mesh name or asset path. Grass density and grass size
are rules, and so is the habitat of each grass billboard and clutter card, which weighs it against the others at a
point. Each fixed slope rule holds until the terrain lists a response in its place: density responses replace
the fixed slope limit and size responses replace the fixed slope shrink. Grass rules only remove or resize what the
painted maps and the terrain's density setting place, so a denser meadow comes from that setting and the rules
decide where it thins. A terrain can thin its grass billboards alone, so tall grass gives way under crowns while the
clutter cards that stand for the forest floor keep their number.

Rules are read leniently. A name nothing reads, a repeated element or a response without a bound is logged and
ignored, so a typing mistake leaves a default or a fixed rule in place and never changes placement silently.

**Trees.** On a terrain that opts in, trees leave the repeating pattern for a
[lattice over the world](../../Source/Environment/Vegetation/Headers/VegetationTreePlacement.h): one candidate per
cell, moved about its cell by a hash of the cell. A candidate passes these tests in order:

1. Exclusion, which nothing later can undo.
2. Intent: the painted tree map must ask for trees, and the candidate stands with a probability of the forest's share
   there times the habitat of the species that does best there. Ground no species likes thins to nothing.
3. Species: a draw weighted by each mesh's density in the descriptor, its habitat and its clumping. Clumping gives
   each mesh a slow noise of its own, and the strength is an exponent: at zero species mix evenly, near one a single
   species holds most of a patch. Density therefore shifts which species holds how much ground, not each tree's odds.
4. Spacing: a candidate stands only if no candidate that passed the tests above, and outranks it by a hash of its
   cell, stands closer than the terrain's share of the sum of both crown radii. Trunks keep a fixed least distance
   whatever the crowns are, so trees without a crown radius do not grow into each other.

Species rules are `<treeRule>` data per mesh slot: habitat responses, size responses between a smallest and a largest
size, a crown radius in metres and the clumping. A mesh keeps the fixed slope limit until it lists a habitat response,
and takes its size from the painted map until it lists a size response. Trees cannot answer to canopy, which they
make. Crown radii are data because a mesh's bounds are unknown until after placement and count stray twigs. A mesh without
one has no crown rather than a guessed one, which would shade grass by a number nobody chose.

Spacing asks about candidates and not about placed trees, so the answer needs one ring of neighbours and no order.
Each chunk evaluates its own cells and those its largest crowns can reach, and two chunks reach the same answer for
every pair across their border. The price is a looser packing than placing trees one after another would reach, which
a smaller share makes up for.

Good ground pushes the forest's edge out and poor ground pulls it in, by as many metres as the terrain asks. The push
and the wandering together stay inside the fade, so rules cannot plant a forest away from its paint or clear solid
paint. The push reads the best habitat of any mesh without its responses to the forest or its edge, which do not exist
until the edge is found. With no tree mesh in the mix the edge stays where the paint and the wandering put it.

**Undergrowth.** Saplings, bushes, rocks and fallen wood are tree meshes on a second lattice with cells of its own,
which a mesh's rule asks for by its layer. They share the trees' buffers, culling and draws, so a new kind needs data
and no code. The two layers do not compete for cells, because one candidate per cell would let every stone cost a tree.
Undergrowth reads exclusions, water and its habitat. It skips the painted tree map and the forest's share, which speak
for trees alone: rocks belong on ground that grows none. A mesh's density is the share of cells it asks for on its best
ground, before spacing and trunks take some back, so a rock near a cliff and a bush at the forest's edge are each set
by one number. Where the meshes together ask for more than every cell, they share the cells in proportion. Undergrowth
stands closer than trees do: its cells can be a metre wide and its own least distance is half a metre, so ferns, ivy and
bramble can close over a forest floor. It yields to trunks, which each chunk works out for the ground just past its
border as well, and never moves one. The terrain's share of the crown radii also sets how far a plant's foot keeps from
a trunk, so a small share lets thickets grow up to it. Its size is drawn
at random from the whole range its rule gives, and size responses only cap it. It gives no canopy, because its shade is
narrower than a field texel, so changing it regrows no grass. Each mesh can lie along the ground, sink into it and
stand still in the wind. Each can also have a draw distance shorter than the trees', and shrinks into the ground as the
viewer nears that distance instead of vanishing at it. Like the trees it has no collision.

**Determinism.** Every pattern point of a chunk and every cell of the tree lattice owns its random draws, and each
rule draws from a stream of its own for that point. No choice depends on chunk order, thread count or how many
candidates were rejected before it, and tuning one rule never moves what another rule or another point drew.

**Steep ground.** A clump is placed along the ground's normal, which keeps its cards' feet on a slope but points
the blades out of it. A terrain can ask for blades that turn towards straight up as the ground steepens. Only the
direction a card's height grows in turns; its foot stays on the slope. It can also ask for tufts: the cards of a
clump draw together there, most at their feet, because a wide card bridges the bends of a slope and shows its square
edges. Drawing does both, so neither is part of a placement's identity, and the culling pads for the longer reach.

**Cost.** All placement runs at load on the task pool. Nothing of it is added to a frame.

**Validation.** A terrain keeps a [census](../../Source/Environment/Vegetation/Headers/VegetationCensus.h) of what it
placed: trees by mesh and grass clumps by billboard layer, counted over a coarse grid when placement ends. The placed
instances are released once they are on the GPU, so the census is what smoke runs, validation scenes and editor
views read. The [placement fixture](../../Source/Scenes/TestPlacement/Headers/TestPlacement.h) gives each rule a
region of its [terrain](../../Assets/Terrain/placementfixture/descriptor.xml) and reports every region where the
census contradicts the rule.

**Planned.** This record governs work that lands in stages. Still to come: the coverage tint following placed density,
and editor views and regeneration.

## Consequences

Placement caches of a terrain that opts in gain the rules in their identity, and the bytes of every exclusion map
and of the forest mask. Grass whose rules read the canopy stands where the trees let it, so its caches carry the
trees' identity and a tree edit regenerates that grass.

Suitability is as coarse as a field texel, so rule-driven edges are soft at that scale, and a crown narrower than a
texel shades only its share of one. Exclusion is sampled per candidate at the map's own resolution and stays sharp.
A trunk keeps its clearance from every excluded texel, so a map one texel wide still parts the trees. A feature
narrower than a field texel still excludes vegetation but does not form a forest edge. The rules' images are held
only while vegetation is placed.

Rock is as coarse as every other field, so grass thins towards a cliff and does not follow a crack in it.

A terrain that lists a grass density response takes responsibility for slope: the fixed slope limit no longer
applies to it. If none of its density responses reads the slope, its grass grows on cliffs.

Every tree setting is part of the placement caches' identity, the crown radii included, because they space the trees,
and so are the vegetation constants in the engine configuration that move a tree. Any other change to how fields or
trees come about, a constant beside that code included, needs a new version of the identity.
Tree buffers hold one slot per lattice cell of a chunk, so a finer lattice costs memory whether or not trees fill it.
A tree map painted sparse to thin the old pattern thins the candidates as well: with spacing in place it should ask
for trees wherever they are wanted.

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
- Spacing against placed trees only: whether a tree stands would depend on a chain of neighbours of any length.
- Undergrowth on the tree lattice: every stone would take a tree's cell, and thinning one would move the other.
- Undergrowth as grass clutter cards: a card has no volume, so a rock or a log reads as flat from close by.
- Larger trees outranking smaller ones: forests would lose their undergrowth species wherever crowns are mixed.
- Species by the best habitat alone: borders between species would follow field texels, with no mixing across them.
- One sequential random stream per chunk: a rule change that rejects one candidate reshuffles every later one.
- Fields cached on disk: they rebuild in a fraction of a cold placement and are not needed when placement caches
  are warm.
- A no-vegetation flag on terrain material layers: it duplicates the exclusion element and gives blend weights no
  threshold.
- Placing clumps upright: their cards' feet would lift off one side of a slope and sink into the other.
- An exclusion for rock: its hard edge would cut the grass off where the paint blends.
- Density from suitability alone for a fuller meadow: rules can only thin, and the fixed slope shrink would still
  bare sloping ground.

See the [placement rule tests](../../Source/UnitTests/Test-Engine/VegetationPlacementRulesTests.cpp), the
[exclusion tests](../../Source/UnitTests/Test-Engine/VegetationExclusionTests.cpp), the
[forest tests](../../Source/UnitTests/Test-Engine/VegetationForestTests.cpp), the
[tree placement tests](../../Source/UnitTests/Test-Engine/VegetationTreePlacementTests.cpp), the
[census tests](../../Source/UnitTests/Test-Engine/VegetationCensusTests.cpp) and the
[field tests](../../Source/UnitTests/Test-Engine/ScalarFieldTests.cpp).
