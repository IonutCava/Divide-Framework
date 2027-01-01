<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0012. Skeletal animation pipeline

Status: in progress. The flat skeleton, sampled clips, the CPU pose evaluator, per-joint bounds, posed culling bounds on the CPU, ray queries against tagged hit volumes, the shared palette buffer, layers and crossfades on the CPU and the greybox character are implemented in [`Source/Geometry/Animations`](../../Source/Geometry/Animations/), with tests in [`SkeletalAnimationTests.cpp`](../../Source/UnitTests/Test-Engine/SkeletalAnimationTests.cpp) and [`BlendedPoseTests.cpp`](../../Source/UnitTests/Test-Engine/BlendedPoseTests.cpp). Compute skinning, the GPU pose source, IK and ragdoll, and morph targets are planned.

## Context

- `SceneAnimator::init` (`Source/Geometry/Animations/SceneAnimator.cpp`) bakes every clip at load into final skinning matrices, one palette per 1/20 s (`ANIMATION_TICKS_PER_SECOND` in `AnimationUtils.h`). Each clip used to have its own GPU buffer.
- The vertex shader skins with one baked frame (`vbInputData.vert`, `boneTransforms.vert`). Nothing interpolates between frames or blends clips. Velocity skins a second time with the pose of the previous frame.
- `SceneGraphNode::prepareRender` used to bind the clip's buffer per draw, so characters playing different clips could not share a batch.
- Animation state lives in one `AnimationComponent` per skinned submesh. `SubMesh::onAnimationChange` and `SubMesh::onAnimationSync` keep siblings in step through events.
- Each submesh used to hold one box per clip, shared by every character drawn with it, so characters on different clips could be culled by each other's bounds.
- `IKComponent` and `RagdollComponent` exist with stub systems (`STUB_SYSTEM` in `Source/ECS/Systems/ECSManager.cpp`). IK and ragdoll are the next animation features, so the pose data must support them.
- Games need ray queries against parts of an animated character, for example its head.

## Decision

- **D1. One palette interface.** Skinning, drawing and motion vectors read only a skin palette: one transform per skinned joint, computed from the current pose. Nothing downstream reads clip data or knows how the pose was produced. All palettes of a frame share one GPU buffer, [`SkinPaletteTable`](../../Source/Geometry/Animations/Headers/SkinPaletteTable.h), written once per frame. Each distinct baked pose is stored once, so submeshes and characters that show the same pose share it. A character's node data holds the offsets of its current and previous pose. Uploading poses costs some bus traffic every frame. In return, clips need no GPU buffers of their own, no draw needs its own binding, and a pose blended on the CPU is drawn exactly like a baked one.
- **D2. Two pose sources.** A character's pose comes from one of two sources, chosen per character and switchable at runtime:
  - *Baked*: the pose is a function of clips, times and blend weights only. A GPU pass samples, blends and builds the palette.
  - *Live*: the CPU samples and blends the same clips each fixed step, runs the live stages (IK, then ragdoll), and uploads the palette.

  Both sources use the same clip data and the same math. The CPU evaluator is the reference, and tests hold the GPU source to it.
- **D3. Clip data.** Clips are stored as parent-relative joint transforms (rotation, translation, scale) sampled on a uniform grid, every joint at every sample. Interpolation between samples is linear for translation and scale and normalized linear with the shortest arc for rotation. Final skinning matrices are not stored.
- **D4. Skeleton.** The skeleton is a flat array of joints sorted parent-first. A separate skin palette maps each palette index, which is the bone index stored in the vertices, to its joint and inverse bind matrix.
- **D5. Bounds.** Each palette entry has two joint-space boxes built from the bind-pose vertices: a *cull* box over every vertex it influences and a *hit* box over the vertices it influences most. Culling bounds are the union of the posed cull boxes for the pose being drawn, which is exact under linear blend skinning. Live characters compute them on the CPU from the current pose. Baked characters compute them in the GPU pose pass from the pose drawn that frame, and on the CPU until that pass exists, because per-clip boxes built at load miss poses between samples and during crossfades. CPU queries on baked characters test a conservative per-character sphere first, then evaluate the exact pose.
- **D6. Hit volumes.** Hit volumes are the posed hit boxes, queried on the CPU and only for characters whose culling bounds the ray reaches. Each volume carries a tag from a bone-name-to-tag table in the model's import settings. The engine stores tags; games give them meaning. [Ragdoll](0070-physics-ragdolls.md) parts cannot be hit, so a ragdolled character that must stay hittable keeps its hit volumes or its character capsule.
- **D7. No skinning cap.** The pre-skinned vertex pool is sized from demand and never freezes or drops a character. A character that does not fit in a frame is skinned in the vertex shader from the same palette for that frame.
- **D8. Greybox test character.** A procedural character with configurable joint, vertex and clip counts is the test asset for the whole series. It produces the same structures the importer produces.
- **D9. Layers and crossfade.** Each character plays a fixed stack of up to four layers. Each layer crossfades between at most two clips and can be limited to part of the skeleton by a per-joint mask. Both pose sources evaluate the same stack, so the GPU source is designed for several clips per character from the start. Until the GPU source exists, a character uses its baked frames when it plays one clip and [`BlendedPose`](../../Source/Geometry/Animations/Headers/BlendedPose.h) when it blends.
  - Interrupting a crossfade with the clip that is fading out turns the fade around without a jump. Interrupting it with a third clip drops the one that contributes less, which can show as a small jump. A snapshot of the pose would hide it, but the baked source can only use clips, times and weights.
- **D10. Morph targets.** Morph weights are tracks in the same clips and blend through the same layers. Sparse offsets apply before skinning, in the compute pass only. Morphing characters always get vertex-pool space, and characters without morphs take the vertex-shader fallback first. Joint bounds grow at load to cover the largest reachable offset.
- **D11. Linear blend skinning.** The new skinning paths blend skin matrices linearly, so posed joint boxes bound every skinned vertex. Dual-quaternion skinning, which the current shader uses, can move vertices outside those boxes; it may return later only as a per-model opt-in that pads its bounds. Until those paths replace it, the current shader keeps dual quaternions and `measureSkinBoundsPadding` pads the bounds by the largest overshoot over the baked frames. Blended poses use the same padding, although they were not part of that measurement. Hit volumes get no padding.

## Consequences

- The baked 20 Hz palettes and the per-submesh animation bounds are replaced. Playback interpolates between samples and can cross-fade clips.
- Clip memory grows with joints times samples rather than palette entries times baked frames.
- A pose that depends on anything other than clips, times and weights needs the live source, which costs CPU time per character per fixed step.
- The vertex shader skinning path stays as the overflow path, so both paths need tests.
- Hit volumes are boxes, so they are coarser than the mesh in both directions: a box can be larger than its part, and a blended vertex can lie outside every hit box. A game that needs exact hits on a part can test the ray against that part's triangles after the box hit.
