# 0035 · Vulkan uploads on the transfer queue

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Texture and buffer loads copied their staging data on the graphics queue. Each copy queued behind the frames already in flight, and the next frame waited for it. Dedicated transfer queues usually map to copy engines that run beside graphics work. They cannot blit, so they cannot generate mipmaps, and they cannot use shader stages in barriers.

## Decision

When the transfer queue is separate (see [0034](0034-vulkan-cross-queue-submission.md)), copy the initial contents of new images and buffers on it. Release ownership to the graphics family with the final layout. A follow-up graphics submission waits for the transfer serial, acquires the resource and generates any missing mipmaps. Updates to resources that graphics already owns, such as region updates, clears and readbacks, stay on the graphics queue. Where `maintenance9` is available, exclusive buffers and qualifying non-attachment optimal images (whose transfer family's `optimalImageTransferToQueueFamilies` bitmask includes the graphics family) skip the release and acquire ownership transfer, and graphics performs the image layout transition after waiting on the transfer serial. The semaphore between the queues still orders and publishes the copy. Depth and stencil images keep the graphics path, because queues without graphics support cannot copy those aspects unless `maintenance10` is enabled. Without a separate transfer queue, all uploads keep the graphics path. OpenGL is unaffected.

## Consequences

A copy overlaps the graphics work submitted before it, and staging memory retires once the transfer serial completes. Each copy also waits on the graphics serial already completed, at no cost, so memory that graphics released stays ordered before its reuse on the device. The graphics queue still waits for an upload before its acquire, so a frame never samples incomplete data. Each upload costs a transfer submission and a small graphics submission. See [vkTexture](../../Source/Platform/Video/RenderBackend/Vulkan/Textures/vkTexture.cpp) and [vkBufferImpl](../../Source/Platform/Video/RenderBackend/Vulkan/Buffers/vkBufferImpl.cpp).
