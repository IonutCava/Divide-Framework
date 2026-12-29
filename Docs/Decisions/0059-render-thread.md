# 0059 · Render thread

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Planned.

## Context

The main thread runs the simulation, waits for [command recording](../../Source/Managers/RenderPassManager.cpp), then [translates every command buffer](../../Source/Platform/Video/GFXDevice.cpp) into graphics API calls. In scenes with many objects or several local players, translation is a large part of its frame. Moving it to another thread usually adds a frame of input latency, which Divide can't accept. OpenGL adds two limits: a context is current on one thread at a time, and EGL refuses to bind one window on two threads, even with separate contexts.

## Decision

Add an optional render thread for OpenGL and Vulkan. It translates, submits and presents. Keep the serial path permanently and test both. The setting starts off, and its automatic mode may keep light frames serial.

- **Hand over each command buffer as soon as it is recorded, in submission order.** Never collect a whole frame first. Translation then overlaps recording of the same frame, so the picture isn't built from older input than on the serial path.
- **Write everything a buffer's draws read before handing it over.** OpenGL can run a draw as soon as it is issued. Material, transform, indirection and shadow slot data, now written once after all passes are recorded, has to be written pass by pass.
- **Read input only once the render thread is free.** The main thread starts a frame after the render thread has finished the previous one, instead of guessing when it will. That costs about the length of the simulation per frame, but a slow frame on the render thread can't make the next frame's input older. The frame on the render thread counts as one of the frames in flight.
- **Keep commands unchanged.** Whatever a command points to lives until deferred destruction releases it. Values that change per frame are copied when the main thread hands the buffer over, never read during translation. Every buffer starts from the same known state.
- **OpenGL:** the render thread owns the window's context while it works. The main thread uses a shared context on its own hidden window. Shader builds and objects that contexts don't share, such as framebuffers, vertex arrays and queries, stay with the window's context. Code asks which thread owns that context, not whether it is the main thread.
- **Vulkan:** separate command buffers may also be translated in parallel. Submission order follows [0018](0018-render-ordering.md).
- **Wait and run serially** for resizes, scene changes, render setting changes and blocking readbacks, and while the editor has extra windows open. The render thread first finishes its work, then lends the window's context to the main thread.
- **Deliver command callbacks on the main thread** at the start of a later frame.

A render thread ships only if it frees main-thread time and neither the median nor the worst input age rises.

## Consequences

- Textures and buffers filled by the main thread need a fence before the render thread uses them.
- Nothing may inspect or change a whole frame between recording and translation.
- Light frames gain little, because each handover has a cost and the slowest ones can get later.
- OpenGL stays limited to one translating thread. Only Vulkan scales further.
- While the render thread is on, it replaces the rule in [0036](0036-splash-reveal-gate.md) that every OpenGL call stays on the main thread. Shader work follows the window's context. What 0036 calls the render thread is today's main thread.
- Passes that must finish before shared data is written, such as shadows, limit how early later buffers can be handed over.
- Readers of command callbacks must accept results a frame later.
