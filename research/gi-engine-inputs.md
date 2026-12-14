# GI inputs in Divide: scene data, pass plumbing and GPU features (ticket #256)

Question: what scene data and GPU features can a global illumination (GI) system rely on in Divide, on both backends?

Sources: the engine checkout at branch `dvd/gi-research-non-raytraced` (head `c97e083`). Paths are repo-relative, with `file:line`. Shader paths are under `assets/shaders/glsl/`. GPU data comes from gpuinfo.org reports for AMD RDNA2, RDNA3 and RDNA4 on Windows (URLs in the GPU features table) and from the Vulkan spec where stated. No engine code was run. Everything below comes from reading the source and the reports.

Conventions that apply throughout: clip space is Y-up with zero-to-one depth, and lighting is linear HDR (decision 0016). Lights and the cluster grid are in view space for each stage and view (`common/lightInput.cmn`, `Source/Rendering/Renderer.cpp:180-300`). Up to `MAX_FRAMES_IN_FLIGHT = 3` frames are in flight (`Source/EngineConfig.h:419`).

## Data available today

Frame order for DISPLAY, from `RenderPassExecutor::doCustomPass` (`Source/Rendering/RenderPass/RenderPassExecutor.cpp:1813-2058`): cull, then the opaque depth/normal prepass and MSAA resolve, then Hi-Z construction and occlusion culling, then light clustering (`Renderer::prepareLighting`), then PostFX prepass (SSAO and SSR) and the previous-depth capture, then the alpha-tested pass, the main pass and OIT/transparency. Stage order is SHADOW, then REFLECTION and REFRACTION, then DISPLAY (`Source/Core/Kernel.cpp:1333-1337`). The sky-light command buffer, which includes the probe update queue, is flushed before all stages (`Source/Managers/RenderPassManager.cpp:234-428`).

