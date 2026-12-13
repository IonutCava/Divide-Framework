<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Reverse-Z projection port plan

Status: approved by the owner on 2026-12-07; PR-0 in progress on `dvd/reverse-z-pr0` (base `master` at `815165012c`). Two adversarial reviews by separate agents have been folded in: one of the first draft, and one of the parts added later (PR-1b and the stencil gate). Appendix D lists what each changed.

Switch every engine projection from forward depth (near = 0, far = 1) to reversed depth (near = 1, far = 0). With the 32-bit float scene depth buffer the engine already uses, reversed depth spreads precision almost evenly over view distance instead of spending nearly all of it in the first few metres. Distant z-fighting goes away, and scenes can use a smaller near plane or a larger far plane without artefacts. Frame time and memory do not change.

The port waits for the stencil gate: six stages of stencil work land first and end with a stencil-masked OIT composite and working selection outlines. Four PRs then run in order: PR-0 adds the contract, a named helper layer and guards with no behaviour change; PR-1 flips the convention; PR-1b uses the new precision to push the WarScene far plane out to its terrain limits; PR-2 removes the forward branch after a soak period.

Owner decisions so far (2026-12-07): D3 approved, with the requirement that `LESS` keeps meaning "closer to the camera"; D7 approved; D2 approved on condition that the far plane is pushed as far as makes sense for WarScene, which is PR-1b; D5 approved; the scene owns the far plane (PR-1b); shadow distance is its own capped setting and the default cascade count is four (PR-1b); the view-distance cap defaults to 3000 m, LightEngine's `visibility` becomes 1000, and WarScene's sun starts at a 1350 m shadow distance (PR-1b). Stencil decisions, made the same day in the stencil research thread: selection outlines and the masked OIT composite land before reverse-Z; stencil goes on the screen target only; the MSAA depth resolve uses sample zero (D10); a device that only offers 24-bit depth with stencil keeps stencil (D6). Soft particles are being reimplemented in PR #111, and PR #136 made its view-ray line independent of depth direction at head `f2b4aa8b0f`.

## How to read this

One box is one unit of work. Every box names the evidence that checks it. Check a box only when its evidence exists: a file, a log line, a test run, or a SHA. Paths and line numbers are from `master` at `03b3e09a21`; PR-0 found every site it cites by symbol on `815165012c`, so its line numbers are left as written. PR-1 refreshes the rest when it starts.

## Where the engine is today

- Both backends use zero-to-one clip depth. OpenGL gets it from `glClipControl( GL_LOWER_LEFT, GL_ZERO_TO_ONE )` in `Source/Platform/Video/RenderBackend/OpenGL/GLWrapper.cpp:519`, so reversed depth works on OpenGL without further setup.
- `Camera::Perspective`, `Camera::Ortho` and `Camera::FrustumMatrix` (declared in `Source/Rendering/Camera/Headers/Camera.h:255`, defined in `Camera.inl`) build forward matrices. Nothing instantiates their `zeroToOneDepth = false` variants.
- Scene cameras end up with a 0.1 m near plane (`Camera::s_minNearZ`) and a 1000 m far plane: the configured view distance is 1000 m (`Scene.cpp:1263`), and every scene that saves `zPlanes` saves the same values. PR-1b lists every place that sets the far plane. At those planes forward 32-bit float depth resolves about 6 mm at 100 m and about 0.6 m at 1 km.
- Scene depth is `GFXDataFormat::FLOAT_32` (`Source/Platform/Video/GFXDevice.cpp:752`). Reflection, refraction, cube, probe and shadow depth are `UNSIGNED_INT` (24-bit).
- The default depth test is `ComparisonFunction::LEQUAL` (`Source/Platform/Video/Headers/RenderStateBlock.h:62`). Depth clears come from `DEFAULT_CLEAR_ENTRY` (white, so depth 1).
- No render target has a stencil attachment, and the stencil path is dormant. Vulkan never sets a stencil attachment in `vkRenderTarget.cpp`. The XML loader swaps the stencil pass and depth-fail operations (`RenderStateBlock.cpp:164` and `:165`). The default depth clear would set stencil to 1, because both backends read the stencil clear from the green channel of a white clear entry (`RTDrawDescriptor.cpp:10`, `vkRenderTarget.cpp:846`, `glFramebuffer.cpp:668`). The stencil gate fixes these before this port starts.
- `zFunc` is saved in scene XML: 472 files under `Projects/` hold 1356 `LEQUAL` and 477 `EQUAL` values. `zBias` and `zUnits` are saved too, all zero.
- Most shader depth maths already takes the projection matrix as input (`ViewSpaceZ`, `ViewSpacePos`, `ViewDistanceFromDepth` in `assets/shaders/glsl/common/utility.cmn`) and needs no change. The sites that assume a direction are listed in Appendix A.

## Decisions

Each decision goes into `docs/decisions/0017-depth-convention.md` in PR-0. Numbers 0007 and 0008 went to the decal and stencil records, and open PRs hold 0009, 0012 and 0016.

