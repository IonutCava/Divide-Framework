# 0021 · Depth convention

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for the helper layer, with forward depth still compiled. Switching to reversed depth is planned.

## Context

The scene depth buffer is 32-bit float. Forward depth (near = 0, far = 1) spends almost all of its float precision in the first metres: with 0.1 m and 1000 m planes it resolves about 6 mm at 100 m and about 0.6 m at 1 km. Reversed depth (near = 1, far = 0) spreads the precision almost evenly over view distance at the same memory and frame cost. Depth direction is assumed by render state and clears set from C++, by projection and frustum maths, and by shaders. Scene XML saves `zFunc` for every material, so changing what that field means would touch hundreds of files.

## Decision

- One switch selects the convention for every projection: `Config::Depth::REVERSE_Z` in [EngineConfig](../../Source/EngineConfig.h). Both conventions keep the zero-to-one range of [0016](0016-rendering-conventions.md) and a finite far plane.
- C++ render state keeps forward meaning: `LESS` passes the nearer fragment, positive depth bias moves away from the camera and a depth clear of 1 is the far plane. The backends translate at the point they apply state through [DepthConvention.h](../../Source/Platform/Video/Headers/DepthConvention.h). Sampler compare functions, stencil state and stencil clears are never translated ([0008](0008-stencil-buffer.md)).
- Shaders and depth textures hold device depth. Shader code reads and writes depth only through [depthConvention.cmn](../../Assets/Shaders/glsl/common/depthConvention.cmn), whose macros exist in forward and reversed forms selected by the `DEPTH_REVERSED` define that `ShaderProgram` emits from the same constant.
- Shadow moments stay forward and linear: the shadow lookup matrix folds the flip in, so shadow readers do not depend on the convention.
- The sky write and the sky test mirror each other exactly, Hi-Z stores the farthest depth, and the MSAA depth resolve uses sample zero, which has no direction.
- Once reversed depth is on, perspective depth targets use 32-bit float depth, because reversed depth gains nothing with integer depth. Shadow depth stays 24-bit, and a device offering only 24-bit depth with stencil keeps stencil and loses the gain.

## Consequences

Materials, saved scenes and passes that set depth state need no change when the switch flips. A raw depth built-in, a depth threshold literal or a literal depth argument in a shader outside the helpers fails the coverage guard in [DepthConventionTests](../../Source/UnitTests/Test-Engine/DepthConventionTests.cpp), which lists audited exceptions with their reasons. Other hard-coded depth values, such as a reduction seed, still need review. The helper layer costs a compile-time branch and no memory, and the switch changes no format size. The [TestDepthPrecision](../../Projects/Rendering%20Experiments/Scenes/TestDepthPrecision.xml) scene shows the precision difference at range.