| Resource | Producer | Format | Frame timing / lifetime | Path |
|---|---|---|---|---|
| Scene depth (+stencil) | DISPLAY prepass (opaque bin only) | D32F + S8, MSAA = `MSAASamples` | Current frame, before the main pass | `Source/Platform/Video/GFXDevice.cpp:762-830`, `RenderPassExecutor.cpp:1454-1475` |
| Hi-Z pyramid | `GFXDevice::constructHIZ` compute after the prepass | R32F, manual mips. The base level is dilated for culling | Current frame, rebuilt per stage that culls | `GFXDevice.cpp:956-1006`, `2932-3009` (dilation comment at `983`) |
| Previous depth | `storePreviousDepthHistory` (non-dilated `constructHIZ`) | R32F, 1 mip, per player | Holds the opaque prepass depth from the previous frame when read before capture. Captured after the PostFX prepass, so SSR sees the previous frame | `GFXDevice.cpp:984-997`, `2582-2587` |
| Normals + roughness | DISPLAY prepass (`prePass.frag:23-38`), MSAA-resolved to `NORMALS_RESOLVED` | RGBA16F: RG = packed **view-space** normal, B = roughness, A = 1 | Current frame. **Opaque only**: the alpha-tested pass (foliage) does not write normals | `GFXDevice.h:338-346`, `GFXDevice.cpp:829`, `RenderPassExecutor.cpp:1603-1650`, `1734-1764` |
| Velocity | Prepass, also written by the alpha-tested pass | RG16F | Current frame | `GFXDevice.cpp:762-830`, `fragmentatoms/output.frag` |
| "ALBEDO" slot | Main pass | RGBA16F, lit HDR colour. **Not a material albedo G-buffer** | Current frame. Reused as OIT accumulation | `GFXDevice.h:338-346`, `GFXDevice.cpp:1117-1141` |
| Previous-frame radiance `SCREEN_PREV` | PreRenderBatch blit before tonemapping, then mips | RGBA16F with mips, per player | **Survives** into the next frame. SSR already reads it | `GFXDevice.cpp:815`, `Source/Rendering/PostFX/PreRenderBatch.cpp:766-790`, `541-623` |
| SSAO | PostFX prepass (depth + normals) | R16F, full res (half-res option) | Current frame, before the main pass. PER_PASS 4 | `GFXDevice.cpp:917-951`, `PreRenderBatch.cpp:541-623` |
| SSR | PostFX prepass (previous radiance, depth, normals, previous depth) | RGBA16F | Current frame, before the main pass. PER_PASS 3, sampled in `IBL.frag` | `GFXDevice.cpp:917-951`, `RenderPassExecutor.cpp:1566-1601` |
| Directional CSM | SHADOW stage. Static cache plus dynamic objects, blit, layered blur | RG32F 2D array **moments (VSM/EVSM)**: 2 lights x 4 splits + 1 world-AO layer, manual mips | Every frame. Static cache persists | `Source/Rendering/Lighting/ShadowMapping/ShadowMap.cpp:303-430`, `CascadedShadowMapsGenerator.cpp:334-461`, `538-605` |
| Spot / point shadows | SHADOW stage | RG16F 2D array (6) / RG16F cube array (4), moments | Every frame | `ShadowMap.cpp:303-430`, `EngineConfig.h:522-527` |
| World AO (sky occlusion) | SHADOW stage custom top-down orthographic pass | Moments in CSM layer `WORLD_AO_LAYER_INDEX = 8`, read via `dvd_WorldAOVPMatrix` (Chebyshev) | Refreshed only when the scene graph `worldAORevision` changes. Excludes terrain, animated, vegetation and translucent nodes by default | `ShadowMap.h:100`, `CascadedShadowMapsGenerator.cpp:463-536`, `fragmentatoms/shadowMapping.frag:32-50`, `Source/ECS/Components/RenderingComponent.cpp:132` |
| No RSM (flux/normal from the light) | not produced | n/a | n/a | the shadow passes write moments only |
| Clustered lights | `Renderer::prepareLighting` compute, per stage and view | 16x8x24 view-space clusters. SSBOs: light block (PER_PASS 9), index list (10), grid (11, decal counts in `.w`), cluster AABBs (12), counts (13). Up to 4096 lights | Current frame, per stage. Positions are view space | `Source/Rendering/Renderer.cpp:180-300`, `common/lightInput.cmn`, `EngineConfig.h:540`, `557-559` |
| Light / shadow matrices | `LightPool::uploadLightData`, `patchShadowIndices` after recording | Per-light VP matrices, CSM splits, softness | Per stage and view | `Source/Rendering/Lighting/Headers/LightPool.h:70-115` |
| Environment probes (radiance) | REFLECTION stage: 6 `doCustomPass` faces per probe via `generateCubeMap` | Capture `ReflectionEnvMap` cube array (6 local + 1 sky). **Colour uses the default descriptor = RGBA8 UNORM**, so captured HDR above 1.0 clamps | At most `MAX_REFLECTIVE_PROBES_PER_PASS = 6` per pass. Update types ALWAYS or ON_DIRTY. Persists across frames | `Source/Scenes/SceneEnvironmentProbePool.cpp:111-135`, `TextureDescriptor.h:73-76`, `GFXDevice.cpp:1913-1986`, `EnvironmentProbeComponent.cpp:175-230` |
| Prefiltered + irradiance probes | Compute: mip, prefilter, irradiance. One stage per frame from a queue | RGBA16F cube arrays. Irradiance 32x32 per face. BRDF LUT 128x128 RG16F | Persist. Several frames of latency per refresh | `SceneEnvironmentProbePool.cpp:32-33`, `138-158`, `326-461`, `472-635` |
| Probe assignment | `RenderingComponent::updateNearestProbes` | One probe index per node (`NodeMaterialData.data.w`) | Lags one frame by design | `RenderingComponent.cpp:1074-1118`, `fragmentatoms/IBL.frag:169-192` |
| Ambient fallback | `IBL.frag` | Flat `dvd_AmbientColour` wherever `getWorldAO() < 1` | The comment says GI should replace it | `IBL.frag:144-192` |
| Node transforms + bounds | `RenderPassExecutor` ring SSBO (PER_BATCH 3) | `NodeTransformData`: transform, **prevTransform**, bounding sphere | Per frame in flight. **Only nodes visible to that pass** | `RenderPassExecutor.cpp:389-521`, `common/nodeDataDefinition.cmn:27` |
| Materials | Ring SSBO (PER_BATCH 5) | 80-byte `NodeMaterialData`. The struct is declared **only under `FRAG_SHADER`** | Visible-only. Slots expire after 6 frames | `nodeDataDefinition.cmn:52-101`, `RenderPassExecutor.h:220`, `EngineConfig.h:463` |
| Material textures | PER_DRAW bindings 0-11 | `sampler2DArray` per draw. **No bindless or descriptor-indexed table** | Per draw only | `common/nodeBufferedInput.cmn:51-92` |
| Mesh geometry | Per-mesh `VertexBuffer` | Packed vertex with position, normal, tangent, UVs, weights. CPU copy only with `_keepCPUData` | Persistent. **Not readable from compute on Vulkan**: VERTEX/INDEX buffers lack `STORAGE_BUFFER` usage | `Source/Platform/Video/Buffers/VertexBuffer/VertexBuffer.cpp:498`, `533`, `Source/Platform/Video/RenderBackend/Vulkan/Buffers/vkBufferImpl.cpp:99-108` vs `122-135` |
| Terrain heightmap | Terrain load | R16F 2D array, clamp-to-border linear sampler. Tessellated patches. CPU vertices kept for physics | Persistent | `Source/Environment/Terrain/Terrain.cpp:451-470`, `641-663` |
| Vegetation instances | Vegetation per chunk | Static source SSBOs (`Tree_data`, `Grass_data`: position+scale, orientation, data). Per-view compacted draw buffers + visible counts from cull compute | Persistent sources. Draw buffers per view | `Source/Environment/Vegetation/Vegetation.cpp:505-548`, `common/vegetationData.cmn` |
| Sky | `Sky.cpp` | `sampler3D` noise. Sky probe captured with dynamic, static and translucent nodes masked | Sky probe refreshes through the queue | `Source/Environment/Sky/Sky.cpp:352`, `SceneEnvironmentProbePool.cpp:326-461` |

