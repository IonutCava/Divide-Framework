# Diffuse GI without hardware ray tracing: which techniques fit Divide? (ticket #255)

Researched 2026-12-14. The research used primary sources (papers, SIGGRAPH/GDC slides, official engine docs and author repositories). Each measured number names its GPU and resolution. Numbers marked **est.** are my own scaling estimates for Divide's tiers. Nobody measured them, so check them in a prototype before relying on them.

Constraints assumed (from the ticket): diffuse indirect only, no HW ray tracing, OpenGL 4.6 and Vulkan 1.4 parity, compute preferred. Static geometry, terrain and coarse trees contribute; everything else only receives. Sponza interiors must hold up, and the range is about 64 m on High. Tiers are High 2–3 ms / ≤1 GB (RX 9070 XT, 1440p), Medium ≤2 ms / ≤512 MB (same GPU), Low ~3 ms / ≤128 MB (weak AMD iGPU, 1080p). An editor "baked sun GI" snapshot of the converged result is the Off-tier fallback.

Context from the Divide repo (read only): there are cubemap environment probes with a compute irradiance pass (`Source/Scenes/SceneEnvironmentProbePool.*`), plus CSM, HiZ, SSAO, SSR and Forward+. No shader uses subgroups or image atomics yet. Divide is MIT licensed, so MIT/Apache references can be reused with attribution, while EULA-only engines (Flax, Unreal, CryEngine) can only be read.

---

## 1. Comparison table

Legend: ●●● good, ●● fair, ● poor. Cost and memory come from the cited measurements where the GPU is named. Everything else is **est.**

