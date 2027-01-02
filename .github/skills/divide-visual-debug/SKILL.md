---
name: divide-visual-debug
description: Diagnose a Divide rendering regression with scene and editor screenshots, deterministic camera sequences, masked frame comparisons or a RenderDoc capture of a specific draw.
---

<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Diagnose a rendering change

Start with [a scene smoke](../divide-smoke/SKILL.md). Check `scene.png` for the game image and `editor.png` for layout and overlays. Record the scene, backend, GPU, settings, camera and expected difference. Keep captures outside the checkout.

## Motion or intermittent artefacts

On Windows, use the smoke skill's `$run` settings for a diagnostic on either backend. Keep timing and allocation experiments separate. Use `orbit` or adapt the [example track](../../../Tools/Smoke/CameraTracks/rise-and-look-down.camtrack). The [camera script tests](../../../Source/UnitTests/Test-Engine/SmokeCameraScriptTests.cpp) cover accepted input.

```powershell
.\Tools\Smoke\FrameworkSmokeTest.ps1 @run -DiagnosticPresents 120 -CameraScript orbit -CameraStepUS 16667 -FreezeSimulation -CaptureRange 61-120 -CaptureEvery 5
```

For GIFs and videos, use a Release build. On Windows, add `-Configuration Release` to a diagnostic with `-CaptureRange` or `-CaptureEvery`. Leave `-PerfMode` off and record after the scene has warmed up. Run acceptance separately in Debug.

For offline animation, add `-FixedCaptureStep` (direct mode `--smokeFixedCaptureStep`). For example, with `$run` set to `Rendering Experiments / LightEngine`:

```powershell
.\Tools\Smoke\FrameworkSmokeTest.ps1 @run -Configuration Release -DiagnosticPresents 84 -CameraScript orbit -FixedCaptureStep -CaptureRange 61-84 -CaptureEvery 4
```

The first counted present samples scene time zero. Each following present advances one [fixed tick](../../../Source/Core/Headers/LoopTimingData.h), including presents skipped by the PNG selection. Exposure and fades follow that clock, as does an optional camera script until its last key. Omit `-CameraStepUS`, `-FreezeSimulation` and `-EditorPaused`. Other step sizes are unsupported. Without the switch, `-CameraStepUS` controls only the camera and simulation keeps its usual timing.

With SDL audio, the run also mixes scene sounds offline, one fixed tick at a time, and writes `audio.wav` beside the attempt's `result.txt`. `audio-ticks.txt` maps each tick to the present that shows it. Before combining them, trim the sound to the tick of the first captured frame. Present 1 shows scene time zero and has no tick, so if the frames start there, delay the sound by one tick instead. Music stays on the audio device and is not in the file.

Check `FIXED_CAPTURE_STEP`, `CAPTURE_TIMING` and `FRAME_CAPTURE` in `events.log` for tick duration, scene time and track time. Application-time effects and load-time variation can still differ between runs. Keep offline captures separate from performance, allocation and acceptance runs.

Check the current attempt's `events.log` for the camera and capture times. Check `frame_capture_truncated` in `result.txt`. Freezing game time cannot remove variation introduced at load. Check animated lights, wind, particles and overlays in the actual scene.

After a successful run, compare consecutive captures with [SmokeFrameDiff](../../../Tools/Smoke/SmokeFrameDiff.ps1). For a before/after comparison, save the first attempt's frames path and pass it as `-ReferenceDirectory` on the second run. The script runs on Windows under Windows PowerShell 5.1 or PowerShell 7.

```powershell
$state = Get-Content -Raw -LiteralPath (Join-Path $run.OutputRoot 'state.json') | ConvertFrom-Json
$frames = Join-Path $state.attempt 'frames'
.\Tools\Smoke\SmokeFrameDiff.ps1 -Directory $frames -Threshold 8
```

Choose a per-channel threshold and `-MaxChangedFraction` for the symptom. Exclude known dynamic rectangles with `-Mask 'x,y,width,height'`, or measure one rectangle with `-Region 'x,y,width,height'`, which adds it to the CSV name so one run can be measured per region. Inspect outliers with `-HeatmapDirectory`. Report skipped frames, masks and tolerances. A low whole-frame difference can still hide a missing object.

## Parallax occlusion mapping

