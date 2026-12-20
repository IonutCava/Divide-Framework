# 0028 · Scene lighting inputs

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The scene owns the day/night cycle and identifies its sun. Shadow recording, light uploads and post-processing all need the same lighting decision. Looking up the scene from each consumer couples the renderer to that policy and can expose lazy sky calculations to parallel recording.

## Decision

The [scene](../../Source/Scenes/Scene.cpp) resolves environmental lighting before recording. It supplies the [light pool](../../Source/Rendering/Lighting/LightPool.cpp) with a [value snapshot](../../Source/Rendering/Lighting/Headers/LightingFrame.h) of light modulation, shadow visibility settings and world occlusion inputs. The pool owns light registration, view selection and GPU data. Each effect owns its contribution rules.

## Consequences

Readers share one decision without callbacks into the scene, allocations or changes to authored lights. The snapshot carries one modulated light, which is all the scene currently drives. Supporting several independently modulated lights would require expanding that representation. Changes made after capture take effect on the next render.