Previous-frame data that survives: `SCREEN_PREV` (HDR radiance + mips), `PREVIOUS_DEPTH`, `prevTransform` per node, velocity, probe cube arrays and static shadow caches. Not kept: previous normals, previous Hi-Z, previous light clusters and any GI history.

## New passes

**Stages and passes.** `RenderStage` is DISPLAY, REFLECTION, REFRACTION, NODE_PREVIEW or SHADOW (`Source/Platform/Video/Headers/RenderAPIEnums.h:243-250`). `RenderStagePass` is `{_stage, _passType, _index, _variant, _pass}`. `TotalPassCountForStage` already reserves extra slots, such as the world-AO pass in SHADOW and the probe faces plus the sky light in REFLECTION (`RenderStagePass.h:41-143`). Stage dependencies are declared in `Kernel.cpp:1333-1337` and scheduled by `RenderStageSchedule` (`Source/Managers/Headers/RenderStageSchedule.h`). Recording dependencies are separate from GPU submission order (decision 0018). A new GI stage such as "after SHADOW, before DISPLAY" means a new enum value. About 25 files size arrays or switch on `RenderStage::COUNT`, so it is not free. The cheaper route is to add passes inside SHADOW or REFLECTION, as world AO and probes already do.

**Precedents to copy:**

| Need | Precedent | Path |
|---|---|---|
| Rasterise the scene from a custom camera with its own cull flags and a static cache refreshed on a revision | World AO pass | `CascadedShadowMapsGenerator.cpp:463-536`, `RenderPassCuller.h:55-70` (`CullOptions`), `Source/Managers/ProjectManager.cpp:1279-1308` |
| Probe capture (6 faces into a cube-array layer) | `GFXDevice::generateCubeMap`, used by environment probes | `GFXDevice.cpp:1913-1986`, `EnvironmentProbeComponent.cpp:175-230` |
| Parallel recording of many small views | `ViewBatch` lanes (SHADOW, REFLECTION, REFRACTION) | `RenderPassManager.cpp:430-463`, `581-687` |
| Compute with storage-image writes and layout barriers | Probe prefilter/irradiance, BRDF LUT, Hi-Z | `SceneEnvironmentProbePool.cpp:472-635`, `GFXDevice.cpp:2932-3009` |
| Compute with buffer atomics + counters | Light cull, Hi-Z occlusion cull, vegetation cull, luminance | `Renderer.cpp:180-300`, `GFXDevice.cpp:3011-3125` |
| Screen-space pass before the main pass, consumed by the forward shader | SSAO/SSR PostFX prepass operators (PER_PASS 3/4) | `PreRenderBatch.cpp:541-623`, `RenderPassExecutor.cpp:1566-1601` |
| Layered rendering | CSM blur geometry shader with `invocations` + `gl_Layer` | `blur.glsl:8`, `65-80`, `CascadedShadowMapsGenerator.cpp:538-605` |
| Rendering into a 3D texture slice | Both backends accept `TEXTURE_3D` attachments with depth-slice selection | `glFramebuffer.cpp:80-110`, `vkRenderTarget.cpp:700-720` |

