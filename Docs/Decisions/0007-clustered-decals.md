# 0007 · Clustered forward decals

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for [storage, culling, surface shading, authored decals and their editor fields](../Architecture/index.md#rendering). The [shared picker](0015-selection-picking.md) uses the same oriented box as the editor gizmo. Transient storage and game-time expiry are adopted. Gameplay and scripts enqueue placements during fixed steps.

## Context

A deferred decal buffer would add screen-sized targets per view, complicate MSAA and exclude translucent receivers.

## Decision

Let each scene own its decals. Keep placement rules and projection maths independent of the GPU for headless [placement](../../Source/UnitTests/Test-Engine/DecalTests.cpp) and [projection](../../Source/UnitTests/Test-Engine/DecalMathTests.cpp) tests. Reuse lighting clusters with separate, bounded decal lists so overflow cannot displace lights. Include the display and planar reflections and refractions. Exclude shadows, cube views and previews.

At both view and cluster limits, keep higher priorities first and favour newer decals on ties. Skip decals on failed uploads to avoid stale projections.

Filter each retained list by screen region before fetching decal records. Store separate row and column bitsets for projected bounds so storage grows linearly with the subdivision count. Each bit identifies a list entry, preserving priority and overflow decisions. Keep the exact box test for surviving candidates.

Describe each definition in its own descriptor under `Assets/Decals/`, shared by every project, and load the descriptors a scene names once at scene load. Cook their textures like other textures, without normal-map processing, into one fixed-size array per layer kind. Show broken or missing content as a placeholder and keep loading. Author placements as components on scene nodes, so scene data saves and loads them and the node transform is the box. Write component changes into the store from one thread after each fixed step's transforms. Register new placements in scene-graph path order, because parallel loading can change creation order. In editor builds, load a definition the scene did not start with when a placement first names it, on an asset loader thread, and add it after the loaded ones so their indices stay valid. Loaded definitions stay loaded until the scene reloads.

Project boxes along [local −Z](0001-world-conventions.md) onto receiving surfaces. Blend lower priorities first, oldest first within a priority. Use texture arrays for portability across both backends. Set receiver masks per material and require skinned surfaces to opt in. Give the solid parts of trees and undergrowth a layer of their own, so only definitions that name it reach them. Keep leaves, grass, water, particles and sky out of decal shading.

Opaque display receivers write decal normals and roughness into the existing pre-pass target so screen-space reflections, ambient occlusion and lighting see the same surface. Cull clusters before drawing it. Use the geometric surface for projection angle in both passes so a decal cannot change its own coverage. Keep colour and the remaining channels in forward shading. Receivers that shade without that target evaluate all channels together. When neither screen-space reflections nor ambient occlusion is enabled, leave decals out of the pre-pass and evaluate every channel in forward shading. Rain wets a surface after its decals, in whichever pass evaluates them. Compile the decal parallax march out while parallax is off. Recompile display shaders when either setting changes.

Keep transient slots in a fixed ring. Reuse holes before evicting the oldest transient decal and preserve authored placements. Use the same game clock for fixed-step expiry and shader fading. A [simulation reset](0020-simulation-reset.md) removes every transient decal.

Give each producer a fixed buffer selected by its stable requester key. Drain in key order and insertion order after transforms settle on each fixed tick. Reject overflow within that producer so worker scheduling cannot change which requests survive. Attached placements use node-local coordinates and expire with their owner. Node identifiers serve only to resolve ownership.

## Consequences

Fixed lists trade memory for predictable work. Shared materials share acceptance. World projections can slide on animated meshes, and on trunks by as much as the wind bends them at that height. Splitting display shading repeats projection and opacity sampling, including any parallax march, without allocating another target. Without screen-space consumers, the pre-pass target keeps the receiver's own normals, so local shadow contact traces ignore decal relief. Decals leave depth and motion unchanged. Target zero steady-state allocations and at most 1 ms on minimum-tier GPUs at 1080p low settings with 256 visible decals. Integrated GPUs are outside that budget and may exceed it even when decals stay out of the pre-pass.
