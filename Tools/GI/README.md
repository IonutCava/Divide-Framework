# Diffuse GI comparison inputs

This throwaway branch runs the [raster probe comparison](RASTER.md). See also the [voxel](HDDA.md) and [distance field](SDF.md) experiments. Start each candidate from the same fixture commit. The shared light hook is [UpdateComparisonLights](../../Source/Managers/ProjectManager.cpp) alongside the smoke camera. [The GI smoke override](../../Source/Core/Kernel.cpp) locks manual exposure at 3.273 and disables adaptive exposure, bloom, volumetrics and god rays for every tier, including Off. Keep the config and project files unchanged between candidates.

## Reproduce a run

Use Windows, the [supervised smoke prerequisites](../../.github/skills/divide-smoke/SKILL.md), PowerShell 7 and the checkout root. Use one external root under H:\t3 per candidate and configuration. Keep it through retries. Run one renderer at a time. The first invocation builds the instrumented Debug editor. Allow cold imports and shader compilation to finish.

```powershell
$root = 'H:\t3\gi-next'
$fixed = 'atrium','war','city','cornell','canopy','window'
$motion = 'travel','flight','day'
$pulse = 'cold','control','reveal'
./Tools/GI/Capture.ps1 -Root $root -Backend Vulkan -View ($fixed + $pulse + $motion)
$attempt = (Get-Content "$root/atrium-Vulkan/state.json" -Raw | ConvertFrom-Json).attempt
$gpu = (Select-String '^GPU uuid=([a-fA-F0-9]{32}) ' "$attempt/events.log").Matches[0].Groups[1].Value
./Tools/GI/Capture.ps1 -Root $root -Backend OpenGL -ExpectedGPU $gpu -View ($fixed + $motion)
foreach ($stop in 19,59,119,129,139,149)
{
    ./Tools/GI/Capture.ps1 -Root $root -Backend OpenGL -ExpectedGPU $gpu -View $pulse -StopAfter $stop
}
```

Read each root's timeline and use the attempt recorded in state.json. Preserve earlier attempts. Require a clean diagnostic completion, matching UUID and camera, zero validation messages and no truncated captures. Inspect scene.png, editor.png, result.txt and events.log. Follow the smoke guide on failure. These are diagnostics with unit tests skipped. Use the [profiling guide](../../.github/skills/divide-profile/SKILL.md) separately for measurements. Never time readback or Cycles.

The camera uses world metres, vertical FoV in degrees and 16,667 µs per successful present. Game time is frozen. Vulkan sequences save every tenth present. OpenGL supports the terminal scene capture only. For either backend the terminal capture is made **after** the target count, so replay from process start with `-StopAfter (N-1)` for Vulkan frame N. Check the actual count in result.txt. Never seek directly to the sample. For motion sample 40, 150, 180 and 190 to separate slow movement, fast movement and the cut. Save complete runs for history effects. Recheck every sampled endpoint on both APIs.

## Views

- **atrium** and **war** share a model-space view. GIAtrium contains Sponza at scale 0.016 at the origin with just the sky and sun. WarScene uses 0.03, yaw −52.361042° and translation (749, 6.4, 48). The scene XML replaces Sponza's imported 0.008 root scale. The reference reads both transforms and the first camera key directly. WarScene scenery, lights and HUD are absent in Cycles.
- **city** and **flight** use GICity. It references the bundled VirtualCity GLB once, static at the origin, −90° X and 0.0254 metres per source unit, restoring its native inch conversion. Bounds span roughly 166 × 169 m horizontally. Leave TestGLTF's small non-static exhibit alone. Flight travels slowly then rapidly and cuts to the opposite side between 3.000 and 3.001 s.
- **cornell**, **canopy** and **window** show the original GIGreybox. Walls are 0.10 m thick. The Cornell panel emits above a shadowed point light. A solid crown and trunk stand over the floor outside a 2 × 2 m opening. **travel** moves Fox through the shade, accelerates across the courtyard to the Cornell box and cuts to the corridor at 3 s. The script translates the skinned mesh, leaving skeletal playback frozen. Mask the far-right Fox in fixed views.
- **cold** starts at (0, 1.5, 0) looking down −Z from scene load. Stay there. The red courtyard reflector and shadow-casting spot both lie behind the camera. After 30 presents the spot switches from 0 to 16, then off after 120. Check 20, 60, 120 and 150. The right patch sits behind the return wall and black screen. **control** repeats the same view without the pulse. **reveal** is a separate process facing the reflector to verify the source. Never prime cold with reveal. Save logs-after/console.log lines containing `GI fixture`.
- **day** holds the camera and advances local solar time from 04:00 to 20:00 in four-minute increments through 240 presents, then holds. The scene uses 21 June, latitude −20°, longitude 0°. Sun intensity follows a positive half sine from 06:00 to 18:00, peaking at 8. Present 120 shows the near-noon sample (119 completed presents, 11:56). The terminal capture is night. Compare dawn, noon, dusk and the last 60 presents. Keep the same host time zone. Scene::processTasks consumes each requested time on a subsequent update, refreshing probes and sky. Cached direction can lag the intensity by a tick. Use logged directions and held endpoints for comparisons. This sequence stresses relighting and is unsuitable for steady-state timing.

