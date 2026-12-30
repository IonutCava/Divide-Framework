# 0058 · Game-stepped characters

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

[0002](0002-physics-step-coupling.md) moves characters inside the scene's physics step, which runs after the game's own update. A host simulation needs the result in the same tick. A client that predicts its own movement must go back to a confirmed tick and run several ticks again at once. Settings applied per frame also made the tick of a height change depend on the frame rate.

## Decision

Let a game choose, per [character](../../Source/ECS/Components/Headers/CharacterControllerComponent.h), who steps it. The physics step stays the default and keeps its behaviour. A character stepped on demand moves only when the game asks, through the same code. Its pending settings apply at the start of that step, so they belong to a tick.

Save a character as a plain value of fixed size. Next to position, velocity, ground and settings it holds the backend's contacts, because rebuilding contacts can change the next step on steep ground. The contacts name bodies of one physics world, so another process must rebuild them and accept a small difference there.

Use saved contacts only in the physics world that wrote them. The backend checks that they are its own and undamaged, and rebuilds them otherwise. The check finds mistakes, not forgery, so a state from another machine is never trusted with contacts: a game drops them before it sends a state and again when it receives one.

Changing a character's shape is not a structural change: it happens on the game thread between physics steps. Adding or removing its inner body is, and waits for a frame start.

## Consequences

An on-demand character sees other bodies where the last physics step left them, so it can trail a moving platform by one tick. Restoring rewinds the character and nothing else. Bodies pushed during a replayed tick are pushed again, so a game must keep loose bodies away from predicted characters or let the host own them. Results repeat exactly only within one build on one machine type.
