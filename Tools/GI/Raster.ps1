# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [string]$Root = 'G:\t3\gi262',
    [string]$Reference = 'H:\t3\gi261\radiance',
    [string]$Cycles = 'H:\t3\gi259\cycles'
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/GalleryHelpers.ps1"
$Baseline = "$Reference/sdf"
function Show-RasterSection([string]$view,[string]$heading,[int]$frame=0)
{
    $large = $view -in 'atrium','war'
    $target = if ($large) { 'scope3' } else { 't3' }
    $match = if ($large) { 'perf3' } else { 't3' }
    $off = if ($large) { 'voxel-perf0' } else { 'sdf-t0' }
    $primary = Get-GIImage $target $view Vulkan $frame
    $label = 'Raster High · Vulkan'
    if ($large)
    {
        $matched = Get-GIImage matched $view Vulkan 120
        if ($matched) { $primary = $matched; $label += ' · 120' }
        else { $label += ' · scoped run, later sample' }
    }
    if (!$primary -or !(Test-Path $primary)) { return }
    "<section id='$view'><h2>$heading</h2><div class='cards'>"
    Show-GICard $label $primary
    $glLabel = if ($large) { 'Raster High · OpenGL · scoped run, later sample' } else { 'Raster High · OpenGL' }
    Show-GICard $glLabel (Get-GIImage $target $view OpenGL $frame)
    $referenceFrame = if ($large) { 120 } else { $frame }
    Show-GICard 'SDF High · Vulkan' (Get-GIImage "sdf-$match" $view Vulkan $referenceFrame)
    Show-GICard 'Voxel High · Vulkan' (Get-GIImage "voxel-$match" $view Vulkan $referenceFrame)
    Show-GICard 'GI Off · Vulkan' (Get-GIImage $off $view Vulkan $referenceFrame)
    Show-GICard 'Cycles' "$Cycles/$view.png"
    if ($view -eq 'canopy') { Show-GICard 'Raster · neutral canopy GI' (Get-GIImage neutral canopy Vulkan 0) }
    Show-GICard 'Raster · all 54 texels' (Get-GIImage full $view Vulkan $frame)
    if ($large)
    {
        Show-GICard 'Raster Medium · Vulkan · later sample' (Get-GIImage scope2 $view Vulkan 0)
        Show-GICard 'Raster High · denser mesh · later sample' (Get-GIImage scopeDense $view Vulkan 0)
    }
    '</div>'
    if ($view -eq 'window')
    {
        '<h3>Room wall approaching the opening</h3><p>Display luma averaged over two columns and 120 rows. Distances in pixels at 1080p.</p>'
        '<table><tr><th>Distance</th><th>208</th><th>138</th><th>98</th><th>68</th><th>43</th><th>18</th><th>3</th></tr>'
        Measure-GIRim $primary 'Raster'
        foreach ($item in @{ SDF='sdf-t3'; Voxel='voxel-t3'; Cycles='cycles' }.GetEnumerator() | Sort-Object Key)
        {
            $file = if ($item.Key -eq 'Cycles') { "$Cycles/window.png" } else { Get-GIImage $item.Value window Vulkan 0 }
            if ($file -and (Test-Path $file)) { Measure-GIRim $file $item.Key }
        }
        '</table>'
    }
    '</section>'
}