## Cycles

Use Blender 4.5.9 LTS. The checked-in greybox GLB was made with the same script and the extra argument `--export`. Export only when rebuilding the fixture. No scene download or bake is required.

```powershell
$blender = 'H:\t3\gi259\blender-4.5.9-windows-x64\blender.exe'
& $blender -b --factory-startup -t 6 --python-exit-code 1 -P Tools/GI/reference.py -- "$root/cycles"
./Tools/GI/Regions.ps1 -View cold -Image "$root/cycles/control.png","$root/cycles/cold.png"
```

Divide uses 1920 × 1080, 4× MSAA, FXAA, modified Reinhard and fixed 3.273 exposure. The fixed sun is white, intensity 8, with rays along normalised (0.25, −1, 0.16). Blender maps XYZ to (X, −Z, Y), uses a sun of strength 8, a constant linear world (0.18, 0.21, 0.25), Standard sRGB at 0 EV, 960 × 540, 32 samples, four diffuse bounces, seed 259 and denoising. Local power is illustrative (180 W point and 350 W spot versus Divide multipliers 3 and 16). Cycles omits the Fox, engine fog, SSAO, probes, atmosphere, bloom and game overlays. Material conversion, attenuation and shadow filters differ. Compare spatial response and colour direction across renderers. Absolute pixel equality has no physical meaning here.

## Comparison rules

Use [Regions.ps1](Regions.ps1) on scene PNGs or numbered frames. It reports mean display RGB in 0–255 units at normalised coordinates. Compare the same view, API, resolution and present against a repeat first. Allow 3 levels per patch channel. If exceeded, repeat three times and flag unstable patches. For same-backend frame differences use [SmokeFrameDiff](../SmokeFrameDiff.ps1) at threshold 8 and at most 1% changed unmasked pixels. Exclude the bottom-right axis, sky, load-dependent actors, HUD, foliage, and moving Fox from static checks. Use the named patches for cross-scene comparisons. Inspect the moving silhouette separately.

For cold, subtract the pre-pulse mean from the on mean and subtract the same drift in control. Require exposed red to rise by more than 6 and exceed the green rise by 3. Flag a screened red change above 3 or above 25% of the exposed change. Record recovery to within 3 after switch-off and the first of three consecutive stable samples. These are proposed comparison tolerances, not results for a GI candidate. The current renderer should show no indirect pulse. Check the visible source in reveal first. In Cornell compare the sign of red minus green on the neutral back wall either side. In canopy and window compare shade against sun and interior against exterior. At the cut inspect trails and recovery against the held endpoint. Use city for scale and streaming, not as a Cycles target.


For the 1080p corridor, keep the whole-frame heatmap for inspection. The ceiling and side edges vary even before the pulse. Score only the back-wall rectangle [300,1620) ? [400,730) and apply the same crop to every candidate. From a Windows PowerShell 5.1 session (the diff helper uses .NET Framework System.Drawing), set the two frame directories to the matching attempts and run

```powershell
./Tools/SmokeFrameDiff.ps1 -Directory $coldFrames -ReferenceDirectory $controlFrames -Threshold 8 -MaxChangedFraction 0.01 -Mask '0,0,1920,400','0,730,1920,350','0,400,300,330','1620,400,300,330'
```

The null check above applies to GI off or identical repeats. A working candidate should change the exposed patch with the light on. Use the pulse and leakage criteria for that comparison.