**How compute and barriers are expressed.** Commands are backend-neutral. `DispatchShaderTaskCommand { uint3 _workGroupSize }` is direct only. There is **no indirect dispatch command** (`Commands.inl:190-197`, `CommandTypes.h:40-70`). `MemoryBarrierCommand { BufferLocks, TextureLayoutChanges }` carries explicit `ImageUsage` transitions (`SHADER_READ`, `SHADER_WRITE`, `SHADER_READ_WRITE`, `RT_*`, `RenderAPIEnums.h:124-136`).

- GL maps them to `glDispatchCompute` and `glMemoryBarrier` masks plus `glTextureBarrier` (`GLWrapper.cpp:1805-1960`).
- Vulkan maps them to `vkCmdDispatch` and sync2 barriers. The transitions **hard-code `COMPUTE_SHADER` as the writer and reader stage** for `SHADER_WRITE` (`vkTexture.cpp:1754-1835`), and so do the GPU-write buffer barriers (`VKWrapper.cpp` around 3990-4080).
- The shader header turns `COMP_ONLY_W`/`COMP_ONLY_RW` resources read-only in every non-compute stage (`ShaderProgram.cpp:1021-1043`).

So in practice **storage writes are compute-only today**. Fragment-shader writes, as in raster voxelisation, need a new access macro, `FRAGMENT_SHADER` barrier stages and Vulkan `fragmentStoresAndAtomics`. That feature is not enabled (`vkDevice.cpp:181-240`).

Other plumbing limits:
- No attachment-less render pass. Raster voxelisation needs a dummy colour target at voxel resolution.
- No async compute. Vulkan creates COMPUTE and TRANSFER queues (`vkDevice.cpp:515-561`), but every submission goes to GRAPHICS.
- 3D textures can be sampled (`Sky.cpp:352`) and created on Vulkan (`vkTexture.cpp:420-445`), but no shader uses a 3D storage image or `imageAtomic*` yet.

## GPU features

The OpenGL column is AMD's Windows driver. RDNA2 = RX 6700 XT, RDNA3 = RX 7900 XTX, RDNA4 = RX 9070 / 9070 XT. "Not enabled" means the device supports it but `vkDevice.cpp:181-240` does not turn it on.