| Technique | Leak resistance (Sponza) | Multi-bounce | Sky visibility | Thin geometry / foliage | Est. GPU / memory per tier (High · Med · Low) | GL 4.6 feasibility | Snapshot suitability | Reference impls (licence) |
|---|---|---|---|---|---|---|---|---|
| **A. Probe grid traced through an SDF (DDGI-style, software tracing)** | ●●● (Chebyshev visibility, backface heuristic, probe relocation) | ●●● (previous-frame probes feed hit shading) | ●●● (rays that miss sample the sky) | ●● (half-voxel SDF expand stops leaks but over-occludes; canopy needs stochastic opacity) | 1.5–2.5 ms / 150–250 MB · 1–1.5 ms / 80–150 MB · 1.5–3 ms / 10–30 MB (**est.**; Flax measured 200–300 MB total) | ●●● core compute, SSBO, image load/store, 3D textures; no atomics on images, no conservative raster | ●●● the converged world-space volume *is* the snapshot | Godot SDFGI (MIT), Wicked DDGI with compute-BVH path (MIT), Flax DDGI (EULA, read only), RTXGI-DDGI (NVIDIA RTX SDK licence, HWRT) |
| **B. Screen-space probes + world radiance cache over an SDF or voxels (Lumen / Brixelizer GI / SmartGI)** | ●●● (probes sit only on visible surfaces) | ●●● (radiance cache feedback) | ●●● | ●● (same SDF issues; Lumen still lists foliage as open work) | Brixelizer GI measured ~2 ms at 4K (0.5× internal) on RX 7900 XTX and ~275 MB at 1440p → High ~1–1.5 ms; Low iGPU **est.** 5–10 ms unless probes are reused (SmartGI ~2 ms / ~30 MB on 2023 mobile flagships) | ●● Brixelizer GI's Vulkan GLSL needs subgroups, `nonuniformEXT` and fp16, and there is no FFX GL backend; a bespoke version is core-only | ● view-dependent; only the coarse world irradiance cache persists | FidelityFX SDK v1.1.4 Brixelizer + Brixelizer GI (MIT), Lumen (UE EULA), SmartGI (no public code) |
| **C. Voxel clipmap + HDDA / bitmask tracing feeding probes (HDDAGI, SmartGI "Bricklizer")** | ●●● with probe visibility; 6-face voxels separate the two sides of a thin wall | ●●● | ●●● | ●● (voxels thinner than a wall leak without face data) | Similar to A; HDDAGI probe trace 0.93 ms vs SDFGI's 2.43 ms (GTX 1650) | ●●● (compute voxelizer avoids conservative raster) | ●●● same as A | Godot HDDAGI PR #119869 (MIT, unmerged), SmartGI (talk only) |
| **D. Voxel cone tracing (clipmaps)** | ● leaks documented by Crassin, Lumen and Godot | ●● (re-injection, 2 bounces + extrapolation in *The Tomorrow Children*) | ●● cone occlusion of the sky | ●●● partial opacity suits foliage | 1–2.5 ms / 100–400 MB · 1–1.5 ms / 50–150 MB · 2–4 ms / 15–40 MB (**est.**; SVOGI 2–3 ms on GTX 780, 16–64 MB) | ●● GS voxelizer with triangle expansion + `imageAtomicCompSwap` (core 4.2); no AMD GL conservative raster | ●● radiance voxels can be converted, but leaks get baked in | Wicked VXGI (MIT), compix/VoxelConeTracingGI (MIT, GL 4.4), Friduric (MIT, GL 4.4), VCTRenderer (MIT, GL) |
| **E. Cascaded light propagation volumes** | ● "very high" leaking (Crassin's comparison); Crytek's own notes cover bleeding | ● single bounce | ● needs separate sky injection | ● | 0.2–0.5 ms / <10 MB at all tiers (**est.**; Crytek's 2009 budget was 3.3 ms on Xbox 360-era consoles) | ●●● | ● low-frequency SH, leaky | Crytek course notes; no maintained open implementation found |
| **F. Screen-space GI / SSIL (visibility bitmask)** | ●●● on screen (only touches visible geometry) | ●● (feeds back last frame) | ● AO-like at best | ●● the thickness heuristic lets light pass behind thin objects | 0.3–0.6 ms (High/Med, half res, **est.**) · 1.5–2.5 ms iGPU; 10–30 MB; measured 0.49–1.13 ms + 0.3 ms denoise at 1080p on RTX 2080 | ●●● | none | SSILVB paper (code in paper), Wicked SSGI (MIT), XeGTAO (MIT, AO only) |
| **G. Radiance cascades** | screen-space: ●● (no data behind the depth buffer); world-space: ●●● | ●● | screen ●, world ●●● | ●● | Screen-space: 3 ms on GTX 1050 (PoE2). World-space 3D: memory ≈ voxelizing the scene at cascade-0 resolution; demo 30–50 ms on RTX 3060 | ●●● | screen: none; world: ●● but huge | RadianceCascadesPaper (MIT plus a CC-BY-ND notice, terms unclear) |
| **H. Surfel / hash-grid radiance caches** | ●●● (surface-attached) | ●●● | ●●● | ●● | Needs a tracer anyway (A/C); GIBS ~7 ms in a large scene (HWRT); GI-1.0 1.9–3.1 ms at 1080p, RX 6900 XT (HWRT) | ●● (compute + buffer atomics + a tracer) | ●● only surfaces the camera has seen | Wicked Surfel GI (MIT, compute-BVH path), Capsaicin GI-1.0 (MIT, HWRT), kajiya (Apache-2.0, HWRT, archived), SHaRC (NVIDIA, "Any DXR GPU") |
| **I. Raster-captured relightable probes (G-buffer cubemaps relit each frame)** | ●●● exact probe visibility from capture depth | ●●● | ●●● | ●●● the rasterizer captures alpha-tested foliage exactly | Per-frame relight 0.5–1 ms / ~25 MB per 8k probes at 6×8×8 texels (**est.**); captures on grid scroll are draw-call bound | ●●● (reuses the cubemap probe pipeline) | ●●● same as A | Division-style radiance transfer probes (offline precompute, GDC 2016); no open impl |
| *Excluded:* precomputed transfer (Enlighten, Silvennoinen & Lehtinen 2017) | ●●● | ●●● | ●●● | ●●● | <5 ms / 72–89 MB on Titan X, but **45–72 min per-scene precompute** | — | — | Violates "no bake step" |

---

## 2. Technique notes

### A. Probe grid updated by compute tracing through an SDF (DDGI-style, "SDF-DDGI")

**How it works.** World-space probe cascades scroll with the camera. Each frame some probes trace rays through an engine-owned scene representation, shade the hits and blend the results into octahedral irradiance plus mean/mean² depth textures. Pixels interpolate the nearest 8 probes with Chebyshev visibility weighting.
- The original DDGI (Majercik et al., JCGT 2019) used HW ray tracing. It measured 2.6 ms for the whole indirect diffuse path on an RTX 2080 Ti at 1920×1080: 32×8×32 probes, 64 rays/probe, 8×8 RGB10A2 irradiance and RG16F depth, with all probes updated every frame. The split was ray gen 0.1, cast 0.8, shade 0.4, probe update 0.7 and sampling 0.5 ms. Ray throughput was ~1.5–1.65 Grays/s. The authors note that adaptive probe selection "would reduce this time considerably". [jcgt.org/published/0008/02/01](https://jcgt.org/published/0008/02/01/)
- The production follow-up (JCGT 2021) adds:
  - 8×8 irradiance + 16×16 visibility texels.
  - A single self-shadow bias.
  - Rays that hit backfaces record 0 irradiance and have their depth shortened by 80% "to further decrease light leaking".
  - A probe relocation optimizer and an Off/Active state machine.
  - Camera-tracking scrolling windows and multiple cascaded volumes.
  - A compute update that is 3× faster than the pixel-shader version.

  [jcgt.org/published/0010/02/01](https://jcgt.org/published/0010/02/01/)

**Without HW RT, shipping precedents replace the BVH ray cast with compute marching:**
- **Godot SDFGI** (MIT, 2020) uses cascades of 128³ R8 SDFs (`CASCADE_SIZE = 128`, up to 8 cascades) with 17³ probes per cascade (6×6 octahedral + SH). The SDF is rebuilt with a jump flood. The author says it is "mostly leak free" if walls are thicker than a voxel of the relevant cascade, and that it ran at a stable 60 fps on a GeForce 1060. Sources: [Godot SDFGI article](https://godotengine.org/article/godot-40-gets-sdf-based-real-time-global-illumination/) and the [`gi.h` constants](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/environment/gi.h). The docs:
  - call it "one of the most demanding global illumination techniques in Godot";
  - state that dynamic objects receive GI but don't contribute;
  - put convergence at 30 frames;
  - recommend **Use Occlusion** against leaks.

  [docs](https://docs.godotengine.org/en/stable/tutorials/3d/global_illumination/using_sdfgi.html)
- **Flax Engine realtime GI** = DDGI + Global SDF + "Global Surface Atlas", explicitly "software raytracing instead of hardware raytracing":
  - up to 4 cascades;
  - total memory "between 200-300 MB": DDGI ≤69 MB, surface atlas ~24 MB, Global SDF ≤65 MB, plus model SDFs;
  - Chebyshev visibility against leaks.

  [Flax docs](https://docs.flaxengine.com/manual/graphics/lighting/gi/realtime.html) (source-available EULA, read only)
- **Wicked Engine DDGI** (MIT) has a pure-compute path. `ddgi_raytraceCS.hlsl` uses `TraceRay_Closest` over a GPU-built BVH (`bvh_*CS.hlsl`) when `RTAPI` is not defined. [repo](https://github.com/turanszkij/WickedEngine/tree/master/WickedEngine/shaders)
- **Lumen** traces a Global SDF of 4 clipmaps of 256³: sparse 8³ bricks, narrow band [-4,+4] voxels, 1 byte. It is built from per-mesh SDFs generated at import, with Embree point queries and 64 sign-test rays per voxel. Mesh SDFs stream from a fixed 320 MB pool. A half-voxel "SDF expand" fixes thin-wall leaks at the cost of over-occlusion. Epic's guidance is "walls should be no thinner than 10 cm". [SIGGRAPH 2022 slides](https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf), [UE docs](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine)

**Quality.**
- Leaks: good in interiors. Sponza is DDGI's showcase, and probe visibility + backface heuristics + relocation target exactly this case. The tracer itself must not let rays through walls, so it needs the SDF expand or 6-face voxels (C).
- Multi-bounce: infinite, through previous-frame probe feedback.
- Sky: a ray that escapes within the trace distance samples the sky, so sky occlusion comes naturally. Beyond 64 m, blend to Divide's existing sky irradiance + top-down world AO.
- Thin geometry: below the SDF voxel size it is either over-occluded (expand) or lost.
- Foliage: treat canopy as a semi-opaque SDF/opacity volume and let rays pass stochastically.
- Dynamic receivers, grass, particles, water and transparents just sample the world volume, which is a natural fit for "receive only".

**Scene data.**
1. Global SDF clipmap. Either composite per-mesh SDFs cooked at import (Lumen and Flax approach; fits the "per-asset precompute" allowance and Divide's cooked-asset pipeline) or build bricks directly from triangles in compute when a cascade scrolls (Brixelizer approach). Terrain merges in as a heightfield (Lumen does the same).
2. A hit-material lookup. Options in rising cost: per-instance/material average albedo through an instance-ID clipmap, a coarse albedo/emissive voxel clipmap (Godot SDFGI), or a surface cache (Lumen/Flax).
3. Direct light at hits:
   - Sun: an SDF shadow ray, or a dedicated low-res top-down GI shadow map. Camera CSM doesn't cover hits behind the camera.
   - Shadow-casting point/spot lights: their existing shadow maps.
   - Unshadowed lights: need a world-space light grid, because Forward+ clusters are screen-space.

**GPU features.**
- Needed: compute, SSBOs, `imageStore` to 2D arrays/3D textures (R8, RGB10A2, R11G11B10F, RG16F) and indirect dispatch for active-probe lists. These are GL 4.3/4.6 core and Vulkan 1.0 core. Buffer atomics are only for compaction.
- Not needed: 3D image atomics, conservative rasterization, sparse textures (use brick atlases with software page tables, as Lumen and Brixelizer do).
- Optional: subgroups. Vulkan core 1.1. On GL, `GL_KHR_shader_subgroup` is "DONE" in Mesa radeonsi ([Mesa features.txt](https://gitlab.freedesktop.org/mesa/mesa/-/raw/main/docs/features.txt)); AMD Windows GL support is unverified, so keep a shared-memory fallback.

**Per-tier sketch (est.).**
- High: 4 cascades of 32×16×32 probes at 0.5/1/2/4 m spacing, covering ±64 m. ~25% of probes updated per frame at 64–128 rays, full-res resolve at 1440p, ~1.5–2.5 ms. Memory: probes ~110 MB at 1.7 KB/probe, SDF ≤64 MB, material IDs/albedo 16–32 MB.
- Medium: 3 cascades with 6×6 irradiance / 14×14 visibility (Godot/Flax sizes) and a half-res resolve; ~1–1.5 ms, 80–150 MB.
- Low: 2 cascades of 16×8×16 at 1–2 m, 32 rays, 1/8 of probes per frame (temporal lag is allowed), SDF 2×128³ R8 (4 MB), quarter-res resolve; 10–30 MB.

**Snapshot.** Best fit of all the families. Probe irradiance is already the *bounced* light at the receiver, because direct light is shaded separately. To snapshot, sweep the cascade window over the level in the editor at the chosen time of day, let it converge, and store tiles. RTXGI already supports baking DDGI data and loading it on platforms without ray tracing ([RTXGI-DDGI](https://github.com/NVIDIAGameWorks/RTXGI-DDGI)). Storing L1 SH without visibility costs ~24 B/probe, so a 256×64×256 m level at 2 m is ~13 MB (**est.**).

**Licences.**
- RTXGI-DDGI: "NVIDIA RTX SDKs LICENSE", proprietary, and needs DXR/VK RT.
- Godot: MIT.
- Wicked: MIT.
- Flax: EULA, read only.
- Unreal: EULA, read only.

### B. Screen-space probes + world-space radiance cache over an SDF (Lumen final gather, AMD Brixelizer GI, Tencent SmartGI)

**How it works.**
- Probes spawn on the depth buffer, e.g. one per 8×8 or 16×16 tile with 8×8 octahedral radiance. They trace through a world representation, sample a world-space radiance cache at hits and interpolate to pixels.
- This sidesteps most probe-grid leaks: "screen probes sidestep the issue by placing probes only on visible surfaces" (AMD).
- Lumen tried and rejected cone tracing ("leaking or over-occlusion unavoidable") and irradiance fields ("leaking and over-occlusion, flat look") before settling on screen probes.

**AMD FidelityFX Brixelizer + Brixelizer GI** (library candidate):
- Brixelizer builds sparse SDF cascades of 64³ voxels in compute, straight from vertex/index buffers. Each occupied voxel gets an 8³ R8 "brick" in a shared atlas. Static and dynamic instances are supported.
- Brixelizer GI keeps a 256³ R11G11B10 radiance-cache atlas fed by the **previous frame's lit output**. It projects screen probes into a per-brick SH2 irradiance cache, then denoises.
- Measured (GDC 2024): ~2 ms at 4K on RX 7900 XTX, ~2.2 ms on RTX 4080, ~1.7 ms at 1080p on RX 7600 XT, all at the default 0.5× internal scale.
- Memory: Brixelizer is 16 MB internal + 128 MB atlas + 1 MB/cascade + scratch. Brixelizer GI is ~110/150/200 MB at 1080p (0.5/0.75/1×), ~130/200/270 MB at 1440p and ~200/320/500 MB at 4K.
- Stated limitations: "surfaces must be in view before bounced lighting can take on its colour", and small-scale detail is lost.
- [GDC 2024 slides](https://gpuopen.com/gdc-presentations/2024/GDC2024_GI_with_AMD_FidelityFX_Brixelizer.pdf), [product page](https://gpuopen.com/fidelityfx-brixelizer/) ("Open source, MIT license", DirectX 12 and Vulkan, GCN+), [Brixelizer intro](https://gpuopen.com/learn/introducing-amd-fidelityfx-brixelizer/) (SDF tracing about matches DXR for AO and shadows on RX 7900 XTX).
- Status: it ships in FidelityFX SDK **v1.1.4** (May 2025; Brixelizer GI 1.0.1). The SDK 2.0 notes say "All SDK version 1 effects are now deprecated to that version of the SDK" ([GitHub](https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK)).

**Brixelizer on GL 4.6** (checked in the v1.1.4 source):
- The Vulkan backend ships GLSL (`#version 450`, glslang, `vulkan1.2`).
- Brixelizer core uses only buffer `atomicAdd`/`atomicMin` plus `ffxWaveMin`/`ffxWaveReadLaneFirst`.
- The Brixelizer GI shaders require `GL_EXT_nonuniform_qualifier`, `GL_KHR_shader_subgroup_arithmetic/ballot` and `FFX_HALF`.
- So a GL port means a custom FFX backend, collapsing descriptor arrays into one buffer (non-uniform block indexing isn't core GL), disabling fp16 and emulating the wave ops. That is moderate work. Vulkan integration is direct.

**Other measured points.**
- **Lumen** on PS5 at 1080p, "High" (Global SDF only), including reflections: 2.77 ms in *Lumen in the Land of Nanite* (surface cache 0.47 + final gather 2.07 + reflections 0.23) and 4.29 ms in *Lyra*.
- **SmartGI** (Tencent, SIGGRAPH 2024 Moving Mobile Graphics):
  - Scene: two-level brick voxelization (4 m bricks, 0.5 m voxels) storing per-face voxel data, "a thin wall has different illumination on its indoor and outdoor sides", traced with HDDA.
  - Screen probes: one per 16×16 px, only 1 of each 2×2 group traced per frame, plus history reprojection.
  - Result: "less than 30MB", "all the GI calculations within 2ms" on 2023 flagship mobile devices.
  - [slides](https://community.arm.com/cfs-file/__key/communityserver-blogs-components-weblogfiles/00-00-00-20-66/siggraph_5F00_mmg_5F00_2024_5F00_SmartGI0722.pdf)

**Quality.** Best per-pixel detail and indirect shadows. Multi-bounce comes from cache feedback. The sky comes from misses. A Brixelizer-style screen-fed cache misses off-screen bounce: a sunlit courtyard only colours the interior after the courtyard has been on screen. Receive-only transparents and volumetrics need a separate world volume lookup (Lumen has a translucency volume), so a world probe grid (A) is still needed.

**Cost per tier (est.).** High ~1–1.5 ms at 1440p half-res on 9070 XT, scaled from the 7900 XTX 4K figure, with ~275 MB. Medium is similar with a smaller atlas. Low doesn't fit as configured: 1.7 ms on a 32-CU RX 7600 XT at 1080p implies several times that on a weak iGPU, and the atlas alone is 128 MB. Fitting Low needs SmartGI-style probe reuse and a small atlas.

**Snapshot.** Weak. Screen probes are view-dependent, and only the coarse per-brick SH cache is world-space. You'd still need A's volume.

**Licences.** FidelityFX SDK v1.1.4: MIT. Lumen: UE EULA. SmartGI: no public code found.

### C. Voxel clipmap with HDDA / occupancy-bitmask tracing feeding probes (Godot HDDAGI, SmartGI)

This is the same probe pipeline as A, but rays march a hierarchical voxel occupancy structure instead of an SDF, which removes the jump-flood/SDF build.
- Godot's **HDDAGI** ([PR #86267](https://github.com/godotengine/godot/pull/86267), Dec 2023, revived as [PR #119869](https://github.com/godotengine/godot/pull/119869), May 2026, open, MIT) motivates the switch: SDFGI must regenerate the whole cascade with a jump flood even for small camera moves. Probe ray tracing measured 2.43 ms (SDFGI) vs 0.93 ms (HDDAGI) on a GeForce 1650 with a static camera. The author claims fewer leaks and better energy conservation. Known issues: device-lost on some Intel GPUs, and it's still unmerged.
- Counter-evidence: Lumen found "voxel bit bricks — slow" and moved to a Global SDF. That makes "SDF vs bitmask" a prototype-time measurement, not a settled answer.

**GL 4.6.** Feasible on core features. A compute voxelizer (triangle/box overlap) avoids conservative raster, which has no cross-vendor GL extension: only `GL_NV_conservative_raster` and `GL_INTEL_conservative_rasterization` exist, and Mesa radeonsi lists neither. Vulkan has `VK_EXT_conservative_rasterization`.

**Snapshot.** Same as A.

### D. Voxel cone tracing (sparse octree / clipmaps)

**How it works.** Voxelize albedo, normal and emission. Inject direct light, often with RSM or shadow-map lookups. Build mips, anisotropically (6 directions) for quality. Then trace a few wide cones per pixel. [Crassin et al. 2011](https://research.nvidia.com/sites/default/files/publications/GIVoxels-pg2011-authors.pdf)

**Measured.**
- **Crassin 2011** (GTX 480, 512² viewport, Sponza): indirect diffuse 7.8 ms with 3 cones, octree creation 280 ms, light injection 16 ms whenever the light moves, ~1024 MB allocated. "Both our approach and LPV suffer from light leaking… on the interior side of the arches".
- ***The Tomorrow Children*** (Q-Games, GDC 2015, PS4): 6 cascades of 32³ anisotropic voxels, with one cascade updated per frame. Sky is injected as 16 spherical radial basis functions. 2 bounces plus an extrapolated third. ~3 ms cascade update + ~3 ms diffuse cone trace at 1/16 resolution + 2.5 ms upscale. [slides mirror](https://cgvr.informatik.uni-bremen.de/theses/finishedtheses/VoxelConeTracing/TheTechnologyOfTomorrowsChildrenFinal.pdf)
- **CryEngine SVOGI**: mode 0 voxelizes only opacity (~16 MB) and samples bounce from shadow maps (RSM); modes 1–2 need ≥64 MB. 4–5 ms on Xbox One and 2–3 ms on a GTX 780 (AO + sun bounce). Documented "light leaking, ghosting, aliasing". [CE3 docs](https://cryengine.com/docs/static/engines/cryengine-3/categories/1114113/pages/19377157)
- **Godot** docs: VoxelGI "will exhibit light leaks if walls and floors are too thin". [docs](https://docs.godotengine.org/en/stable/tutorials/3d/global_illumination/introduction_to_global_illumination.html)
- **Lumen**: "Voxel Cone Tracing - leaky… merging geometry properties into a volume causes lots of leaking, especially in the lower mip maps."

**Quality.** Sponza leaks are the core weakness. Partial-opacity voxels suit foliage canopies well. Multi-bounce works through re-injection.

**GL 4.6.** The OpenGL Insights voxelization (geometry-shader triangle expansion + `imageAtomicCompSwap` RGBA8 averaging on `r32ui` 3D images) uses GL 4.2 core image atomics. 3D image atomics on `R32_UINT` are mandatory in Vulkan. Float image atomics aren't portable on GL (NV extension only), so pack values into uints. Wicked VXGI (MIT) uses 6 clipmaps and a GS voxelizer with conservative raster optional (`VOXELIZATION_CONSERVATIVE_RASTERIZATION_ENABLED` commented out), plus a jump-flood SDF to accelerate cone steps. OpenGL demos: compix/VoxelConeTracingGI (MIT, GL 4.4, clipmaps), Friduric/voxel-cone-tracing (MIT, GL 4.4), jose-villegas/VCTRenderer (MIT, anisotropic, static/dynamic split).

**Memory (est.).** Anisotropic 128³ × 6 faces × RGBA8 ≈ 50 MB per level, or ×2 for RGBA16F. High needs 3–5 levels (100–400 MB). Low can use isotropic 64³ (~1 MB radiance per level).

**Snapshot.** Possible (bake radiance voxels to probe SH), but leaks are baked in.

### E. (Cascaded) light propagation volumes

**How it works.** Render reflective shadow maps (flux + normal) for each light. Inject virtual point lights as 2-band SH into a 32³ grid. Propagate iteratively, with a geometry volume for crude occlusion, and nest cascades around the camera.

**Evidence.** Crytek's 2009 course notes target "around 3.3 ms" on Xbox 360/PS3-era hardware for a single bounce. They admit "light bleeding through a thin double-sided object" and temporal flicker from RSM resolution, and mitigate both with half-cell injection shifts and anisotropic upsampling. [course notes](https://advances.realtimerendering.com/s2009/Light_Propagation_Volumes.pdf) Crassin 2011 measured LPV at 37 ms vs 32 ms for VCT in the same frame on a GTX 480, with LPV leaking "very high". I couldn't retrieve the I3D 2010 cascaded LPV paper (Crytek URL dead), so I have no figures from it.

**Fit.** Cheap and simple on GL. But it fails the Sponza leak test, is single-bounce, has no proper sky visibility and makes poor snapshot data. Only plausible as a stop-gap Low tier.

### F. Screen-space GI (SSGI / SSIL with visibility bitmask)

**How it works.** Horizon-based marching of the depth buffer, gathering last frame's lit colour. The **visibility bitmask** (Therrien, Levesque, Gilet, *The Visual Computer*, arXiv Jan 2023) replaces the two horizon angles with a 32-sector bitmask and a constant thickness, so light passes behind thin objects. The sampling pass costs 0.49–1.13 ms at 1920×1080 on an RTX 2080 (radius 0.8–3, 8–16 samples), only 0.01–0.02 ms over GTAO, plus a 0.3 ms denoise. [arXiv 2301.11376](https://arxiv.org/abs/2301.11376)

**iGPU proxy.** XeGTAO "High" costs 2.39 ms at 1080p on an i7-1195G7 iGPU and 0.56 ms on an RTX 2060. [XeGTAO](https://github.com/GameTechDev/XeGTAO) (MIT, archived)

**Fit.** Divide already has SSAO and HiZ, so an SSIL pass is a small step. It has no off-screen emitters or occluders and no real sky visibility, so it is a **near-field complement** at every tier (Lumen also traces screen space first), never the GI solution. No snapshot value. References: Wicked `ssgiCS.hlsl` (MIT), and Godot SSIL ("good *secondary* source of indirect lighting").

### G. Radiance cascades

**How it works.** Sannikov (Grinding Gear Games; WIP paper, repo 2023-08 to 2025-04) stores the radiance field as cascades with rising angular and falling spatial resolution. Total memory is about that of cascade 0. [paper repo](https://github.com/Raikiri/RadianceCascadesPaper)
- **Screen-space** cascades shipped in *Path of Exile 2*: 3 ms on a GTX 1050. The paper names the limitation itself: "light sources outside of the view don't cast indirect light, invisible occluders don't cast shadows and there's no data about any geometry behind the depth buffer". That is acceptable for PoE2's top-down camera, not for first-person interiors.
- **World-space 3D** cascades: "just storing a cascade 0 is practically equivalent to voxelizing the entire scene - this is often a 'dealbreaker'". The screen-probe demo with world-space intervals runs at 30–50 ms per frame on an RTX 3060.

**Fit.** Research stage for 3D, with no production world-space implementation found. It is worth revisiting later as a better replacement for the angular/spatial layout of A's probes ("a drop-in improvement for any implementation that uses a uniform grid of radiance probes"), not as the first prototype.

### H. Surfel and hash-grid radiance caches

- **GIBS** (EA SEED, SIGGRAPH 2021) spawns surfels from the G-buffer and "combines hardware ray tracing" with surfel caching. It averaged ~7 ms in a large-draw-distance scene. [slides](https://www.advances.realtimerendering.com/s2021/SIGGRAPH%20Advances%202021%20-%20Surfel%20GI.pdf)
- **Wicked Surfel GI** (MIT) runs on its compute BVH: 100k-surfel capacity and an 8-level cascaded grid.
- **AMD GI-1.0** (tech report Oct 2022, arXiv 2310.19855) pairs a screen cache with a two-level spatial-hash world cache. It needs DXR 1.1 and measured 1.9–3.1 ms at 1080p, ¼ spp, on RX 6900 XT. Reported issues: radiance feedback only works if the reflector was visible last frame ("can hurt interior scenes"), and leaks when rays are shorter than a cell. [arXiv](https://arxiv.org/abs/2310.19855), code in [Capsaicin](https://github.com/GPUOpen-LibrariesAndSDKs/Capsaicin) (MIT).
- **NVIDIA SHaRC** lists "Any DXR GPU". [RTXGI 2](https://github.com/NVIDIA-RTX/RTXGI)
- SmartGI's critique: surfel solutions "suffer from the lack of scene representation when the camera enters the scene for the first time".

**Fit.** The cache is independent of how rays are traced, but without HW RT it still needs A's or C's tracer. It adds spawn/recycle/binning complexity, and it only covers surfaces the camera has seen, which weakens the snapshot. Treat it as an optional High-tier cache refinement, not a first prototype.

### I. Raster-captured relightable probes (engine-specific option)

Instead of tracing, rasterize each probe's surroundings once, since geometry is mostly static. Capture a small cube G-buffer: albedo, normal and radial depth at e.g. 6×8×8 texels. Then **relight those texels each frame** in compute: sun via a GI shadow map, local lights via their shadow maps, sky for texels with no geometry, previous-frame probes for multi-bounce. Convolve to irradiance and keep the depth moments for DDGI visibility.

Precedents are offline: *The Division*'s radiance-transfer probes ([GDC 2016](https://gdcvault.com/play/1023273/Global-Illumination-in-Tom-Clancy)) and McGuire et al. 2017 light-field probes, which are precomputed (1–2 min/scene, 128 probes in 500 MB for San Miguel) ([I3D 2017](https://research.nvidia.com/sites/default/files/pubs/2017-02_Real-Time-Global-Illumination/light-field-probes-final.pdf)).

**For Divide (est.).**
- Strengths: it reuses the cubemap probe capture path, and the rasterizer captures alpha-tested foliage and thin walls exactly. The per-frame relight is cheap: ~3M texels for 8k probes, ~25 MB.
- Weakness: every cascade scroll needs new 6-view captures. Rasterizing a 128-probe plane is 768 tiny views, which is draw-call and triangle-setup bound, so it gets worse as the camera moves faster.

This is a credible alternative if the SDF build proves troublesome, but it scales worse than compute tracing.

### Excluded: precomputed light transport

Silvennoinen & Lehtinen 2017 (SIGGRAPH Asia/TOG) reconstructs fully dynamic lighting from sparse radiance probes: 3.90 ms in its teaser, <5 ms, ~72–89 MB on a Titan X. It needs **45–72 min of per-scene precompute** (Sponza 45 min). [paper](https://arisilvennoinen.github.io/Publications/Real-time_Global_Illumination_by_Precomputed_Local_Reconstruction_from_Sparse_Radiance_Probes.pdf) Enlighten-style precompute is in the same family. Both break the "no bake step" constraint. Methods that need HW RT as published (GIBS, GI-1.0, SHaRC, RTXGI, kajiya) are listed only for their caching ideas.

---

## 3. Cross-cutting findings that shape any prototype

1. **Scene representation is the real decision.** A, B and C differ mostly in the final gather and can share one scene representation.
   - Per-mesh SDF cooked at import + runtime clipmap composite (Lumen, Flax). Fits Divide's cooked assets and needs no voxelizer.
   - Compute brick build from triangles on scroll (Brixelizer). No import step; Brixelizer's article says animated meshes "severely slow down the voxelization stage" and cost grows with cascade size, but Divide's contributing geometry is static.
   - Occupancy bitmask + HDDA (HDDAGI, SmartGI).

   All three run on core GL 4.6 compute. Decide by prototype measurement; the evidence on SDF vs bitmask speed conflicts.
2. **Hit shading needs material data the SDF lacks.** Brixelizer GI uses the previous frame's lit screen (cheap, but has the off-screen blind spot). Lumen and Flax use a surface cache (best, complex). Godot SDFGI uses coarse voxel albedo/emission (middle ground). Start with per-instance average albedo (cheapest); add voxel albedo if colour bleeding looks wrong.
3. **Sun visibility at off-screen hits.** Camera-fitted CSM doesn't cover the GI volume. Use an SDF shadow ray or a top-down GI shadow map covering ±64 m. With static geometry and a slow time-of-day sun, the shadow map is re-rendered rarely.
4. **Foliage.** Every SDF/voxel method struggles with canopies: Lumen adds extra surface bias for foliage and lists foliage quality as ongoing work. Model coarse canopies as partial-opacity volumes so rays continue with a transmission probability, and keep grass receive-only.
5. **GL feature budget.** Nothing in A, C, F or I needs non-core GL. D needs GL 4.2 image atomics plus a GS voxelizer. Brixelizer GI's GLSL needs subgroups, non-uniform indexing and fp16. Treat subgroups only as an optional fast path until AMD Windows GL support is confirmed.

---

## 4. Ranked shortlist for prototyping

1. **A. SDF-traced world-space probe cascades (DDGI-style, compute only).**
   - Meets every hard constraint with core features on both APIs.
   - Proven leak controls for Sponza-type interiors.
   - Multi-bounce and sky visibility come for free.
   - Fixed, tier-tunable memory, from ~10–30 MB on the iGPU to ~150–250 MB on High (Flax measured 200–300 MB).
   - Receive-only objects just sample the volume.
   - The converged volume doubles as the Off-tier snapshot (RTXGI's bake-for-non-RT precedent).
   - Open references: Godot SDFGI, Wicked DDGI (both MIT).
2. **B. Screen-space probe final gather + world radiance cache on the same SDF.**
   - The High/Medium quality layer over #1: per-pixel detail, fewer probe leaks, Lumen-class results within 2–3 ms.
   - Prototype **Brixelizer GI** on Vulkan first, as the library baseline: MIT, AMD-tuned, measured ~1.7–2 ms, ~275 MB at 1440p.
   - Keep in mind: GL parity needs a port, v1 effects are frozen in SDK 1.1.4, and the screen-fed cache misses off-screen bounce, so #1's world volume is still needed.
3. **F. SSIL with visibility bitmask as a near-field complement.** Cheapest win (~0.5–1.1 ms at 1080p on RTX 2080), builds on existing SSAO/HiZ, adds contact bounce at all tiers including Off. Not standalone.
4. **C. Voxel-occupancy + HDDA tracing as the alternative tracer inside #1.** Use it if SDF composition or update costs too much. HDDAGI's 2.6× faster probe tracing (GTX 1650) and SmartGI's 30 MB / 2 ms on mobile make it the leading Low-tier candidate.
5. **I. Raster-captured relightable probes.** A non-SDF variant of #1 that reuses the cubemap probe pipeline. Exact foliage and thin-wall capture, but scroll-time capture cost grows with camera speed.
6. **D. Voxel cone tracing clipmaps.** Good foliage and sky, but the leaks are documented by Crassin, Lumen and Godot, memory is 100–400 MB at High, and voxelization on GL is awkward.
7. **H. Surfel / hash-grid caches.** Need #1's tracer anyway, add complexity, and the coverage gaps weaken the snapshot.
8. **E. Cascaded LPV.** Cheap, but leaky, single-bounce and without proper sky. A stop-gap only.
9. **G. Radiance cascades.** Screen-space can't see off-screen or occluded geometry; world-space 3D is research-stage and memory-bound. Revisit later as a probe-layout upgrade for #1.

**Gaps and unverified items.**
- All per-tier costs for Divide are estimates. No technique has been measured on the RX 9070 XT or a weak AMD iGPU.
- AMD Windows OpenGL support for `GL_KHR_shader_subgroup` is unverified; gpuinfo data couldn't be retrieved.
- The I3D 2010 cascaded LPV paper couldn't be retrieved.
- SmartGI's device list wasn't named beyond "2023 flagship mobile".
- The DDGI 2019 numbers are HW RT throughput; SDF marching per ray is typically slower, and AMD's Brixelizer article reports parity only for short AO and shadow rays.

---

## Answer

Ranked candidates for prototyping:

1. **SDF-traced world-space probe cascades (DDGI-style, compute only).** Only core GL 4.6/Vulkan compute. Visibility-weighted probes handle Sponza leaks, multi-bounce and sky come for free, and memory scales from ~10–30 MB (iGPU) to ~150–250 MB (High). The converged volume is also the "baked sun GI" snapshot. Godot SDFGI, Flax and Wicked show it works without HW RT.
2. **Screen-space probe final gather + world radiance cache on the same SDF (Lumen / Brixelizer GI style).** High/Medium detail upgrade with the lowest leaking. Prototype AMD's MIT Brixelizer GI on Vulkan first (~2 ms at 4K on RX 7900 XTX, ~275 MB at 1440p); GL needs a port, and it misses off-screen bounce.
3. **SSIL with visibility bitmask.** Cheap (~0.5–1.1 ms at 1080p, RTX 2080) near-field complement for every tier including Off; never standalone (no off-screen light or sky visibility).
4. **Voxel-occupancy + HDDA tracer (HDDAGI / SmartGI).** Alternative scene representation for #1 if SDF upkeep is costly, and the best Low-tier bet (0.93 vs 2.43 ms probe trace on GTX 1650; ~30 MB / ~2 ms on 2023 mobile).
5. **Raster-captured relightable probes.** Reuses the cubemap pipeline with exact foliage capture, but capture cost grows with camera speed.
6. **Lower:** voxel cone tracing (documented leaks, 100–400 MB), surfel/hash-grid caches (need #1's tracer anyway), cascaded LPV (leaky single bounce), radiance cascades (screen-space only or research-stage 3D).

---

## Sources

- Majercik, Guertin, Nowrouzezahrai, McGuire, "Dynamic Diffuse Global Illumination with Ray-Traced Irradiance Fields", JCGT 8(2), 2019 — https://jcgt.org/published/0008/02/01/
- Majercik, Marrs, Spjut, McGuire, "Scaling Probe-Based Real-Time Dynamic Global Illumination for Production", JCGT 10(2), 2021 — https://jcgt.org/published/0010/02/01/
- NVIDIA RTXGI-DDGI (v1.3, NVIDIA RTX SDKs licence) — https://github.com/NVIDIAGameWorks/RTXGI-DDGI ; RTXGI 2 (SHaRC/NRC) — https://github.com/NVIDIA-RTX/RTXGI
- Godot SDFGI docs — https://docs.godotengine.org/en/stable/tutorials/3d/global_illumination/using_sdfgi.html ; GI overview — https://docs.godotengine.org/en/stable/tutorials/3d/global_illumination/introduction_to_global_illumination.html ; SDFGI article (2020-06-28) — https://godotengine.org/article/godot-40-gets-sdf-based-real-time-global-illumination/ ; `gi.h` — https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/environment/gi.h
- Godot HDDAGI PRs — https://github.com/godotengine/godot/pull/86267 , https://github.com/godotengine/godot/pull/119869
- Flax Engine realtime GI docs — https://docs.flaxengine.com/manual/graphics/lighting/gi/realtime.html
- Wicked Engine shaders (MIT) — https://github.com/turanszkij/WickedEngine/tree/master/WickedEngine/shaders
- Wright, Narkowicz, Kelly, "Lumen: Real-time Global Illumination in Unreal Engine 5", SIGGRAPH 2022 Advances — https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf ; Lumen technical details — https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine
- AMD, "Global Illumination with AMD FidelityFX Brixelizer", GDC 2024 — https://gpuopen.com/gdc-presentations/2024/GDC2024_GI_with_AMD_FidelityFX_Brixelizer.pdf ; product page — https://gpuopen.com/fidelityfx-brixelizer/ ; "Introducing AMD FidelityFX Brixelizer" (2024-07-09) — https://gpuopen.com/learn/introducing-amd-fidelityfx-brixelizer/ ; Brixelizer GI manual — https://gpuopen.com/manuals/fidelityfx_sdk/techniques/brixelizer-gi/ ; SDK repo (v1.1.4 tag, MIT) — https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK
- Cao (Tencent), "SmartGI: Global Illumination with Space Voxelization on Mobile", SIGGRAPH 2024 Moving Mobile Graphics — https://community.arm.com/cfs-file/__key/communityserver-blogs-components-weblogfiles/00-00-00-20-66/siggraph_5F00_mmg_5F00_2024_5F00_SmartGI0722.pdf
- Boissé et al., "GI-1.0: A Fast and Scalable Two-level Radiance Caching Scheme", AMD 2022 / arXiv 2310.19855 — https://arxiv.org/abs/2310.19855 ; Capsaicin (MIT) — https://github.com/GPUOpen-LibrariesAndSDKs/Capsaicin
- Crassin, Neyret, Sainz, Green, Eisemann, "Interactive Indirect Illumination Using Voxel Cone Tracing", Pacific Graphics 2011 — https://research.nvidia.com/sites/default/files/publications/GIVoxels-pg2011-authors.pdf
- McLaren, "The Technology of The Tomorrow Children", GDC 2015 (mirror) — https://cgvr.informatik.uni-bremen.de/theses/finishedtheses/VoxelConeTracing/TheTechnologyOfTomorrowsChildrenFinal.pdf
- CRYENGINE 3 SVOGI docs — https://cryengine.com/docs/static/engines/cryengine-3/categories/1114113/pages/19377157
- Kaplanyan, "Light Propagation Volumes in CryEngine 3", SIGGRAPH 2009 Advances — https://advances.realtimerendering.com/s2009/Light_Propagation_Volumes.pdf
- Therrien, Levesque, Gilet, "Screen Space Indirect Lighting with Visibility Bitmask", arXiv 2301.11376 (2023) — https://arxiv.org/abs/2301.11376
- Intel XeGTAO (MIT) — https://github.com/GameTechDev/XeGTAO
- Sannikov, "Radiance Cascades: A Novel Approach to Calculating Global Illumination" (WIP) — https://github.com/Raikiri/RadianceCascadesPaper
- Halén et al. (EA SEED), "Global Illumination Based on Surfels", SIGGRAPH 2021 Advances — https://www.advances.realtimerendering.com/s2021/SIGGRAPH%20Advances%202021%20-%20Surfel%20GI.pdf
- McGuire, Mara, Nowrouzezahrai, Luebke, "Real-Time Global Illumination using Precomputed Light Field Probes", I3D 2017 — https://research.nvidia.com/sites/default/files/pubs/2017-02_Real-Time-Global-Illumination/light-field-probes-final.pdf
- Silvennoinen, Lehtinen, "Real-time Global Illumination by Precomputed Local Reconstruction from Sparse Radiance Probes", TOG 36(6), 2017 — https://arisilvennoinen.github.io/Publications/Real-time_Global_Illumination_by_Precomputed_Local_Reconstruction_from_Sparse_Radiance_Probes.pdf
- Stefanov, "Global Illumination in Tom Clancy's The Division", GDC 2016 — https://gdcvault.com/play/1023273/Global-Illumination-in-Tom-Clancy
- OpenGL VCT demos (MIT): https://github.com/compix/VoxelConeTracingGI , https://github.com/Friduric/voxel-cone-tracing , https://github.com/jose-villegas/VCTRenderer
- Mesa GL/Vulkan feature matrix — https://gitlab.freedesktop.org/mesa/mesa/-/raw/main/docs/features.txt