function Show-RasterSequence([string]$title,[string[]]$views,[int[]]$steps)
{
    $frames = foreach ($n in $steps)
    {
        $cards = foreach ($view in $views)
        {
            $run = if ($view -in 'cold','control' -and (Test-Path "$Root/extended/$view-Vulkan/state.json")) { 'extended' } else { 't3' }
            Show-GICard "$view · $n" (Get-GIImage $run $view Vulkan $n)
        }
        if ($cards) { "<div class='cards' data-step='$n'>$cards</div>" }
    }
    if ($frames)
    {
        "<section class='sequence'><h2>$title</h2><label>Present <output></output><input type='range' min='0' max='$($frames.Count-1)' value='0'></label>$frames</section>"
    }
}
$page = @(
    Show-RasterSection 'cornell' 'Cornell box'
    Show-RasterSection 'canopy' 'Tree canopy'
    Show-RasterSection 'window' 'Window'
    Show-RasterSection 'cold' 'Hidden spot on · 60' 60
    Show-RasterSection 'control' 'Spot held off · 60' 60
    if ((Get-GIImage t3 control Vulkan 150) -and (Test-Path "$Reference/sdf/t3/control-Vulkan/state.json"))
    {
        '<section><h2>Fixed camera stability</h2><p>Mean per-pixel luma deviation, control presents 60–150 at intervals of 10.</p><table><tr><th>Vulkan</th><th>Exposed</th><th>Screened</th><th>Full frame</th></tr>'
        Measure-GIControl t3 'Raster'
        Measure-GIControl full 'Raster · all 54 texels'
        Measure-GIControl sdf-t3 'SDF'
        Measure-GIControl voxel-t3 'Voxel'
        Measure-GIControl sdf-t0 'Off'
        '</table></section>'
    }
    Show-RasterSection 'atrium' 'Sponza · 1440p'
    Show-RasterSection 'war' 'WarScene · 1440p'
    Show-RasterSection 'day' 'Near noon · 11:56' 120
    Show-RasterSection 'travel' 'Fox and moving camera · 150' 150
    if (Get-GIImage t3 travel OpenGL 190)
    {
        '<section><h2>Travel after the cut · 190</h2><div class="cards">'
        foreach ($api in 'Vulkan','OpenGL') { Show-GICard "Raster · $api" (Get-GIImage t3 travel $api 190) }
        '</div></section>'
    }
    Show-RasterSection 'flight' 'VirtualCity after the cut · 190' 190
    Show-RasterSequence 'Hidden spot · on after 30 and off after 120' @('cold','control','reveal') (1..22 | ForEach-Object {$_*10})
    Show-RasterSequence 'Camera travel · cut just after 180' @('travel','flight') (1..30 | ForEach-Object {$_*10})
    Show-RasterSequence 'Solar sweep · 04:00 to 20:00, then night' @('day') @(10,30,60,90,120,150,180,210,240,300)
)
@"
<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Raster probes / Divide</title>
<style>
body{font:16px/1.45 system-ui;background:#14171b;color:#ecf0f4;margin:auto;padding:2.5vw;max-width:1780px}
h1,h2{letter-spacing:-.025em}h2{margin-top:0}a,output{color:#8de3dc}
section{padding:24px 0;border-top:1px solid #384048;overflow:auto}.cards{display:grid;grid-template-columns:repeat(3,1fr);gap:15px}
img{width:100%;display:block;border-radius:5px}p{color:#c0cbd5;margin:8px 0 18px}input{width:65%;vertical-align:middle;margin:0 18px 16px;accent-color:#8de3dc}
th,td{text-align:right;padding:5px 12px;border-bottom:1px solid #394047;font-variant-numeric:tabular-nums}th:first-child{text-align:left}
[hidden]{display:none}.sequence .cards{grid-template-columns:repeat(auto-fit,minmax(min(420px,100%),1fr))}
@media(max-width:900px){.cards{grid-template-columns:1fr 1fr}}@media(max-width:540px){.cards{grid-template-columns:1fr}}
</style>
<h1>Divide · raster probes</h1>
<p>Can cached surface captures relight unseen walls and keep up with a moving camera?</p>
<p>RX 9070 XT · fixed exposure 3.273 · bloom, auto-exposure, god rays and volumetrics off. Select a preview for its original PNG.
<a href="#canopy">Canopy</a> · <a href="#window">Window rim</a> · <a href="#cold">Hidden light</a> · <a href="#atrium">Sponza</a> · <a href="#day">Day</a> · <a href="metrics.csv">Timings</a></p>
<p>Divide uses a shadowed point and an emissive panel in Cornell. Cycles uses an area source, its own display transform and half resolution. Compare colour and visibility. The three moving sequences below use Vulkan raster captures.</p>
$($page -join [Environment]::NewLine)
<script>
for(const s of document.querySelectorAll('.sequence')){
  const input=s.querySelector('input'),frames=s.querySelectorAll('[data-step]')
  input.oninput=()=>{frames.forEach((f,i)=>f.hidden=i!==+input.value);s.querySelector('output').value=frames[input.value].dataset.step}
  input.oninput()
}
</script></html>
"@ | Set-Content "$Root/index.html" -Encoding utf8
