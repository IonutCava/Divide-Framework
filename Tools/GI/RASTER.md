# Can raster captures relight unseen surfaces and keep up with travel?

Throwaway experiment. Never merge. The original [raster measurements](https://github.com/IonutCava/Divide-Framework/issues/262#issuecomment-7732291215) use commit `4ad47fdb28`. The fixed 7×7 comparison uses `543a02d8c1`. Give each variant a separate capture root. Use the [fixture rules](README.md) for camera tracks, pulse timings, tolerances, reference conversion and masks. No prebake, camera readback or hardware ray queries. The renderer only enables the experiment in smoke mode.

## What is measured

- [Import](../../Source/Geometry/Importer/GIPrototype.inl) flattens the static fixture and uses a one-based [material palette](../../Source/Geometry/Importer/GIMaterials.inl). Each greybox triangle survives. Other assets use meshoptimizer's sloppy simplifier with a 4,096 triangle target. The retained first vertex selects the material across collapsed seams. War adds coarse terrain and crossed tree cards [at upload](../../Source/Rendering/Headers/GIPrototype.h). This is a single-asset proxy, with averaged textures and opaque cutouts. Proxy holes, wrong materials and coarse shadows are possible.
- [GPU triangle rasterisation](../../assets/shaders/glsl/giPrototype.glsl) runs in compute on both APIs. A workgroup immediately captures six faces on a world-key miss. At grid widths of 12 and 16, all grids start at 3×3. The inner two can recapture at 7×7 when a coarse sample has face depth below eight cells. Smaller grids keep the fixed 7×7 inner and 3×3 outer layout. Both sizes use homogeneous edge functions. Shared atomic depth picks the nearest covered surface using 16 bits for depth and 16 for triangle index. The persistent texel stores face depth, signed material index and quantised geometric normal. There is no voxel or mesh-distance-field traversal. This tests one software raster implementation, not a general performance bound on hardware layered rasterisation.
- [Submission](../../Source/Rendering/Renderer.cpp) orders capture, shadow clear, shadow raster and relighting with compute barriers. The shadow pass rebuilds one 512² sun map and up to eight 128² local cubes from the same off-screen proxy. Only the first directional contributes. A light must be in the engine light list and within the first twelve entries. Probes shade both sides and include emission. For another bounce they look up the previous irradiance half a cell along the exposed normal, capped at 0.5 m. The selected probe must face the hit and its axial depth must admit the path. This check is approximate on diagonals. The sky is a constant colour scaled by sun intensity.
- [Update](../../assets/shaders/glsl/common/giUpdate.cmn) replaces coarse history with one full 294-texel integration on promotion, even on a skipped period. Regular updates rotate through the samples. High evaluates 65 refined or 12 coarse texels and Medium evaluates 43 or 8. The `DVD_GI_RAYS` override counts coarse texels. Refined work scales with the ratio of face areas. It shares the directional lobes, temporal and spatial filters and [receiver interpolation](../../assets/shaders/glsl/common/giProbes.cmn) with the other experiments. Both resolutions use the same six centre rays for visibility. The inner grids reserve full storage even for coarse probes.
- Refinement visits staggered rows in batches sized by proxy triangle count and grid width. A promotion seeds history with the equivalent number of ordinary updates. A static grid visits one batch per frame. Above 0.01 cells of centre movement per frame it visits one every third frame. Above half a cell it defers upgrades. These thresholds include view rotation and depend on frame rate. Refined probes keep their resolution until eviction.
- The five grids have 16³ probes each at High, 12³ at Medium and 8³ at Low. Spacing doubles from 0.5 to 8 metres. A 128 m outer span does not guarantee 64 m in all directions because the grid leads the camera and fades at the edges. Fragments outside it use fallback ambient.
- The GPU allocation logged as resident includes all three uses of the single display buffer extension (double-buffered lobes, cubemaps and shadow scratch), triangles and the palette. Compute workgroup scratch adds 1,176 bytes per active capture group. Allow another copy of the triangle buffer for staging. This describes requested storage, excluding driver allocation granularity, compiler scratch and unrelated engine assets. The CPU keeps the proxy and allocates separate temporary vertex, index and material vectors while simplifying.
- An editor sun bake could accumulate sun-only indirect lobes on a fixed world grid, then discard surface captures and scratch. Disable local lights, sky and emission, freeze the sun and reset history. Page fixed cells across the scene, retaining visibility and a time key. Keep direct sun live. A scrolling camera cache alone cannot cover the whole scene. No snapshot serializer is part of the experiment.

## Reproduce

Use PowerShell 7 and [the supervisor](../../.github/skills/divide-smoke/SKILL.md) with the shared per-user GPU queue. Use a clean shell. If this checkout predates the queue, temporarily use the supervisor at 6ab4b57e28 for every invocation and restore it afterwards. Do not nest queue wrappers. Keep roots between retries. Check timeline, selected attempt, events, both PNGs, validation output and result for every run.

```powershell
$d = 'G:/t3/gi262-repeat'
./Tools/GI/Capture.ps1 -Root "$d/t3" -Tier 3 -Backend Vulkan -View cornell,cold,control,window,canopy,reveal,travel,flight,day
$a = (Get-Content "$d/t3/cornell-Vulkan/state.json" -Raw | ConvertFrom-Json).attempt
$gpu = (Select-String '^GPU uuid=([a-fA-F0-9]{32}) ' "$a/events.log").Matches[0].Groups[1].Value
./Tools/GI/Capture.ps1 -Root "$d/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View cornell,window,canopy
./Tools/GI/Capture.ps1 -Root "$d/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View cold,control -StopAfter 59
./Tools/GI/Capture.ps1 -Root "$d/extended" -Tier 3 -Backend Vulkan -View cold,control -StopAfter 220
$env:DVD_GI_NEUTRAL = '1'
./Tools/GI/Capture.ps1 -Root "$d/neutral" -Tier 3 -Backend Vulkan -View canopy
$env:DVD_GI_NEUTRAL = $null
foreach ($api in 'Vulkan','OpenGL')
{
    $settings = @{ Backend=$api; ExpectedGPU=$gpu; At1440=$true; Perf=$true }
    ./Tools/GI/Capture.ps1 @settings -Root "$d/scope3" -Tier 3 -View atrium,war,flight,travel -StopAfter 360 -Scopes
    ./Tools/GI/Capture.ps1 @settings -Root "$d/scope2" -Tier 2 -View atrium,war -StopAfter 360 -Scopes
    foreach ($tier in 0,3,2)
    {
        ./Tools/GI/Capture.ps1 @settings -Root "$d/perf$tier" -Tier $tier -View atrium,war -StopAfter 600
    }
}
./Tools/GI/Capture.ps1 -Root "$d/matched" -Tier 3 -Backend Vulkan -At1440 -Perf -View atrium,war -StopAfter 119
./Tools/GI/Capture.ps1 -Root "$d/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View travel,flight -StopAfter 189
./Tools/GI/Capture.ps1 -Root "$d/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View day -StopAfter 119
$env:DVD_GI_RAYS = '54'
./Tools/GI/Capture.ps1 -Root "$d/full" -Tier 3 -Backend Vulkan -View control,window
./Tools/GI/Capture.ps1 -Root "$d/scopeFull" -Tier 3 -Backend Vulkan -At1440 -Perf -Scopes -View atrium -StopAfter 360
$env:DVD_GI_RAYS = $null
$env:DVD_GI_TRIANGLES = '16384'
./Tools/GI/Capture.ps1 -Root "$d/scopeDense" -Tier 3 -Backend Vulkan -At1440 -Perf -Scopes -View atrium,flight -StopAfter 360
$env:DVD_GI_TRIANGLES = $null
python ./Tools/GI/RasterMetrics.py $d
./Tools/GI/Raster.ps1 -Root $d -Reference H:/t3/gi261/radiance -Cycles H:/t3/gi259/cycles
```

Open index.html locally. The previews are embedded. Original PNG links require the local capture directories. Use Regions.ps1 on the PNGs. Open metrics.csv for summaries and each scope run's raster.csv for individual GPU samples. The capture column includes the dirty check. Shadow and Relight together measure the update after capture. Submit is CPU command recording in microseconds, excluding driver execution and initial upload. The per-scope distribution drops the first 64 samples. The shared tracks split the cut across samples 181 and 182. At 16,667 µs per step, step 180 lands 60 µs into the 1 ms transition. Compare both costs and report their peak separately. Travel stops its fast leg at 2.5 s, while flight keeps moving until 3 s. The metrics script checks for gaps in both streams and assumes the observed result delay of three engine steps on Vulkan or six on OpenGL. Check the delay on other systems. Whole-frame GPU numbers use 32-present block means after dropping 128 warmup presents. Compare unscoped runs against Off on the same API to include receiver costs. Keep initial capture and recapture spikes separate from steady-state medians.

## Check colour transfer

Use the named [regions](Regions.ps1) on the full PNGs. Keep camera, exposure and the direct light unchanged. On the shaded floor calculate green minus the average of red and blue. The sign should be positive and neutralising only the canopy GI albedo should remove most of the tint. At 3.1 m the underside lies below the nearest 0.5 m grid centre at 3.25 m. A lookup in the hit cell alone drops this bounce.

For the hidden spot, compare cold and control at 20, 60, 120 and 150 as in the [fixture rules](README.md). Check the spatial distribution too. The axial sample of a coarse face can give a small distant reflector a disproportionate share of the hemisphere. Check the screened wall and window separately because finer sampling alone cannot detect a lookup on the wrong side of a wall. The Cycles spot power and display transform differ from Divide's. Avoid calibrating a light multiplier against the final PNG.

## Check adaptive sampling

Capture the same travel sequence on the fixed 3×3, fixed 7×7 and adaptive branches. Compare the exposed and screened patches at presents 190, 200 and 210 with each run's own held endpoint at 300. Inspect the whole wall for local colour patches. Check the first frames of cold too, while the light is still off. Compare steady noise separately from the response after the switch.

For Low, run travel with the default cadence and again with `DVD_GI_PERIOD=4`. Inspect the screened room and the horizontal transition on the exposed wall at presents 190 and 300. To isolate grid coverage, repeat with `DVD_GI_GRID=12` at the same ray budget and period. This also enables refinement.

For flight, report slow and fast capture distributions, both cut samples and the first captures after stopping. Inspect the early samples in Sponza's raster.csv as well. A cheaper initial capture can shift work into subsequent frames. Compare the combined capture, shadow and relighting costs during refinement because the promotion frame integrates a whole cubemap.