- **D1. One device convention.** Clip depth is zero-to-one with near = 1 and far = 0 for every projection the engine builds, in every stage: display, reflection, refraction, probes, shadows, node preview and 2D. No per-pass variants.
- **D2. The far plane stays finite.** An infinite far plane is a separate decision. `zPlanes.y` feeds cluster slices, CSM splits, the grid fade, linear-depth debug views and the far frustum plane, and each would need its own treatment. The flip itself keeps today's planes so its captures compare like for like; PR-1b then moves the WarScene far plane out.
- **D3. C++ render state stays in forward terms; the backends translate.** `RenderStateBlock::_zFunc` keeps meaning "`LESS` passes the nearer fragment", `_zBias` and `_zUnits` keep meaning "positive moves away from the camera", and a depth clear value keeps meaning "1 is the far plane". One shared set of `constexpr` helpers converts them where the backends apply state. Reason: the saved XML, the editor's depth-function list, `Material.cpp`, `Sky.cpp`, `Terrain.cpp`, existing tests and every open PR keep working unchanged. `docs/architecture/gpu-resources.md` already asks for flips to live in the backend. The rule has one boundary that the decision record states outright: `ComparisonFunction` is in forward terms only in `RenderStateBlock::_zFunc`. `SamplerDescriptor::_depthCompareFunc` and stencil functions compare raw stored values and are never translated, so a comparison sampler reading a depth attachment must be written against device depth. Stencil needs no translation at all: stencil values, masks, operations and the stencil clear are the same in both conventions, and `_stencilZFailOp` keeps meaning "the depth test failed" because the depth test is translated as a whole. The things that flip are the depth compare function, depth clear values, depth bias and, once the engine uses it, the depth-bounds range. Depth bounds is still a to-do in `VKWrapper.cpp:473`; whoever enables it routes its minimum and maximum through the convention.
- **D4. Shaders and depth textures hold device depth.** Shader code does not hard-code 0, 1 or a comparison direction for depth. It uses named helpers from a new `assets/shaders/glsl/common/depthConvention.cmn`, which C++ tests include directly, as they already do for `hizConservative.cmn`.
- **D5. Shadow moments stay forward and linear.** `ShadowMap::BiasedViewProjection` folds the depth flip into the lookup matrix, and `vsm.frag` writes `1 - gl_FragCoord.z` in its `ORTHO_PROJECTION` branch. Every reader, including `shadowMapping.frag`, `shadowUtils.frag` and the sampler PR #136 adds, stays as it is. Spot and point shadows store linear distance and are not affected. Storing reversed moments instead would bring no gain from the depth port itself: the moments live in a colour target, and orthographic depth is linear either way. It would mean flipping the Chebyshev comparison, the bias sign and the white moment clear, and editing every reader. One idea is worth a separate experiment after the port, not part of it: variance is `E[d²] - E[d]²`, which loses float precision as `d` approaches 1, so encoding moments with typical receivers near 0 could reduce variance noise. That is reasoning, not a measurement, and it is a choice of moment encoding that either depth convention allows.
- **D6. Perspective depth targets move to 32-bit float.** Planar reflection and refraction, cube, and probe depth go from `UNSIGNED_INT` to `FLOAT_32`. Both are 4 bytes per texel. Shadow depth stays 24-bit: it is orthographic or short range and gains nothing. The screen target is a separate case. The stencil gate changes its depth to 32-bit float with 8-bit stencil (`VK_FORMAT_D32_SFLOAT_S8_UINT`, `GL_DEPTH32F_STENCIL8`) before this port starts, and the targets this decision moves stay depth-only (owner decision), so the two format changes do not overlap. On a device that only offers 24-bit depth with stencil, the screen target keeps stencil, gives up the precision gain of reversed depth, and warns once at start-up (owner decision). Rendering stays correct there; only the gain is lost.
- **D7. The sky write and the sky test mirror exactly.** `sky.glsl` writes clip `z = w - Z_TEST_SIGMA` today; reversed, it writes `z = Z_TEST_SIGMA`. The test `depth >= INV_Z_TEST_SIGMA` becomes `depth <= Z_TEST_SIGMA` behind `IS_SKY_DEPTH( d )`. Because reversed depth is `1 - forward depth`, both classify every pixel as they do now, so the flip does not change god rays or SSR. One existing quirk carries over unchanged and is out of scope: with 0.1 m and 1000 m planes the test also counts geometry beyond about 909 m as sky. The flip leaves it alone. PR-1b has to tighten it, because a 3000 m far plane would move that band to about 2308 m, inside WarScene's terrain.
- **D8. Hi-Z stores the farthest depth, which is now the minimum.** `HiZConstruct.glsl` reduces with `min` from an initial 1. `HiZCull` takes the nearest corner as the maximum clip z, and `HIZ_OCCLUDED` and `HIZ_PROJECTABLE_CORNER` mirror. Epsilons keep their value: reversed depth is `1 - forward depth`, so a depth difference means the same distance as before.
- **D9. `ToLinearDepth( depth, zPlanes )` keeps its name and meaning** (positive view distance) with the reversed formula `n * f / ( n + d * ( f - n ) )`. The private copy `TestZ` in `SSAOPass.glsl` is replaced by the macro.
- **D10. MSAA depth resolve uses sample zero** (owner decision). Sample zero does not depend on the depth direction, so this port has nothing to translate. Today `vkRenderTarget.cpp:852` prefers average, then minimum, then maximum; stage 2 of the stencil gate replaces that before PR-0. If stencil is ever resolved, it uses sample zero too. This covers Vulkan. OpenGL resolves depth with a nearest-filtered blit (`glFramebuffer.cpp:562`), which takes no resolve mode and is not changed by the flip.
- **D11. The switch is one constant.** `Config::Depth::REVERSE_Z` in `Source/EngineConfig.h` drives the C++ helpers, and `ShaderProgram.cpp` emits a matching `DEPTH_REVERSED` define. PR-0 adds it as `false`, PR-1 sets it to `true`, PR-2 removes it together with the forward branch. A C++ `constexpr` cannot select a preprocessor branch in a shader header that a test includes, so every convention-dependent shader macro exists in two named forms, `X_FORWARD` and `X_REVERSED`, and `X` is an alias chosen by `DEPTH_REVERSED`. C++ tests call the two named forms directly and never the alias; one test checks that the define `ShaderProgram.cpp` emits agrees with the constant.

## Program rules

- [ ] Follow the agent workflow in `AGENTS.md`. Each PR gets a quick smoke with `Tools/FrameworkSmokeTest.ps1 -DiagnosticPresents` on the scenes its section names before it opens, and a review by a separate agent with fresh context before it merges.
- [ ] PR-1 stacks on PR-0 and targets its branch. After PR-0 merges, retarget PR-1 to `master`. PR-2 follows the same rule.
- [ ] After every rebase onto `master` and again before merge, re-run the audit in Appendix A against the rebased tree. New code that reads depth, sets a depth clear, or builds a projection without the helpers fails the audit.
- [ ] Builds are warning-free and tests pass on every platform CI covers.
- [ ] The stencil gate edits files this plan cites. Before PR-0 starts, refresh every path and line number in this plan against `master`. Evidence: the SHA the refresh was made against, in the status line.
- [ ] Budgets, checked in PR-1: GPU pass times and CPU stage times within run-to-run noise of the PR-0 build on WarScene in Release; `-MidFrameAllocations Report` counts unchanged. VRAM does not change by construction: the only format change this port makes (D6) replaces one 4-byte-per-texel format with another. The stencil attachment's VRAM cost belongs to the stencil gate and is measured there. The harness has no VRAM counter, so this is shown by the format mapping in `vkResources.cpp` and `glResources.cpp`, not measured.

## Stencil gate. Lands before PR-0

**Decided (owner, 2026-12-07).** "I want selection outlines working first then reverse-z", and "the OIT mask should also go in". The stencil work was researched in its own thread and gets its own plan and PRs. No stencil plan document exists in the repository yet. This section records only the order, what the gate leaves for this port, and what this port must not break.

**Stages, in order.** Check a stage when its PR is merged; the evidence is the merge SHA.

- [x] 1. Fix the dormant stencil path. Merged in #141 (`86a5e703e7`).
  - The XML loader reads `stencilPassOp` into `_stencilZFailOp` and the reverse (`RenderStateBlock.cpp:164`, `:165`).
  - Stencil clears to 0 by default instead of 1 (`RTDrawDescriptor.cpp:10`, read at `vkRenderTarget.cpp:846` and `glFramebuffer.cpp:668`).
  - The OpenGL clear (`glFramebuffer.cpp:660` to `:675`) forces depth write on but leaves whatever stencil write mask the last draw set.
  - `GLStateTracker::setDefaultState` (`glStateTracker.cpp:51`) resets the tracker's copy of the state without issuing it to the driver. It issues every default explicitly, the depth function included.
