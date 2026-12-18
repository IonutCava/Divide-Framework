# 0034 · Vulkan cross-queue submission

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The Vulkan backend opens graphics, compute and transfer queues, but every immediate submission went to the graphics queue. Binary semaphores chained those submissions into the next frame, and per-slot fences tracked completion. That chain only orders work on one queue. Work on another queue family needs an explicit wait for every consumer, and a release and acquire for every exclusive resource it hands over. Some devices, mostly integrated GPUs, expose only one queue family.

## Decision

Give every immediate command context a timeline semaphore and signal its submit serial on it. Completion, command buffer reuse and deferred deletion read that counter instead of fences. A submission on another queue names the queue and serial it waits for. Only contexts on the graphics queue join the binary semaphore chain into the frame. Other queues reach graphics only through timeline waits.

When a device has no separate family for a queue type, that type uses the graphics queue and behaves like it. Callers ask whether a queue is separate before planning an ownership transfer. Transfer exclusive resources with a release on the producing family and a matching acquire on the consuming family. Use concurrent sharing only where the access pattern makes it cheaper and the resource cannot lose compression.

## Consequences

Retirement waits on actual GPU completion of every queue that may still read the resource. A consumer that waits for a serial of another queue stalls its own queue until that serial completes, so producers submit early. See [immediate contexts](../../Source/Platform/Video/RenderBackend/Vulkan/VKWrapper.cpp), [queue selection](../../Source/Platform/Video/RenderBackend/Vulkan/vkDevice.cpp) and [render ordering](0018-render-ordering.md).
