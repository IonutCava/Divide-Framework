# 0017: Depth convention

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Status: the helper layer is implemented with `Config::Depth::REVERSE_Z = false`,
so the engine still renders forward depth (near = 0, far = 1). Switching to
reversed depth (near = 1, far = 0) is planned in
[the reverse-Z plan](../plans/reverse-z-projection-plan.md).

## Context

The scene depth buffer is 32-bit float. With forward depth, float precision is
spent almost entirely in the first metres in front of the camera: at a 0.1 m
near plane and a 1000 m far plane, depth resolves about 6 mm at 100 m and about
0.6 m at 1 km. Reversed depth spreads float precision almost evenly over view
distance at the same memory and frame cost.

Depth direction is assumed in three places: render state and clears set by C++
code, projection and frustum maths, and shaders that read or write depth.
Scene XML stores `zFunc` for every material (`RenderStateBlock::SaveToXML`),
so changing the meaning of that field would touch hundreds of files.

## Decision

- **D1. One device convention.** Every projection the engine builds uses the
  same clip depth convention, chosen by `Config::Depth::REVERSE_Z` in
  `Source/EngineConfig.h`: zero-to-one depth, with near = 1 and far = 0 when
  the constant is `true`. Matrices passed to `Camera::setProjection( mat4, … )`
  follow it too.
- **D2. The far plane stays finite.** An infinite far plane is a separate
  decision.
- **D3. C++ render state stays in forward terms; the backends translate.**
  `RenderStateBlock::_zFunc` keeps meaning "`LESS` passes the nearer fragment",
  `_zBias` and `_zUnits` keep meaning "positive moves away from the camera",
  and a depth clear value keeps meaning "1 is the far plane". The backends
  convert them where they apply state, through `ToDeviceDepthCompare`,
  `ToDeviceDepthBias` and `ToDeviceDepth` in
  `Source/Platform/Video/Headers/DepthConvention.h`. Saved XML, materials and
  passes that set `_zFunc` need no change. Boundaries:
  - `SamplerDescriptor::_depthCompareFunc` and stencil compare functions are
    never translated. A comparison sampler reading a depth attachment compares
    stored device depth.
  - Stencil values, masks, operations and the stencil clear are the same in
    both conventions (see [0008](0008-stencil-buffer.md)). The stencil clear
    value next to a depth clear value is never converted.
  - Depth-bounds testing is not used yet; whoever enables it routes its range
    through the convention.
- **D4. Shaders and depth textures hold device depth.** Shader code does not
  hard-code 0, 1 or a comparison direction for depth. It uses the macros in
  `assets/shaders/glsl/common/depthConvention.cmn`: `ToLinearDepth`,
  `IS_SKY_DEPTH`, `SKY_CLIP_Z`, `DEPTH_FARTHEST`, `DEPTH_NEAREST`,
  `DEPTH_BEHIND`, `LIGHT_DEPTH_FROM_DEVICE`, `HIZ_OCCLUDED`,
  `HIZ_PROJECTABLE_CORNER`, and the `DEPTH_NEAR` and `DEPTH_FAR` defines.
  `ViewDistanceFromDepth`, `ViewSpaceZ` and `ViewSpacePos` take the projection
  matrix and work in either convention.
- **D5. Shadow moments stay forward and linear.** `ShadowMap::BiasedViewProjection`
  folds the depth flip into the shadow lookup matrix, and `vsm.frag` stores
  `LIGHT_DEPTH_FROM_DEVICE( gl_FragCoord.z )`, so shadow readers are the same
  in both conventions.
- **D6. Perspective depth targets use 32-bit float depth** once reversed depth
  is on, because reversed depth only gains precision with float depth. Shadow
  depth stays 24-bit. A device that only offers 24-bit depth with stencil keeps
  stencil on the screen target and loses the gain (see
  [0008](0008-stencil-buffer.md)).
- **D7. The sky write and the sky test mirror each other exactly.** The sky
  writes clip `z = w - Z_TEST_SIGMA` forward and `z = Z_TEST_SIGMA` reversed;
  `IS_SKY_DEPTH` tests `depth >= INV_Z_TEST_SIGMA` forward and
  `depth <= Z_TEST_SIGMA` reversed. Because reversed depth is one minus forward
  depth, both classify every pixel the same way.
- **D8. Hi-Z stores the farthest depth.** `HiZConstruct.glsl` reduces with
  `DEPTH_FARTHEST` starting from `DEPTH_NEAR`; `HiZCull` compares the nearest
  projected corner against it.
- **D9. `ToLinearDepth( depth, zPlanes )`** returns positive view distance in
  both conventions.
- **D10. The MSAA depth resolve uses sample zero**, which does not depend on
  depth direction.
- **D11. One switch.** `ShaderProgram` emits `DEPTH_REVERSED`, `DEPTH_NEAR` and
  `DEPTH_FAR` from `DepthConventionShaderDefines()`, so C++ and shaders cannot
  disagree. Every convention-dependent shader macro exists as `X_FORWARD` and
  `X_REVERSED`, and `X` is an alias chosen by `DEPTH_REVERSED`. C++ tests call
  the named forms, so both stay covered whichever convention is compiled.

## Consequences

- A shader that writes or reads depth outside the helpers fails the coverage
  test in `Source/UnitTests/Test-Engine/DepthConventionTests.cpp`, which scans
  `assets/shaders/glsl` and names the file and line. Lines that are correct in
  both conventions are listed there with their reason.
- Projection builders (`Camera::Perspective`, `Camera::Ortho`,
  `Camera::FrustumMatrix`) take a `reverseDepth` template argument, and
  `Frustum::computePlanes` takes the convention so its near and far planes stay
  correct.
- Budgets: the helper layer adds no GPU or CPU work beyond a compile-time
  branch, and no memory. The switch itself changes no format size (32-bit
  integer and float depth are both 4 bytes per texel).