| Feature | Vulkan 1.4 (AMD RDNA2-4) | OpenGL 4.6 on AMD | Engine uses today? | Source |
|---|---|---|---|---|
| 3D storage images, R32 integer image atomics | Core. All three report `shaderStorageImageExtendedFormats` (the spec says enabling it has no practical effect). R32_UINT/SINT image atomics are in the required-format table (spec, not re-fetched) | Core 4.2+ image load/store incl. `image3D`. `imageAtomic*` on r32ui/r32i, `imageAtomicExchange` on r32f. Max 3D size 8192. 48 image units, 32 fragment image uniforms | Sampled 3D only. Storage images are 2D or cube arrays. No image atomics | vk [54068](https://vulkan.gpuinfo.org/displayreport.php?id=54068), [53481](https://vulkan.gpuinfo.org/displayreport.php?id=53481), [41465](https://vulkan.gpuinfo.org/displayreport.php?id=41465); gl [17603](https://opengl.gpuinfo.org/displayreport.php?id=17603), [17675](https://opengl.gpuinfo.org/displayreport.php?id=17675); [VK features](https://docs.vulkan.org/spec/latest/chapters/features.html) |
| Fragment stores and atomics | `fragmentStoresAndAtomics` and `vertexPipelineStoresAndAtomics` supported. **Not enabled** | Core | No (compute-only macros) | as above; `ShaderProgram.cpp:1021-1043` |
| Conservative rasterisation | `VK_EXT_conservative_rasterization` on all three (overestimate; `primitiveOverestimationSize` 0; no fully-covered input). **Not enabled** | **None**: no NV, INTEL or AMD conservative raster extension | No | vk reports; gl reports |
| Sparse 3D textures | `sparseResidencyImage3D` on all three (RDNA4 has the standard 3D block shape). Not enabled | `GL_ARB_sparse_texture` (3D up to 8192). **No `ARB_sparse_texture2`**, so shaders cannot query residency | No | vk and gl reports |
| Subgroups | Core 1.1: basic, vote, arithmetic, ballot, shuffle, relative, clustered and quad in all stages. Wave 64 with size control (32-64) | `GL_KHR_shader_subgroup` on AMD Windows drivers since about 22.11 (355 AMD reports). Also `ARB_shader_ballot`, `ARB_shader_group_vote` | No | vk reports; gl [17603](https://opengl.gpuinfo.org/displayreport.php?id=17603); `opengl.gpuinfo.org` extension query |
| Float atomics | **Varies by generation.** Add: RDNA4 buffer+image; RDNA3 buffer only; RDNA2 none. Min/max: RDNA2 buffer+image, RDNA3 buffer only, RDNA4 buffer+image. FP16 atomic add: none | **None** (no `NV_shader_atomic_float*`) | No | vk [54068](https://vulkan.gpuinfo.org/displayreport.php?id=54068), [53481](https://vulkan.gpuinfo.org/displayreport.php?id=53481), [41465](https://vulkan.gpuinfo.org/displayreport.php?id=41465) |
| 64-bit atomics | Buffer + image int64 atomics | `NV_shader_atomic_int64` (buffer/shared only), `ARB_gpu_shader_int64` | No | vk and gl reports |
| Async compute | A dedicated compute+transfer+sparse queue family exists | Not exposed | Queues created, **never submitted to** | vk [54068](https://vulkan.gpuinfo.org/displayreport.php?id=54068); `vkDevice.cpp:515-561` |
| Indirect dispatch | Core `vkCmdDispatchIndirect`. `drawIndirectCount` supported | Core 4.3 `glDispatchComputeIndirect`. `ARB_indirect_parameters` | **No command for it** (indirect draws only) | spec; `Commands.inl:190-197` |
| Layered rendering | Geometry-shader layer (enabled). `shaderOutputLayer` supported but not enabled. `multiview` supported | Geometry-shader `gl_Layer` (core). `ARB_shader_viewport_layer_array` and `AMD_vertex_shader_layer` (layer from the vertex shader) | Geometry-shader layering in CSM blur | vk and gl reports; `blur.glsl:65-80` |
| 16-bit storage / arithmetic | `storageBuffer16BitAccess`, `shaderFloat16`, `shaderInt16` supported. Not enabled | `AMD_gpu_shader_half_float`, `AMD_gpu_shader_int16` | No (16F formats only) | vk and gl reports |
| Bindless / descriptor indexing | Descriptor indexing features **enabled** but unused by materials | `ARB_bindless_texture` present on AMD Windows (not core) | No: textures bound per draw | `vkDevice.cpp:181-240`; gl reports; `nodeBufferedInput.cmn:51-92` |
| SPIR-V on GL | n/a | `ARB_gl_spirv` present. The engine probes support levels | GLSL source path | `glShader.h:48-56` |

## Gaps

Ordered by how many of the six GI families they block. "Constrains" means a workaround exists at some cost.

1. **No scene representation reachable from compute.**
   - Vulkan vertex and index buffers cannot be bound as storage (`vkBufferImpl.cpp:99-108`).
   - Transforms and materials cover only the nodes visible to the current pass, and materials expire after 6 frames.
   - `NodeMaterialData` exists only in fragment shaders.
   - Textures are bound per draw with no bindless table.
   - Blocks **SDF** and **world-space radiance cascades** outright. It also blocks the compute path for **voxel** GI and any relit probe or surface cache (**probe grid**). 4 families. The raster paths avoid it, and GL buffers are untyped, so the gap is mostly in the abstraction and on Vulkan.
2. **Storage writes are compute-only by construction.** The `COMP_ONLY` macros, the compute-stage barriers in Vulkan, `fragmentStoresAndAtomics` being off and the missing attachment-less pass together block raster voxelisation (**voxel**) and splat injection (**LPV**). 2 families. The compute alternatives depend on gap 1.
3. **Probe pipeline limits.**
   - Capture is RGBA8, so HDR clamps (`SceneEnvironmentProbePool.cpp:111-135`).
   - Each probe costs 6 full cull-and-record passes, with at most 6 probes per pass.
   - Each node gets one probe and no blending.
   - The probe queue advances one stage per frame.
   - No depth or visibility moments are stored.
   - Constrains **probe grid** heavily and feeds the irradiance cache that **voxel** and **SDF** GI would also use. 1 family blocked at scale, 3 affected.
4. **No indirect dispatch command.** This affects incremental clipmap, brick and probe updates in **voxel**, **SDF**, **probe grid**, **LPV** and **radiance cascades**. 5 families constrained, none blocked: a fixed dispatch with early-out works.
5. **No reflective shadow map.** Shadow passes write moments only. Blocks **LPV** injection and any RSM-based bounce. Voxel GI can inject direct light by sampling the existing moment maps.
6. **Feature parity holes on GL with AMD.**
   - No conservative raster (**voxel** needs geometry-shader triangle expansion or MSAA).
   - No float atomics (**voxel** and **LPV** fall back to `imageAtomicCompSwap` loops on r32ui, and Vulkan on RDNA2/3 needs the same for images).
   - No sparse residency queries (sparse **voxel** and **SDF**).
   - No async compute anywhere on GL.
   - **Screen-space** and **radiance cascades** lose nothing on GL.
7. **Screen-space inputs are incomplete.**
   - Normals miss alpha-tested foliage.
   - Hi-Z mip 0 is dilated, and `PREVIOUS_DEPTH` has no mips, so a ray-march pyramid is needed.
   - No GI history buffers.
   - Constrains **screen-space** and **screen-space radiance cascades**. A material albedo G-buffer is not needed: forward shading applies indirect light in the main pass, as SSR already does.
8. **Vulkan features available but not enabled:** conservative raster, fragment and vertex stores, `shaderOutputLayer`, float atomics, 16-bit storage and sparse 3D. Enabling them is cheap, but each needs a GL fallback.

What each GI family loses on GL 4.6 with AMD:
- **Voxel:** no conservative raster and no float atomics. Use geometry-shader expansion and compare-and-swap averaging.
- **SDF:** nothing. Positive-float `atomicMin` on r32ui works.
- **Probe grid by raster capture:** nothing. Layered capture works through `AMD_vertex_shader_layer` or the geometry shader.
- **Screen-space:** nothing.
- **LPV:** no float atomics. Use additive blending into 3D slices or gather in compute.
- **Radiance cascades:** nothing.
- **All families:** no async compute and no sparse residency queries.

Incidental findings, not GI blockers:
- The GL backend probes `GL_EXT_mesh_shader` but dispatches `glDrawMeshTasksNV` (`GLWrapper.cpp:562` vs `1822`). `EXT_mesh_shader` is missing on the RX 6700 XT GL report, while `NV_mesh_shader` is present on both reports.
- Probe captures store HDR into RGBA8 UNORM, which clamps (table above).

## Answer

- **Reliable today on both backends:**
  - Current-frame depth (D32F) and a dilated R32F Hi-Z.
  - View-space normals + roughness (RGBA16F, opaque prepass only) and RG16F velocity.
  - Last frame's HDR radiance with mips (`SCREEN_PREV`) and depth (`PREVIOUS_DEPTH`).
  - SSAO and SSR before the main pass.
  - CSM, spot and point shadows as moment maps, plus a top-down world-AO moment layer.
  - View-space clustered lights.
  - 6 local + 1 sky probes (RGBA16F prefiltered/irradiance; capture is RGBA8, one probe per node).
  - The R16F terrain heightmap and static vegetation instance SSBOs.
  - No material albedo buffer, which forward shading does not need. No reflective shadow map.
- **Plumbing:**
  - Compute dispatch with explicit layout barriers is portable.
  - Probe capture (`generateCubeMap`), world-AO style custom passes, `ViewBatch` and SHADOW/REFLECTION pass slots are the precedents for new passes.
  - Missing: indirect dispatch, fragment-stage storage writes (compute-only macros and Vulkan barriers), attachment-less passes and async compute.
- **Main gap:** no scene geometry or material data reachable from compute. Vulkan vertex buffers are not storage, data covers visible nodes only, and textures are bound per draw. This blocks SDF and world-space radiance cascades and forces raster paths for voxels and probes.
- **Hardware:**
  - AMD Vulkan has conservative raster, fragment atomics, sparse 3D, subgroups, async compute and 16-bit types, none of them enabled. Float image add exists only on RDNA4.
  - AMD GL has subgroups and layer-from-vertex but no conservative raster, float atomics or sparse residency queries.
  - Screen-space GI, SDF, raster-captured probe grids and radiance cascades lose nothing on GL. Voxel and LPV need compare-and-swap or geometry-shader workarounds.
