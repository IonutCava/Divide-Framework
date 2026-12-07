# 0008: Stencil buffer

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

`RenderStateBlock` (`Source/Platform/Video/Headers/RenderStateBlock.h`) already
carries stencil state, both backends translate it, and the editor exposes it
per material. No render target uses a stencil attachment yet, and several
parts of the path were never exercised: the XML loader swapped the pass and
depth-fail operations, the default depth clear set stencil to 1, OpenGL clears
honoured a leftover stencil write mask, and the OpenGL state tracker assumed
the driver started in the `RenderStateBlock` default state.

Selection outlines, per-team outline and x-ray views, and a stencil-masked OIT
composite need a stencil buffer. The reversed-depth port must be written
against a depth-stencil screen target, so this work lands first.

## Decision

### Implemented

- The default depth clear is `DEFAULT_DEPTH_CLEAR_ENTRY`
  (`Source/Platform/Video/Buffers/RenderTarget/RTDrawDescriptor.cpp`): depth
  `1`, stencil `0`. For depth attachments `RTClearEntry::_colour.r` is the depth
  value and `_colour.g` the stencil value. Depth slots never use
  `DEFAULT_CLEAR_ENTRY`.
- Render-target depth-stencil clears write every depth and stencil bit on both
  backends. OpenGL enables depth writes and the full stencil write mask around
  `glClearNamedFramebufferfi` and restores the previous masks afterwards,
  matching Vulkan load-op clears, which ignore the masks.
- After creating its context, the OpenGL backend pushes every
  `RenderStateBlock` field to the driver
  (`GLStateTracker::applyDefaultRenderState`), so the tracker's cached state
  matches the driver from the first draw. Cached-state setters outside
  `activateStateBlock` (`setDepthWrite`, `setStencilWriteMask`) update the
  cache together with the driver.
- `LoadFromXML` reads `stencilPassOp` and `stencilZFailOp` into the matching
  fields.
- **Format:** the screen depth texture (`GFXDevice`, packing
  `GFXImagePacking::DEPTH_STENCIL`, `FLOAT_32`) is `D32_SFLOAT_S8_UINT`
  (`GL_DEPTH32F_STENCIL8`). AMD exposes no 24-bit depth attachment formats, so
  this is the primary path. A device without `D32_SFLOAT_S8_UINT` attachments
  falls back to `D24_UNORM_S8_UINT`, keeps stencil, loses reversed-depth
  precision, and logs one warning at startup.
- **Scope:** the screen target attaches it as `RTAttachmentType::DEPTH_STENCIL`,
  and so does the `OIT` target that shares it. Planar reflection and
  refraction (and their OIT targets), cube, probe and shadow targets stay
  depth-only.
- **Vulkan attachment:** a depth-stencil render-target attachment sets both
  `pDepthAttachment` and `pStencilAttachment` with the same view, load/store
  ops, clear and resolve, plus `stencilAttachmentFormat` for pipelines.
  Attachment views cover both aspects; sampled views read depth only
  (`vkTexture::GetViewAspectFlags`).
- **MSAA:** Vulkan resolves depth and stencil with `SAMPLE_ZERO`. OpenGL
  resolves depth only. Post-processing does not sample stencil until a
  feature needs it.
- **Bit allocation (8 bits):** `Config::Stencil` in `Source/EngineConfig.h`.

  | Bits | Owner | Constant | Use |
  |---|---|---|---|
  | 0-3 | Game | `GAME_BITS_MASK` | Free for game projects |
  | 4-6 | Engine | `HIGHLIGHT_CHANNEL_MASK` | Highlight channel: 0 = none, 1-7 = channel |
  | 7 | Engine | `OIT_COVERAGE_BIT` | OIT coverage mask |

  Engine passes mask their reads and writes to their own bits and never touch
  bits 0-3. Game passes never touch bits 4-7.
- **OIT mask:** every OIT accumulation pipeline built by `RenderingComponent`
  writes `OIT_COVERAGE_BIT` with `ALWAYS`/`REPLACE` on samples that pass the
  depth test (`RenderPassExecutor::ConfigureOITCoverageMark`). The composite
  tests `EQUAL` against that bit with stencil writes off
  (`RenderPassExecutor::ConfigureOITCompositeStencilTest`). An unmarked sample
  received no accumulation, so its revealage is 1 and the composite shader
  would discard it anyway: masked and unmasked output match. The composite
  keeps that discard for targets without stencil, where the stencil test
  always passes. The OIT pass owns its stencil state; material stencil
  settings apply to the other passes only.

### Planned

- **Highlight channels:** one engine mechanism draws outlines and x-ray views.
  One channel value is reserved for selection and overrides any other channel
  on the same object; game projects map their own groups, such as teams, onto
  the remaining six. The colour comes from a palette indexed by channel, not
  from the stencil reference.
- **Stencil reference:** stays in `RenderStateBlock`. Highlight passes use at
  most seven reference values, so batch splits stay bounded.
- **Selection outlines:** drawn through the highlight channel, including the
  parts hidden behind other geometry. They replace the view-angle rim tint
  applied for selected nodes in `BRDF.frag` and `water.glsl`.
- **Reversed depth:** stencil operations need no translation. Only depth
  compare functions, depth clear values and depth-bounds ranges change, and
  the depth clear value stays separate from the stencil clear value.

## Budgets

- **VRAM:** the stencil plane adds one byte per sample to the screen depth
  target. Measured on an RX 9070 XT: +2.5 MiB at 1080p, +8.5 MiB at 4K, about
  +10 MiB at 1080p with 4x MSAA, plus the matching resolve image.
- **Frame time:** attaching stencil must not change frame time beyond run-to-run
  noise in a Release smoke A/B. Highlight passes cost a handful of extra draws
  per highlighted object.
- **OIT mask:** the composite must not cost more than the unmasked composite.
  Measured on an RX 9070 XT in Release at 1080p with 4x MSAA (`TestOIT`): the
  `OIT Composition` GPU scope drops from 0.08 ms to 0.03 ms; `OIT Accumulation`
  stays at 0.04 ms.

## Consequences

- Stencil state saved in scene or material XML now loads as saved. No asset in
  the repository used stencil, so no data changes.
- Every render-target depth clear also clears stencil to 0, so passes can rely
  on a zeroed stencil buffer at the start of each render pass that clears
  depth. The OpenGL window back buffer (`SCREEN_TARGET_ID`) clears depth only;
  no engine pass uses its stencil.
- `DEFAULT_DEPTH_CLEAR_ENTRY` is the shared depth clear value for render-target
  passes. The reversed-depth port still has to change the other depth defaults
  and explicit depth functions, such as `RenderStateBlock::_zFunc` and the
  `_zFunc` overrides set by individual passes.
