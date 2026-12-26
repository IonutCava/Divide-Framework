# 0077 · Lighting volumes

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for the box and its reflections. Planned for global illumination.

## Context

Indirect light has to stay still while the camera moves. Probe grids that follow the camera recompute light as they scroll, and the result flickers in places the sun never reaches. Rooms, arcades and streets need bounced light far more than open terrain does.

## Decision

An author places a lighting volume on a scene node, wherever bounced light matters. The node gives its position, turn and scale, the volume its size. Global illumination and reflections are separate switches on the same volume, because both need the same box and usually the same places.

Probes stand at fixed points in the world. The camera changes only the order in which they update, never their positions or their light. The rest of the scene keeps its normal outdoor light, and a volume fades into it over an authored distance. Where volumes overlap, the smallest one wins. A volume that is not ready yet lights nothing.

Each probe keeps a small picture of a simplified copy of the scene around it. Changing the light only needs that picture, so capture work ends once a volume is ready. Static objects join the copy by themselves. Moving objects receive the light but don't give any off.

New captures replace old ones in place, because a second copy would nearly double the memory. Reflections of the scene that are drawn beside the update can misjudge what one of those probes sees, for a frame. This is the one exception to the rule about a [compute region's](0076-async-compute-regions.md) output.

Match a path-traced reference by eye. Prefer steady light over accurate light.

## Consequences

Light has to be authored: a place without a volume gets no bounce. Video memory grows with a volume's size and falls with its probe spacing. Lamps and surfaces thinner than the probe spacing can leak or go missing. Moving or editing static objects rebuilds the volume around them. Terrain outside a volume keeps a flat fill light, darker than the sky light a volume gives it, so a building's volume should end inside its walls.
