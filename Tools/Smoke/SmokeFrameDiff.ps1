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

Runs on Windows under Windows PowerShell 5.1 or PowerShell 7. See .github/skills/divide-visual-debug/SKILL.md.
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
# Bitmaps are read and written from PowerShell, where both editions resolve System.Drawing at run time. Compiling
# against it needs different references under each edition and .NET version, so the compiled helper takes bytes only.
if (-not ('SmokeFrameComparer' -as [type]))
{
    Add-Type -Language CSharp -TypeDefinition @'
using System;

public static class SmokeFrameComparer
{
    public sealed class Result
    {
        public long Pixels;
        public long Changed;
        public double MeanAbs;
        public int MaxAbs;
    }

    // a, b: width * height BGRA pixels; masks: x, y, w, h quadruples; region: empty or one x, y, w, h quadruple;
    // heat: null or a zeroed width * height BGRA buffer that receives the grey-scale difference
    public static Result Compare(byte[] a, byte[] b, int width, int height, int threshold, int[] masks, int[] region, byte[] heat)
    {
        Result result = new Result();
        long sum = 0;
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
        return result;
    }
}
'@
}

$bitmapFormat = [System.Drawing.Imaging.PixelFormat]::Format32bppArgb

# Arrays are assigned by statement: an if used as an expression sends its result through the pipeline,
# which unrolls a pixel buffer element by element and turns an empty array into $null.
function Read-FramePixels([string] $path, [byte[]] $reuse)
{
    $bitmap = [System.Drawing.Bitmap]::new($path)
    try
    {
        $width = $bitmap.Width
        $height = $bitmap.Height
        $rowBytes = $width * 4
        $pixels = $reuse
        if ($null -eq $pixels -or $pixels.Length -ne $rowBytes * $height)
        {
            $pixels = [byte[]]::new($rowBytes * $height)
        }
        $data = $bitmap.LockBits([System.Drawing.Rectangle]::new(0, 0, $width, $height), [System.Drawing.Imaging.ImageLockMode]::ReadOnly, $bitmapFormat)
        try
        {
            for ($y = 0; $y -lt $height; ++$y)
            {
                [Runtime.InteropServices.Marshal]::Copy([IntPtr]::Add($data.Scan0, $y * $data.Stride), $pixels, $y * $rowBytes, $rowBytes)
            }
        }
        finally
        {
            $bitmap.UnlockBits($data)
        }
    }
    finally
    {
        $bitmap.Dispose()
    }
    return [PSCustomObject]@{ Width = $width; Height = $height; Pixels = $pixels }
}

function Save-Heatmap([byte[]] $heat, [int] $width, [int] $height, [string] $path)
{
    $bitmap = [System.Drawing.Bitmap]::new($width, $height, $bitmapFormat)
    try
    {
        $rowBytes = $width * 4
        $data = $bitmap.LockBits([System.Drawing.Rectangle]::new(0, 0, $width, $height), [System.Drawing.Imaging.ImageLockMode]::WriteOnly, $bitmapFormat)
        try
        {
            for ($y = 0; $y -lt $height; ++$y)
            {
                [Runtime.InteropServices.Marshal]::Copy($heat, $y * $rowBytes, [IntPtr]::Add($data.Scan0, $y * $data.Stride), $rowBytes)
            }
        }
        finally
        {
            $bitmap.UnlockBits($data)
        }
        $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    }
    finally
    {
        $bitmap.Dispose()
    }
}

$maskValues = New-Object 'System.Collections.Generic.List[int]'
foreach ($rect in $Mask)
{
    foreach ($value in $rect.Split(',')) { $maskValues.Add([int]$value) }
}
$masks = $maskValues.ToArray()
[int[]] $regionValues = @()
if ($Region)
{
    $regionValues = $Region.Split(',')
}
$csvSuffix = if ($Region) { '-' + ($Region -replace ',', '_') } else { '' }

if ($HeatmapDirectory)
{
    [IO.Directory]::CreateDirectory($HeatmapDirectory) | Out-Null
}

# Compares two frames from Read-FramePixels and writes the heat map when a path is given.
function Compare-FramePixels($from, $to, [string] $heatmapPath)
{
    $heat = $null
    if ($heatmapPath)
    {
        $heat = [byte[]]::new($to.Pixels.Length)
    }
    $result = [SmokeFrameComparer]::Compare($from.Pixels, $to.Pixels, $to.Width, $to.Height, $Threshold, $masks, $regionValues, $heat)
    if ($heatmapPath)
    {
        Save-Heatmap $heat $to.Width $to.Height $heatmapPath
    }
    return $result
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
        $current = Read-FramePixels $frame.FullName $currentPixels
        $reference = Read-FramePixels $referenceByName[$frame.Name].FullName $referencePixels
        $currentPixels = $current.Pixels
        $referencePixels = $reference.Pixels
        if ($reference.Width -ne $current.Width -or $reference.Height -ne $current.Height)
        {
            throw "Frame $present is $($current.Width)x$($current.Height); its reference is $($reference.Width)x$($reference.Height)."
        }

        $heatmap = if ($HeatmapDirectory) { Join-Path $HeatmapDirectory ('diff-ref-{0:D6}.png' -f $present) } else { $null }
        $result = Compare-FramePixels $reference $current $heatmap
        Add-Comparison "ref->$present" "$present" $result
    }
    $csv = Join-Path $Directory "reference-diff$csvSuffix.csv"
}
else
{
    $rows.Add('previous,current,pixels,changed_pixels,changed_fraction,mean_abs,max_abs')
    $previous = Read-FramePixels $frames[0].FullName $null
    $spare = $null
    $previousPresent = Get-PresentNumber $frames[0]
    for ($index = 1; $index -lt $frames.Count; ++$index)
    {
        $current = Read-FramePixels $frames[$index].FullName $spare
        $present = Get-PresentNumber $frames[$index]
        if ($current.Width -ne $previous.Width -or $current.Height -ne $previous.Height)
        {
            throw "Frame $present is $($current.Width)x$($current.Height); frame $previousPresent is $($previous.Width)x$($previous.Height)."
        }

        $heatmap = if ($HeatmapDirectory) { Join-Path $HeatmapDirectory ('diff-{0:D6}-{1:D6}.png' -f $previousPresent, $present) } else { $null }
        $result = Compare-FramePixels $previous $current $heatmap
        Add-Comparison "$previousPresent->$present" "$previousPresent,$present" $result

        $spare = $previous.Pixels
        $previous = $current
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
