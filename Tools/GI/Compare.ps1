# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [string]$Root = 'H:\t3\gi261\shadows\voxel',
    [string]$Baseline = 'H:\t3\gi261\shadows\sdf',
    [string]$PreviousVoxel = 'H:\t3\gi261',
    [string]$PreviousSDF = 'H:\t3\gi260',
    [string]$Cycles = 'H:\t3\gi259\cycles',
    [string]$Output = (Join-Path $Root 'index.html')
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
function Get-GIImage([string]$run, [string]$view, [string]$api, [int]$frame)
{
    if ($run.StartsWith('old-'))
    {
        $Root = $PreviousVoxel
        $Baseline = $PreviousSDF
        $run = $run.Substring(4)
    }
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
$noise = @(
    Measure-GIControl sdf-t0 'Off'
    Measure-GIControl sdf-t3 'SDF'
    Measure-GIControl t3 'Voxel'
    Measure-GIControl sdf-vis 'SDF + visibility'
    Measure-GIControl vis 'Voxel + visibility'
)
$sections = foreach ($view in 'cornell','window','cold','control','canopy','atrium','war','day','travel','flight')
{
    $frame = if ($view -in 'cold','control') { 60 } else { 0 }
    if ($view -eq 'flight') { $frame = 190 }
    $refRun = 'sdf-t3'
    $cards = @(
        Show-GICard 'Off' (Get-GIImage sdf-t0 $view Vulkan $frame)
        Show-GICard 'SDF High' (Get-GIImage $refRun $view Vulkan $frame)
        Show-GICard 'Voxel High' (Get-GIImage t3 $view Vulkan $frame)
        Show-GICard 'Cycles' "$Cycles/$view.png"
        Show-GICard 'SDF + visibility' (Get-GIImage sdf-vis $view Vulkan $frame)
        Show-GICard 'Voxel + visibility' (Get-GIImage vis $view Vulkan $frame)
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
    if ($cards.Count -gt 1 -and (Get-GIImage t3 $view Vulkan $frame)) { "<section id='$view'><h2>$view</h2><div>$cards</div></section>" }
    if ($view -in 'cornell','window')
    {
        $pairs = foreach ($run in 'sdf-t0','sdf-t3','t3')
        {
            $label = switch ($run) { 'sdf-t0' { 'GI off' } 'sdf-t3' { 'SDF High' } 't3' { 'Voxel High' } }
            $old = Get-GIImage "old-$run" $view Vulkan 0
            $new = Get-GIImage $run $view Vulkan 0
            if ($old -and $new)
            {
                Show-GICard "$label / before" $old
                Show-GICard "$label / updated" $new
            }
        }
        if ($pairs) { "<section id='$view-controls'><h2>$view / shadow changes</h2><div class='pairs'>$pairs</div></section>" }
    }
    if ($view -eq 'window' -and (Get-GIImage dry window Vulkan 0))
    {
        $cases = [ordered]@{
            cycles='Cycles'; 'sdf-t3'='SDF'; t3='Voxel'; dry='Bloom off'
            dryvis='Axial visibility'; nearest='Nearest probe'; nosun='No sun bounce'
            one='Single bounce'; hemisphere='Single bounce / room-facing rays only'; offdry='GI off'
        }
        $rows = @()
        $crops = foreach ($run in $cases.Keys)
        {
            $file = if ($run -eq 'cycles') { "$Cycles/window.png" } else { Get-GIImage $run window Vulkan 0 }
            if (!$file -or !(Test-Path $file)) { continue }
            $rows += Measure-GIRim $file $cases[$run]
            Show-GICard $cases[$run] $file -Rim
        }
        "<section id='rim'><h2>Left window jamb</h2><p>Read left to right towards the opening. The smooth glow persists without bloom and with axial visibility. Nearest probe sampling turns it into steps. Compare Single bounce with its room-facing control.</p><p>All tests after Voxel disable bloom. The room-facing test removes courtyard-facing directions from Single bounce. The gradient depends on these directions. Removing them also discards valid sky and reflected light and underlights the room. Mean display luma (0-255) at the indicated pixel distance from the opening on the room wall, averaged across two columns and rows 480-599. Cycles uses the same normalised region.</p><table cellpadding='6'><tr><th>Distance</th><th>208</th><th>138</th><th>98</th><th>68</th><th>43</th><th>18</th><th>3</th></tr>$rows</table><div>$crops</div></section>"
    }
    if ($view -in 'atrium','war')
    {
        foreach ($api in 'Vulkan','OpenGL')
        {
            $tiers = @(
                Show-GICard 'Off' (Get-GIImage perf0 $view $api 0)
                Show-GICard 'Medium' (Get-GIImage perf2 $view $api 0)
                Show-GICard 'High' (Get-GIImage perf3 $view $api 0)
                Show-GICard 'SDF High' (Get-GIImage sdf-perf3 $view $api 0)
                Show-GICard 'Voxel Medium tuned' (Get-GIImage tune2 $view $api 0)
                Show-GICard 'Voxel High tuned' (Get-GIImage tune3 $view $api 0)
            )
            if ($tiers.Count -gt 1 -and (Get-GIImage perf3 $view $api 0)) { "<section><h2>$view $api / 1440p Release</h2><div>$tiers</div></section>" }
        }
        $low = @(
            Show-GICard 'Off' (Get-GIImage igpu0 $view Vulkan 0)
            Show-GICard 'SDF Low' (Get-GIImage sdf-igpu1 $view Vulkan 0)
            Show-GICard 'Voxel Low' (Get-GIImage igpu1 $view Vulkan 0)
            Show-GICard 'Low, reduced sampling (320 presents)' (Get-GIImage tune $view Vulkan 0)
        )
        if ($low.Count -gt 1 -and (Get-GIImage igpu1 $view Vulkan 0)) { "<section><h2>$view integrated Vulkan / 1080p Release</h2><div>$low</div></section>" }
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
            Show-GICard "SDF $i" (Get-GIImage $ref $view Vulkan $i)
            Show-GICard "Voxel $i" (Get-GIImage t3 $view Vulkan $i)
            Show-GICard "SDF OpenGL $i" (Get-GIImage sdf-motion $view OpenGL $i)
            Show-GICard "Voxel OpenGL $i" (Get-GIImage motion $view OpenGL $i)
        }
        if ($motion -and (Get-GIImage t3 $view Vulkan 10)) { "<section><h2>$view / matched sequence</h2><div>$motion</div></section>" }
    }
}
@"
<!doctype html><meta charset="utf-8"><title>Voxel HDDA / Divide</title>
<style>.pairs{grid-template-columns:repeat(2,minmax(0,1fr))}a{color:#83e7ff}table{border-collapse:collapse;margin-bottom:24px;font-variant-numeric:tabular-nums}td,th{padding:7px 12px;border-bottom:1px solid #424651;text-align:right}th:first-child{text-align:left}article{min-width:0}body{font:16px system-ui;color:#eceff5;background:#16191e;margin:3vw}h2{text-transform:capitalize}div{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(360px,100%),1fr));gap:16px}img{width:100%}section{border-top:1px solid #424651;margin-top:16px}p{color:#b4cfeb}</style>
<h1>Diffuse GI / Mesh distance fields and hierarchical voxels</h1>
<p><a href="#cornell-controls">Cornell before and after</a> / <a href="#window-controls">Window before and after</a> / <a href="#rim">Window rim</a> / <a href="#cold">Hidden light</a> / <a href="#noise">Noise</a></p>
<p>High on Vulkan unless labelled. Both tracers use the same updated sun shadows, point shadows and world AO. Only cards marked before use the original shaders. Sun and opaque compare partial and opaque foliage with cascaded shadows disabled.</p>
<p>Volumetrics and god rays off. Compare the left wall against the screened right wall. Cold and control use present 60. Open locally for original PNGs.</p>
<p>Use Control for noise with the light held off. Compare Cornell and Window with sun shadow cascades (CSM) disabled to distinguish direct shadow errors. Check Canopy with the same direct light and different bounce settings. The far city centre lies outside the probe volume.</p>
$($sections -join [Environment]::NewLine)
<section id="noise"><h2>Fixed camera noise</h2>
<p>Mean per-pixel standard deviation of display luma (0-255), sampled every ninth pixel at presents 60 through 150 in steps of ten. Lower means steadier. Includes all sources of temporal variation.</p>
<table cellpadding="6"><tr><th>Vulkan control</th><th>Exposed</th><th>Screened</th><th>Full frame</th></tr>$noise</table></section>
"@ | Set-Content -LiteralPath $Output -Encoding utf8
