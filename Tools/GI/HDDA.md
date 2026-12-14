# Hierarchical voxel comparison

Use [the shared views and region definitions](README.md). For matched captures, keep the renderer, lights, shadows, world AO and probe shaders identical. Create a disposable branch from the voxel commit. Restore the SDF traversal shader and field importer from the paired replay branch, then change the scope labels from `GI HDDA` to `GI SDF` in Renderer and RenderPassManager. Commit the replay before capture. Return to the voxel branch afterwards.

```powershell
git restore --source=prototype/gi-sdf-radiance-replay -- Source/Geometry/Importer/GIPrototype.inl assets/shaders/glsl/giPrototype.glsl
```

Both field layouts store a submesh ID. The [surface table](../../Source/Geometry/Importer/GIMaterials.inl) supplies average albedo and linear HDR emission to [probe hits](../../assets/shaders/glsl/common/giSurface.cmn). This is a static material approximation. It cannot resolve individual texels, dynamic material overrides or the emitting side of a surface.

## Matched captures

Run in PowerShell 7 in the repository root with the instrumented editor prerequisites. Use a clean shell, one renderer at a time and a separate root per configuration. Keep each root across retries. Check actual GPU UUID, result, validation messages and the images as in the fixture guide.

```powershell
$root = 'H:/t3/gi261/radiance/voxel' # use the sibling sdf directory for the reference
./Tools/GI/Capture.ps1 -Root "$root/t3" -Tier 3 -Backend Vulkan -View cold,control,window,cornell,canopy,travel,day,flight
$state = Get-Content "$root/t3/cold-Vulkan/state.json" -Raw | ConvertFrom-Json
$gpu = (Select-String '^GPU uuid=([a-fA-F0-9]{32}) ' "$($state.attempt)/events.log").Matches[0].Groups[1].Value
./Tools/GI/Capture.ps1 -Root "$root/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View cold,control -StopAfter 59
./Tools/GI/Capture.ps1 -Root "$root/t3" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View cornell,window
./Tools/GI/Capture.ps1 -Root "$root/motion" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View travel -StopAfter 149
./Tools/GI/Capture.ps1 -Root "$root/motion" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View flight -StopAfter 189
$env:DVD_GI_VIS = $env:DVD_GI_SPATIAL = '0'
./Tools/GI/Capture.ps1 -Root "$root/open" -Tier 3 -Backend Vulkan -View cold,control
$env:DVD_GI_VIS = $env:DVD_GI_SPATIAL = $null
$env:DVD_GI_NO_CSM = '1'
$env:DVD_GI_OPAQUE = '0'
./Tools/GI/Capture.ps1 -Root "$root/sun" -Tier 3 -Backend Vulkan -View canopy
if ((Split-Path $root -Leaf) -eq 'sdf')
{
    ./Tools/GI/Capture.ps1 -Root "$root/nocsm" -Tier 0 -Backend Vulkan -View cornell,window
}
$env:DVD_GI_OPAQUE = '1'
./Tools/GI/Capture.ps1 -Root "$root/opaque" -Tier 3 -Backend Vulkan -View canopy
$env:DVD_GI_OPAQUE = $env:DVD_GI_NO_CSM = $null
# Also record t0 under the SDF root using tier 0 and the same Vulkan views.
# Run this after capturing both sets from the updated branches.
./Tools/GI/Compare.ps1 -Output H:/t3/gi261/radiance/index.html
```

Use one override per row starting from High. Clear it before the next row. Each control keeps the other lighting and filtering paths active.

| Output directory | Override | Views |
|---|---|---|
| darkpanel | `DVD_GI_EMISSION=0` | cornell |
| nosky | `DVD_GI_SKY=0` | canopy, window, cornell |
| novis | `DVD_GI_VIS=0` | window, control |
| nofilter | `DVD_GI_SPATIAL=0` | window, control |
| neutral | `DVD_GI_NEUTRAL=1` | canopy, window |
| porous | `DVD_GI_OPAQUE=0` | canopy |

For the voxel window investigation reuse the High and Off views. Clear overrides between runs. Use the open settings above with `DVD_GI_NEAREST=1` for nearest, `DVD_GI_NO_SUN=1` for nosun, `DVD_GI_BOUNCE=0` for one. For hemisphere, keep the single-bounce setting and set `DVD_GI_WALL_TEST=1`. This compile-time diagnostic discards positive Z probe rays for the entire scene, with the original divisor. It is meaningful only on the inward-facing jamb. It intentionally loses energy and is unsuitable as a general fix. Clear all overrides and rerun Compare.ps1 after collecting these captures. The gallery samples the room wall to the left of the opening, ending before the bright reveal.

For the gallery, capture atrium and war at present 120 with `-Perf -StopAfter 119` for all tiers below, using `-At1440` on desktop only. Use a separate parent directory for the timings below so the gallery keeps its matched captures.

## Attribution

Use `-Perf -Scopes -StopAfter 600 -View atrium,war` with the same capture script, and keep screenshots out of the timed blocks. For 1440p use `-At1440` and roots perf0, perf2 and perf3 on both APIs. For 1080p Vulkan use `-Adapter <integrated UUID>` and roots igpu0 and igpu1. OpenGL selects the device through the OS. Do not treat the discrete GPU as integrated.

- [Construction](../../Source/Geometry/Importer/GIPrototype.inl) rasterises the same model triangles and colours at source import or geometry reuse. Leaf zero means empty. Three levels of child masks live in the same allocation. The timer splits rasterisation and reduction. There is no serialized voxel cache.
- [Traversal](../../assets/shaders/glsl/giPrototype.glsl) clips rays to the mesh grid and crosses empty regions of width 8, 4, 2 or 1. WarScene terrain and tree columns still limit the step. The binary shell lacks a signed interior. If the occupancy gradient vanishes, use the face where the ray entered the cell.
- [Probes](../../assets/shaders/glsl/common/giUpdate.cmn) and [receiver sampling](../../assets/shaders/glsl/common/giProbes.cmn) are shared by both tracers. Keep axial visibility on for matched High runs. The open control disables the visibility checks and the spatial history filter that uses them. Use `DVD_GI_TRACE_ONLY=1` for the trace root to update probes with receiver sampling disabled. Compare with perf3. The probe scope includes lighting, history and toroidal address calculation. To bound scrolling effects run flight at 1440p with 320 presents in scroll and then fixed with `DVD_GI_FIXED=1`. The second run fixes the grid at the starting eye while the camera moves. Different ray contents can dominate this delta.
- Clear overrides between experiments. In tune3 use 8 rays and a period of 2. In tune2 use 6 rays and a period of 2. Set `DVD_GI_RAYS` and `DVD_GI_PERIOD` accordingly. The period interleaves valid probes and always updates newly exposed cells. For timing in tune use 320 presents at Low with 2 rays, period 4, `DVD_GI_GRID=4`, `DVD_GI_SIZE=96` and `DVD_GI_NEAREST=1` and both open settings. This reduces coverage and drops interpolation. Do not combine nearest lookup with axial visibility.
