<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Skeletal animation

This guide is the contract for skeletal animation: how a pose is produced, how it reaches skinning, and how animated characters are culled and hit by rays. The decisions behind it are in [0012. Skeletal animation pipeline](../Decisions/0012-skeletal-animation-pipeline.md).

Each section says whether it describes implemented behaviour or planned work. [Implementation steps](#implementation-steps) tracks progress.

## Entry points

| Area | Source | Status |
|---|---|---|
| Import of bones, weights and clips | `DVDConverter` in `Source/Geometry/Importer/DVDConverter.cpp` | Implemented |
| Per-model import settings and hit volume tags | `MeshImporter::loadMeshDataFromFile` in `Source/Geometry/Importer/MeshImporter.cpp` | Implemented |
| Old baked palettes | `SceneAnimator`, `AnimEvaluator` in `Source/Geometry/Animations/` | Implemented. Drawn only if a model's clips cannot be sampled |
| Flat skeleton | `Animation::Skeleton` in `Source/Geometry/Animations/Headers/Skeleton.h` | Implemented |
| Sampled clips | `Animation::AnimationClip` in `Source/Geometry/Animations/Headers/AnimationClip.h` | Implemented |
| CPU pose evaluator | `Source/Geometry/Animations/Headers/PoseEvaluation.h` | Implemented, the reference for the GPU pose source |
| Layers and crossfades | `BlendedPose` in `Source/Geometry/Animations/` | Implemented |
| Poses supplied by a game | `LivePose` in `Source/Geometry/Animations/` | Implemented |
| GPU pose source | `SkinPalettePass` in `Source/Rendering/`, `SkinPaletteTable` in `Source/Geometry/Animations/`, `buildSkinPalettes.glsl` | Implemented |
| Per-joint bounds and hit volume tags | `Source/Geometry/Animations/Headers/JointBounds.h` | Implemented |
| Greybox test character | `Source/Geometry/Animations/Headers/GreyboxCharacter.h` | Implemented |
| Playback state | `AnimationComponent`, `AnimationSystem` in `Source/ECS/` | Implemented, to be reworked |
| IK and ragdoll | `IKComponent`, `RagdollComponent` in `Source/ECS/Components/Headers/` | Stub systems |
| Skinning in the vertex shader | `vbInputData.vert`, `boneTransforms.vert` in `Assets/Shaders/glsl/vertexatoms/` | Implemented, reads the shared palettes. Fallback for characters without a place in the pool |
| Skinning in a compute pass | `SkinnedVertexPool` in `Source/Rendering/`, `SkinnedVertexCache` in `Source/Geometry/Animations/`, `skinVertices.glsl` | Implemented |
| Tests | `SkeletalAnimationTests.cpp`, `BlendedPoseTests.cpp`, `LivePoseTests.cpp`, `SkinnedVertexCacheTests.cpp` in `Source/UnitTests/Test-Engine/` | Implemented |

## The current system

Implemented. This section describes what the new pipeline replaces.

- `SceneAnimator::init` bakes every clip at load into final skinning matrices, one palette every 1/20 s (`ANIMATION_TICKS_PER_SECOND`). Frame k holds the pose at (k + 1) / 20 s.
- `AnimEvaluator::evaluate` writes the animated local transform into the shared `Bone` tree, so evaluation is not reentrant.
- Rotation keys are slerped and position keys are lerped. Scale keys are stepped.
- `AnimationComponent::frameTicked` picks a frame index. The vertex shader reads that frame from the clip's buffer, which `SceneGraphNode::prepareRender` binds per draw.
- `SubMesh::buildBoundingBoxesForAnim` skins every index of a submesh for every baked frame to build one box per clip.

The new types below are built next to the old data at load. Step 1 also fixed two problems in the old path:

- `SceneAnimator::init` puts the bind pose back into the `Bone` tree after baking. Before, the tree kept the last baked frame, and `SceneAnimator::save` wrote that frame to the animation cache as the bind pose.
- The `AnimEvaluator` constructor keeps all of a channel's scale keys when any of them is not 1. Before, it dropped each unit key on its own, which stretched the neighbouring keys over its time.
- `VertexBuffer::PackBoneWeights` renormalizes a vertex's weights and packs them to bytes that sum to exactly 255. Before, each weight was rounded on its own, so a vertex could skin to slightly more or less than its blended position.
- The geometry cache version (`Import::GEOMETRY_CACHE_VERSION` in `MeshImporter.h`) went up so cached vertices pick up the new weight packing, and the animation cache is only read when the geometry also came from its cache. A fresh geometry import therefore rebuilds the animation cache with the corrected bind pose and scale keys.

## Pose pipeline

The pipeline has five stages. Stages 1, 2, 4 and 5 are implemented on the CPU and on the GPU. Stage 3 is planned.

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

- **Baked.** Implemented. The pose is a function of clips, times and blend weights. `SkinPalettePass` runs stages 1, 2, 4 and 5 for every distinct pose at frame start.
- **Live.** Partly implemented: a game can supply the pose of each simulation step through `AnimationComponent::SetCharacterPose` (`LivePose`). Planned: the CPU runs stages 1 to 5 in the fixed simulation step and uploads the palette. IK and ragdoll characters use this source. A character switches source at runtime, for example when it becomes a ragdoll.

The CPU evaluator is the reference for both. Keep `EvaluateLayers` and `buildSkinPalettes.glsl` the same: a change to one needs the same change in the other.

<a id="layers-and-crossfade"></a>

### Layers and crossfade

Implemented for the baked source in `BlendedPose`, which is the authority where this section differs. Switching clips fades smoothly instead of snapping, and a layer can play on part of the skeleton.

- Each character has a fixed stack of up to four layers (planned `Config::Animation::MAX_LAYERS`). Layer 0 covers the whole skeleton. Higher layers blend over the result below them in order, for example a reload on the upper body over running legs.
- A layer holds a weight, an optional joint mask, and up to two clip slots: the clip it is fading to and the clip it is fading from. Each slot has its own time, speed and loop flag.
- Playing a clip on a layer with a fade time moves the current clip to the fading-from slot and ramps the new clip's weight from 0 to 1 over that time. A new request during a fade keeps whichever slot has more weight as the fading-from clip and drops the other, so a layer never holds more than two clips. The dropped clip had at most half the weight, so an interrupted fade can show a small step; freezing the blended pose as a snapshot would remove it without changing the layer layout. A fade time of zero switches at once.
- A joint mask is a per-joint weight array built at load from bone names, for example "spine_01 and its descendants". Masks are shared by every character with the same skeleton, so a layer stores only a mask index.
- Evaluation per layer: sample both slots, blend them by the fade weight with `BlendPoses`, then blend the layer over the pose below with its weight multiplied by its mask, using the per-joint `BlendPoses`.
- Fade and layer weights advance only in the fixed simulation step, linearly, so replays reproduce them. Fade times and masks are game data, set from scene XML or scripts, not compiled constants.
- While a baked character blends, its culling bounds are one box that no blend of the model's clips can leave.
- The GPU source evaluates the same stack: up to eight clip samples per character.

<a id="morph-targets"></a>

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

### Clips

`Animation::AnimationClip` stores the local transform of every joint at every sample, sample-major: sample s of joint j is at `s * jointCount + j`. Joints a clip does not animate hold their bind pose. Clips do not store matrices.

Samples are uniform in time. Sample 0 is at time 0 and sample N − 1 is at the clip duration, so a looping clip's last sample usually equals its first.

### Sample rate

The sample rate is chosen per clip from its keys. The constants are in `Config::Animation` in `Source/EngineConfig.h`.

1. Find the key grid rate g from the smallest gap between keys of any channel, and check that every key lies on that grid within a small tolerance.
2. If there is no grid, use `MIN_SAMPLE_RATE_HZ`.
3. If g is at most `MAX_SAMPLE_RATE_HZ`, use the smallest multiple of g that is at least `MIN_SAMPLE_RATE_HZ`. A 24 Hz clip is sampled at 48 Hz, so every key is a sample.
4. If g is above `MAX_SAMPLE_RATE_HZ`, divide it by the smallest whole number that brings it to `MAX_SAMPLE_RATE_HZ` or below.
5. The sample count is the duration times the rate, rounded up, plus one, and at least 2.

Values between keys come from the channel's own interpolation when the clip is built: lerp for position and scale, slerp for rotation. Before the first key a channel holds its first key. After the last key it blends towards the first key over the rest of the clip, like `AnimEvaluator::evaluate`. A channel replaces the whole local transform, like `AnimEvaluator::evaluate`: a key kind it has no keys for takes the identity value (zero translation, no rotation, unit scale). This matters for scale, because the importer drops a scale track whose keys are all 1. Joints without a channel hold their bind pose.

### Sampling at runtime

`SampleClip(clip, time, loop, out)` wraps the time in `D64` when `loop` is set and clamps it otherwise. A clip with zero duration always gives its first sample. Between two samples it lerps translation and scale and uses normalized lerp on the shorter arc for rotation. Reverse playback is the caller's job: pass the mirrored time.

## Bounds and hit volumes

### Joint bounds

Implemented. `Animation::JointBounds` holds two boxes per palette entry, both in joint space, built from the bind-pose vertices:

- The **cull** box covers every vertex the entry influences with a non-zero weight.
- The **hit** box covers the vertices the entry influences most. A tie goes to the lower palette index.

`JointBoundsBuilder` takes one vertex at a time (position, bone indices, packed weights), so it can read vertices straight from the vertex buffer. A vertex with no weights is counted and reported but adds to no box.

A box posed with its joint's model transform holds every vertex that the joint fully owns. A skinned position is a weighted average of points that each lie in one of its joints' posed cull boxes, so it lies inside the single box that encloses all of them. It need not lie inside any one of those boxes. This needs the weights to sum to one, which `VertexBuffer::PackBoneWeights` guarantees. The box enclosing all posed cull boxes is therefore a valid culling bound for any pose.

Hit boxes have no such guarantee. A blended vertex, for example on a bent elbow, can land outside every posed hit box, so a ray can pass through the skin and miss. Step 2 decides how much to pad hit boxes, or whether to test the cull box of the dominant joints as a fallback.

### Culling bounds

Culling does not follow the pose of a character. Each submesh gets one box per clip at load, plus one box for anything that crossfades and layers can produce. [SkinBounds.h](../../Source/Geometry/Animations/Headers/SkinBounds.h) builds them. `PoseBounds` gives the box of a single pose, for live stages that no clip box can cover.

### Hit volumes

Implemented in [SkinBounds.h](../../Source/Geometry/Animations/Headers/SkinBounds.h) and `AnimationComponent`.

- A hit volume is a palette entry's hit box posed with its joint's model transform and the character's world transform.
- A ray query first tests the character's culling bounds and only then its hit volumes. Characters are tested on the CPU against the pose they currently show.
- [Ragdoll](../Decisions/0070-physics-ragdolls.md) parts cannot be hit. A ragdolled character that must stay hittable keeps its hit volumes or its capsule.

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
- A name that matches no node in the model is reported once per load. So is a name that matches a node pruning dropped because it is neither skinned nor animated, and a name that matches a kept joint that skins no vertices, because neither has a hit volume.
- The engine stores the tag hash per palette entry. Games decide what a tag means, for example a damage multiplier.
- Tags do not change geometry, so they are resolved at every load and are not part of the geometry cache name.

## Greybox character

Implemented. `BuildGreyboxCharacter(descriptor)` builds a skinned test character with no asset files:

- A spine chain whose last joint is named `head`, two legs and two arms, above an unskinned scene root and with one unskinned helper leaf that pruning must drop.
- A tessellated box around every bone. Each ring of four vertices is weighted between the bone and its parent, with packed weights that sum to 255.
- Clips of sine-wave rotations with whole cycles, so they loop, and optionally animated scale.
- Seeded randomness only, so the same descriptor gives the same character.

The descriptor sets the seed, joint count, rings per joint, clip count, clip duration and key rate. The output holds the `Bone` tree, the `AnimEvaluator` clips and the vertex streams, so tests feed it through the same functions as imported models.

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
- Clip samples equal the channel values at key times.
- The CPU palette equals the old `AnimEvaluator` path at sample times, and stays close between samples.
- Looping clips wrap in both directions and other clips clamp.
- Blend endpoints, per-joint weights and the shorter-arc rule.
- ModelToLocal inverts LocalToModel, and a partial LocalToModel from an edited joint matches a full one.
- Hit boxes contain the vertices of their joint, and skinned vertices lie inside the posed cull bounds at every sample.
- Tag resolution, including the default tag, unknown and pruned names, and names of joints without a palette entry.
- Reading the tag table from import settings: the default tag, entries, case-insensitive element and attribute names, nameless entries, a missing block, and Bob's shipped settings.
- Greybox determinism and counts.
- A channel without scale keys keeps unit scale over a scaled bind pose.
- `VertexBuffer::PackBoneWeights` sums to 255 and keeps unused influences at zero.

## Known limitations

- The old baked palettes stay in memory although almost nothing reads them.
- A character that blends is culled with a box as wide as its joints can reach.
- Bounds are boxes in joint space, so a posed box can be larger than the vertices it covers, and a posed hit box can miss blended vertices of its joint.
- Pruning drops nodes that are neither skinned nor animated, such as weapon sockets or IK targets placed as helper nodes. A keep list in the import settings is planned for when attachments or IK need them.
- `JointTransform` is not laid out for GPU buffers: its scale sits at byte 28, where std430 would expect a `vec3` at 32. `SkinPalettePass` repacks the samples instead of uploading them directly.
- Caches written before this change keep the old bind pose until their geometry is reimported; the geometry cache version bump forces that on the next load.
- Morph targets are not supported.

<a id="implementation-steps"></a>

## Implementation steps

1. **Implemented.** Flat parent-first skeleton, sampled parent-relative clips, CPU pose evaluator with tests, per-joint bounds, hit volume tags and the greybox character.
2. **Implemented.** Culling bounds and hit volume ray queries.
3. **Implemented.** [Layers and crossfade](#layers-and-crossfade), and a shared palette buffer skinned in the vertex shader.
4. **Implemented.** Compute skinning into a demand-sized vertex pool, with motion vectors from the previous pose in the same pool.
5. **Implemented.** The GPU pose source for baked characters, with the same layers, masks and crossfades as the CPU. Exact bounds of the drawn pose for occlusion culling are planned as a follow-up.
6. **Planned.** IK, then ragdoll, as live stages.
7. **Planned.** [Morph targets](#morph-targets): import, weight tracks in clips, and a morph stage before skinning in the compute pass.

## Invariants

- A joint's parent index is lower than its own.
- Every palette entry maps to a valid joint or to `INVALID_JOINT` with an identity result.
- Clip samples are sample-major and cover every joint.
- Pose functions allocate nothing and read nothing but their arguments.
- Nothing downstream of the skin palette reads clip data.
- Every skinning path skins normals and tangents for the display pre-pass, which writes the normals that main-pass lighting reads. Only shadow and other depth-only passes may skip them. `boneTransforms.vert` does this for the vertex shader and the compute pass.
