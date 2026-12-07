# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 5.1

<#
.SYNOPSIS
Compares consecutive smoke frame captures (frames/frame-KKKKKK.png) and reports how much each pair changed.

.DESCRIPTION
Writes frame-diff.csv into -Directory with one row per consecutive pair: the present numbers, the compared pixel count,
the pixels whose largest channel difference exceeds -Threshold, that count as a fraction, and the mean and maximum
absolute channel difference. -Mask x,y,w,h excludes a screen rectangle (repeatable). -HeatmapDirectory writes one
grey-scale difference image per pair. See docs/architecture/rendering.md#scripted-camera-and-frame-sequences.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $Directory,
    [ValidateRange(0, 255)]
    [int] $Threshold = 8,
    [ValidatePattern('^\d+,\d+,\d+,\d+$')]
    [string[]] $Mask = @(),
    [string] $HeatmapDirectory = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($env:OS -ne 'Windows_NT')
{
    throw 'SmokeFrameDiff requires Windows (System.Drawing).'
}

$Directory = (Resolve-Path -LiteralPath $Directory).ProviderPath
if ($HeatmapDirectory)
{
    $HeatmapDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($HeatmapDirectory)
}

$frames = @(Get-ChildItem -LiteralPath $Directory -Filter 'frame-*.png' |
            Where-Object { $_.Name -match '^frame-(\d+)\.png$' } |
            Sort-Object { [int]($_.Name -replace '^frame-(\d+)\.png$', '$1') })
if ($frames.Count -lt 2)
{
    throw "Need at least two frame-*.png captures in $Directory."
}

Add-Type -AssemblyName System.Drawing
if (-not ('SmokeFrameDiffer' -as [type]))
{
    Add-Type -ReferencedAssemblies System.Drawing -Language CSharp -TypeDefinition @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class SmokeFrameDiffer
{
    public sealed class Result
    {
        public long Pixels;
        public long Changed;
        public double MeanAbs;
        public int MaxAbs;
    }

    public static byte[] Load(string path, out int width, out int height, byte[] reuse)
    {
        using (Bitmap bitmap = new Bitmap(path))
        {
            width = bitmap.Width;
            height = bitmap.Height;
            Rectangle rect = new Rectangle(0, 0, width, height);
            BitmapData data = bitmap.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try
            {
                int rowBytes = width * 4;
                byte[] pixels = (reuse != null && reuse.Length == rowBytes * height) ? reuse : new byte[rowBytes * height];
                for (int y = 0; y < height; ++y)
                {
                    Marshal.Copy(IntPtr.Add(data.Scan0, y * data.Stride), pixels, y * rowBytes, rowBytes);
                }
                return pixels;
            }
            finally
            {
                bitmap.UnlockBits(data);
            }
        }
    }

    // masks: x, y, w, h quadruples
    public static Result Compare(byte[] a, byte[] b, int width, int height, int threshold, int[] masks, string heatmapPath)
    {
        Result result = new Result();
        long sum = 0;
        byte[] heat = string.IsNullOrEmpty(heatmapPath) ? null : new byte[width * height * 4];
        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                bool masked = false;
                for (int m = 0; m + 3 < masks.Length; m += 4)
                {
                    if (x >= masks[m] && x < masks[m] + masks[m + 2] && y >= masks[m + 1] && y < masks[m + 1] + masks[m + 3])
                    {
                        masked = true;
                        break;
                    }
                }
                if (masked)
                {
                    continue;
                }

                int i = (y * width + x) * 4;
                int largest = 0;
                for (int c = 0; c < 3; ++c)
                {
                    int d = Math.Abs(a[i + c] - b[i + c]);
                    sum += d;
                    if (d > largest)
                    {
                        largest = d;
                    }
                }
                ++result.Pixels;
                if (largest > threshold)
                {
                    ++result.Changed;
                }
                if (largest > result.MaxAbs)
                {
                    result.MaxAbs = largest;
                }
                if (heat != null)
                {
                    byte v = (byte)Math.Min(255, largest * 4);
                    heat[i] = v;
                    heat[i + 1] = v;
                    heat[i + 2] = v;
                    heat[i + 3] = 255;
                }
            }
        }
        result.MeanAbs = result.Pixels > 0 ? (double)sum / (result.Pixels * 3) : 0.0;

        if (heat != null)
        {
            using (Bitmap bitmap = new Bitmap(width, height, PixelFormat.Format32bppArgb))
            {
                BitmapData data = bitmap.LockBits(new Rectangle(0, 0, width, height), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
                try
                {
                    for (int y = 0; y < height; ++y)
                    {
                        Marshal.Copy(heat, y * width * 4, IntPtr.Add(data.Scan0, y * data.Stride), width * 4);
                    }
                }
                finally
                {
                    bitmap.UnlockBits(data);
                }
                bitmap.Save(heatmapPath, ImageFormat.Png);
            }
        }
        return result;
    }
}
'@
}

