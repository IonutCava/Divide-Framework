# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [string]$Root = 'H:\t3\gi260',
    [string]$Cycles = 'H:\t3\gi259\cycles'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
function Get-GIImage([string]$run, [string]$view, [string]$api, [int]$frame)
{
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
function Show-GICard([string]$title,[string]$file)
{
    if (!$file -or !(Test-Path $file)) { return }
    $image = [Drawing.Image]::FromFile($file)
    $preview = [Drawing.Bitmap]::new($image,800,450)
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
$noise = @(
    Measure-GIControl t0 'Off'
    Measure-GIControl t3 'High'
    Measure-GIControl vis 'High + visibility'
    Measure-GIControl rays48 'High, 48 rays'
)
$sections = foreach ($view in 'cold','control','cornell','window','canopy','atrium','war','city','day','travel','flight')
{
    $frame = if ($view -in 'cold','control') { 60 } else { 0 }
    $cards = @(
        Show-GICard 'Off' (Get-GIImage t0 $view Vulkan $frame)
        Show-GICard 'High · Vulkan' (Get-GIImage t3 $view Vulkan $frame)
        Show-GICard 'High · OpenGL' (Get-GIImage t3 $view OpenGL $frame)
        Show-GICard 'High + visibility' (Get-GIImage vis $view Vulkan $frame)
        Show-GICard 'High, 48 rays' (Get-GIImage rays48 $view Vulkan $frame)
        Show-GICard 'No CSM, High' (Get-GIImage sun $view Vulkan $frame)
        Show-GICard 'No CSM, High without sun bounce' (Get-GIImage sky $view Vulkan $frame)
        Show-GICard 'No CSM, High with opaque crown' (Get-GIImage opaque $view Vulkan $frame)
        Show-GICard 'Single bounce' (Get-GIImage single $view Vulkan $frame)
        Show-GICard 'Cycles' "$Cycles/$view.png"
        Show-GICard 'CSM disabled · Off' (Get-GIImage nocsm $view Vulkan $frame)
        Show-GICard 'Medium · Vulkan' (Get-GIImage t2 $view Vulkan $frame)
        Show-GICard 'Low · Vulkan' (Get-GIImage t1 $view Vulkan $frame)
    )
    if ($cards.Count -gt 1) { "<section><h2>$view</h2><div>$cards</div></section>" }
    if ($view -in 'atrium','war')
    {
        foreach ($api in 'Vulkan','OpenGL')
        {
            $tiers = @(
                Show-GICard 'Off' (Get-GIImage perf0 $view $api 0)
                Show-GICard 'Medium' (Get-GIImage perf2 $view $api 0)
                Show-GICard 'High' (Get-GIImage perf3 $view $api 0)
                Show-GICard 'High + visibility' (Get-GIImage perfvis $view $api 0)
            )
            if ($tiers.Count -gt 1) { "<section><h2>$view $api / 1440p Release</h2><div>$tiers</div></section>" }
        }
        $low = @(
            Show-GICard 'Off' (Get-GIImage igpu0 $view Vulkan 0)
            Show-GICard 'Low' (Get-GIImage igpu1 $view Vulkan 0)
            Show-GICard 'Low, reduced sampling' (Get-GIImage tune $view Vulkan 0)
        )
        if ($low.Count -gt 1) { "<section><h2>$view integrated Vulkan / 1080p Release</h2><div>$low</div></section>" }
    }
    if ($view -in 'cold','travel','day','flight')
    {
        $times = switch ($view)
        {
            cold { 20,60,120,150 }
            day { 10,60,120,180,240 }
            default { 40,150,180,190 }
        }
        $run = if ($view -eq 'flight' -and (Test-Path "$Root/cut/flight-Vulkan/state.json")) { 'cut' } else { 't3' }
        $motion = foreach ($i in $times) { Show-GICard "Present $i" (Get-GIImage $run $view Vulkan $i) }
        if ($motion) { "<section><h2>$view · Vulkan sequence</h2><div>$motion</div></section>" }
    }
}
@"
<!doctype html><meta charset="utf-8"><title>Mesh SDF · Divide</title>
<style>body{font:16px system-ui;color:#eceff5;background:#16191e;margin:3vw}h2{text-transform:capitalize}div{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(360px,100%),1fr));gap:16px}img{width:100%}section{border-top:1px solid #424651;margin-top:16px}p{color:#b4cfeb}</style>
<h1>Diffuse GI · Mesh distance fields</h1>
<p>Can world probes pick up light behind the camera without leaking through the divider?</p>
<p>Volumetrics and god rays off. Compare the left wall against the screened right wall. Cold and control use present 60. Open locally for original PNGs.</p>
<p>Use Control for noise with the light held off. Compare Cornell and Window with sun shadow cascades (CSM) disabled to distinguish direct shadow errors. Check Canopy with the same direct light and different bounce settings. The far city centre lies outside the probe volume.</p>
<section><h2>Fixed camera noise</h2>
<p>Mean per-pixel standard deviation of display luma (0-255), sampled every ninth pixel at presents 60 through 150 in steps of ten. Lower means steadier. Includes all sources of temporal variation.</p>
<table cellpadding="6"><tr><th>Vulkan control</th><th>Exposed</th><th>Screened</th><th>Full frame</th></tr>$noise</table></section>
$($sections -join [Environment]::NewLine)
"@ | Set-Content "$Root/index.html" -Encoding utf8
