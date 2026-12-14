# GI libraries for Vulkan + OpenGL without hardware ray tracing (issue #254)

Research date: 2026-12-14. The research used primary sources: official repositories, licence files, SDK docs, release notes, shader source and vendor talks. The search covered libraries and SDKs plus separable GI modules from permissive open-source engines. Bespoke techniques belong to a separate ticket.

Relevant engine facts: Divide's shaders are a single GLSL tree (`assets/shaders/glsl`) used by both backends. The OpenGL backend compiles GLSL and can optionally consume SPIR-V through `GL_ARB_gl_spirv` (`Source/Platform/Video/RenderBackend/OpenGL/Shaders/Headers/glShader.h`). The Forward+ prepass already writes normals and velocity (`Source/Rendering/RenderPass/RenderPass.cpp`). Vendored code must be MIT-compatible with recorded provenance (`docs/dependencies.md`); Apache-2.0 is already accepted (CTRE).

## Summary table

| Candidate | Licence | Backends today | Non-RT? | Maintenance (latest) | Tier / fit |
|---|---|---|---|---|---|
| **AMD FidelityFX Brixelizer GI 1.0.1** (FidelityFX SDK v1.1.4) | MIT | D3D12, Vulkan (Vulkan shaders are GLSL) | Yes, compute SDF tracing | Frozen: last update in SDK v1.1.4 (2025-05-08); removed from SDK 2.x | **Tier 2, best**. Library form, AMD-tuned, published costs. GL backend must be written. |
| **Ogre-Next VCT + IFD (+ CIVCT)** | MIT | OpenGL 3+/4.x, Vulkan, D3D11, Metal (one GLSL source for GL and Vulkan) | Yes, voxel cone tracing | Engine active (v3.0.0 2024-10-15, master 2026-12); VCT code mostly untouched since 2022; CIVCT "alpha" | **Tier 1, only candidate, conditional**. It is an engine module, not a library. |
| Godot SDFGI (HDDAGI PR) | MIT | Vulkan, D3D12, Metal through RenderingDevice (GLSL 450). No GL path in Godot. | Yes, SDF + probes | Godot 4.8-stable (2026-12-10). HDDAGI PR #86267 open since 2023-12. | Tier 2, runner-up. Best match to the lighting model, but heavy to lift. |
| Wicked Engine DDGI / Surfel GI (software BVH), VXGI | MIT | D3D12, Vulkan (HLSL) | DDGI/Surfel: compute BVH fallback. VXGI: yes. | Active (v0.72.156, 2026-12-02) | Tier 2, weak. HLSL, bindless-coupled engine module. |
| Atlas Engine DDGI (software BVH) | MIT | Vulkan (GLSL) | Yes, compute BVH fallback | Active hobby engine (push 2026-11-25; release 0.2.0 2024-09) | Tier 2, weak. Toy engine, no published costs. |
| NVIDIA RTXGI-DDGI v1.3.7 | NVIDIA RTX SDKs License | D3D12, Vulkan | No (requires DXR/VK RT) | Dormant (2023-05) | **Excluded** by licence and RT. |
| NVIDIA RTXGI 2.x (NRC, SHaRC) | NVIDIA RTX SDKs License | D3D12, Vulkan | No (path-tracing caches) | Active (v2.9.0, 2026-11-12) | Excluded |
| NVIDIA VXGI | GameWorks EULA (object code only) | D3D11 (0.9 docs) | Yes | Abandoned (2.0 announced 2018) | Excluded |
| AMD GI-1.0/1.2 (Capsaicin) | MIT | D3D12 Ultimate only | No (DXR) | Active (v1.3, 2025-11-20) | Excluded (RT) |
| AMD FSR Radiance Caching (preview) | Signed DLL in FSR SDK | D3D12, RDNA 4 | Path-tracing companion | Preview 0.9 | Excluded |
| O3DE Diffuse Probe Grid | Apache-2.0 OR MIT | D3D12, Vulkan, Metal | Real-time mode needs RT; baked mode needs an RT bake | Active | Excluded |
| Flax Engine DDGI (Global SDF + Surface Atlas) | Flax EULA, 4% royalty | Vulkan, D3D11/12 | Yes, software SDF tracing | Active | Excluded by licence |
| Godot VoxelGI | MIT | Forward+ only | Yes | Active | Excluded (manual bake) |
| GitHub demos (compix VCT, Friduric VCT, LPV, radiance cascades 3D) | MIT/GPL/none | OpenGL or WebGL | Yes | Mostly dormant | Not libraries |

