# Mesh field experiment

This records the original mesh-field study. To replay it with directional probes, follow the [matched comparison guide](HDDA.md) instead. Use the [fixture guide](README.md) for scene setup, camera tracks and region definitions. This branch is disposable. Start the next tracer from the shared fixture commit and bring over the probe code and the comparison settings explicitly. Keep the same light pulse, simulation freeze, exposure and camera tracks. Capture sets include an Off run with the same post effects disabled.

## Reproduction

Run from the repository root in PowerShell 7. Start with a clean shell. Use a separate output directory for each combination of settings, and reuse it for retries. Keep the integrated GPU UUID separate from the discrete one. Check the actual device in events.log.

```powershell
$root = 'H:\t3\gi260'
$views = 'cold','control','window','cornell','canopy','travel','day','flight','city'
foreach ($tier in 0,3)
{
    ./Tools/GI/Capture.ps1 -Root "$root/t$tier" -Tier $tier -Backend Vulkan -View $views
    ./Tools/GI/Capture.ps1 -Root "$root/t$tier" -Tier $tier -Backend Vulkan -View atrium,war -At1440
}
$state = Get-Content "$root/t3/cold-Vulkan/state.json" -Raw | ConvertFrom-Json
$gpu = (Select-String '^GPU uuid=([a-fA-F0-9]{32}) ' "$($state.attempt)/events.log").Matches[0].Groups[1].Value
./Tools/GI/Capture.ps1 -Root "$root/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View cold,control -StopAfter 59
./Tools/GI/Capture.ps1 -Root "$root/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View atrium,war -At1440
$env:DVD_GI_VIS = '1'
./Tools/GI/Capture.ps1 -Root "$root/vis" -Tier 3 -Backend Vulkan -View cold,control,cornell,window
$env:DVD_GI_VIS = $null
$env:DVD_GI_NO_CSM = '1'
./Tools/GI/Capture.ps1 -Root "$root/nocsm" -Tier 0 -Backend Vulkan -View cornell,window
$env:DVD_GI_NO_CSM = $null
$env:DVD_GI_BOUNCE = '0'
./Tools/GI/Capture.ps1 -Root "$root/single" -Tier 3 -Backend Vulkan -View cold -StopAfter 60
$env:DVD_GI_BOUNCE = $null
$env:DVD_GI_RAYS = '48'
./Tools/GI/Capture.ps1 -Root "$root/rays48" -Tier 3 -Backend Vulkan -View control
$env:DVD_GI_RAYS = $null
$env:DVD_GI_NO_CSM = '1'
./Tools/GI/Capture.ps1 -Root "$root/sun" -Tier 3 -Backend Vulkan -View canopy
$env:DVD_GI_NO_SUN = '1'
./Tools/GI/Capture.ps1 -Root "$root/sky" -Tier 3 -Backend Vulkan -View canopy
$env:DVD_GI_NO_SUN = $null
$env:DVD_GI_OPAQUE = '1'
./Tools/GI/Capture.ps1 -Root "$root/opaque" -Tier 3 -Backend Vulkan -View canopy
$env:DVD_GI_OPAQUE = $null
$env:DVD_GI_NO_CSM = $null
./Tools/GI/Compare.ps1 -Root $root -Cycles H:/t3/gi259/cycles
```

For Release timings repeat atrium and war with `-Perf -StopAfter 600` in separate roots. Add `-Scopes` for GPU pass attribution. Compare tiers 0, 2 and 3 with `-At1440` on the discrete GPU. Compare 0 and 1 without that switch using `-Adapter <integrated UUID>` on Vulkan. OpenGL uses the OS-selected device. Compare warmed whole-frame GPU time against matched Off, including material shading. The probe scope alone excludes the receiver. Keep loading, readback, frame scopes, API validation and capture sequences separate when interpreting results.

## What to share

- [Probe updates](../../assets/shaders/glsl/common/giUpdate.cmn) require a world distance query, cell pitch, grid dimension and a ray query returning hit position, colour and transmission. Swap [the tracer](../../assets/shaders/glsl/giPrototype.glsl) while retaining the same lighting, sampling, history and coverage.
- [Receiver lookup](../../assets/shaders/glsl/common/giProbes.cmn) uses three camera-centred grids in world coordinates. Match the [dispatch and storage](../../Source/Rendering/Renderer.cpp) and [diffuse integration](../../assets/shaders/glsl/fragmentatoms/IBL.frag). The rolling grid uses packed coordinates modulo 1024 per axis, valid for these paths only. The city centre is beyond the coarsest grid in the aerial view. Judge nearby geometry and the cut separately.
- [Import](../../Source/Geometry/Importer/GIPrototype.inl) flattens one selected model per scene into an approximate signed Manhattan field. It uses material averages and fixture-specific placement. WarScene adds sampled terrain and occupied tree columns. The greybox crown uses a colour and position heuristic. Other props, cutout detail and dynamic contributors are outside this experiment.
- `DVD_GI_SIZE` changes field width and depth in cells. Height is half that value. `DVD_GI_VERSION` forces a cache format test. Change one at a time and inspect the import hash, cache decision and invalidation flags in logs-after/console.log. Each model has one cache slot. A rebuild replaces it.
- The three tiers use 8, 12 and 16 probes per axis per level with 4, 8 and 12 rays per update. Override with `DVD_GI_RAYS`. For the reduced sampling experiment set `DVD_GI_NEAREST=1` and `DVD_GI_RAYS=2` on Low. It reads only the closest probe and can fall back inside solids. Clear both overrides after the run. The visibility variant uses six axial distances per probe. The single-bounce switch removes indirect feedback while keeping temporal accumulation. The sky term approximates daylight. Local lighting uses a bounded subset of the uploaded lights.
