# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 5.1

<#
.SYNOPSIS
Compares smoke frame captures (frames/frame-KKKKKK.png): consecutive frames of one run, or the same frames of two runs.

.DESCRIPTION
Without -ReferenceDirectory, writes frame-diff.csv into -Directory with one row per consecutive pair: the present
numbers, the compared pixel count, the pixels whose largest channel difference exceeds -Threshold, that count as a
fraction, and the mean and maximum absolute channel difference.

With -ReferenceDirectory, compares each frame in -Directory with the same-named frame in -ReferenceDirectory instead
and writes reference-diff.csv into -Directory with one row per present. Frames that exist in only one directory are
listed and skipped; the run fails when no frame names match.

-Mask x,y,w,h excludes a screen rectangle (repeatable). -Region x,y,w,h restricts every comparison to one screen
rectangle and adds it to the CSV name (frame-diff-x_y_w_h.csv), so one run can be measured per region. -HeatmapDirectory writes one grey-scale difference image per
comparison. -MaxChangedFraction fails the run (exit code 1) when any comparison changes a larger fraction of pixels.
See docs/architecture/rendering.md#scripted-camera-and-frame-sequences.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $Directory,
    [ValidateRange(0, 255)]
    [int] $Threshold = 8,
    [ValidatePattern('^\d+,\d+,\d+,\d+$')]
    [string[]] $Mask = @(),
    [ValidatePattern('^\d+,\d+,\d+,\d+$')]
    [string] $Region = '',
    [string] $HeatmapDirectory = '',
    [string] $ReferenceDirectory = '',
    # Fraction of compared pixels, 0 to 1; negative disables the check.
    [ValidateRange(-1.0, 1.0)]
    [double] $MaxChangedFraction = -1.0
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($env:OS -ne 'Windows_NT')
{
    throw 'SmokeFrameDiff requires Windows (System.Drawing).'
}

$Directory = (Resolve-Path -LiteralPath $Directory).ProviderPath
if ($ReferenceDirectory)
{
    $ReferenceDirectory = (Resolve-Path -LiteralPath $ReferenceDirectory).ProviderPath
}
if ($HeatmapDirectory)
{
    $HeatmapDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($HeatmapDirectory)
}

function Get-FrameCaptures([string] $path)
{
    return @(Get-ChildItem -LiteralPath $path -Filter 'frame-*.png' |
             Where-Object { $_.Name -match '^frame-(\d+)\.png$' } |
             Sort-Object { [int]($_.Name -replace '^frame-(\d+)\.png$', '$1') })
}

function Get-PresentNumber($frame)
{
    return [int]($frame.Name -replace '^frame-(\d+)\.png$', '$1')
}

