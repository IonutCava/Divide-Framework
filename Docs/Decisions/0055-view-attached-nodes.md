# 0055 · View-attached nodes

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. [RenderPassExecutor](../../Source/Rendering/RenderPass/RenderPassExecutor.cpp) places these nodes and [RenderingComponent](../../Source/ECS/Components/Headers/RenderingComponent.h) holds the attachment.

## Context

A first-person weapon has to follow the camera exactly, belong to one player's view and never cut into the world. The camera turns every rendered frame while node transforms advance on the simulation tick, so a node that follows the camera through its transform lags behind it. A weapon is also longer than the distance from the eye to a wall the player is touching.

## Decision

- **Ownership.** A renderable node can be attached to one local player's view. It is drawn only when that player's own camera renders the display stage, so it casts no shadow and appears in no reflection, probe or other player's view. Ownership uses the local player index of the display pass, with or without the split layout of 0052.
- **Placement.** An attached node's world transform is read as a view-space transform. The renderer combines it with the camera of the view being drawn while it prepares that view, so the simulation tick never shows in it.
- **Scale toward the eye.** The renderer shrinks the node about the eye. The image stays the same, and the node's lit position stays inside the space the player already occupies. Moving only its depth would leave the far end lit as if it were inside the wall.
- **Reserved depth.** Attached nodes write the nearest half of the device depth range. That covers world distances up to about twice the near plane, where a player's collision shape leaves no geometry. It also frees them from the near plane, which would cut a shrunken node. The mapping lives with the other depth helpers of [0021](0021-depth-convention.md) and has both directions.
- **Projection.** An attachment can have its own vertical field of view. The renderer compares it with the camera that draws the node, because a view can change shape between the scene update and the frame.
- **Animation.** An attachment carries a pose that applies on top of the node's transform. Held objects sway and bob through it. Moving the transform instead would refresh bounds, shadows and spatial data every tick, and would show the simulation rate.
- **One pass.** Attached nodes use the normal passes, materials and lighting.
- **Distance.** An attached node counts as being at the eye. It draws at full detail, ignores its render range and takes the reflection probe of the place its player stands in.
- **Reflections.** Screen-space reflections skip the reserved depth range, both for the pixels they shade and for the surfaces they hit, because a position rebuilt from such a depth is wrong. Attached nodes reflect environment probes.
- **Ambient occlusion.** The distance to an attached surface can be recovered from its reserved depth. Its occlusion uses that distance and a [kernel](../../Assets/Shaders/glsl/SSAOPass.glsl) sized for held objects. Attached nodes and the world do not occlude each other.
- **Shadows.** An attached node sits inside the body of the player holding it, so that body would always shadow it. Attached nodes ignore casters within a fixed [clearance](../../Assets/Shaders/glsl/common/viewAttachment.cmn) towards the light. Anything farther away, such as a roof or a tree, still shadows them. Leaving the body out of the shadow maps would also remove the player's shadow from the ground.

## Consequences

- The topmost attached node belongs under the scene root. Its bounds are in view space, so a parent that is culled by its own world bounds would hide it.
- An attached node cannot be a planar reflector or refractor, and it needs a perspective camera.
- Attached nodes write no velocity, so motion blur leaves them sharp.

Anything others should see, such as the weapon in a player's hands, its shadow and its reflection, needs a second, ordinary node. That node can be hidden from its owner's own view, and still casts its shadow and shows in reflections there. A caster inside the shadow clearance that is not the player's body, such as a low beam, does not shadow an attached node. World geometry nearer than the reserved range also loses its screen-space reflections. World geometry nearer than the reserved range draws behind an attached node, so a player shape much narrower than that range could show the overlap.
