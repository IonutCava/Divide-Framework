# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param([string]$Root = 'H:/t3/gi263', [string]$Cycles = 'H:/t3/gi259/cycles')
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/GalleryHelpers.ps1"
$names = [ordered]@{m0='World only';m1='Bounce';m2='Contact';m3='Both · fused';m7='Both · split'}
function Show-Sweep([string]$view)
{
    "<h2>$view</h2><div>"
    $n = 300
    foreach ($title in $names.Values)
    {
        $n += 60
        Show-GICard "$title · $n" (Get-GIImage settled $view Vulkan $n)
    }
    Show-GICard 'Cycles · reference' "$Cycles/$view.png"
    '</div>'
}
function Show-Track([int]$present)
{
    "<h2>Travel · $present</h2><div>"
    foreach ($key in $names.Keys)
    {
        Show-GICard $names[$key] (Get-GIImage $key travel Vulkan $present)
    }
    '</div>'
}
function Test-ContactIDs([string]$group)
{
    $state = "$Root/$group/canopy-Vulkan/state.json"
    if (!(Test-Path $state)) { return $false }
    $path = (Get-Content $state -Raw | ConvertFrom-Json).attempt
    if (!(Test-Path "$path/logs-after/console.log")) { return $false }
    $log = Get-Content "$path/logs-after/console.log" -Raw
    $slot = 0
    foreach ($name in 'DefaultLight','Fill','POINT','Control','SPOT')
    {
        ++$slot
        if (!$log.Contains("contact=$slot name=$name ")) { return $false }
    }
    return $true
}
function Show-Contacts([string]$group,[string]$title)
{
    "<h2>$title</h2><div>"
    $n = 0
    foreach ($label in 'All eligible','Sun','Second directional','Point','Point · casting disabled','Spot','Unused ID')
    {
        $n += 10
        Show-GICard "$label · $n" (Get-GIImage $group canopy Vulkan $n)
    }
    '</div>'
}
$sources = foreach ($group in 'settled','coverage','world','ids','direct','perf','repeatPerf','m0','m1','m2','m3','m7','repeat')
{
    foreach ($state in Get-ChildItem "$Root/$group/*/state.json" -ErrorAction SilentlyContinue)
    {
        $path = (Get-Content $state.FullName -Raw | ConvertFrom-Json).attempt
        if (!(Test-Path "$path/result.txt") -or !(Select-String '^status=success$' "$path/result.txt")) { continue }
        $api = if ($state.Directory.Name.EndsWith('-OpenGL'))
        {
            if (!(Select-String '4.6.0 Core Profile Context' "$path/logs-after/console.log" -Quiet))
            {
                throw "Expected an OpenGL 4.6 core profile in $path"
            }
            'OpenGL 4.6 core'
        }
        else { 'Vulkan' }
        $head = (Get-Content "$path/head.txt" -Raw).Trim().Substring(0,10)
        "<tr><td>$group</td><td>$($state.Directory.Name)</td><td>$api</td><td>$(Split-Path $path -Leaf)</td><td>$head</td></tr>"
    }
}
$body = @(
    '<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width"><title>Divide · Screen-space comparison</title>'
    '<style>body{font:16px/1.5 system-ui;background:#14181c;color:#eaeff5;margin:2vw}div{display:grid;gap:14px;grid-template-columns:repeat(auto-fit,minmax(min(100%,390px),1fr))}img{display:block;width:100%}h2{border-top:1px solid #49525c;padding-top:18px}a{color:#84dbe4}table{border-collapse:collapse;font-variant-numeric:tabular-nums}td,th{padding:5px 12px;text-align:right;border-bottom:1px solid #374451}p{margin:.4em 0 1em}article{min-width:0}</style>'
    '<h1>Divide · Near-field lighting</h1><p>RX 9070 XT · Raster High · fixed exposure 3.273 · bloom, volumetrics and god rays off. Open a preview for the full PNG.</p>'
    '<p>Vulkan at 1080p. Static views use the second sweep of 60-present intervals after 300 warmup presents. The moving views replay identical camera steps in independent runs. Cycles uses an area emitter in Cornell. Its direct shadows differ from the point light in Divide.</p>'
    Show-Sweep cornell
    Show-Sweep window
    '<h2>Ray coverage</h2><p>Green marks bounce coverage. Red marks any blocked light. Blue indicates a matching depth sample.</p><div>'
    Show-GICard 'Cornell · both' (Get-GIImage coverage cornell Vulkan 0)
    '</div>'
    if (Test-Path "$Root/metrics.csv")
    {
        '<h2>1440p GPU timings · Vulkan and OpenGL 4.6 core</h2><p>Median milliseconds after warmup. Increment includes the main pass relative to world only. Split components already include their own setup. <a href="metrics.csv">All timings</a></p><section style="overflow:auto"><table><tr><th>View</th><th>Mode</th><th>World</th><th>Dispatch</th><th>p95</th><th>Main</th><th>Increment</th></tr>'
        foreach ($r in Import-Csv "$Root/metrics.csv")
        {
            "<tr><td>$($r.scene)</td><td>$($r.mode)</td><td>$($r.world)</td><td>$($r.dispatch)</td><td>$($r.dispatch95)</td><td>$($r.main)</td><td>$($r.delta)</td></tr>"
        }
        '</table></section>'
        if (Test-Path "$Root/repeat.csv")
        {
            '<p><a href="repeat.csv">Sponza OpenGL repeat · three measured sweeps</a></p>'
        }
        '<div>'
        foreach ($view in 'atrium','war')
        {
            foreach ($api in 'Vulkan','OpenGL')
            {
                Show-GICard "$view · $api · end of sweep" (Get-GIImage perf $view $api 0)
            }
        }
        '</div>'
    }
    if (Test-Path "$Root/world")
    {
        '<h2>Off-camera bounce · screen effects off</h2><div>'
        foreach ($n in 30,60,150)
        {
            Show-GICard "Cold · $n" (Get-GIImage world cold Vulkan $n)
        }
        '</div>'
    }
    if (Test-Path "$Root/m0")
    {
        foreach ($p in 125,135,140,145,150,180,181,182,183,190) { Show-Track $p }
        '<h2>OpenGL · travel at 140</h2><div>'
        foreach ($key in 'm3','m7') { Show-GICard $names[$key] (Get-GIImage $key travel OpenGL 140) }
        '</div>'
    }
    if ((Test-ContactIDs ids) -and (Test-ContactIDs direct))
    {
        '<p>Light isolation uses a separate courtyard with the world probes off. Each ID gets ten presents. The two points are neighbours, only one casts shadows.</p>'
        Show-Contacts ids 'Contact masks · one light at a time'
        Show-Contacts direct 'Direct lighting · one contact mask at a time'
    }
    '<h2>Capture sources</h2><p>These diagnostics span several prototype commits. Each row identifies the selected attempt.</p>'
    '<section style="overflow:auto"><table><tr><th>Group</th><th>View</th><th>API</th><th>Attempt</th><th>Commit</th></tr>'
    $sources
    '</table></section>'
    if (Test-Path "$Root/validation.csv") { '<p><a href="validation.csv">Run manifest</a></p>' }
    '</html>'
)
$body | Set-Content "$Root/index.html" -Encoding utf8
