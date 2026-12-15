# Screen-space lighting experiment

Throwaway branch for [the screen-space question](https://github.com/IonutCava/Divide-Framework/issues/263). Keep it off the integration branches. The starting point is [adaptive raster probes](RASTER.md) at `7c2f827e67`. This is a working baseline with off-camera bounce. It does not select a world-space technique.

## Reproduce

Use the [smoke supervisor](../../.github/skills/divide-smoke/SKILL.md) on Windows with a single render at a time. Use PowerShell 7 in the project root. On this branch temporarily use the queued supervisor from `6ab4b57e28` and restore the original when done. Do not nest queues. Keep output outside the checkout. Use the same adapter on both APIs and inspect timeline, logs, events, result, scene and editor images for the selected attempt. All runs here are diagnostics. Use the [Cycles recipe](README.md#cycles) for the optional Cornell and Window reference PNGs. The timing parser and gallery require the OpenGL 4.6 core profile reported by the test driver.

```powershell
$d = 'H:/t3/gi263'
$env:DVD_GI_SCREEN = '9'
./Tools/GI/Capture.ps1 -Root "$d/settled" -Tier 3 -Backend Vulkan -View cornell,window -StopAfter 600
$a = (Get-Content "$d/settled/cornell-Vulkan/state.json" -Raw | ConvertFrom-Json).attempt
$gpu = (Select-String '^GPU uuid=([a-fA-F0-9]{32}) ' "$a/events.log").Matches[0].Groups[1].Value
$env:DVD_GI_SCREEN = '3'
$env:DVD_GI_SCREEN_DEBUG = '1'
./Tools/GI/Capture.ps1 -Root "$d/coverage" -Tier 3 -Backend Vulkan -View cornell
$env:DVD_GI_SCREEN_DEBUG = $null
$env:DVD_GI_SCREEN = '8'
foreach ($api in 'Vulkan','OpenGL')
{
    ./Tools/GI/Capture.ps1 -Root "$d/perf" -Tier 3 -Backend $api -ExpectedGPU $gpu -View atrium,war -StopAfter 1440 -At1440 -Perf -Scopes
}
python Tools/GI/ScreenMetrics.py "$d/perf" | Set-Content "$d/metrics.csv"
./Tools/GI/Capture.ps1 -Root "$d/repeatPerf" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View atrium -StopAfter 2880 -At1440 -Perf -Scopes
python Tools/GI/ScreenMetrics.py "$d/repeatPerf" | Set-Content "$d/repeat.csv"
$env:DVD_GI_SCREEN = '2'
$env:DVD_GI_CONTACT_ID = '99'
$env:DVD_GI_SCREEN_DEBUG = '1'
./Tools/GI/Capture.ps1 -Root "$d/ids" -Tier 0 -Backend Vulkan -View canopy -StopAfter 80
$env:DVD_GI_SCREEN_DEBUG = $null
./Tools/GI/Capture.ps1 -Root "$d/direct" -Tier 0 -Backend Vulkan -View canopy -StopAfter 80
$env:DVD_GI_CONTACT_ID = $null
$env:DVD_GI_SCREEN = '0'
./Tools/GI/Capture.ps1 -Root "$d/world" -Tier 3 -Backend Vulkan -View cold -StopAfter 150
foreach ($mode in 0,3,7,2,1)
{
    $env:DVD_GI_SCREEN = "$mode"
    ./Tools/GI/Capture.ps1 -Root "$d/m$mode" -Tier 3 -Backend Vulkan -View travel -DenseTravel -StopAfter 210
}
$env:DVD_GI_SCREEN = '3'
./Tools/GI/Capture.ps1 -Root "$d/repeat" -Tier 3 -Backend Vulkan -View travel -DenseTravel -StopAfter 210
foreach ($mode in 3,7)
{
    $env:DVD_GI_SCREEN = "$mode"
    ./Tools/GI/Capture.ps1 -Root "$d/m$mode" -Tier 3 -Backend OpenGL -ExpectedGPU $gpu -View travel -StopAfter 139
}
$env:DVD_GI_SCREEN = $null
./Tools/GI/Screen.ps1 -Root $d -Cycles H:/t3/gi259/cycles
```

## Reading the trials

- Modes 0, 1, 2, 3 and 7 run neither screen effect, bounce, contact, fused and split respectively. Mode 0 allocates no screen payload. Mode 9 steps through these modes every 60 presents on a stationary track. The first sweep overlaps world-probe warmup. Compare frames 360, 420, 480, 540 and 600. The independent travel replays control for this. The 1 ms camera cut spans presents 181 and 182.
- Mode 8 uses the same order in blocks of 144 probe updates on static High tracks. Discard the first sweep. The measurement script matches timestamps to their submission steps using the observed three-frame Vulkan and six-frame OpenGL delays. It checks the expected passes on every step and keeps positions 32 through 135 per block. Report median and p95 of per-frame dispatch sums. The extra main-pass work is estimated by comparing median dispatch plus summed display main scopes against the off block. This includes run-to-run variation in scene work. Exclude world capture, shadow maps and relighting from the screen increment.
- A fused dispatch shares depth reconstruction, the receiver normal and output write. Its two sets of rays have different directions. The split version recomputes the receiver and preserves bounce across a buffer barrier. Report its two scopes once each. Compare fused minus bounce to estimate marginal shadow cost. Do not add a standalone shadow measurement to fused time.
- The per-pixel record holds premultiplied indirect light and coverage, four 16-bit IDs and view depth. All enabled modes reserve the same 16 bytes per half-resolution pixel and one 16-byte header. Split reuses it in place. The half-resolution payload is also allocated in the off interval of a sweep. Existing HDR and depth histories are reused. No screen history is allocated for contacts.
- ID 99 cycles through all eligible lights, then one-based light indices every ten presents in GIContacts. The full-screen diagnostic shows contact blockers in red and bounce coverage in green. Compare each mask to the same frame with debugging off. The two points are separated by 10 cm. The farther one is a non-casting control. Map shadows may already hide a blocked light, so a mask is not a brightness delta.
- Scope is a single perspective view at the two fixture resolutions. Prepass depth excludes surfaces missing from that pass. It carries no per-object caster flag. The previous HDR image can include surfaces absent from depth and specular highlights. The bounce estimate has no dedicated denoiser, and screen misses use the original world term. SSAO is retained on diffuse GI per the map. Test with fixed settings and allow three 8-bit levels per channel for small differences. Inspect changed regions and repeat noise rather than treating individual pixels as a pass/fail test.
