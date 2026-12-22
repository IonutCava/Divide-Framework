# 0036 · Splash reveal gate and pipeline builds behind the splash

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. This is the extra reveal condition and the asynchronous pipeline creation that [0014](0014-shader-pipeline-warmup.md) planned. Replaying recorded descriptors stays planned there.

## Context

With empty engine and driver caches, building Vulkan graphics pipelines dominates start-up. The reveal used to need one display draw, and the sky qualified, so material pipelines could build in the first visible frame. When the reveal did wait, the pipelines were built one after another on the render thread, which also froze the splash.

## Decision

Between the splash appearing and the reveal, a [gate](../../Source/Platform/Video/Shaders/Headers/WarmupRevealGate.h) holds the scene back until several consecutive scene frames pass with no draw skipped for a missing pipeline, no pipeline build in flight and no visible node or queued material waiting for its shader program. The wait shares the 60 second cap of 0014, counted from the splash appearing, so a slow scene load leaves less time to build behind the splash. The cap waives the gate alone, and builds still in flight then finish before the next frame.

While the gate holds, the Vulkan backend builds a missing graphics pipeline on the asset workers from copied inputs and skips the draws that need it. Uniforms sent to a skipped pipeline still reach its program. Only render targets that opt in may skip draws: the scene, transparency, reflection, refraction, environment probe and shadow targets. Every other target builds as before, because nothing redraws it. When such a target needs a pipeline a worker is still building, the render thread builds it again rather than wait behind other work on the asset workers, and discards the worker's result. Compute pipelines build as before.

Content that outlives a frame must not keep a frame with skipped draws:

- Passes that report pending shaders report them for as long as the gate holds. Shadow and world ambient occlusion caches therefore stay provisional and are drawn again after the reveal.
- The gate advances a content revision when work settles. Environment probes and the sky light follow it and draw again. The sky light goes first, because probe captures are lit by it. Until a probe draws again, nodes inside it are lit by the sky light.

A target that keeps its content across frames may opt in only if its owner follows one of these two signals. Each opted-in target clears its colour in its own pass, so a skipped draw never exposes undefined pixels. The scene target clears only while the gate holds, because its multisampled colour starts undefined and screen-space reflections feed the lit colour back into later frames.

Shader modules that are replaced or unloaded are destroyed on the render thread once no build is in flight. A reloaded program waits for its builds before its pipelines are discarded.

After the reveal, and after the cap, a missing pipeline builds on the render thread as before. Skipping draws in a visible frame would need a placeholder for every material kind, and the planned replay is the cheaper way to make such misses rare.

OpenGL links each program's stages as a separable program and joins them in a program pipeline object when the program is first bound. Compiling on separate contexts did not work, so every OpenGL call stays on the main thread. When the driver compiles in parallel (`GL_KHR_parallel_shader_compile` or `GL_ARB_parallel_shader_compile`), the main thread hands each program loaded from source to the driver's compiler threads at the start of a frame, within a small time budget, and the first bind only reads the result. Programs restored from a cached binary are not handed over, because restoring one is already fast. If that early link fails, the same bind retries the lazy path that links only the stages that compiled. A compile or link that still fails is not retried until the module is loaded again. A failed program bind skips that draw; while the gate holds, that frame is incomplete, and a successful bind means the stages are attached. The scene is presented only if the selected handoff frame skipped no draw, unless the wait was waived. A rejected handoff reopens the gate without moving the cap counted from the splash appearing. A failed capture retries its own probe. A failed filtering bind requeues processing for that layer. Neither waits for unrelated binds to succeed. OpenGL uses the same gate: programs are first bound behind the splash, and its reveal also waits for material programs and for provisional content.

## Consequences

Shadows are drawn every frame while the gate holds and once more after the reveal. The reveal comes later even when everything is cached, because it waits for every material program and the settle frames rather than for the first sky draw. When no other capture waits to be filtered, the settle frames cover the sky light and one probe drawing again. Other probes may finish after the reveal. A new opt-in target, or a new cache on an existing one, has to follow the gate. See the [gate tests](../../Source/UnitTests/Test-Engine/WarmupRevealGateTests.cpp).