Set `rendering.parallax.quality` to High and use a frozen camera in `Rendering Experiments / TestParallax` with the [mesh](../../../Tools/Smoke/CameraTracks/mesh-pom.camtrack) or [decal](../../../Tools/Smoke/CameraTracks/decal-pom.camtrack) track. Use [terrain](../../../Tools/Smoke/CameraTracks/terrain-pom.camtrack) in `Games / WarScene`. Compare the same present with quality Off. Select a material debug view in the editor or pass `-MaterialDebugView` to a diagnostic smoke run.

- `PARALLAX_HEIGHT` shows the initial filtered height. White is the top of the relief.
- `PARALLAX_DEPTH` shows the hit depth. White means one full relief depth or deeper.
- `PARALLAX_STEPS` maps the visible hit's linear iterations to Turbo from 0 to 32. Zero is black. These three views follow the newest contributing relief decal over its receiver.
- `PARALLAX_SHADOW` shows the lowest combined relief visibility across directional lights. White means no attenuation. Enable self-shadowing globally and on the surface under test.
- `PARALLAX_OVERDRAW` sums decal iterations on the receiver, including clipped marches. Turbo saturates at 64 steps. Black means no decal marched.

Parallax is off in the committed `Config.xml`. Pass `-ParallaxQuality 1` or `2` (direct mode `--smokeParallaxQuality=`) to turn it on for one run.

For counters, use matching diagnostic captures at native resolution with `-MSAASamples 0` and no UI. Search the smoke output for `[ParallaxMetrics]`. The following views encode data, so their colours have no visual meaning.

- `PARALLAX_SOURCES` counts distinct visible material slots, terrain layer indices and decal records. The newest contributing relief decal hides its receiver in this count. Layer indices are local to a terrain, so isolate one terrain per run.
- `PARALLAX_METRICS` counts receiver pixels, terrain layer contributions and all decal marches on those pixels. The average includes zero-step hits. Initial samples, refinement and shadow rays are excluded. Pixels with more than 15 decal rays or 255 steps are reported separately and excluded from totals. The cumulative `failed_height_import_slots` count includes every failed slot, even if another height source succeeds. BC4 load failures are cumulative load events. A cached asset can skip import.

Only tagged, resolved opaque or cutout pixels survive the capture. Blending, resizing and MSAA can corrupt or remove samples. Use ordinary rendering for frame-time measurements.

## Clustered decals

Run a Windows diagnostic on `Rendering Experiments / TestDecals` with `-MaterialDebugView DECAL_HEATMAP`. Let the simulation advance. Check the overlap stack from the [greybox generator](../../../Tools/Assets/GenerateDecalGreybox.py) for white overflow and follow the moving box. The heat map shows cluster coverage. It cannot verify surface shading. For shading, run the [tour track](../../../Tools/Smoke/CameraTracks/testdecals-tour.camtrack) with `-FreezeSimulation`, `-CameraStepUS 16667`, `-CaptureEvery 120` and the debug view off. Each capture lands in the middle of a hold.

For a grazing view of the non-square bullet hole, turn material debug off and set `rendering.parallax.quality` in `Config/Config.xml` to 2. Run the [relief track](../../../Tools/Smoke/CameraTracks/testdecals-relief.camtrack) with `-FreezeSimulation -CameraStepUS 16667 -DiagnosticPresents 150 -CaptureRange 86-110 -CaptureEvery 1`. Check the hold through present 90 for shimmer. Compare matching frames against quality 0, then restore the original setting. For a fixed close-up timing run, use the same track with `-CameraStepUS 1000 -DiagnosticPresents 720 -PerfMode -GpuScopeTimings` and omit capture flags. This keeps the camera on the initial hold inside both quality tiers' distance limits.

For a lighting regression, compare matching `LightEngine` captures with simulation frozen and the debug view off. Use `-ReferenceDirectory` and report the tolerance.

## Missing or incorrect draw

Windows configuration generates Nsight and RenderDoc launch profiles under `Output/Build/<preset>/Profiling/` for the Debug editor.
Open the generated profile for the current checkout.

1. Use a RenderDoc capture to separate missing geometry, bad input and pipeline state. On Windows Vulkan, add `-RenderDocInjectExe` with the absolute path to `renderdoccmd.exe` to a diagnostic. Injection still needs a capture trigger. Connect RenderDoc to the current attempt's `renderdoc/target.json` identity, verify the PID and GPU, and trigger one frame after scene readiness. For OpenGL use RenderDoc directly.
2. Find the pass marker and draw. Check indices, offsets, vertex data, bound resources, depth, blending and output targets before and after the event. Follow the first discrepancy into the [rendering map](../../../Docs/Architecture/index.md#rendering).
3. Recheck the symptom with the same camera and normal validation. Keep replay data local.