$frames = @(Get-FrameCaptures $Directory)
if ($ReferenceDirectory)
{
    $referenceByName = @{}
    foreach ($frame in @(Get-FrameCaptures $ReferenceDirectory)) { $referenceByName[$frame.Name] = $frame }
    $onlyCurrent = @($frames | Where-Object { -not $referenceByName.ContainsKey($_.Name) } | ForEach-Object { $_.Name })
    $currentNames = @{}
    foreach ($frame in $frames) { $currentNames[$frame.Name] = $true }
    $onlyReference = @($referenceByName.Keys | Where-Object { -not $currentNames.ContainsKey($_) } | Sort-Object)
    if ($onlyCurrent.Count -gt 0) { Write-Warning "Only in ${Directory}: $($onlyCurrent -join ', ')" }
    if ($onlyReference.Count -gt 0) { Write-Warning "Only in ${ReferenceDirectory}: $($onlyReference -join ', ')" }
    $frames = @($frames | Where-Object { $referenceByName.ContainsKey($_.Name) })
    if ($frames.Count -lt 1)
    {
        throw "No frame-*.png capture in $Directory has a same-named capture in $ReferenceDirectory."
    }
}
elseif ($frames.Count -lt 2)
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

    // masks: x, y, w, h quadruples; region: empty or one x, y, w, h quadruple
    public static Result Compare(byte[] a, byte[] b, int width, int height, int threshold, int[] masks, int[] region, string heatmapPath)
    {
        Result result = new Result();
        long sum = 0;
        byte[] heat = string.IsNullOrEmpty(heatmapPath) ? null : new byte[width * height * 4];
        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                bool masked = region.Length == 4 &&
                              (x < region[0] || x >= region[0] + region[2] || y < region[1] || y >= region[1] + region[3]);
                for (int m = 0; !masked && m + 3 < masks.Length; m += 4)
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
$regionValues = if ($Region) { [int[]]@($Region.Split(',') | ForEach-Object { [int]$_ }) } else { [int[]]@() }
$csvSuffix = if ($Region) { '-' + ($Region -replace ',', '_') } else { '' }

if ($HeatmapDirectory)
{
    [IO.Directory]::CreateDirectory($HeatmapDirectory) | Out-Null
}

$rows = New-Object 'System.Collections.Generic.List[string]'
$summaries = New-Object 'System.Collections.Generic.List[object]'
$culture = [Globalization.CultureInfo]::InvariantCulture

function Add-Comparison([string] $label, [string] $rowPrefix, $result)
{
    $fraction = if ($result.Pixels -gt 0) { $result.Changed / $result.Pixels } else { 0.0 }
    $rows.Add(('{0},{1},{2},{3},{4},{5}' -f $rowPrefix, $result.Pixels, $result.Changed,
               $fraction.ToString('0.000000', $culture), $result.MeanAbs.ToString('0.0000', $culture), $result.MaxAbs))
    $summaries.Add([PSCustomObject]@{ Pair = $label; ChangedFraction = $fraction; MeanAbs = $result.MeanAbs; MaxAbs = $result.MaxAbs })
}

if ($ReferenceDirectory)
{
    $rows.Add('present,pixels,changed_pixels,changed_fraction,mean_abs,max_abs')
    $currentPixels = $null
    $referencePixels = $null
    foreach ($frame in $frames)
    {
        $present = Get-PresentNumber $frame
        $width = 0
        $height = 0
        $referenceWidth = 0
        $referenceHeight = 0
        $currentPixels = [SmokeFrameDiffer]::Load($frame.FullName, [ref]$width, [ref]$height, $currentPixels)
        $referencePixels = [SmokeFrameDiffer]::Load($referenceByName[$frame.Name].FullName, [ref]$referenceWidth, [ref]$referenceHeight, $referencePixels)
        if ($referenceWidth -ne $width -or $referenceHeight -ne $height)
        {
            throw "Frame $present is ${width}x${height}; its reference is ${referenceWidth}x${referenceHeight}."
        }

        $heatmap = if ($HeatmapDirectory) { Join-Path $HeatmapDirectory ('diff-ref-{0:D6}.png' -f $present) } else { $null }
        $result = [SmokeFrameDiffer]::Compare($referencePixels, $currentPixels, $width, $height, $Threshold, $masks, $regionValues, $heatmap)
        Add-Comparison "ref->$present" "$present" $result
    }
    $csv = Join-Path $Directory "reference-diff$csvSuffix.csv"
}
else
{
    $rows.Add('previous,current,pixels,changed_pixels,changed_fraction,mean_abs,max_abs')
    $width = 0
    $height = 0
    $previousPixels = [SmokeFrameDiffer]::Load($frames[0].FullName, [ref]$width, [ref]$height, $null)
    $spare = $null
    $previousPresent = Get-PresentNumber $frames[0]
    for ($index = 1; $index -lt $frames.Count; ++$index)
    {
        $currentWidth = 0
        $currentHeight = 0
        $currentPixels = [SmokeFrameDiffer]::Load($frames[$index].FullName, [ref]$currentWidth, [ref]$currentHeight, $spare)
        $present = Get-PresentNumber $frames[$index]
        if ($currentWidth -ne $width -or $currentHeight -ne $height)
        {
            throw "Frame $present is ${currentWidth}x${currentHeight}; frame $previousPresent is ${width}x${height}."
        }

        $heatmap = if ($HeatmapDirectory) { Join-Path $HeatmapDirectory ('diff-{0:D6}-{1:D6}.png' -f $previousPresent, $present) } else { $null }
        $result = [SmokeFrameDiffer]::Compare($previousPixels, $currentPixels, $width, $height, $Threshold, $masks, $regionValues, $heatmap)
        Add-Comparison "$previousPresent->$present" "$previousPresent,$present" $result

        $spare = $previousPixels
        $previousPixels = $currentPixels
        $previousPresent = $present
    }
    $csv = Join-Path $Directory "frame-diff$csvSuffix.csv"
}

[IO.File]::WriteAllLines($csv, $rows, [Text.UTF8Encoding]::new($false))
Write-Output "Compared $($frames.Count) frames ($($summaries.Count) comparisons); wrote $csv"
$summaries | Sort-Object ChangedFraction -Descending | Select-Object -First 5 |
    Format-Table Pair, @{ Label = 'Changed'; Expression = { $_.ChangedFraction.ToString('P2') } }, @{ Label = 'MeanAbs'; Expression = { $_.MeanAbs.ToString('0.00') } }, MaxAbs -AutoSize |
    Out-String | Write-Output

if ($MaxChangedFraction -ge 0.0)
{
    $failures = @($summaries | Where-Object { $_.ChangedFraction -gt $MaxChangedFraction })
    if ($failures.Count -gt 0)
    {
        Write-Output ("{0} of {1} comparisons changed more than {2} of their pixels: {3}" -f $failures.Count, $summaries.Count,
                      $MaxChangedFraction.ToString('P2', $culture), (($failures | ForEach-Object { $_.Pair }) -join ', '))
        exit 1
    }
}
