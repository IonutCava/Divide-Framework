# 0016 · Rendering coordinates and colour

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Local axis flips and gamma corrections can fix one backend while breaking an offscreen pass or the editor viewport on another.

## Decision

Use Y-up clip space, a bottom-left texture origin and zero-to-one depth on both backends. Convert source orientation at import and platform presentation orientation at the backend boundary. Light in linear HDR. Apply output encoding once, accounting for the target's sRGB support.

## Consequences

Shared shaders, UI and scene previews can use the same conventions. Fix winding, presentation and encoding discrepancies at their boundaries. See [OpenGL](../../Source/Platform/Video/RenderBackend/OpenGL/GLWrapper.cpp) and [Vulkan](../../Source/Platform/Video/RenderBackend/Vulkan/VKWrapper.cpp).
