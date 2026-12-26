# 0076 · Compute regions beside the graphics queue

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for Vulkan.

## Context

Some compute work needs only data that is ready when the frame starts, and only later passes read its result. On the graphics queue it still delays shadows and the depth pass. [0034](0034-vulkan-cross-queue-submission.md) covers immediate submissions on other queues. The frame's own command stream could only reach the graphics queue.

## Decision

The frame's commands can hold compute regions, each between a [begin and an end command](../../Source/Platform/Video/Headers/Commands.inl). The end only closes the recording. A later wait command is the join: graphics work after it runs once the regions have finished, and work before it runs beside them. A frame joins once, and a region recorded after that runs in place.

A region waits on the GPU for every earlier graphics frame. It may therefore read what the CPU wrote straight into mapped memory for this frame and what the GPU finished in earlier frames, but nothing this frame's graphics work produces. That includes staging copies, so a buffer that is created or filled through one is ready for regions from the next frame on. Until the join, graphics work must not touch what the region writes. The swapchain image is acquired after the join, so nothing before the join may draw to it.

Regions read and write buffers. Image layout changes stay on the graphics queue. A buffer used by a region says so when it is created, and both queue families then share it. A pipeline used in a region lists the pass slots it needs, so that its layout leaves out images owned by graphics.

OpenGL and devices without a separate compute family run the region in place, with the same commands and the same results. So do builds with the GPU profiler, which only knows the graphics queue. A [renderer setting](../../Config/Config.xml) does the same on every device, for comparisons.

## Consequences

A region adds submissions to the frame, so it pays only for work long enough to overlap with graphics. Both queues share the same GPU, so graphics slows down while they overlap. Judge a region by the frame time and not by its own duration.

Debug scopes time the graphics queue. A region writes its own [timestamps](../../Source/Platform/Video/Headers/RenderAPIWrapper.h), and the results arrive some frames later.
