# 0070 · Physics ragdolls

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. Motors that drive a ragdoll toward an animated pose are planned.

## Context

Games want bodies that go limp, for example a character thrown by an explosion. Such a figure is many small, fast, jointed bodies. If they were ordinary moving bodies, they would block characters, stop shots, trigger gameplay contacts and differ between machines in a networked game. Creating them at the moment of the hit would also allocate in the middle of a frame.

## Decision

- **Ragdolls are decoration.** Nothing in the simulation of a game may depend on one: not its pose, not where it comes to rest, not whether it exists. Each machine runs its own, and two machines may show different falls. A game that needs the fall as state uses an authored animation or its own replicated bodies.
- **They never block.** Non-blocking bodies collide with static bodies and float in fluids. Moving bodies, characters, sensors on the moving layer and other non-blocking bodies pass through them, and picking, blasts and collision callbacks leave them out. The parts of a ragdoll do not block each other either, so limbs can overlap. There is no option for parts that are ordinary moving bodies, because nothing needs one.
- **No query reports a part.** Parts belong to no scene node, so even a ray query that asks for non-blocking bodies leaves them out.
- **The caller owns the pool.** A [ragdoll](../../Source/Physics/Headers/PhysicsRagdoll.h) is created once, at load, and then started, read and parked any number of times. The engine keeps no pool and picks no victim when all are busy, because only the game knows which figure matters least. A parked ragdoll is out of the simulation but still holds one body per part, which counts against the scene's body capacity. A ragdoll belongs to no scene. The owner parks it when its scene is left, because the scene's floor goes away with it.
- **Parts are plain data.** A part has a parent, a capsule or box, a mass, a joint position on both sides, and swing and twist limits around a rest rotation. A joint that bends one way gets a rest rotation in the middle of its range. The description knows nothing about skeletons or meshes. The code that owns a skeleton fills it in and maps part poses back to its bones.
- **The game works out its own pushes.** A start takes a common velocity, an extra velocity for each part and an impulse on one part. How a blast falls off with distance or lifts a figure is game policy, so the engine only applies the result. Start velocities do not depend on how mass was evened out between the parts. An impulse does: it changes the part's velocity by the impulse divided by its evened-out mass.
- **The backend stays hidden.** Types of the physics library do not leave [the backend](../../Source/Physics/Jolt/JoltRagdoll.cpp). A backend without ragdolls returns none, and callers must cope with that.

## Relation to skeletal animation

[0012](0012-skeletal-animation-pipeline.md) plans ragdolls as a live stage of the pose pipeline. A ragdoll cannot be hit, so a character that must stay hittable while limp keeps its hit volumes or its character capsule (D6). `RagdollComponent` remains a stub until that stage exists. The stage can then use the interface chosen here, and motors can be added to the same joints.

## Consequences

- Starting, stepping, reading and parking allocate nothing in engine code. The physics library still allocates a few small blocks when bodies enter its broad phase, and one in each step in which a non-blocking body moves, as it does for every layer with moving bodies.
- Masses are evened out between neighbouring parts so that the joints stay stable. The total stays the same, but one part can weigh more or less than described.
- A part that starts on the far side of a one-sided mesh is not pushed back through it. The start pose must be on the right side.
- Limbs can pass through the figure's own body. The joint limits have to keep the pose plausible.
