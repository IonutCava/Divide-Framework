# 0019 · Render API validation levels

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Debug builds must stay interactive, but full render API validation made them unusable: Vulkan best practices and synchronization validation together cost several times the rest of the frame, and synchronous OpenGL debug output serialises the driver. Smoke runs are the gate that treats every validation message as a failure, so they must keep the strictest checks regardless of a developer's local settings.

## Decision

[`Configuration`](../../Source/Core/Headers/Configuration.h) splits render API debugging into a master switch, `enableRenderAPIDebugging`, and three opt-in features: `enableRenderAPIBestPractices`, `enableRenderAPISyncValidation` (Vulkan synchronization validation) and `enableSynchronousRenderAPIDebugging` (OpenGL `GL_DEBUG_OUTPUT_SYNCHRONOUS`). The features apply only while the master switch is on. [`XML/config.xml`](../../XML/config.xml) keeps core validation on and the three features off for interactive work. `assertOnRenderAPIError` also makes OpenGL output synchronous, because an assertion has to fire on the offending call.

[Smoke runs](../../Source/Core/RenderSmokeTest.cpp) ignore `config.xml` for the three features: best practices and synchronization validation default to on and synchronous output to off, and each can be changed for one run. Turning a feature off is a diagnostic choice; full acceptance keeps both validation features on. Perf mode turns all API validation off.

With synchronous output off, the driver may call [`GLUtil::DebugCallback`](../../Source/Platform/Video/RenderBackend/OpenGL/glResources.cpp) from its own thread. The callback reads main-thread state, such as the debug scope stack and the bound program, only on the main thread with the main context, and reports it as unknown otherwise.

## Consequences

Interactive Debug sessions can miss best-practice and synchronization hazards; the smoke gate catches them, and a developer chasing one turns the feature on in `config.xml`. Asynchronous OpenGL messages carry less context than synchronous ones; enable synchronous output to tie a message to its call. Any new validation feature needs its own switch and a pinned smoke default rather than following the local configuration.