$maskValues = New-Object 'System.Collections.Generic.List[int]'
foreach ($rect in $Mask)
{
    foreach ($value in $rect.Split(',')) { $maskValues.Add([int]$value) }
}
$masks = $maskValues.ToArray()

if ($HeatmapDirectory)
{
    [IO.Directory]::CreateDirectory($HeatmapDirectory) | Out-Null
}

$rows = New-Object 'System.Collections.Generic.List[string]'
$rows.Add('previous,current,pixels,changed_pixels,changed_fraction,mean_abs,max_abs')
$summaries = New-Object 'System.Collections.Generic.List[object]'

$width = 0
$height = 0
$previousPixels = [SmokeFrameDiffer]::Load($frames[0].FullName, [ref]$width, [ref]$height, $null)
$spare = $null
$previousPresent = [int]($frames[0].Name -replace '^frame-(\d+)\.png$', '$1')
for ($index = 1; $index -lt $frames.Count; ++$index)
{
    $currentWidth = 0
    $currentHeight = 0
    $currentPixels = [SmokeFrameDiffer]::Load($frames[$index].FullName, [ref]$currentWidth, [ref]$currentHeight, $spare)
    $present = [int]($frames[$index].Name -replace '^frame-(\d+)\.png$', '$1')
    if ($currentWidth -ne $width -or $currentHeight -ne $height)
    {
        throw "Frame $present is ${currentWidth}x${currentHeight}; frame $previousPresent is ${width}x${height}."
    }

    $heatmap = if ($HeatmapDirectory) { Join-Path $HeatmapDirectory ('diff-{0:D6}-{1:D6}.png' -f $previousPresent, $present) } else { $null }
    $result = [SmokeFrameDiffer]::Compare($previousPixels, $currentPixels, $width, $height, $Threshold, $masks, $heatmap)
    $fraction = if ($result.Pixels -gt 0) { $result.Changed / $result.Pixels } else { 0.0 }
    $rows.Add(('{0},{1},{2},{3},{4},{5},{6}' -f $previousPresent, $present, $result.Pixels, $result.Changed,
               $fraction.ToString('0.000000', [Globalization.CultureInfo]::InvariantCulture),
               $result.MeanAbs.ToString('0.0000', [Globalization.CultureInfo]::InvariantCulture), $result.MaxAbs))
    $summaries.Add([PSCustomObject]@{ Pair = "$previousPresent->$present"; ChangedFraction = $fraction; MeanAbs = $result.MeanAbs; MaxAbs = $result.MaxAbs })

    $spare = $previousPixels
    $previousPixels = $currentPixels
    $previousPresent = $present
}

$csv = Join-Path $Directory 'frame-diff.csv'
[IO.File]::WriteAllLines($csv, $rows, [Text.UTF8Encoding]::new($false))
Write-Output "Compared $($frames.Count) frames ($($summaries.Count) pairs); wrote $csv"
$summaries | Sort-Object ChangedFraction -Descending | Select-Object -First 5 |
    Format-Table Pair, @{ Label = 'Changed'; Expression = { $_.ChangedFraction.ToString('P2') } }, @{ Label = 'MeanAbs'; Expression = { $_.MeanAbs.ToString('0.00') } }, MaxAbs -AutoSize |
    Out-String | Write-Output
