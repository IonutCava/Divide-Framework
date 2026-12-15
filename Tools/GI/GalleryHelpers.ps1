# Copyright (c) 2026 DIVIDE-Studio
Add-Type -AssemblyName System.Drawing
function Get-GIImage([string]$run, [string]$view, [string]$api, [int]$frame)
{
    if ($run.StartsWith('sdf-'))
    {
        $Root = $Baseline
        $run = $run.Substring(4)
    }
    if ($run.StartsWith('voxel-'))
    {
        $Root = "$Reference/voxel"
        $run = $run.Substring(6)
    }
    $state = "$Root/$run/$view-$api/state.json"
    if (!(Test-Path $state)) { return }
    $path = (Get-Content $state -Raw | ConvertFrom-Json).attempt
    $valid = (Test-Path "$path/result.txt") -and (Select-String '^status=success$' "$path/result.txt") -and
        !(Select-String '^frame_capture_truncated=1' "$path/result.txt")
    if (!$valid -and (!$frame -or $api -eq 'Vulkan')) { return }
    if ($frame -and $api -eq 'Vulkan')
    {
        $sample = "$path/frames/frame-{0:d6}.png" -f $frame
        if (Test-Path $sample) { return $sample }
        if (!(Select-String "^presents=$frame$" "$path/result.txt")) { return }
    }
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
