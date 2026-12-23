# 0067 · Low-latency mode

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. Polling input between the wait and the ticks that use it is planned.

## Context

When the GPU is the slowest part of a frame, the main thread builds frames faster than they are drawn. Finished frames then queue up, and the input in each of them ages by one GPU frame for every frame ahead of it. The queue exists for a reason: while the main thread is late, the GPU can carry on with a waiting frame.

## Decision

Let a [project](../../Source/Managers/ProjectManager.cpp) ask for low latency in its `config.xml`. While it is active, the [graphics device](../../Source/Platform/Video/Headers/GFXDevice.h) starts a new frame only when at most one earlier frame is unfinished. OpenGL and Vulkan apply the same limit.

The wait stays at the start of the frame, before the main loop polls input. The [main loop](../../Source/Core/Kernel.cpp) still polls after the ticks, so a frame uses input read before its own wait. Once it polls between the two, waiting no longer adds to the age of the input.

It is off by default, because most projects are better served by an even frame rate. It is a project setting rather than a user preference, because it follows from how a game plays.

Don't wait for every earlier frame. The GPU would then be idle while the main thread builds each frame.

Buffers and other per-frame resources stay sized for the full number of [frames in flight](../Glossary.md), so the setting can change while the engine runs.

## Consequences

- One late main-thread frame can now leave the GPU without work, so the frame rate can drop.
- Nothing changes while the main thread is the slowest part, because no frames are waiting.
- With VSync on, finished frames can still wait for the display. This setting doesn't limit those.
