# 0024 · Render API validation levels

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Debug builds must stay interactive, but full render API validation made them unusable: Vulkan best practices and synchronization validation together cost several times the rest of the frame, and synchronous OpenGL debug output serialises the driver. Smoke runs are the gate that treats every validation message as a failure, so they must keep the strictest checks regardless of a developer's local settings.

## Decision

[`Configuration`](../../Source/Core/Headers/Configuration.h) splits render API debugging into a master switch, `enableRenderAPIDebugging`, and three opt-in features: `enableRenderAPIBestPractices` (Vulkan best-practices validation; on OpenGL, deprecated, portability and performance messages plus a robust, isolated context), `enableRenderAPISyncValidation` (Vulkan synchronization validation) and `enableSynchronousRenderAPIDebugging` (OpenGL `GL_DEBUG_OUTPUT_SYNCHRONOUS`). The features apply only while the master switch is on. [`Config/Config.xml`](../../Config/Config.xml) keeps core validation on and the three features off for interactive work. `assertOnRenderAPIError` also makes OpenGL output synchronous, because an assertion has to fire on the offending call.

[Smoke runs](../../Source/Core/RenderSmokeTest.cpp) pin the three features independently of `Config/Config.xml`, with both validation features on unless a diagnostic run turns them off; the [smoke guide](../../.github/skills/divide-smoke/SKILL.md#api-validation) lists the options. Full acceptance and the pre-PR quick smoke keep both validation features on.

With synchronous output off, the driver may call [`GLUtil::DebugCallback`](../../Source/Platform/Video/RenderBackend/OpenGL/glResources.cpp) from its own thread. Even on the main thread, asynchronous output can arrive after the call that raised it. The callback therefore reads main-thread state, such as the debug scope stack and the bound program, only for the main context with synchronous output on and on the main thread, and reports it as unknown otherwise.

## Consequences

Interactive Debug sessions can miss best-practice and synchronization hazards; the smoke gate catches them, and a developer chasing one turns the feature on in `UserData/Config.xml`. Asynchronous OpenGL messages carry less context than synchronous ones; enable synchronous output to tie a message to its call. Any new validation feature needs its own switch and a pinned smoke default rather than following the local configuration.
