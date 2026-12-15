# 0023 · Load-time asset workers

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The asset-loader pool is sized for running frames, where its workers compete with the render, high-priority and conversion pools. Startup and scene loads leave most of those pools idle while import, material and shader work queue on the asset-loader pool. Creating or destroying threads around each load would churn per-thread state, such as task arenas and OpenGL shared contexts.

## Decision

Create the asset-loader pool at its load-time size: half the hardware threads, capped by `ThreadPoolSizing::MAX_LOAD_ASSET_WORKERS` and never below the runtime count. Outside loads, park the workers above the runtime count. Startup and every scene load or switch raise the limit until the scene activates or startup reveals the window. An explicit `runtime.assetLoaderThreads` keeps one count for both.

Debug builds keep the runtime count during loads. Their allocator and iterator checks serialise the extra workers, so loads get slower.

## Consequences

Parked threads keep their task arenas and graphics contexts, and peak memory during a load rises with the extra workers. Code that needs the number of workers currently running asks the pool for it, not for its thread count. See [ThreadPoolSizing](../../Source/Core/Headers/ThreadPoolSizing.h), [TaskPool](../../Source/Core/TaskPool.cpp) and [PlatformContext](../../Source/Core/PlatformContext.cpp).