## Brixelizer GI (AMD FidelityFX SDK v1.1.4), best tier-2 candidate

**What it is.** Brixelizer builds sparse distance fields from triangles in compute, then GI traces them. AMD describes Brixelizer GI as "a compute-based real-time dynamic global illumination solution built upon the sparse distance fields" and "a simplified implementation of AMD GI-1.0". It is "Implemented in compute without hardware-accelerated ray-tracing" ([product page](https://gpuopen.com/fidelityfx-brixelizer/)). The algorithm places 8x8 octahedral screen probes on visible depth, traces them through the SDF and feeds world-space SH radiance and irradiance caches. AMD notes that screen probes "sidestep" probe light leaking ([GDC 2024 deck](https://gpuopen.com/gdc-presentations/2024/GDC2024_GI_with_AMD_FidelityFX_Brixelizer.pdf), slides 16–18).

**Licence.** MIT ([LICENSE.txt at v1.1.4](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v1.1.4/LICENSE.txt)). The GDC deck says "Fully open-source via the MIT license". It fits vendoring with provenance.

**Maintenance.** Brixelizer GI shipped in SDK v1.1.0 (2024-07-09). The last update was 1.0.1 in v1.1.4 (2025-05-08) ([release notes](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/releases/tag/v1.1.4)). SDK v2.0.0 (2025-08-20) and later "FSR SDK" releases (latest v2.4.0, 2026-10-28) ship only upscalers, frame generation, denoisers and radiance caching. The `main` tree contains no Brixelizer source, only a sample image. Treat it as a frozen drop pinned to tag `v1.1.4`.

**Backends, shaders and hardware.**
- D3D12 needs HLSL `CS_6_6` ([Brixelizer docs](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/brixelizer/)).
- The Vulkan backend compiles **GLSL** entry points with `glslang --target-env vulkan1.2` (`sdk/src/backends/vk/shaders/brixelizer*/*.glsl`, `CMakeShadersBrixelizerGI.txt`). Those shaders use `GL_EXT_samplerless_texture_functions`, `GL_EXT_nonuniform_qualifier`, `GL_KHR_shader_subgroup_arithmetic` and `GL_KHR_shader_subgroup_ballot`.
- The GLSL resource callbacks index descriptor arrays non-uniformly: `r_vertex_buffers[nonuniformEXT(bufferIdx)]` and `r_cascade_brick_maps[nonuniformEXT(cascadeID)]`, with up to 24 cascades (`ffx_brixelizer_callbacks_glsl.h`, `ffx_brixelizergi_callbacks_glsl.h`, `FFX_BRIXELIZER_MAX_CASCADES 24`).
- Hardware: "Requires AMD GCN architecture-class GPUs and above". The deck reports results on AMD and NVIDIA.

**Integration surface.**
- **Scene data.**
  - Each instance supplies a world AABB, a 3x4 transform, a registered vertex and index buffer (`ffxBrixelizerRegisterBuffers`) and a static or dynamic flag.
  - Static instances persist. Changes to static geometry require invalidation jobs.
  - Dynamic instances are discarded after one frame, and dynamic cascades triple the cascade resources ([Brixelizer docs](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/brixelizer/)).
  - Divide's rule that moving objects do not contribute means only static cascades are needed.
- **GI inputs.**
  - Depth and history depth, normals and history normals, roughness, motion vectors and a blue-noise texture.
  - An environment map, which provides sky lighting for missed rays, and the previous frame's lit output, which provides multi-bounce.
  - Current and previous view and projection matrices.
  - `FFX_BRIXELIZER_GI_FLAG_DEPTH_INVERTED` supports reverse-Z ([Brixelizer GI docs](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/brixelizer-gi/); `ffx_brixelizergi.h`).
- **Outputs.** App-owned `RGBA16_FLOAT` diffuse and specular textures at display size, composited "the same way you would do with Image based lighting". `FFX_BRIXELIZER_GI_FLAG_DISABLE_SPECULAR` gives diffuse-only output. Internal resolution can be 100%, 75%, 50% or 25%.
- **Resource ownership.** The app creates the SDF atlas (512³ `R8_UNORM`, so 128 MiB, a compile-time constant `FFX_BRIXELIZER_STATIC_CONFIG_SDF_ATLAS_SIZE`), the brick AABBs, the per-cascade AABB trees, the brick maps and the scratch buffer. The GI context creates and owns its internal caches through the backend.
- **Synchronisation and submission.** Effects call a backend `FfxInterface` of about 20 callbacks: create, register and destroy resources, create pipelines, `fpScheduleGpuJob` and `fpExecuteGpuJobs` (`ffx_interface.h`). Jobs are recorded into the app's command list, and the app submits. Brixelizer statistics are read back "with a delay". **An OpenGL port means implementing this interface over GL, using the 4,692-line Vulkan backend (`ffx_vk.cpp`) as reference, and porting the GLSL.**

**Published costs.**
- GPU time at the default 0.5x internal scale, tested on SDK-era drivers ([GDC 2024 deck](https://gpuopen.com/gdc-presentations/2024/GDC2024_GI_with_AMD_FidelityFX_Brixelizer.pdf), slide 54):
  - RX 7900 XTX at 4K: about 2 ms
  - RTX 4080 at 4K: about 2.2 ms
  - **RX 7600 XT at 1080p: about 1.7 ms**
- Brixelizer memory (slide 55): 16 MB of internal buffers, the 128 MB SDF atlas, 1 MB per cascade and a scene-dependent scratch buffer.
- Brixelizer GI memory by internal scale. The rows are read from the PDF text layout:

  | Resolution | 0.5x | 0.75x | 1x |
  |---|---|---|---|
  | 1080p | ~110 MB | ~150 MB | ~200 MB |
  | 1440p | ~130 MB | ~200 MB | ~270 MB |
  | 4K | ~200 MB | ~320 MB | ~500 MB |

- No 9070 XT or integrated-GPU numbers are published.

**Shortfalls against the constraints.**
- **Off-screen light is missed.** The radiance cache is "filled using screen space information". Surfaces "must be in view before bounced lighting can take on its colour", and changes "take effect only when they are in view" (slide 56). In interiors, a light or a lit wall behind the camera does not bounce until it is seen. Point and spot lights, including their shadows, enter only through the lit frame.
- **Foliage is unsupported.** "Currently, Brixelizer GI does not support foliage" (alpha-clipped geometry) ([GPUOpen, 2024-07](https://gpuopen.com/learn/brix-foliage-gi)). Tree canopies would not occlude sky light.
- **Small detail is lost** (slide 56).
- **Low tier fails on memory.** The 128 MB atlas alone uses the whole 128 MB budget. A smaller atlas requires editing a compile-time constant, which shrinks brick capacity; this is untested.
- **The baked-sun snapshot is awkward.** The world cache is sparse per-brick SH tied to the SDF brick layout, so an Off-tier snapshot needs a custom export.
- **No upstream fixes.** The library is frozen.
- **GL port work.** Replace the Vulkan-only GLSL features: samplerless fetches become `texelFetch`. Flatten the non-uniformly indexed buffer arrays (24 cascade buffers and the per-mesh vertex and index buffers) into single buffers with offsets, because GL 4.6 core has no non-uniform descriptor indexing or descriptor-indexing SPIR-V. Confirm `GL_KHR_shader_subgroup` on AMD's GL driver, or replace subgroup reductions with shared-memory reductions. Support was **unverified**.
- **Meets.** Medium (≤2 ms, ≤512 MB at 1440p) and High look plausible from the 7600 XT and 7900 XTX figures but need measurement on the 9070 XT. Sky visibility, multi-bounce, dynamic sun and lights, and no bake all match.

## Ogre-Next VCT + IFD (+ CIVCT), only tier-1 candidate (conditional)

**What it is.** Ogre-Next implements voxel cone tracing and an "Irradiance Field with Depth (IFD)... inspired on DDGI" that is generated from VCT voxels or from rasterisation. Cascaded Image VCT (CIVCT) voxelises each mesh once and stitches cascades around the camera ([GI methods](https://ogrecave.github.io/ogre-next/api/latest/_gi_methods.html), [IVCT](https://ogrecave.github.io/ogre-next/api/latest/_image_voxel_cone_tracing.html)).

**Licence.** MIT (`COPYING`: "OGRE (www.ogre3d.org) is made available under the MIT License") ([repo](https://github.com/OGRECave/ogre-next)).

**Maintenance.** v3.0.0 shipped 2024-10-15. Master is active (pushed 2026-12-12), but the last functional VCT commits date from 2022 (`VctCascadedVoxelizer::popCascade`). The manual still says: "Currently CIVCT is in alpha state" ([GiMethods.md](https://github.com/OGRECave/ogre-next/blob/master/Docs/src/manual/Rendering/GiMethods.md)).

**Backends and shaders.** One GLSL source per pass serves both Ogre's OpenGL and Vulkan render systems through `vulkan(...)` and `vulkan_layout(...)` macros (`Samples/Media/VCT/LightInjection_cs.glsl`). HLSL and Metal variants also exist. VCT and IFD "Requires DX11/GL4 level hardware". CIVCT status, quoted from the manual:
- "Vulkan works great, but on low VRAM GPUs you may run out of VRAM ... Specially with e.g. 4 cascades"
- "OpenGL works, same issues as Vulkan. But needs a few workarounds and may run into issues due to the 32 texture unit limit. Also the way OGL calculates mipmaps makes the GI darker"

**Integration surface.**
- **Inputs.** The voxelisers consume Ogre meshes and materials (albedo, normal, emissive). Light injection ray-marches the voxels for shadows and does not use shadow maps (`LightInjection_piece_cs.any`). Bounces are injected separately (`LightVctBounceInject`).
- **Outputs.** The result is sampled inside Ogre's PBS material shaders, which in Divide would mean edits to the Forward+ shaders.
- **Ownership and submission.** Ogre's `TextureGpuManager`, `HlmsComputeJob` and compositor own all resources and submission (`Components/Hlms/Pbs/{include,src}/{Vct,IrradianceField}`). **Only the shaders and algorithms can be lifted. The host side must be rewritten against Divide's RHI.**

**Published costs.**
- Classic VCT voxelisation: "10k triangles can take 10ms to voxelize on a Radeon RX 6800 XT". CIVCT aims to be "10x to 100x" faster.
- CIVCT per-mesh voxels: 2–3 MB of VRAM and disk at 64³, or 0.5–0.75 MB at 64×32×32, for each mesh and material combination ([Ogre blog, 2021-10-25](https://www.ogre3d.org/2021/10/25/upcoming-global-illumination-improvements-in-ogre-next)).
- VCT needs "Massive amounts of VRAM". IFD has "Very good performance" that does not vary with view.
- **No frame-time figures are published.**

**Shortfalls against the constraints.**
- It is not a library, so the lift cost is high.
- Camera-following coverage (~64 m) depends on CIVCT, which is alpha. Classic VCT and IFD cover a fixed volume.
- "Light leaking is still a problem, but less so than other techniques". IFD adds depth to fight leaks.
- VRAM rules out the Low tier.
- No budget evidence exists.
- **Meets.** Automatic per-asset precomputation is acceptable, which suits CIVCT's per-mesh voxelisation "offline ... (or during load time)". Dynamic lights are supported ("small performance cost"), only static objects bounce light, and multi-bounce is available.

## Godot SDFGI (and the HDDAGI pull request), tier-2 runner-up

**Fit.** SDFGI is fully runtime with no bake. Static meshes contribute and dynamic objects only receive ("Dynamic (not supported with SDFGI)"). Dynamic lights are supported, sky is sampled and bounce feedback provides multiple bounces. Light visibility is ray-marched through the SDF (`sdfgi_direct_light.glsl`), so it does not depend on screen space, unlike Brixelizer. "Use Occlusion" reduces leaks at extra cost. "SDFGI is only supported when using the Forward+ renderer" ([docs](https://docs.godotengine.org/en/stable/tutorials/3d/global_illumination/using_sdfgi.html)).

**Licence and maintenance.** MIT. Godot 4.8-stable was released 2026-12-10. HDDAGI, the proposed replacement, is still an open PR ([#86267](https://github.com/godotengine/godot/pull/86267), opened 2023-12-17, updated 2026-02-17).

**Shaders and backends.** GLSL 450 with Vulkan-style sets, bindings and separate samplers, running on RenderingDevice (Vulkan, D3D12, Metal). Godot's own GL "Compatibility" renderer does not support it. The source is about 3,000 lines of shaders (`servers/rendering/renderer_rd/shaders/environment/{gi,sdfgi_*}.glsl`) plus 4,331 lines of `gi.cpp`, which is shared with VoxelGI.

**Integration surface.** The engine must rasterise static geometry into each cascade region (`RendererSceneRenderRD::_render_sdfgi`, albedo, emission and facing), provide lights and sky, and supply the normal-roughness, depth and velocity buffers. Outputs are ambient and reflection buffers. The cascades are 128³ (`cascade_size = 128`), up to 8 of them, each with a 17³ probe grid. Godot's RenderingDevice owns all resources.

**Published costs.** Godot's maintainer reports 2.43 ms on a GTX 1650 for SDFGI's light update and probe tracing alone, with a static camera; HDDAGI takes 0.93 ms. He also reports that SDFGI "drops frames very significantly when moving" because it regenerates the cascade with a jump flood (PR #86267). Godot's docs call SDFGI "one of the most demanding global illumination techniques in Godot". No memory figures are published.

**Shortfalls.** The module is deeply coupled to Godot's renderer, so lifting it is a port of both host code and shaders. Camera motion causes frame spikes. There are leaks and SH colour issues, which HDDAGI addresses but which remain unmerged. No published budget numbers exist.

## Wicked Engine (DDGI, Surfel GI, VXGI) and Atlas Engine DDGI, weak tier-2 options

**Wicked Engine** ([repo](https://github.com/turanszkij/WickedEngine), MIT, D3D12 and Vulkan, HLSL compiled to DXIL or SPIR-V).
- Its docs list DDGI and Surfel GI among the effects that "fall back to software ray tracing implementation using compute resources" when hardware RT is unavailable. The fallback uses `wiGPUBVH`, a compute-built scene BVH ([docs](https://github.com/turanszkij/WickedEngine/blob/master/Content/Documentation/WickedEngine-Documentation.md)). `ddgi_raytraceCS.hlsl` calls `TraceRay_Closest`, whose non-RT branch walks `bvhNodeBuffer`.
- VXGI uses 6 clipmaps with a jump-flood SDF (`ShaderInterop_VXGI.h`).
- Shortfalls:
  - The shaders are HLSL and heavily bindless (`bindless_buffers[descriptor_index(...)]`), which GL 4.6 core cannot express.
  - The modules are tied to Wicked's scene and renderer.
  - Software BVH tracing on an integrated GPU is unproven.
  - No costs are published.

**Atlas Engine** ([repo](https://github.com/tippesi/Atlas-Engine), MIT, Vulkan, GLSL).
- DDGI (`data/shader/ddgi/*`) traces with a compute BVH unless `AE_HARDWARE_RAYTRACING` is defined (`data/shader/raytracer/bvh.hsh`).
- The shaders are GLSL, but they require `GL_EXT_nonuniform_qualifier`.
- It is a single-maintainer "toy engine", with no costs and no release since 0.2.0 (2024-09).

## Excluded, with reasons

- **NVIDIA RTXGI-DDGI v1.3.7** ([repo](https://github.com/NVIDIAGameWorks/RTXGI-DDGI)).
  - "Algorithm implementations provided here require graphics APIs and platforms with support for GPU ray tracing".
  - Its licence allows distribution only "in object code format" and forbids use "in any manner that would cause it to become subject to an open source software license". It also requires NVIDIA marks in credits ([License.txt](https://github.com/NVIDIAGameWorks/RTXGI-DDGI/blob/main/License.txt)).
  - The probe-update passes are compute, and the app owns ray tracing, so a non-RT tracer is technically possible. **The licence still excludes it.**
  - RTXGI 2.x keeps the same licence and contains only path-tracing radiance caches ([repo](https://github.com/NVIDIAGameWorks/RTXGI)).
- **NVIDIA VXGI.**
  - The 0.9 release "Supports Direct3D 11 only", with memory "about 15 MB to 2.5 GB" ([release notes](https://archive.docs.nvidia.com/gameworks/content/gameworkslibrary/visualfx/vxgi/releasenotes.html)).
  - Under the GameWorks EULA, "no license is granted ... to integrate, embed or distribute the Source Code", and distribution is "in Object Code form only" ([EULA](https://developer.nvidia.com/gameworks-source-sdk-eula)).
  - It has been abandoned since VXGI 2.0 (2018).
- **AMD GI-1.0/1.2 (Capsaicin).** MIT, but it requires "Direct3D12 Ultimate capable hardware" and DXR ([repo](https://github.com/GPUOpen-LibrariesAndSDKs/Capsaicin)). Brixelizer GI is its compute port.
- **AMD FSR Radiance Caching.** A D3D12 preview for RDNA 4 that ships as a signed DLL and accompanies path tracing ([GPUOpen](https://gpuopen.com/amd-fsr-radiancecaching/)).
- **O3DE Diffuse Probe Grid.** Real-time mode requires DXR or Vulkan RT, and "Bake Textures" also needs the ray-traced mode ([docs](https://docs.o3de.org/docs/user-guide/components/reference/atom/diffuse-probe-grid/)).
- **Flax Engine DDGI.** This is technically the closest design match: "software raytracing instead of hardware raytracing" against a Global SDF and Surface Atlas, using 200–300 MB ([docs](https://docs.flaxengine.com/manual/graphics/lighting/gi/realtime.html)). It is governed by the Flax EULA with a 4% royalty ([licensing](https://flaxengine.com/licensing)), so it is not permissive.
- **Godot VoxelGI.** It requires an editor bake.
- **kajiya** (archived; GI needs RTX) and **Spartan Engine** (custom licence; "All three methods require hardware ray tracing").
- **Unreal Lumen and CryEngine SVOGI.** Both are proprietary EULAs; not evaluated further. The Unreal EULA page refused fetching.
- **The Forge "Aura".** The Forge's README lists Aura as an example living in a separate `Custom-Middleware` repo, which now returns 404, so its licence cannot be verified.
- **DiligentFX.** Apache-2.0 with GL and Vulkan, but it has no GI module (only SSAO, SSR, TAA, bloom, DOF and epipolar scattering).
- **bgfx `31-rsm`.** BSD-2 and runs on GL and Vulkan, but it is a reflective-shadow-map example without indirect occlusion.
- **GitHub demos.** These are not integrable libraries:
  - [compix/VoxelConeTracingGI](https://github.com/compix/VoxelConeTracingGI): MIT, OpenGL 4.4, clipmap VCT; lists "Hardly any performance optimizations" and "Light leaking"; last release 2016.
  - [Friduric/voxel-cone-tracing](https://github.com/Friduric/voxel-cone-tracing): MIT, OpenGL 4.4 demo.
  - LPV repos: GPL or WebGL.
  - [tmpvar/radiance-cascades-3d-grid](https://github.com/tmpvar/radiance-cascades-3d-grid): MIT but "currently unrunnable".
  - LuxGI and SDFDDGI: no licence.
- **Radeon Rays 4.x.** MIT compute ray intersection for D3D12 and Vulkan. It is a building block for software-traced DDGI, not a GI library.

## Open questions to settle before committing

1. Does AMD's Windows OpenGL driver expose `GL_KHR_shader_subgroup` on the RX 9070 XT and on AMD integrated GPUs? Brixelizer GI's GLSL requires the arithmetic and ballot subgroup features.
2. What is Brixelizer GI's real cost and memory on the RX 9070 XT at 1440p, at 0.5x and 0.75x with specular disabled? How badly does screen-space radiance injection hurt Sponza with lights behind the camera?
3. Does a 256³ Brixelizer atlas hold enough bricks for a 64 m range? That determines whether the Low tier is reachable at all.

## Answer

- **Tier 1 (runs on Vulkan and OpenGL):** No drop-in library qualifies. The only candidate is **Ogre-Next's VCT + IFD (Irradiance Field with Depth), with CIVCT cascades**. It is MIT, non-RT, and one GLSL source already runs on Ogre's OpenGL and Vulkan backends. However, it is an engine module whose host side must be rewritten, CIVCT is still alpha, VCT is VRAM-heavy, and no frame costs are published. Treat it as source to lift, not a qualifying library.
- **Tier 2 (Vulkan library; we write the OpenGL backend):** **AMD FidelityFX Brixelizer GI 1.0.1** (SDK v1.1.4) is the best candidate. It is MIT, compute-only SDF tracing on AMD's own target, with a diffuse-only flag and published costs (about 1.7 ms at 1080p on an RX 7600 XT, about 2 ms at 4K on an RX 7900 XTX). Its Vulkan shaders are already GLSL behind an `FfxInterface` of about 20 callbacks, which an OpenGL backend would implement. Gaps: it is frozen (dropped from SDK 2.x), injects light from screen space only, ignores foliage, and its 128 MB atlas breaks the Low tier.
- **Runner-up:** Godot SDFGI (MIT, GLSL, world-space light injection), but it is costly to lift and spikes when the camera moves.
