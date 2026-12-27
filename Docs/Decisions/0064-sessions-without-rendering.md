# 0064 · Sessions without rendering

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

A game host may run on a machine without a GPU or a screen. It has to load the same scenes and run the same
simulation as every player, at a steady rate, and leave the processor to that work.

## Decision

The None backend runs complete sessions. It answers one question, `canRender()`, with no. Shared code asks that
question instead of comparing backend names, and only where it would otherwise do work that feeds pictures: the
render passes, the splash, the final copy to the window and the editor, which cannot be opened. Everything else is
skipped inside the backend's own placeholder objects. They read no shader source and no image files, so a texture loaded
from a file reports a size of 1x1 and no transparency. Game code must not derive state from the size or content of a
texture. Data it needs, such as a height map, is loaded as data through ImageTools.

The simulation, physics, navigation, animation, scripts, audio and network do not know which backend runs. State they
need must never come from a picture or from GPU memory.

Without pictures the loop is paced by the simulation tick. It sleeps until the next tick is due, and never longer than
one frame at the target rate, because the network is served once per loop. The user's frame rate limit does not apply,
since a low one could delay ticks. A minimised window does not pause the game.

Software Vulkan on SDL's off-screen display remains the way to get pictures without a GPU. It costs far more processor
time and memory, so it is for tests, not for hosts.

## Consequences

The framework smoke can run such a session. It counts simulation ticks instead of presents, and the Windows supervisor
runs it under its own process name so that nobody in the GPU queue waits for it.

A host starts faster and needs a fraction of the memory. Errors in shaders and images stay unnoticed there. A new
feature that computes game state while rendering will not work on a host, so compute it in the simulation. Work that
only feeds pictures and starts outside the placeholders needs a `canRender()` check.

See [the backend question](../../Source/Platform/Video/Headers/RenderAPIWrapper.h),
[the placeholders](../../Source/Platform/Video/RenderBackend/None/Headers/NonePlaceholderObjects.h),
[loop pacing](../../Source/Core/LoopTimingData.cpp) and
[the tests](../../Source/UnitTests/Test-Engine/NoneRendererTests.cpp).
