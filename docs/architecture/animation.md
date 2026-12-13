<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Skeletal animation

This guide is the contract for skeletal animation: how a pose is produced, how it reaches skinning, and how animated characters are culled and hit by rays. The decisions behind it are in [0012. Skeletal animation pipeline](../decisions/0012-skeletal-animation-pipeline.md).

Each section says whether it describes implemented behaviour or planned work. [Implementation steps](#implementation-steps) tracks progress.

## Entry points

| Area | Source | Status |
|---|---|---|
| Import of bones, weights and clips | `DVDConverter` in `Source/Geometry/Importer/DVDConverter.cpp` | Implemented |
| Per-model import settings and hit volume tags | `MeshImporter::loadMeshDataFromFile` in `Source/Geometry/Importer/MeshImporter.cpp` | Implemented |
| Old baked palettes and GPU buffers | `SceneAnimator`, `AnimEvaluator` in `Source/Geometry/Animations/` | Implemented, to be replaced |
| Flat skeleton | `Animation::Skeleton` in `Source/Geometry/Animations/Headers/Skeleton.h` | Implemented |
| Sampled clips | `Animation::AnimationClip` in `Source/Geometry/Animations/Headers/AnimationClip.h` | Implemented |
| CPU pose evaluator | `Source/Geometry/Animations/Headers/PoseEvaluation.h` | Implemented |
| Per-joint bounds and hit volume tags | `Source/Geometry/Animations/Headers/JointBounds.h` | Implemented |
| Greybox test character | `Source/Geometry/Animations/Headers/GreyboxCharacter.h` | Implemented |
| Playback state | `AnimationComponent`, `AnimationSystem` in `Source/ECS/` | Implemented, to be reworked |
| IK and ragdoll | `IKComponent`, `RagdollComponent` in `Source/ECS/Components/Headers/` | Stub systems |
| Skinning in the vertex shader | `vbInputData.vert`, `boneTransforms.vert` in `assets/shaders/glsl/vertexatoms/` | Implemented, reads baked palettes |
| Tests | `Source/UnitTests/Test-Engine/SkeletalAnimationTests.cpp` | Implemented for step 1 |

## The current system

Implemented. This section describes what the new pipeline replaces.

- `SceneAnimator::init` bakes every clip at load into final skinning matrices, one palette every 1/20 s (`ANIMATION_TICKS_PER_SECOND`). Frame k holds the pose at (k + 1) / 20 s.
- `AnimEvaluator::evaluate` writes the animated local transform into the shared `Bone` tree, so evaluation is not reentrant.
- Rotation keys are slerped and position keys are lerped. Scale keys are stepped.
- `AnimationComponent::frameTicked` picks a frame index. The vertex shader reads that frame from the clip's buffer, which `SceneGraphNode::prepareRender` binds per draw.
- `SubMesh::buildBoundingBoxesForAnim` skins every index of a submesh for every baked frame to build one box per clip.

The new types below are built next to the old data at load and do not change rendering yet. Step 1 also fixed two problems in the old path:

- `SceneAnimator::init` puts the bind pose back into the `Bone` tree before baking each clip and after the last one. Before, the tree kept the last baked frame: `SceneAnimator::save` wrote it to the animation cache as the bind pose, and a joint one clip animated and the next did not kept the earlier clip's pose for the whole later clip.
- The `AnimEvaluator` constructor keeps all of a channel's scale keys when any of them is not 1. Before, it dropped each unit key on its own, which stretched the neighbouring keys over its time.
- `VertexBuffer::PackBoneWeights` renormalizes a vertex's weights and packs them to bytes that sum to exactly 255. Before, each weight was rounded on its own, so a vertex could skin to slightly more or less than its blended position.
- The geometry cache version (`Import::GEOMETRY_CACHE_VERSION` in `MeshImporter.h`) is bumped so cached vertices pick up the new weight packing. Geometry and animation files share `Import::FlatGeometryCacheFileName`. A `.DVDAnim` opens with a `DVDAnimId` header that stores the geometry cache version plus model name and path; `Import::AnimationCacheMatches` validates that header. A warm geometry cache whose model has animations is used only when a matching animation cache exists; otherwise `loadMesh` force-cold imports again. If a geometry write then fails, `Import::ImportData::_publishAnimationCache` stays false and `MeshImporter::loadAnimations` keeps the in-memory clips but does not write a `.DVDAnim`, so an older readable `.DVDGeom` cannot pair with a newer skeleton. A successful animation-cache validation keeps those bytes on `Import::ImportData` via `MeshImporter::retainAnimationCache`, and `MeshImporter::loadAnimations` consumes them without reopening the file, so a concurrent recook that removes or replaces the `.DVDAnim` file cannot abort the mesh or feed mismatched data. A rejected file leaves no bytes behind. If the `.DVDAnim` write itself fails, the error is logged and the mesh still loads with its animations; the next load imports again.

## Pose pipeline

The pipeline has five stages. Stages 1, 2, 4 and 5 are implemented on the CPU. Stage 3 is planned.

1. **Sample.** Read one clip at one time: `SampleClip`.
2. **Blend.** Combine sampled poses with weights: `BlendPoses`.
3. **Live stages (planned).** IK, then ragdoll, edit the local pose of a live character. The baked source skips this stage.
4. **Local to model.** Walk the joints in order and compose each local transform with its parent's model transform: `LocalToModel`.
5. **Skin palette.** Multiply each skinned joint's model transform by its inverse bind matrix: `BuildSkinPalette`.

All functions take caller-owned spans and allocate nothing. They are pure: the same inputs give the same palette on every run and every thread.

### Hooks for live stages

Implemented, so IK and ragdoll can be added as stage 3 without changing the data:

- The local pose is a plain span of parent-relative transforms that a stage can edit in place.
- `LocalToModel` takes a first joint. Joints are parent-first, so after a stage edits one joint, recomputing from that joint updates it and everything after it, which includes all its descendants. An IK chain edits its root joint first and recomputes from there.
- `ModelToLocal` converts model transforms back to a local pose. Ragdoll bodies produce model or world transforms; converting them back lets the pose blend between animation and physics with the same functions.
- `BlendPoses` has a per-joint weight overload, so a stage can fade in on part of the skeleton, for example a ragdoll taking over the upper body.
- `Skeleton::findJoint` and `Skeleton::parents` let a stage find its chain by bone name and walk it.
- Joint bounds are per palette entry in joint space, so a ragdoll can size its bodies from the same boxes the hit volumes use.

### Pose sources

Planned beyond the CPU reference.

- **Baked.** The pose is a function of clips, times and blend weights. A compute pass runs stages 1, 2, 4 and 5 for every baked character at frame start.
- **Live.** The CPU runs stages 1 to 5 in the fixed simulation step and uploads the palette. IK and ragdoll characters use this source. A character switches source at runtime, for example when it becomes a ragdoll.

The CPU evaluator is the reference for both. A GPU result must match it within the tolerance the tests state.

### Layers and crossfade

Planned for step 3, for both pose sources. Switching clips fades smoothly instead of snapping, and a layer can play on part of the skeleton.

- Each character has a fixed stack of up to four layers (planned `Config::Animation::MAX_LAYERS`). Layer 0 covers the whole skeleton. Higher layers blend over the result below them in order, for example a reload on the upper body over running legs.
- A layer holds a weight, an optional joint mask, and up to two clip slots: the clip it is fading to and the clip it is fading from. Each slot has its own time, speed and loop flag.
- Playing a clip on a layer with a fade time moves the current clip to the fading-from slot and ramps the new clip's weight from 0 to 1 over that time. A new request during a fade keeps whichever slot has more weight as the fading-from clip and drops the other, so a layer never holds more than two clips. The dropped clip had at most half the weight, so an interrupted fade can show a small step; freezing the blended pose as a snapshot would remove it without changing the layer layout. A fade time of zero switches at once.
- A joint mask is a per-joint weight array built at load from bone names, for example "spine_01 and its descendants". Masks are shared by every character with the same skeleton, so a layer stores only a mask index.
- Evaluation per layer: sample both slots, blend them by the fade weight with `BlendPoses`, then blend the layer over the pose below with its weight multiplied by its mask, using the per-joint `BlendPoses`.
- Fade and layer weights advance only in the fixed simulation step, linearly, so replays reproduce them. Fade times and masks are game data, set from scene XML or scripts, not compiled constants.
- Culling bounds come from the blended pose that is drawn, so they cover crossfades and layers; see [culling bounds](#culling-bounds).
- The GPU source in step 5 evaluates the same stack: up to eight clip samples per character, with masks in a shared buffer.

### Morph targets

Planned as step 7. Nothing imports morph targets today. This section fixes the shape so the earlier steps leave room for it.

- **Data.** A morph target stores sparse position, normal and tangent offsets: only the vertices it moves, sorted by vertex index. The importer reads them from assimp's `aiMesh::mAnimMeshes` and stores them in the mesh cache.
- **Weights in clips.** Morph weights are one more track in an `AnimationClip`: one float per target per sample, on the same grid and sampled the same way as joint transforms. Weights interpolate linearly, so layers and crossfades blend them like any other value, and a mask can select a set of targets, for example a face layer.
- **Order.** Morph offsets apply to the bind-pose vertex before skinning, as glTF specifies. Skinning then uses the morphed position, normal and tangent.
- **Where it runs.** The step 4 compute pass applies active targets, then skins, writing into the vertex pool. Morphing characters always get pool space. Under D7, a character that does not fit in a frame normally falls back to vertex-shader skinning, but the vertex shader does not apply morphs. So when the pool is short, characters without morphs fall back first. The pool grows from demand until every morphing character fits.
- **Bounds.** At load, each palette entry's cull and hit boxes grow by the largest offset any of its vertices can reach with all of that vertex's targets at their largest weight in any clip. Ray and culling tests stay the same box tests.
- **Budgets.** Morph memory is 36 bytes per moved vertex per target (three `float3` offsets) before compression. Step 7 states the GPU cost per active target.

## Data formats

Implemented.

### Joint transform

`Animation::JointTransform` holds a rotation quaternion, a translation and a scale, in that order. It is 48 bytes, because the quaternion is 16-byte aligned. A transform is parent-relative unless a function name says otherwise.

Normalize rotations with `NormalizedRotation`. `quatf::normalize` uses an approximate reciprocal square root that leaves about 1e-4 of error, which compounds along a joint chain.

`ToMatrix` builds the engine `mat4` for a transform. In the engine convention, `a * b` applies `a` and then `b`, and row 3 holds the translation. Do not use `GetMat4(quat)` for joint matrices: it produces the inverse rotation in that convention.

### Skeleton

`Animation::Skeleton` stores joints in flat arrays sorted parent-first: a joint's parent always has a lower index. Per joint it holds the parent index (`INVALID_JOINT` for a root), the name, the name hash and the bind pose.

The skin palette is separate. Palette index p is the bone index stored in the vertices. `paletteJoints()[p]` gives its joint and `inverseBind()[p]` its inverse bind matrix. A palette index that no joint uses maps to `INVALID_JOINT` and produces an identity matrix.

`BuildSkeleton` converts an imported `Bone` tree. It keeps a node if it is skinned, animated by any clip, or an ancestor of a kept node. Other nodes are dropped, and their transforms do not affect any kept joint. The bind pose is decomposed from each node's local transform. A negative determinant is stored as a negative x scale. Shear cannot be stored, so it is reported once per model.

Reflections have one stored form. `CanonicalizeReflection` rewrites any transform with a negative scale axis the way `DecomposeJointMatrix` would: an odd number of negative axes becomes a negative x scale, and an even number becomes positive scale with the matching rotation. Clip samples, bind poses and `ModelToLocal` results all use that form, so two transforms with the same matrix also blend to that matrix instead of collapsing an axis.

### Clips

`Animation::AnimationClip` stores the local transform of every joint at every sample, sample-major: sample s of joint j is at `s * jointCount + j`. Joints a clip does not animate hold their bind pose. Clips do not store matrices.

Sample k is at k divided by the sample rate, and the last sample is at the clip duration. When the duration is a whole number of sample periods every span is one period long. Otherwise only the last span is shorter, so samples stay on the source's key grid. `SampleTime` gives a sample's time. A looping clip's last sample usually equals its first.

### Sample rate

The sample rate is chosen per clip from its keys. The constants are in `Config::Animation` in `Source/EngineConfig.h`.

1. Find the key grid rate g from the smallest gap between keys of any channel, excluding a terminal key at the clip duration when earlier keys establish the regular grid. Check that all regular keys lie on that grid within a small tolerance.
2. If there is no grid, use `MIN_SAMPLE_RATE_HZ`.
3. If g is at most `MAX_SAMPLE_RATE_HZ`, use the smallest multiple of g that is at least `MIN_SAMPLE_RATE_HZ`. A 24 Hz clip is sampled at 48 Hz, so every key is a sample.
4. If g is above `MAX_SAMPLE_RATE_HZ`, divide it by the smallest whole number that brings it to `MAX_SAMPLE_RATE_HZ` or below.
   Steps 3 and 4 allow a small relative tolerance for float noise in g, and the result is clamped to the two limits, so a 60.005 Hz grid is sampled at 60 Hz rather than above the maximum.
5. The sample count is the number of whole sample periods in the duration plus one, plus one more for the duration when it falls between periods, and at least 2.

Values between keys come from the channel's own interpolation when the clip is built: lerp for position and scale, slerp for rotation. Before the first key a channel holds its first key. After the last key it blends towards the first key over the rest of the clip, like `AnimEvaluator::evaluate`. A channel replaces the whole local transform, like `AnimEvaluator::evaluate`: a key kind it has no keys for takes the identity value (zero translation, no rotation, unit scale). This matters for scale, because the importer drops a scale track whose keys are all 1. Joints without a channel hold their bind pose.

### Sampling at runtime

`SampleClip(clip, time, loop, out)` wraps the time in `D64` when `loop` is set and clamps it otherwise. A clip with zero duration always gives its first sample. Between two samples, weighted by where the time falls in that span, it lerps translation and scale and uses normalized lerp on the shorter arc for rotation. Reverse playback is the caller's job: pass the mirrored time.

## Bounds and hit volumes

### Joint bounds

Implemented. `Animation::JointBounds` holds two boxes per palette entry, both in joint space, built from the bind-pose vertices:

- The **cull** box covers every vertex the entry influences with a non-zero weight.
- The **hit** box covers the vertices the entry influences most. A tie goes to the lower palette index.

`JointBoundsBuilder` takes one vertex at a time (position, bone indices, packed weights), so it can read vertices straight from the vertex buffer. A vertex with no weights is counted and reported but adds to no box.

A box posed with its joint's model transform holds every vertex that the joint fully owns. Under linear blend skinning, a skinned position is a weighted average of points that each lie in one of its joints' posed cull boxes, so it lies inside the single box that encloses all of them. It need not lie inside any one of those boxes. This needs the weights to sum to one, which `VertexBuffer::PackBoneWeights` guarantees. For linear blend skinning, the box enclosing all posed cull boxes is therefore a valid culling bound for the exact pose being drawn.

Two limits shape how the bounds are used:

- **Linear blend skinning only.** `boneTransforms.vert` currently blends dual quaternions when a model uses them, and normalizes the blended rotation. A vertex between two joints rotating apart then keeps its distance from them instead of moving inward, so it can leave the enclosing box. For example, a vertex at x = 1 split evenly between joints rotated +30° and −30° about z reaches x ≈ 0.866 under linear blending but x ≈ 1 under dual quaternions. Decided (2026-12-10): the new skinning paths in steps 3 and 4 use linear blend skinning, so the bounds are exact. Dual quaternions may return later as a per-model opt-in that pads its bounds.
- **Only the pose evaluated.** The guarantee holds for the pose `PoseBounds` is given. A box built from sampled poses does not cover the poses between them: interpolating between two samples, or crossfading two clips, rotates joints through orientations no sample holds. A vertex at x = 1 on a joint that one clip holds at 0° and another at 180° about z reaches |y| = 1 halfway through a crossfade, outside both clips' boxes. Culling bounds are therefore computed from the pose that is drawn, not from per-clip boxes.

Hit boxes have no such guarantee. A blended vertex, for example on a bent elbow, can land outside every posed hit box, so a ray can pass through the skin and miss. Step 2 decides how much to pad hit boxes, or whether to test the cull box of the dominant joints as a fallback.

### Culling bounds

`PoseBounds(skeleton, bounds, model, out)` returns that union for one pose. It is implemented.

Planned use:

- **Baked characters.** Decided (2026-12-10): the GPU pose pass computes each character's box from the pose it draws that frame, with the same posed-cull-box union as `PoseBounds`, and GPU culling reads it in the same frame. This covers interpolation, crossfades and layers. It replaces `SubMesh::buildBoundingBoxesForAnim`.
- **CPU queries on baked characters.** The CPU does not read the GPU boxes back. Each character has a conservative sphere, built at load, that holds every vertex in any pose its clips can produce; step 2 defines how it is built. A ray that reaches the sphere evaluates that character's exact pose on the CPU with the same functions, then tests its posed boxes.
- **Live characters.** `PoseBounds` runs on the current pose after the live stages, once per fixed step.

### Hit volumes

Tag resolution is implemented. The ray query is planned for step 2.

- A hit volume is a palette entry's hit box posed with its joint's model transform and the character's world transform.
- A ray query first tests the character's culling bounds and only then its hit volumes. Characters are tested on the CPU against the pose of the last fixed step.
- A ragdolled character is hit through its physics bodies.

### Tag table

Implemented. The model's import settings file, `<model file>.import.xml`, can name the hit volume tag of each bone:

```xml
<import version="1">
    <hitVolumes default="body">
        <bone name="head" tag="head"/>
        <bone name="neck" tag="head"/>
    </hitVolumes>
</import>
```

- `Animation::ReadHitVolumeTable` reads the block. Element and attribute names, such as `hitVolumes`, `bone` and `name`, ignore case like the rest of the import settings. A `bone` entry without a name is skipped and reported once per load.
- Bone names are exact and case-sensitive.
- A joint without an entry gets the `default` tag. An empty or missing default leaves it untagged, and it can still be hit.
- A name that matches no node in the model is reported once per load. So is a name that matches a node pruning dropped because it is neither skinned nor animated, and a name that matches a kept joint without a hit volume: one with no palette entry, or one that is no vertex's largest influence, so its hit box is empty.
- The engine stores the tag hash per palette entry. Games decide what a tag means, for example a damage multiplier.
- Tags do not change geometry, so they are resolved at every load and are not part of the geometry cache name.

## Greybox character

Implemented. `BuildGreyboxCharacter(descriptor)` builds a skinned test character with no asset files:

- A spine chain whose last joint is named `head`, two legs and two arms, above an unskinned scene root and with one unskinned helper leaf that pruning must drop.
- A tessellated box around every bone, wound counter-clockwise seen from outside, the engine's default front face. Each ring of four vertices is weighted between the bone and its parent, with packed weights that sum to 255.
- Clips of sine-wave rotations with whole cycles, so they loop, and optionally animated scale. With `_partialClips`, odd-numbered clips leave every fourth bone without a channel, like an upper-body clip.
- Seeded randomness only, so the same descriptor gives the same character.

The descriptor sets the seed, joint count, rings per joint, clip count, clip duration, key rate, animated scale and partial clips. Duration and key rate must be finite and positive; generated channels are limited to `Config::Animation::MAX_GREYBOX_CLIP_KEY_COUNT` keys. Invalid descriptors are logged and return an empty character. Regular keys stay on the configured tick grid, with a final key at the requested duration when it falls between ticks. The output holds the `Bone` tree, the `AnimEvaluator` clips and the vertex streams, so tests feed it through the same functions as imported models.

The planned test scene places a few hundred of these characters with different clips and time offsets.

## Frame phases and determinism

- Clips, skeletons and joint bounds are built at load. Nothing in this pipeline loads data during the frame.
- Planned: live characters evaluate in the fixed simulation step. Baked characters evaluate at frame start from times advanced by the fixed step. Rendering reads poses and never changes them.
- Sampling depends only on its inputs, and character times advance only by the fixed step, so replays reproduce poses exactly.

## Budgets

The baked source should handle 500 greybox characters of 64 joints and 4,000 vertices each in under 1 ms of GPU time on a current mid-range GPU, and under 3 ms on the lowest supported tier. Live characters should cost under 20 µs of CPU time per 64-joint character per fixed step.

Clip memory is joints × samples × 48 bytes per clip. A 64-joint, 2-second clip at 30 Hz has 61 samples and uses about 183 KiB. Joint bounds hold two boxes and one tag hash per palette entry.

The GPU and CPU budgets assume two active clips per character on average, for example one crossfade. A character with all four layers fading samples up to eight clips.

These budgets are targets until step 3 measures the test scene.

## Inspection

- Implemented: at load, each skinned mesh logs one line with its joint count before and after pruning, palette size, clip count, total samples, clip bytes, hit volume count and unweighted vertex count.
- Planned: a debug view of posed hit volumes with their tags, smoke counters for characters, palettes, pool use and evaluation time, and an editor view of the skeleton and clip state.

## Tests

`Source/UnitTests/Test-Engine/SkeletalAnimationTests.cpp` covers step 1 under the `[animation]` tag:

- Parent-first order, pruning and the palette mapping.
- `ToMatrix` and decomposition round trips, and agreement with the import path's matrix.
- Clip samples equal the channel values at key times, and off-grid duration endpoints preserve the regular key grid.
- A reflection stored with different negative axes blends with its decomposed form without collapsing.
- Baking a clip in `SceneAnimator::init` gives the same frames whether or not another clip was baked before it.
- The CPU palette equals the old `AnimEvaluator` path at sample times, and stays close between samples.
- Looping clips wrap in both directions and other clips clamp.
- Blend endpoints, per-joint weights and the shorter-arc rule.
- ModelToLocal inverts LocalToModel, and a partial LocalToModel from an edited joint matches a full one.
- Hit boxes contain the vertices of their joint, and skinned vertices lie inside the posed cull bounds at every sample.
- Tag resolution, including the default tag, unknown and pruned names, and names of joints without a hit volume.
- Reading the tag table from import settings: the default tag, entries, case-insensitive element and attribute names, nameless entries, and a missing block.
- A built clip keeps its requested duration and key-grid sample rate, including off-grid duration endpoints and sub-epsilon tick rates.
- A channel without scale keys keeps unit scale over a scaled bind pose.
- `VertexBuffer::PackBoneWeights` sums to 255 and keeps unused influences at zero.

## Known limitations

- Rendering, playback and culling still use the old baked data.
- Bounds are boxes in joint space, so a posed box can be larger than the vertices it covers, and a posed hit box can miss blended vertices of its joint.
- Pruning drops nodes that are neither skinned nor animated, such as weapon sockets or IK targets placed as helper nodes. A keep list in the import settings is planned for when attachments or IK need them.
- `JointTransform` is not laid out for GPU buffers: its scale sits at byte 28, where std430 would expect a `vec3` at 32. The GPU pose source in step 5 repacks clips into an explicit GPU layout instead of uploading samples directly.
- Caches written before this change are imported again on the next load: the geometry cache version changed, and their animation caches lack a matching `DVDAnimId` header.
- Morph targets are not supported.

## Implementation steps

1. **Implemented.** Flat parent-first skeleton, sampled parent-relative clips, CPU pose evaluator with tests, per-joint bounds, hit volume tags and the greybox character.
2. **Planned.** Culling bounds and hit volume ray queries for both sources.
3. **Planned.** A per-character table with [layers and crossfade](#layers-and-crossfade), and a shared palette buffer skinned in the vertex shader, plus the test scene and baseline numbers.
4. **Planned.** Compute skinning into a demand-sized vertex pool, with motion vectors from the previous frame's buffer.
5. **Planned.** The GPU pose source for baked characters, with the same layers, masks and crossfades as the CPU.
6. **Planned.** IK, then ragdoll, as live stages.
7. **Planned.** [Morph targets](#morph-targets): import, weight tracks in clips, and a morph stage before skinning in the compute pass.

## Invariants

- A joint's parent index is lower than its own.
- Every palette entry maps to a valid joint or to `INVALID_JOINT` with an identity result.
- Clip samples are sample-major and cover every joint.
- Pose functions allocate nothing and read nothing but their arguments.
- Nothing downstream of the skin palette reads clip data.
- Every skinning path skins normals and tangents for the display pre-pass, which writes the normals that main-pass lighting reads. Only shadow and other depth-only passes may skip them. `boneTransforms.vert` does this today; the step 3 vertex-shader path and the step 4 compute pass must keep it.
