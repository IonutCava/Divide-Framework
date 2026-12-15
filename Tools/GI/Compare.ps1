# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [string]$Root = 'H:\t3\gi261\radiance\voxel',
    [string]$Baseline = 'H:\t3\gi261\radiance\sdf',
    [string]$Cycles = 'H:\t3\gi259\cycles',
    [string]$Output = (Join-Path $Root 'index.html')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
function Get-GIImage([string]$run, [string]$view, [string]$api, [int]$frame)
{
    if ($run.StartsWith('sdf-'))
    {
        $Root = $Baseline
        $run = $run.Substring(4)
    }
    $state = "$Root/$run/$view-$api/state.json"
    if (!(Test-Path $state)) { return }
    $path = (Get-Content $state -Raw | ConvertFrom-Json).attempt
    $valid = (Test-Path "$path/result.txt") -and (Select-String '^status=success$' "$path/result.txt") -and
        !(Select-String '^frame_capture_truncated=1' "$path/result.txt")
    if (!$valid -and (!$frame -or $api -eq 'Vulkan')) { return }
    if ($frame -and $api -eq 'Vulkan') { return "$path/frames/frame-{0:d6}.png" -f $frame }
    if ($frame -and (!$valid -or !(Select-String "^presents=$frame$" "$path/result.txt")))
    {
        # A full OpenGL sweep ends at 150. Find the last successful matching terminal frame.
        $match = Get-ChildItem "$Root/$run/$view-$api/attempt-*/result.txt" |
            Sort-Object LastWriteTime -Descending | Where-Object {
                (Select-String '^status=success$' $_.FullName) -and
                (Select-String "^presents=$frame$" $_.FullName) -and
                !(Select-String '^frame_capture_truncated=1' $_.FullName)
            } | Select-Object -First 1
        if (!$match) { return }
        $path = $match.DirectoryName
    }
    return "$path/scene.png"
}
function Show-GICard([string]$title,[string]$file,[switch]$Rim)
{
    if (!$file -or !(Test-Path $file)) { return }
    $image = [Drawing.Image]::FromFile($file)
    if ($Rim)
    {
        $scale = $image.Width / 1920.0
        $crop = [Drawing.Rectangle]::new(320*$scale,260*$scale,480*$scale,480*$scale)
        $preview = $image.Clone($crop,$image.PixelFormat)
    }
    else
    {
        $preview = [Drawing.Bitmap]::new($image,800,450)
    }
    $stream = [IO.MemoryStream]::new()
    try
    {
        $preview.Save($stream,[Drawing.Imaging.ImageFormat]::Jpeg)
        $data = [Convert]::ToBase64String($stream.ToArray())
        $url = ([uri][IO.Path]::GetFullPath($file)).AbsoluteUri
        "<article><a href='$url'><img alt='$title' src='data:image/jpeg;base64,$data'></a><p>$title</p></article>"
    }
    finally
    {
        $stream.Dispose()
        $preview.Dispose()
        $image.Dispose()
    }
}
function Measure-GIControl([string]$run, [string]$label)
{
    $frames = @()
    try
    {
        foreach ($present in 6..15)
        {
            $file = Get-GIImage $run control Vulkan ($present * 10)
            if (!$file -or !(Test-Path $file)) { return }
            $bitmap = [Drawing.Bitmap]::new($file)
            $frames += $bitmap
            if ($bitmap.Width -ne 1920 -or $bitmap.Height -ne 1080) { return }
        }
        $cells = foreach ($rect in @(@(365,475,614,691),@(1306,475,1555,691),@(0,0,1920,1080)))
        {
            $deviations = for ($x = $rect[0]; $x -lt $rect[2]; $x += 9)
            {
                for ($y = $rect[1]; $y -lt $rect[3]; $y += 9)
                {
                    $sum = $squares = 0.0
                    foreach ($frame in $frames)
                    {
                        $pixel = $frame.GetPixel($x,$y)
                        $luma = .2126*$pixel.R + .7152*$pixel.G + .0722*$pixel.B
                        $sum += $luma
                        $squares += $luma*$luma
                    }
                    [Math]::Sqrt([Math]::Max(0.0,$squares/10.0 - $sum*$sum/100.0))
                }
            }
            '<td>{0:N2}</td>' -f ($deviations | Measure-Object -Average).Average
        }
        "<tr><th>$label</th>$cells</tr>"
    }
    finally
    {
        foreach ($frame in $frames) { $frame.Dispose() }
    }
}
function Measure-GIRim([string]$file,[string]$label)
{
    $image = [Drawing.Bitmap]::new($file)
    try
    {
        $scale = $image.Width / 1920.0
        $cells = foreach ($x in 410,480,520,550,575,600,615)
        {
            $sum = 0.0
            foreach ($y in 480..599)
            {
                foreach ($u in $x..($x+1))
                {
                    $p = $image.GetPixel([Math]::Floor($u*$scale),[Math]::Floor($y*$scale))
                    $sum += .2126*$p.R + .7152*$p.G + .0722*$p.B
                }
            }
            '<td>{0:N1}</td>' -f ($sum/240)
        }
        "<tr><th>$label</th>$cells</tr>"
    }
    finally
    {
        $image.Dispose()
    }
}
function Show-CanopyColour
{
    $cases = [ordered]@{
        'sdf-t0'='Off'; 'sdf-t3'='SDF High'; t3='Voxel High'; cycles='Cycles'
        'sdf-neutral'='SDF / neutral canopy GI'; neutral='Voxel / neutral canopy GI'
        'sdf-porous'='SDF / porous canopy'; porous='Voxel / porous canopy'
    }
    $rows = foreach ($key in $cases.Keys)
    {
        $file = if ($key -eq 'cycles') { "$Cycles/canopy.png" } else { Get-GIImage $key canopy Vulkan 0 }
        if (!$file -or !(Test-Path $file)) { continue }
        $shade = & "$PSScriptRoot/Regions.ps1" -View canopy -Image $file | Where-Object Region -eq shade
        $green = $shade.G - ($shade.R + $shade.B) / 2
        '<tr><th>{0}</th><td>{1:F1}</td><td>{2:F1}</td><td>{3:F1}</td><td>{4:+0.0;-0.0;0.0}</td></tr>' -f $cases[$key],$shade.R,$shade.G,$shade.B,$green
    }
    "<h3>Floor in the canopy shadow</h3><p>Mean display RGB on the floor just left of the trunk, from 0 to 255. Compare each High row with its neutral canopy control to isolate the colour carried by probe rays.</p><table><tr><th>Vulkan / reference</th><th>Red</th><th>Green</th><th>Blue</th><th>Green minus mean of red and blue</th></tr>$rows</table>"
}
function Show-CornellColour
{
    $images = [ordered]@{
        'Off' = Get-GIImage sdf-t0 cornell Vulkan 0
        'SDF High' = Get-GIImage sdf-t3 cornell Vulkan 0
        'Voxel High' = Get-GIImage t3 cornell Vulkan 0
        'Cycles' = "$Cycles/cornell.png"
        'Voxel / panel GI off' = Get-GIImage darkpanel cornell Vulkan 0
        'Voxel / sky off' = Get-GIImage nosky cornell Vulkan 0
    }
    $patches = 'leftWall','rightWall','tallBox','shortBox','leftShadow','rightShadow'
    $rows = foreach ($label in $images.Keys)
    {
        $file = $images[$label]
        if (!$file -or !(Test-Path $file)) { continue }
        $samples = & "$PSScriptRoot/Regions.ps1" -View cornell -Image $file
        $cells = foreach ($region in $patches)
        {
            $sample = $samples | Where-Object Region -eq $region
            '<td title="RGB {0} / {1} / {2}">{3:+0.0;-0.0;0.0}</td>' -f $sample.R,$sample.G,$sample.B,($sample.R-$sample.G)
        }
        "<tr><th>$label</th>$cells</tr>"
    }
    if ($rows)
    {
        "<h3>Colour on neutral surfaces</h3><p>Mean red minus green in the displayed image (0–255 per channel). Positive values lean red, negative values lean green. Hover for RGB. The wall samples are on the back wall. Cycles also has a warm emissive panel, so compare the left-to-right change within each row.</p><table><tr><th>Vulkan / reference</th><th>Back left</th><th>Back right</th><th>Tall box</th><th>Short box</th><th>Left shadow</th><th>Right shadow</th></tr>$rows</table>"
    }
}
$noise = @(
    Measure-GIControl sdf-t0 'Off'
    Measure-GIControl sdf-t3 'SDF'
    Measure-GIControl t3 'Voxel'
    Measure-GIControl novis 'Voxel / visibility off'
    Measure-GIControl nofilter 'Voxel / spatial filter off'
    Measure-GIControl sdf-open 'SDF / visibility and spatial filter off'
    Measure-GIControl open 'Voxel / visibility and spatial filter off'
)
$sections = foreach ($view in 'cornell','window','cold','control','canopy','atrium','war','day','travel','flight')
{
    $frame = if ($view -in 'cold','control') { 60 } else { 0 }
    if ($view -eq 'flight') { $frame = 190 }
    if ($view -eq 'day') { $frame = 120 }
    $refRun = 'sdf-t3'
    $cards = @(
        Show-GICard 'Off' (Get-GIImage sdf-t0 $view Vulkan $frame)
        Show-GICard 'SDF High' (Get-GIImage $refRun $view Vulkan $frame)
        Show-GICard 'Voxel High' (Get-GIImage t3 $view Vulkan $frame)
        Show-GICard 'Cycles' "$Cycles/$view.png"
        if ($view -eq 'cornell') { Show-GICard 'Voxel / panel GI off' (Get-GIImage darkpanel $view Vulkan $frame) }
        Show-GICard 'SDF / neutral canopy GI' (Get-GIImage sdf-neutral $view Vulkan $frame)
        Show-GICard 'Voxel / neutral canopy GI' (Get-GIImage neutral $view Vulkan $frame)
        Show-GICard 'SDF / porous canopy' (Get-GIImage sdf-porous $view Vulkan $frame)
        Show-GICard 'Voxel / porous canopy' (Get-GIImage porous $view Vulkan $frame)
        Show-GICard 'Voxel / sky off' (Get-GIImage nosky $view Vulkan $frame)
        Show-GICard 'Voxel / visibility off' (Get-GIImage novis $view Vulkan $frame)
        Show-GICard 'Voxel / spatial filter off' (Get-GIImage nofilter $view Vulkan $frame)
        Show-GICard 'SDF / visibility and spatial filter off' (Get-GIImage sdf-open $view Vulkan $frame)
        Show-GICard 'Voxel / visibility and spatial filter off' (Get-GIImage open $view Vulkan $frame)
        Show-GICard 'SDF High / OpenGL' (Get-GIImage sdf-t3 $view OpenGL $frame)
        Show-GICard 'Voxel High / OpenGL' (Get-GIImage t3 $view OpenGL $frame)
        Show-GICard 'Off / no CSM' (Get-GIImage sdf-nocsm $view Vulkan $frame)
        if ($view -eq 'canopy')
        {
            foreach ($run in 'sun','opaque')
            {
                Show-GICard "SDF / $run / no CSM" (Get-GIImage "sdf-$run" $view Vulkan 0)
                Show-GICard "Voxel / $run / no CSM" (Get-GIImage $run $view Vulkan 0)
            }
        }
    )
    if ($cards.Count -gt 1 -and (Get-GIImage t3 $view Vulkan $frame))
    {
        $title = if ($view -eq 'day') { 'Day / near noon (11:56, present 120)' } else { $view }
        "<section id='$view'><h2>$title</h2><div>$cards</div>"
        if ($view -eq 'cornell') { Show-CornellColour }
        if ($view -eq 'canopy') { Show-CanopyColour }
        '</section>'
    }
    if ($view -eq 'window' -and (Get-GIImage t3 window Vulkan 0))
    {
        $cases = [ordered]@{
            cycles='Cycles'; 'sdf-t3'='SDF'; t3='Voxel'
            novis='Visibility off'; nofilter='Spatial filter off'; nosky='Sky off'
            open='Visibility and spatial filter off'; nearest='Nearest probe / visibility and spatial filter off'; nosun='No sun bounce'
            one='Single bounce'; hemisphere='Single bounce / room-facing rays only'; 'sdf-t0'='GI off'
        }
        $rows = @()
        $crops = foreach ($run in $cases.Keys)
        {
            $file = if ($run -eq 'cycles') { "$Cycles/window.png" } else { Get-GIImage $run window Vulkan 0 }
            if (!$file -or !(Test-Path $file)) { continue }
            $rows += Measure-GIRim $file $cases[$run]
            Show-GICard $cases[$run] $file -Rim
        }
        "<section id='rim'><h2>Left window jamb</h2><p>Read left to right towards the opening. Compare the shape of the gradient across sampling modes.</p><p>The room-facing test removes courtyard-facing directions from Single bounce. This also discards some valid sky and reflected light. Mean display luma (0-255) at the indicated pixel distance from the opening on the room wall, averaged across two columns and rows 480-599. Cycles uses the same normalised region.</p><table cellpadding='6'><tr><th>Distance</th><th>208</th><th>138</th><th>98</th><th>68</th><th>43</th><th>18</th><th>3</th></tr>$rows</table><div>$crops</div></section>"
    }
    if ($view -in 'atrium','war')
    {
        foreach ($api in 'Vulkan','OpenGL')
        {
            $tiers = @(
                Show-GICard 'Off' (Get-GIImage perf0 $view $api 0)
                Show-GICard 'SDF High' (Get-GIImage sdf-perf3 $view $api 0)
                Show-GICard 'Voxel High' (Get-GIImage perf3 $view $api 0)
                Show-GICard 'Cycles' "$Cycles/$view.png"
                Show-GICard 'Voxel Medium' (Get-GIImage perf2 $view $api 0)
                Show-GICard 'Voxel Medium tuned' (Get-GIImage tune2 $view $api 0)
                Show-GICard 'Voxel High tuned' (Get-GIImage tune3 $view $api 0)
            )
            if ($tiers.Count -gt 1 -and (Get-GIImage perf3 $view $api 0)) { "<section id='$view-$api'><h2>$view $api / 1440p Release</h2><div>$tiers</div></section>" }
        }
        $low = @(
            Show-GICard 'Off' (Get-GIImage igpu0 $view Vulkan 0)
            Show-GICard 'SDF Low' (Get-GIImage sdf-igpu1 $view Vulkan 0)
            Show-GICard 'Voxel Low' (Get-GIImage igpu1 $view Vulkan 0)
            Show-GICard 'Voxel Low, reduced sampling' (Get-GIImage tune $view Vulkan 0)
        )
        if ((Get-GIImage sdf-igpu1 $view Vulkan 0) -and (Get-GIImage igpu1 $view Vulkan 0) -and (Get-GIImage igpu0 $view Vulkan 0)) { "<section><h2>$view integrated Vulkan / 1080p Release</h2><div>$low</div></section>" }
    }
    if ($view -in 'cold','travel','day','flight')
    {
        $times = switch ($view)
        {
            cold { 20,60,120,150 }
            day { 10,60,120,180,240 }
            default { 40,150,180,190 }
        }
        $motion = foreach ($i in $times)
        {
            $ref = 'sdf-t3'
            $stamp = if ($view -eq 'day') { '≈ {0:hh\:mm} (present {1})' -f [TimeSpan]::FromMinutes(240 + 4*($i-1)),$i } else { $i }
            Show-GICard "SDF $stamp" (Get-GIImage $ref $view Vulkan $i)
            Show-GICard "Voxel $stamp" (Get-GIImage t3 $view Vulkan $i)
            Show-GICard "SDF OpenGL $i" (Get-GIImage sdf-motion $view OpenGL $i)
            Show-GICard "Voxel OpenGL $i" (Get-GIImage motion $view OpenGL $i)
        }
        if ($motion -and (Get-GIImage t3 $view Vulkan 10))
        {
            $heading = if ($view -eq 'day') { 'Day–night sweep / 04:00 to 20:00' } else { "$view / matched sequence" }
            $layout = if ($view -eq 'day') { ' class="sweep"' } else { '' }
            "<section><h2>$heading</h2><div$layout>$motion</div></section>"
        }
    }
}
@"
<!doctype html><meta charset="utf-8"><title>Diffuse GI / SDF and Voxel HDDA / Divide</title>
<style>a{color:#83e7ff}table{border-collapse:collapse;margin-bottom:24px;font-variant-numeric:tabular-nums}td,th{padding:7px 12px;border-bottom:1px solid #424651;text-align:right}th:first-child{text-align:left}article{min-width:0}body{font:16px system-ui;color:#eceff5;background:#16191e;margin:3vw}h2{text-transform:capitalize}div{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(360px,100%),1fr));gap:16px}img{width:100%}section{border-top:1px solid #424651;margin-top:16px}p{color:#b4cfeb}@media(min-width:760px){.sweep{grid-template-columns:repeat(2,minmax(0,1fr))}}section{overflow-x:auto}</style>
<h1>Diffuse GI / Mesh distance fields and hierarchical voxels</h1>
<p><a href="#cornell">Cornell</a> / <a href="#canopy">Canopy</a> / <a href="#atrium-Vulkan">Sponza atrium</a> / <a href="#day">Day</a> / <a href="#window">Window</a> / <a href="#rim">Window rim</a> / <a href="#cold">Hidden light</a> / <a href="#noise">Noise</a></p>
<p>High on Vulkan unless labelled. Both tracers use directional probes, blended grids, temporal filtering and visibility checks unless labelled otherwise. The greybox crown is solid in Divide and Cycles. Neutral canopy GI preserves its luminance and removes colour only at probe hits. Porous canopy samples gaps. Sun and opaque compare those coverage modes with cascaded shadows disabled.</p>
<p>Off keeps the engine's ambient lighting. Both tracers use the same probe ray directions, so sampling patterns can match. Cornell uses a point light and a warm emitting panel. Panel GI off removes the panel's contribution to probes while keeping its visible material. Sky off removes only the light returned by rays that miss.</p>
<p>Divide uses fixed exposure 3.273 with auto-exposure, bloom, volumetrics and god rays off. Atrium contains only Sponza, the sky and the sun. Cycles uses its own display transform. Cold and control use present 60. Open locally for original PNGs.</p>
<p>Use Control for noise with the light held off. Compare High with the neutral and porous canopy controls under matching direct light. The no-CSM views have no sun shadow on the floor and clip highlights. The far city centre lies outside the probe volume.</p>
$($sections -join [Environment]::NewLine)
<section id="noise"><h2>Fixed camera noise</h2>
<p>Mean per-pixel standard deviation of display luma (0-255), sampled every ninth pixel at presents 60 through 150 in steps of ten. Lower means steadier. Includes all sources of temporal variation.</p>
<table cellpadding="6"><tr><th>Vulkan control</th><th>Exposed</th><th>Screened</th><th>Full frame</th></tr>$noise</table></section>
"@ | Set-Content -LiteralPath $Output -Encoding utf8