- [x] 2. Switch the MSAA depth resolve to sample zero (D10), as its own change with MSAA captures. Merged in #143 (`9260696cbf`).
- [x] 3. Merged in #148 (`54886f8c43`). Attach 32-bit float depth with 8-bit stencil to the screen target (`GFXDevice.cpp:751`, `:783`) and to the OIT target that shares its depth (`GFXDevice.cpp:1122`), unused at first, with performance and VRAM checks. Vulkan gains the stencil attachment it never sets today (`vkRenderTarget.cpp:876`). The planar reflection and refraction OIT targets keep depth only.
- [x] 4. Recorded in `docs/decisions/0008-stencil-buffer.md` (#141). Record the stencil bit contract in `docs/decisions/`: the low four bits belong to the game; the high four to the engine, as three highlight-channel bits (seven channels plus "none", one channel reserved for selection, which overrides team colour) and one OIT mask bit.
- [x] 5. Merged in #154 (`815165012c`). Stencil-masked OIT composite. Captures match the unmasked composite exactly, with MSAA on and off, on both backends. The discard in `OITComposition.glsl` stays, because the planar targets have no stencil.
- [ ] 6. Not merged yet: `docs/decisions/0008-stencil-buffer.md` still lists selection outlines as planned, and the rim tint is still in `BRDF.frag` and `water.glsl`. PR-0 changes no behaviour, so it proceeds; the flip (PR-1) waits for this stage or for the owner's go. Selection outlines on the highlight-channel system. `_stencilRef` stays in `RenderStateBlock`, occluded parts of a selected object still show the outline, and the outline replaces the rim tint in `BRDF.frag:54` to `:64` and `water.glsl:154` to `:160`.

Two details of stage 6 are proposals from the stencil research agent that the owner has not confirmed: drawing the outline by shifted redraws, with a full-screen filter later for crowds, and letting the nearest of two overlapping highlighted objects win by drawing them front to back.

Per-team x-ray views, and stencil resolve or sampling for post-processing, come after reverse-Z and do not block it.

**Notes for the stencil plan**, from the second review of this document:

- The harness captures frames on Vulkan only (`Tools/FrameworkSmokeTest.ps1:124`), so "captures match on both backends" in stage 5 needs an OpenGL capture path or a different OpenGL check.
- Nothing in the harness selects a node during a smoke run. Stage 6 needs a way to do that before its outline can be captured, and PR-1's capture checklist relies on it.
- `GLStateTracker::setDefaultState` also runs at shutdown (`GLWrapper.cpp:820`). Once stage 1 makes it issue driver calls, check that a context is still current there. The reviewer raised this and could not confirm it.
- The reviewer recalled, without checking the specification, that Vulkan may require the depth and stencil resolve modes to match on some devices. Sample zero for both, as decided, satisfies that either way.

**What the gate changes for this port.**

- The screen target has a depth-stencil attachment when PR-0 starts. Every PR-0 edit to a depth clear converts the depth value and leaves the stencil value next to it alone.
- OpenGL's start-up state already matches the tracker, so PR-0 changes no behaviour on either backend. Without stage 1, the flip would leave OpenGL's first `LEQUAL` passes running with the driver's initial `GL_LESS` against a depth buffer cleared to 0, drawing nothing.
- D10 is settled before PR-0, so the port has no resolve mode to translate.
- The outline and masked-composite draws set their depth test through `RenderStateBlock::_zFunc`, in forward terms like every other draw, so the flip does not touch them. Both are on the PR-1 capture checklist.

## PR-0. Contract, helper layer and guards, with no behaviour change

**Depends on.** The stencil gate, all six stages merged. PR #111 merged, so its reimplemented soft particles are part of the audit. Branch `dvd/reverse-z-pr0`, from `origin/master`.

**Contract.**

- [x] Create `docs/decisions/0017-depth-convention.md`, marked planned, with D1 to D11. Done: status "planned".
- [x] Edit the coordinate convention section of `docs/architecture/gpu-resources.md` to point at it.

**C++ helper layer.** Every helper is `constexpr`, takes the convention as a template or function argument so tests cover both, and defaults to `Config::Depth::REVERSE_Z`.

- [x] `Source/EngineConfig.h`: add `Config::Depth::REVERSE_Z = false`.
- [x] New `Source/Platform/Video/Headers/DepthConvention.h`: `DEPTH_NEAR`, `DEPTH_FAR`, `ToDeviceDepthCompare( ComparisonFunction )`, `ToDeviceDepth( F32 )` for clear values, `ToDeviceDepthBias( F32 )`. Done as `DepthNear<>` and `DepthFar<>` variable templates beside the three functions, each taking the convention as a defaulted template argument, plus `DepthConventionShaderDefines()`.
- [x] Apply `ToDeviceDepthCompare` where the backends set the depth test: `glStateTracker.cpp:1082`, `VKWrapper.cpp:2832` and `VKWrapper.cpp:3083`. Sampler comparison (`_depthCompareFunc`) and stencil are not depth tests and stay untranslated.
- [x] `GLStateTracker::setDefaultState` (`glStateTracker.cpp:51`): route the start-up `glDepthFunc` call that stage 1 of the stencil gate adds through `ToDeviceDepthCompare`, and confirm that call exists. Background: the tracker assumes `LEQUAL` while the driver starts at `GL_LESS`, and `:1080` only calls `glDepthFunc` on a change, so without the sync the first `LEQUAL` passes after the flip would draw nothing, and cached passes such as world AO would keep that empty result. Done: the call is in `GLStateTracker::applyDefaultRenderState`, added by stage 1 (#141), and goes through `ToDeviceDepthCompare`. The bias check in `activateStateBlock` now also fires when only the units change.
- [x] Apply `ToDeviceDepth` to the depth value where the backends clear depth: `vkRenderTarget.cpp:837` and `:845`, both branches of the OpenGL clear (`glFramebuffer.cpp:668` and `:672`), `GLWrapper.cpp:1499`, and the depth member of the initial clear in `vkTexture.h:181` (`vkTexture::MakeInitialClearPlan`). The stencil clear value beside each of them (`vkRenderTarget.cpp:846`, the last argument at `glFramebuffer.cpp:668`, the stencil member at `vkTexture.h:181`) is never converted. The explicit texture clears at `vkTexture.cpp:1161` and `glTexture.cpp:351` take a `UColour4`, have no callers today, and stay raw.
- [x] Apply `ToDeviceDepthBias` at `glStateTracker.cpp:1126`, `VKWrapper.cpp:2847` and `VKWrapper.cpp:3088` to `:3090`.
- [x] `Camera.h` and `Camera.inl`: add a `reverseDepth` template argument to `Perspective`, `Ortho` and `FrustumMatrix` with the reversed terms (perspective: `m[2][2] = n / ( f - n )`, `m[3][2] = f * n / ( f - n )`; orthographic: `m[2][2] = 1 / ( f - n )`, `m[3][2] = f / ( f - n )`). `static_assert` that reversed depth is only combined with zero-to-one. Done: the argument defaults to `Config::Depth::REVERSE_Z`, so `Camera.cpp` and `CascadedShadowMapsGenerator.cpp` pick up the convention without edits.
- [x] `Frustum::computePlanes`: take the convention and swap the near and far rows when reversed.
- [x] `ShadowMap::BiasedViewProjection`: use a bias matrix whose depth row maps clip z to `w - z` when reversed (D5).
- [x] `ShadowMap::CascadeSliceSphere` (`ShadowMap.cpp:71`): unproject at `DEPTH_NEAR` instead of the literal 0.
- [x] `vkRenderTarget.cpp:852`: confirm the depth resolve is sample zero after stage 2 of the stencil gate (D10). Nothing to translate. Confirmed: `VK_RESOLVE_MODE_SAMPLE_ZERO_BIT` at `vkRenderTarget.cpp:855` on `815165012c`.
- [x] `ShaderProgram.cpp:609`: emit `DEPTH_REVERSED`, `DEPTH_NEAR` and `DEPTH_FAR`. `Z_TEST_SIGMA` stays; `INV_Z_TEST_SIGMA` stays only inside the forward form of `IS_SKY_DEPTH`.

**Shader helper layer.** New `assets/shaders/glsl/common/depthConvention.cmn`. Each macro has an `_FORWARD` and a `_REVERSED` form plus the alias (D11):

- [x] `ToLinearDepth` (moved from `utility.cmn`), `IS_SKY_DEPTH`, `SKY_CLIP_Z( w )`, `DEPTH_FARTHEST( a, b )`, `DEPTH_NEAREST( a, b )`, `DEPTH_BEHIND( sceneDepth, fragmentDepth )` (positive when the fragment is in front), `LIGHT_DEPTH_FROM_DEVICE( z )`, and `HIZ_OCCLUDED` and `HIZ_PROJECTABLE_CORNER` moved from `hizConservative.cmn`. `ViewDistanceFromDepth` moved with it.
- [x] Route every site in Appendix A through them. The forward forms reproduce today's expressions exactly, including `d >= INV_Z_TEST_SIGMA` for the sky.

**Tests.** New `Source/UnitTests/Test-Engine/DepthConventionTests.cpp`, registered in `TEST_ENGINE_SOURCE`, so new tests stay out of `RendererTests.cpp`, which PRs #111 and #136 both edit. Two existing spots in `RendererTests.cpp` still change: the Hi-Z truth table at `:3617` to `:3626` moves to the new file, and `:4564` compares against `ToDeviceDepth( 1.f )` instead of the literal.

- [x] For both conventions: `Perspective`, `Ortho` and `FrustumMatrix` map the near plane to `DEPTH_NEAR` and the far plane to `DEPTH_FAR`; `ViewDistanceFromDepth` and `ToLinearDepth` return the view distance for points across the range. Forward depth reconstructs the 1000 m point only to 0.1 %, reversed to 0.01 %; the test states both tolerances.
- [x] Frustum planes built from the forward and the reversed matrix of one camera classify the same points and boxes the same way, and their corners agree within tolerance.
- [x] `ToDeviceDepthCompare` truth table for all eight functions; applying it twice returns the input.
- [x] Stencil is outside the convention. `vkTexture::MakeInitialClearPlan` (`vkTexture.h:227`) gains the convention as a defaulted argument, like the other helpers, so the test can call it for both: the plan of a depth-stencil texture has depth `ToDeviceDepth( 1.f )` and stencil 0 in each. The existing check at `RendererTests.cpp:4564` and `:4565` covers only the compiled convention.
- [x] `BiasedViewProjection` of a known orthographic light returns forward linear depth in both conventions. `CascadeSliceSphere` returns the same centre and radius for both.
- [x] Hi-Z macros: the truth table moved from `RendererTests.cpp` passes for the forward forms, and its mirror passes for the reversed forms.
- [x] Sky macros: for depths across the range, `IS_SKY_DEPTH_REVERSED( 1 - d )` equals `IS_SKY_DEPTH_FORWARD( d )`.
- [x] The define `ShaderProgram.cpp` emits matches `Config::Depth::REVERSE_Z`.
- [x] Coverage guard: a test reads `assets/shaders/glsl` and fails, naming file and line, when one of these appears outside `depthConvention.cmn` and an allow-list of audited lines: `gl_FragCoord.z`, `gl_FragDepth`, `gl_Position.z`, `gl_Position.zw`, `Z_TEST_SIGMA`, `INV_Z_TEST_SIGMA`, or `ViewSpacePos` called with a literal depth. Each allow-list entry carries its reason. Known entries: the full-screen triangles at clip `z = 0` in `baseVertexShaders.glsl:13`, `EdgeDetection.glsl:26` and `SMAA.glsl:38` and `:60` (their pipelines do not depth test), `InfiniteGrid.glsl:64`, `display.glsl:19`, `fragmentatoms/debug.frag:144`, and two comments. The guard catches raw depth built-ins and literals. It cannot see a `min` or `max` over sampled depth; review and the PR-1 capture checklist cover those. Done: the allow-list matches file and code text instead of line numbers, and also lists `vsm.frag`, `sky.glsl` and `particles.glsl`, whose lines now go through helpers. The guard fails when an allow-list entry no longer matches. After review it also flags `0.9999` thresholds and a numeric literal as the depth argument of `ViewSpacePos`, `UnprojectPoint` or a `gl_Position = vec4(...)` write, parsing nested calls; the FXAA and blur geometry-stage quads, the grass cull position and the SSR roughness cut-off are allow-listed with reasons.

**Tooling.** `Tools/SmokeFrameDiff.ps1` compares consecutive frames in one directory and can only exclude rectangles.

- [x] Add `-ReferenceDirectory <dir>`, which compares each frame with the same-numbered frame of another run, and `-Region x,y,w,h`, which restricts the comparison to a rectangle. Update the tool's description in `docs/architecture/rendering.md`. `-ReferenceDirectory` was already on `master`; `-Region` is new.

**Validation scene.** Scene cameras run at 0.1 m and 1000 m until PR-1b, so the scene is designed for those planes and saves them.

- [x] Create `Projects/Rendering Experiments/Scenes/TestDepthPrecision`: pairs of small greybox quads with contrasting colours, separated by 1 cm, at 10 m, 100 m, 300 m, 600 m and 900 m. Forward depth resolves the first pair, is marginal on the second and cannot separate the rest; reversed depth resolves all of them by a wide margin. The quads stay small because depth interpolated across one very large polygon loses precision in either convention. Document the scene in `docs/architecture/rendering.md` and in the test-scene list in `AGENTS.md`.
- [x] Add `Tools/SmokeCameraTracks/depth-precision-sweep.camtrack`, a slow push and pan across the pairs.
- [ ] Baseline on forward depth: run with `-CameraScript`, `-FreezeSimulation` and `-CaptureEvery`, then `Tools/SmokeFrameDiff.ps1 -Region` once per pair. Record the changed-pixel fraction between consecutive frames. The pairs from 300 m out are expected to shimmer. Evidence: the CSV numbers in the PR body.

**Verify.**

- [x] `Divide-Test-Engine` passes; the build is warning-free. Evidence: 947 test cases pass locally (Windows, MSVC Debug); no new MSVC warnings; clang-cl 22 syntax check of every changed `.cpp` reports no warnings on added lines.
- [x] Quick smoke on WarScene, TestReflections, LightEngine and TestDepthPrecision, Vulkan. One WarScene run with `-Backend OpenGL`. Evidence (2026-12-13): all five `RESULT status=success presents=121` with empty `errors.log` on Vulkan; the OpenGL `errors.log` holds only the context-creation fallback lines. The TestDepthPrecision still frame already shows the 900 m pair's back quad winning over the front one under forward depth.
- [ ] Captures of TestDepthPrecision and TestPBR with a camera script and `-FreezeSimulation`, taken on `master` and on this PR, compared with `-ReferenceDirectory`, match within tolerance. This is the proof that the helper layer changed nothing. Scenes with content that is random per run, such as WarScene, are compared by eye instead.

**Merge.**

- [ ] Review by a separate agent.

## PR-1. Flip the convention

**Depends on.** PR-0 merged. PRs #136 and #111 merged first where possible (see the conflict table).

**Files.**

- [ ] `Source/EngineConfig.h`: `Config::Depth::REVERSE_Z = true`.
- [ ] Depth formats (D6): `GFXDevice.cpp:1013` and `:1064`, `SceneEnvironmentProbePool.cpp:119`.
- [ ] Bump the shader cache version if the header defines do not already change the cache fingerprint (`docs/architecture/shader-descriptors.md`).
- [ ] Log the convention and the scene depth format once at start-up, and add `depth=reversed` to the smoke `START` event in `Source/Core/RenderSmokeTest.cpp`, so a run records which convention it used.
- [ ] Update the tests that hard-code forward results: `LightingTests.cpp:234` (biased depth equals clip depth) and `BoundsTests.cpp:120` (planes from the identity matrix). Expected to pass unchanged, and confirmed by the run: `LightingTests.cpp:354`, `:947` and `:995`, and `RendererTests.cpp:83`.
- [ ] Set `0017-depth-convention.md` to implemented. Update `docs/architecture/gpu-resources.md` and `rendering.md`.

**Verify, unit.**

- [ ] `Divide-Test-Engine` passes, including `DepthConventionTests.cpp` and the coverage guard.

**Verify, live.**

- [ ] TestDepthPrecision with the same track as the PR-0 baseline: the changed-pixel fraction in the 300 m, 600 m and 900 m pair regions drops to the level of the 10 m pair.
- [ ] Quick smoke on WarScene, TestPBR, TestReflections, LightEngine and TestDepthPrecision, Vulkan and OpenGL, with zero validation messages.
- [ ] Inspect captures, not just present counts, for each feature that reads depth: sky, SSAO, SSR, god rays, depth of field, cascaded, spot and point shadows, world AO, clustered lights at range, Hi-Z culling (no missing objects under the orbit track), water reflection and refraction, environment probes, soft particles if still present, the stencil-masked OIT composite, selection outlines on visible and occluded parts of an object, the editor grid, gizmo manipulation and its grid, depth preview and `DEBUG_DEPTH` view. Include one run with MSAA on. The harness captures on Vulkan only (`Tools/FrameworkSmokeTest.ps1:124`), so OpenGL is checked by smoke runs with zero validation messages plus the owner looking at an OpenGL run from its first frame, unless an OpenGL capture path exists by then. The selection-outline capture needs the way to select a node in a smoke run that stage 6 of the stencil gate adds.
- [ ] Compare TestPBR and TestReflections captures against the PR-0 build with `Tools/SmokeFrameDiff.ps1 -ReferenceDirectory`. Expected differences are limited to distant z-fighting and distant SSAO, whose depth-precision bias shrinks; anything else is a finding.
- [ ] Release perf A/B against the PR-0 build with `-PerfMode`; budgets from the program rules hold.
- [ ] Full acceptance (`-MinimumPresents 300`) on WarScene.

**Merge.**

- [ ] Review by a separate agent, with the Appendix A audit re-run on the rebased tree.

## PR-1b. Push the WarScene far plane to its terrain limits

**Depends on.** PR-1 merged. This cannot come first: at a 0.1 m near plane, forward depth resolves about 5 m at 3 km.

**What the source says today.**

- WarScene's terrain (`assets/terrain/main/descriptor.xml`) is 2048 m square and centred on the origin (`Terrain.cpp:707`), so the longest view across it, corner to corner, is about 2900 m. Its water plane is 4608 m square and centred on the origin, so its edge is 2304 m from the centre.
- No single place owns the far plane:
  - The DEFAULT utility camera gets `runtime.cameraViewDistance` (1000 in `XML/config.xml`) at `Scene.cpp:1263` and `GFXDevice.cpp:2199`.
  - A player camera copies DEFAULT (`ProjectManager.cpp:591`) and then loads the `zPlanes` saved in the scene XML (`ProjectManager.cpp:599`, `Camera.cpp:1053`). A resolution change resets it to the configured distance (`ProjectManager.cpp:539`). Five scenes save `zPlanes`, all as 0.1 and 1000.
  - The editor camera, the node preview camera and WarScene's first-person and third-person cameras copy DEFAULT when they are created (`Editor.cpp:346`, `:354`, `WarScene.cpp:620`, `:627`).
  - The depth preview linearises against the configured distance (`GFXDevice.cpp:3177`).
  - A camera track can set the clip planes (`CameraAnimator.cpp:535`).
- Node culling uses the scene's own `options.visibility` (`SceneRenderState::generalVisibility`). It is 1000 in every scene except LightEngine (2000) and TestNavigation (500).
- Several effects scale with the far plane or with `options.visibility` and would change if either simply moved:
  - Cascade splits are fractions of the camera's clip range (`CascadedShadowMapsGenerator.cpp:204` to `:243`), so three times the range means roughly a third of the shadow texel density.
  - SSAO `MaxRange`, `FadeDistance` and the blur depth threshold (`SSAOPass.glsl:172`, `:261`) are fractions of the range.
  - The sky dome and the infinite plane are sized from DEFAULT's far plane at scene load (`Scene.cpp:754`, `:807`).
  - Cluster depth slices are spread over `log( far / near )`.
  - The sky test (D7) counts geometry beyond about 909 m as sky today. With 0.1 m and 3000 m planes that band would start at about 2308 m, inside the terrain's 2900 m diagonal.
  - Static shadow content is rebuilt each time the camera travels 5% of `options.visibility` (`ShadowPassState.h:53`), so 50 m today and 150 m at 3000.

**Decided (owner, 2026-12-07): the scene owns the far plane.** The far plane is the smaller of the scene's `options.visibility` and `runtime.cameraViewDistance`, which becomes an upper cap that a user can lower on slow hardware. Raising the global default instead was rejected: it would change cascades, SSAO range and cluster slices in every scene.

The second review found two consequences of this rule. The owner decided both on 2026-12-07:

- **The cap's default has to rise.** It is 1000 today, so WarScene's 3000 m request would be clamped and this PR would do nothing. Decided: the default becomes 3000.
- **Other scenes change once the cap rises.** LightEngine's `visibility` is 2000 and TestNavigation's is 500, while both render with a 1000 m far plane today. Decided: LightEngine's `visibility` becomes 1000, which keeps its far plane and its light layout as they are. TestNavigation's far plane drops to 500 m, where its nodes are already culled.

**Cascades and the far plane.** The split scheme blends a logarithmic and a uniform term (`splitLambda`, 0.9 in `XML/config.xml`), and the uniform term grows with the far plane. With three cascades the splits are at about 35 m, 108 m and 1000 m today. At a 3000 m far plane they would move to about 103 m, 287 m and 3000 m, and a fourth cascade would only bring them back to about 76 m, 166 m, 430 m and 3000 m. An extra cascade therefore does not restore today's quality near the camera; a shadow distance that no longer follows the far plane does. The engine already allows four cascades (`Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT`); the default is three (`csm.splitCount`).

**Decided (owner, 2026-12-07).** Shadow distance becomes its own setting in metres with a hard, adjustable cap. Long-distance tree and terrain shadows are wanted. The default cascade count becomes four. Nothing replaces shadows beyond the shadow distance: fog and other effects hide the transition, so far shadow cascades and distance-field shadows are out of scope.

With four cascades, a 0.1 m near plane and `splitLambda` 0.9, the split formula gives these boundaries. The second review recomputed them from the source.

| Shadow distance | Cascade boundaries |
|---|---|
| 1000 m | 26 m, 59 m, 165 m, 1000 m |
| 1350 m | 35 m, 78 m, 214 m, 1350 m |
| 1500 m | 39 m, 86 m, 235 m, 1500 m |
| 2000 m | 51 m, 113 m, 301 m, 2000 m |
| 3000 m | 76 m, 166 m, 430 m, 3000 m |

Today's first cascade ends at 35 m. Four cascades match that at a shadow distance of about 1350 m; every 150 m beyond it costs roughly 9% of the texel density nearest the camera. Decided (owner, 2026-12-07): WarScene's sun starts at 1350 m. Raising it later, from captures and timings, trades away sharpness near the camera. The compiled default for `splitLambda` is 0.95 (`Configuration.h:264`), which gives different boundaries, so tests state the value they use.

**Work.**

- [ ] Record the ownership decision in `docs/decisions/0017-depth-convention.md` or a new record, and document it in `docs/architecture/cameras.md`.
- [ ] Compute the far plane in one function, from the active scene's `options.visibility` and the cap, and use it at every source listed above: DEFAULT, player cameras at creation, at load and on a resolution change, the cameras copied from DEFAULT, and the depth preview. The `zPlanes` maximum saved with a player camera stops setting the far plane; the near plane is still read. A camera track that animates the clip planes is clamped to the cap.
- [ ] Raise the default of `runtime.cameraViewDistance` in `XML/config.xml` and `Configuration.h` from 1000 to 3000.
- [ ] Set WarScene's `visibility` to 3000, the terrain diagonal rounded up, and LightEngine's to 1000. List every scene's far plane before and after in the PR body.
- [ ] Give each directional light a shadow distance in metres, saved with the scene, with a new editor field registered beside the light's existing ones (`DirectionalLightComponent.cpp:28` to `:75`). The cascade count has no editor field today and is not saved per light; it stays a configuration value. The effective distance is the smallest of the light's value, the camera's far plane and a new hard cap in `XML/config.xml` under `rendering.shadowMapping.csm`. The change has to handle three things in the current code:
  - Split fractions are normalised by the camera's clip range (`CascadedShadowMapsGenerator.cpp:232`) and converted back with it (`:255` to `:264`, `ShadowMap.cpp:61`, `:62`). Both ends must use the shadow range, or the cascades land at the wrong distances.
  - The generator reads its settings from a copy taken when it is constructed (`CascadedShadowMapsGenerator.cpp:53`). The cap has to be read live to take effect without a restart.
  - `LightPool.cpp:304` detects a changed shadow camera from the camera's `zPlanes`. It must also react when the shadow distance or the cap changes.
- [ ] Set WarScene's sun to 1350 m to start, and tune it from captures and timings.
- [ ] Change the default cascade count from three to four: `csm.splitCount` in `XML/config.xml`, its default in `Source/Core/Headers/Configuration.h`, and `DirectionalLightComponent::csmSplitCount`. Cost: one more shadow pass and its blur per shadow-casting directional light. VRAM does not change: the cascade array, the static cache and the blur target are already sized for four (`ShadowMap.cpp:329`, `:348`, `CascadedShadowMapsGenerator.cpp:173`).
- [ ] Re-tune the caster size thresholds. `g_minExtentsFactors` (`CascadedShadowMapsGenerator.cpp:36` to `:42`) drops small casters per cascade index: 0.025, 1.75, 75 and 125. With four cascades over 1350 m the third and fourth thresholds start much nearer the camera than the third does today (108 m), so medium-sized objects would lose their shadows at distances where they have them now. Choose the thresholds by the distance each cascade covers, so every caster that has a shadow at a given distance today keeps it.
- [ ] Fade shadows out over the end of the last cascade. Today the shadow range ends at the far plane, so there is no visible edge; with a shorter shadow distance there would be a hard line across the terrain.
- [ ] Trees stop drawing at 500 m in WarScene (`treeVisibility`), so tree shadows end there whatever the shadow distance. The owner wants long-distance tree shadows: raise `treeVisibility` towards the shadow distance as far as the frame time allows, and record the value chosen.
- [ ] Express the SSAO range, fade and blur depth threshold in metres, or rescale them, so SSAO behaves as it does today.
- [ ] Tighten the sky test so its band stays at the very end of the range, either with a threshold derived from the planes or by writing the sky at the exact far plane, which reversed float depth has the precision for. Choose from captures of god rays and SSR at range. This is the follow-up D7 names; here it is required, not optional.
- [ ] Size the sky dome and the infinite plane from the scene's far plane (`Scene.cpp:754`, `:807`). The dome's size may not affect the image, because `sky.glsl` forces the sky's depth and the sky is never culled; confirm, and drop that half if so.
- [ ] Keep WarScene's static shadow rebuild step near today's 50 m, by expressing it in metres or lowering the fraction (`ShadowPassState.h:53`), and record the choice.
- [ ] Add a camera track that looks across the terrain from each corner and from the highest point.

**Verify.**

- [ ] Captures from that track show no terrain or object cut off by the far plane, and no z-fighting at range. The water plane's edge is 2304 m from the centre, inside the far plane in most directions: confirm that the infinite plane, fog or the horizon hides it.
- [ ] From a terrain corner, the far terrain is not treated as sky: god rays do not shine through it and SSR reflects it.
- [ ] SSAO captures near the camera match PR-1 within tolerance.
- [ ] Shadow captures near the camera match PR-1 within tolerance at 1350 m. Terrain shadows reach the shadow distance, tree shadows reach as far as trees are drawn, and the fade at the end is hidden by fog from the corner and high-point views.
- [ ] An object that casts a shadow at 100 m and at 300 m on PR-1 still casts one, for a small, a medium and a large caster.
- [ ] Lowering either cap takes effect at once, without a restart, and the cascades redistribute over the shorter range.
- [ ] Unit tests for the split calculation: boundaries for a given distance, cascade count and an explicit `splitLambda`, and the cap taking effect.
- [ ] Release `-PerfMode` A/B against PR-1 on WarScene: state the frame-time cost of the extra visible terrain, water, nodes and the fourth cascade, and confirm the frame stays within 16.66 ms on the reference machine. If it does not, lower the distances and record why.
- [ ] Quick smoke on WarScene, LightEngine and TestNavigation, Vulkan and OpenGL; LightEngine's binding self-check still passes and its captures match PR-1.
- [ ] Review by a separate agent.

## PR-2. Remove the forward branch

**Depends on.** PR-1 and PR-1b merged and two weeks without a depth regression.

- [ ] Remove `Config::Depth::REVERSE_Z`, the `DEPTH_REVERSED` branches, the unused `zeroToOneDepth = false` matrix variants, `Z_TEST_SIGMA` and `MAT4_BIAS_NEGATIVE_ONE_Z` if nothing uses them. The named helpers stay.
- [ ] Reduce `DepthConventionTests.cpp` to the reversed convention.
- [ ] Quick smoke on WarScene; review by a separate agent.

## Conflicts with open PRs

Checked against the file lists and diffs of all 16 open PRs on 2026-12-07. None of them adds a site that assumes a depth direction beyond the two named below, so every other overlap is a text merge. "This plan" in the table means the files PR-0 and PR-1 edit.

The stencil gate has no PRs yet, so it is not in the table. It will edit files this plan also edits: `glStateTracker.cpp`, `glFramebuffer.cpp`, `vkRenderTarget.cpp`, `GFXDevice.cpp`, `RenderStateBlock.cpp`, and the shaders `BRDF.frag`, `water.glsl` and `OITComposition.glsl`. The gate merges first and PR-0 branches from the result, so the overlap is handled by order, not by merging. The audit in Appendix A runs on the tree with the gate in it.

The table does not cover PR-1b, which is written after PR-1 merges. One overlap is already known: PR #136 edits `XML/config.xml`, `Configuration.h`, `Configuration.cpp`, `DirectionalLightComponent.cpp` and `.h`, and `LightPool.cpp` and `.h`, all of which PR-1b edits too. #136 should merge first; PR-1b re-checks the open PRs when it starts.

| PR | Overlap | Risk | Handling |
|---|---|---|---|
| #136 volumetric scattering | Reads scene depth through `ViewSpacePos` and the inverse projection, which is convention-neutral. Its new cascade sampler compares `dvd_shadowLightVP` depth with moments, neutral under D5. Its temporal pass used to pass the literal `1.f` to `ViewSpacePos` as "far" to build a view ray; since head `f2b4aa8b0f` it builds the ray from x and y alone, with no depth value, so nothing in the PR assumes a depth direction. Shared files: `RendererTests.cpp`, `ShaderCompilerTests.cpp`, `Renderer.cpp`, `RenderSmokeTest.cpp`, `GlobSources.cmake`, `rendering.md`. | Low | Text merge only. Merge #136 before PR-1 so the flip is validated with volumetric scattering in the capture checklist. |
| #111 CPU particles | At the diff checked, it deletes the soft-particle depth compare and the particle shadow fragment from `particles.glsl`. The owner has since asked that PR to reimplement soft particles, so it will read scene depth again. It also adds `state._zFunc = ComparisonFunction::LEQUAL` and scene XML with `zFunc`, both correct under D3. Shared files: `EngineConfig.h`, `RendererTests.cpp`, `GlobSources.cmake`, `rendering.md`. | Medium | Merge #111 before PR-0 and re-run the audit on its final `particles.glsl`. A fade computed from view distances (`ViewDistanceFromDepth` with the projection matrix) is correct in both conventions and needs no change; a fade on raw depth differences goes through `DEPTH_BEHIND` in PR-0. |
| #119 grass push | `GFXDevice.cpp` and `.h` (viewport stack), `instanceCullVegetation.glsl` (frustum sphere radius). No depth semantics. Shared files: `EngineConfig.h`, `GFXDevice.cpp`, `GlobSources.cmake`, `rendering.md`. | Low | Text merge only. |
| #132 load-path tables | `ShaderProgram.cpp` and `.h`, `ShaderCompilerTests.cpp`. PR-0 edits the shader header defines in `ShaderProgram.cpp`. | Low | Text merge only. |
| #139 NVTT serialisation | `EngineConfig.h`, where PR-0 adds `Config::Depth`. | Low | Text merge only. |
| #127 XML utility | `RenderSmokeTest.cpp` and `Tools/FrameworkSmokeTest.ps1`; PR-1 adds a field to the smoke `START` event. `GlobSources.cmake`. The later XML caller migration re-saves the repo's XML; D3 leaves saved `zFunc` strings alone, so the two do not interact. | Low | Text merge only. Keep D3. |
| #131 camera listeners | `Camera.cpp` and `Camera.h` at lines 38, 77 and 308, away from the projection builders at 255. | Low | Text merge only. |
| #130 Vulkan callbacks | `VKWrapper.cpp` around lines 515 to 830 and `vkTexture.cpp` around 220. This plan edits `VKWrapper.cpp` around 2830 to 3090. `GlobSources.cmake`. | Low | Text merge only. |
| #123 MSVC warnings | `SceneEnvironmentProbePool.cpp` and `EnvironmentProbeComponent.cpp`; PR-1 changes one format line in the first. | Low | Text merge only. |
| #125, #128 | `AGENTS.md`, where PR-0 adds a scene to the test-scene list. #128 also adds decision 0005, which is one of the numbers this plan avoids. | Low | Text merge only. |
| #129, #135 | `GlobSources.cmake` test registration. | Low | Text merge only. |
| #126, #133, #134 | No shared files. #126 edits `Terrain.cpp`, which this plan leaves alone under D3. | None | None. |

## Appendix A. Audit: every site that assumes a depth direction

Shader sites:

| File | Site | Change |
|---|---|---|
| `common/utility.cmn:68` | `ToLinearDepth` | Formula (D9) |
| `SSAOPass.glsl:249` | `TestZ` copy of the same formula | Use `ToLinearDepth` |
| `sky.glsl:23` | `gl_Position.z = gl_Position.w - Z_TEST_SIGMA` | `SKY_CLIP_Z`, reversed form `Z_TEST_SIGMA` (D7) |
| `godRays.glsl:14` | `depth >= INV_Z_TEST_SIGMA` | `IS_SKY_DEPTH` |
| `ScreenSpaceReflections.glsl:49`, `:166`, `:185`, `:268`, `:290` | Sky tests | `IS_SKY_DEPTH` |
| `ScreenSpaceReflections.glsl:271` | `roughness < INV_Z_TEST_SIGMA` | Not a depth test. Replace with its own roughness constant; do not mirror |
| `HiZConstruct.glsl:34`, `:39` | `max` reduction from 0 | `DEPTH_FARTHEST` from `DEPTH_NEAR` (D8) |
| `common/HiZCullingAlgorithm.cmn:102`, `:103` | Farthest of four taps; nearest corner is `clip_min.z` | `DEPTH_FARTHEST`; nearest corner by convention |
| `common/hizConservative.cmn:6`, `:7` | `HIZ_PROJECTABLE_CORNER`, `HIZ_OCCLUDED` | Mirror (D8) |
| `fragmentatoms/vsm.frag:11` | Moments from `gl_FragCoord.z` | `LIGHT_DEPTH_FROM_DEVICE` (D5) |
| `particles.glsl:80` | Scene depth minus fragment depth | `DEPTH_BEHIND`. #111 rewrites this file and reimplements soft particles; audit its final version instead of this line |
| `InfiniteGrid.glsl:19`, `:20` | Unprojects at 0 and 1 as near and far | `DEPTH_NEAR`, `DEPTH_FAR` |
| `lightBuildClusteredAABBs.glsl:26` to `:29` | Unprojects at 0 and 1 | `DEPTH_NEAR`, `DEPTH_FAR`; the result is the same line either way |

Shader sites checked and left alone: `ViewSpaceZ`, `ViewSpacePos`, `ViewDistanceFromDepth`, `GetClusterZIndex`, the SSAO kernel and its depth-step bias, SSR ray marching in view space, `IsInFrustum`, `SPOT_SHADOW_INSIDE_FRUSTUM`, `EdgeDetection.glsl` (absolute depth differences), `output.frag` OIT weights (`gl_FragCoord.w`), `computeDepth` in `utility.frag`, `display.glsl` depth copy, `DepthOfField.glsl` and `postProcessing.glsl` (linear depth input), `fbPreview.glsl`, `depthPass.glsl` and `IMGUI.glsl` (through `ToLinearDepth`), and the SSAO up and down sampling (nearest-match selection).

C++ sites: the list under PR-0. Checked and left alone: `Material.cpp:1403` to `:1440`, `Sky.cpp:420`, `Terrain.cpp:641` and `GFXDevice.cpp:729` (semantic under D3); `Camera::unProject` and `Camera::project` (x and y only); `GodRays::ProjectLightToScreen` (view-space z and clip w); the ImGui and CEGUI paths (depth test off, own matrices); `RenderQueue` sorting (distance based); `Renderer.cpp` cluster build (matrix driven); the Vulkan viewport depth range, which stays 0 to 1.

Not cleared by reading, so checked live in PR-1: `ImGuizmo` probes the projection to decide whether it is reversed (`Source/ThirdParty/ImGuizmo/ImGuizmo.cpp:1115` to `:1119`), and that probe's result changes with the port. Picking uses the result symmetrically, but its grid clipping may differ, so gizmo manipulation and the gizmo grid are on the capture checklist.

## Appendix B. Alternatives rejected

- **Reverse through the viewport depth range** (`minDepth = 1`, `maxDepth = 0`) with forward matrices: correct images but no precision gain, because the precision is already lost in the clip-space divide.
- **Raw device values in C++ state with named aliases, as Unreal Engine does:** needs a rewrite of 472 XML files, silently breaks any scene or code written against the old meaning while PRs are in flight, and collides with the XML port's re-save.
- **Reversed depth for camera views only, forward for shadows:** two conventions, per-stage compare functions and clear values, and a wrong-convention bug every time a pass is added.
- **Flip in one PR without the helper layer:** every open PR that touches depth becomes a silent semantic conflict, and the change cannot be bisected or A/B tested.
- **Infinite far plane now:** see D2.

## Appendix C. Risks

- **A depth site missed by the audit.** The coverage guard catches raw depth built-ins, `0.9999` thresholds and literal depth arguments to the unproject helpers and clip-space writes in shaders, but not other hard-coded depth values such as a reduction seed; the per-feature capture checklist and review catch the rest. Symptoms are loud: missing geometry, inverted occlusion, a missing sky.
- **Depth formats differ by hardware.** A `FLOAT_32` request falls back to 24-bit where 32-bit float depth is missing, and an `UNSIGNED_INT` request becomes 32-bit float where 24-bit is missing (`vkResources.cpp:279` to `:289`). Rendering is correct in every combination; only the precision gain varies. The same holds for the screen target on a device that only offers 24-bit depth with stencil (D6); the start-up warning names the format in use.
- **A comparison sampler on a depth attachment** written later against forward depth would always pass or always fail. D3 states the rule; no such sampler exists today.
- **Stale cached shaders** compiled with forward defines. Covered by the cache-version item in PR-1.
- **Explicit matrices passed to `Camera::setProjection( mat4, … )`.** The only caller is the cascade generator, which builds its matrix with `Camera::Ortho`. The contract states that explicit matrices follow D1.

## Appendix D. What the adversarial review changed

A separate agent with fresh context reviewed the first draft against the source and the open PRs. It confirmed the matrix terms, the frustum plane swap, the reversed `ToLinearDepth`, the claim that device-depth epsilons keep their meaning, D5 (every shadow lookup goes through `ShadowMap::BiasedViewProjection`), the completeness of the D3 backend sites, and that every cited path and symbol exists. Its findings, each checked against the source before being accepted:

- **Conflict table.** The draft missed PR #139 and described eight PRs as touching only `GlobSources.cmake`. The table now lists the real shared files. No open PR adds a new depth-dependent site.
- **OpenGL start-up state.** The tracked depth function and the driver's differ until the first change; the flip would have left early passes drawing nothing. PR-0 now syncs it.
- **Sky.** The draft's reason for moving the sky to the exact far plane was wrong, and the exact test would have changed which pixels god rays and SSR treat as sky. D7 now mirrors today's write and test exactly.
- **Shader macros in C++ tests.** A `constexpr` cannot select a preprocessor branch, so tests would have kept exercising the forward macros after the flip. D11 now requires two named forms per macro.
- **Tests.** `RendererTests.cpp:4564` would have failed at the flip and was not listed; `LightingTests.cpp:234` changes; four tests the draft listed do not.
- **Validation.** The test scene's planes were unreachable (scene cameras are fixed at 0.1 m and the view distance), `SmokeFrameDiff.ps1` could not do cross-run or per-region comparison, the coverage guard's reach was overstated, and the VRAM budget was not measurable. Each is corrected in place.
- **Smaller corrections.** The `vkTexture.cpp:1161` clear takes a byte colour and stays raw; the ImGuizmo claim is replaced by a live check; the comparison-sampler boundary of D3 is stated.

The review could not build or run anything, so these remain open until PR-1's live checks: the visible effect of the OpenGL start-up mismatch, MSAA sky edges, and whether the shader cache fingerprint changes with the new defines.

### Second review: PR-1b and the stencil gate

Three parts of this plan are newer than the first review: PR-1b (far plane, shadow distance and the four-cascade default), the stencil gate with its effects on D3, D6, D10 and PR-0, and the note on PR #136's fix. A second agent with fresh context reviewed those against the source. It confirmed the cascade tables by recomputing them, every stencil-gate claim about the current source, D3's statement that stencil needs no translation (it found no stencil path that depends on depth direction), the #136 fix at head `f2b4aa8b0f`, and that no text elsewhere still assumed a depth-only screen target or a resolve-mode swap. Its findings, each checked against the source before being accepted:

- **Far-plane rule.** The cap is 1000 today, so WarScene's request would have been clamped; and with the cap raised, LightEngine (`visibility` 2000) and TestNavigation (500) would change. The draft said LightEngine keeps 1000 m, which was wrong. PR-1b now states both consequences, and the owner has decided them.
- **Far-plane sources.** The draft said the configured distance overrides the `zPlanes` saved in the scene XML. At load it is the other way round, and four more places set or assume a far plane. PR-1b now lists them and routes them through one function.
- **Tree shadows.** One item said tree shadows stop at 500 m and another required them to reach the shadow distance. The work item now raises `treeVisibility` and the check matches it.
- **Caster thresholds.** Shadow casters are dropped by size per cascade index, so a fourth cascade would have removed shadows that exist today. PR-1b now re-tunes the thresholds and checks casters at fixed distances.
- **Near-camera sharpness.** The draft claimed 1500 m keeps today's sharpness; the first cascade would be about 9% coarser. The starting value is now 1350 m, which matches today.
- **Editor.** The draft placed the new field next to a cascade-count field that does not exist.
- **Smaller corrections.** Four cascades cost no VRAM (the targets are already sized for four); the SSAO blur threshold, the sky test, the infinite plane and the static shadow rebuild step also scale with the range; the water plane's edge is inside the far plane; the split tables hold for `splitLambda` 0.9, not the compiled default; the new stencil test needed a convention argument; OpenGL has no resolve mode and no capture path; the decision number may be taken; two line numbers were off.

Still open after the second review: which WarScene objects the caster thresholds affect depends on their sizes, which the reviewer did not measure; and whether a resolution change fires after player creation during a normal start-up was judged from the order of the source only. The stencil gate has no plan document, so its own content is unreviewed.
