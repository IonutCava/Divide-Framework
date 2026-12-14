# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [Parameter(Mandatory)][ValidateSet('atrium','war','cold','control','window','canopy','cornell','city','reveal')][string]$View,
    [Parameter(Mandatory)][string[]]$Image
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
# Normalised interior patches in the scene buffer, origin at top left.
$regions = switch ($View)
{
    { $_ -in 'cold','control' } { @{ exposed = .19,.44,.32,.64; screened = .68,.44,.81,.64 } }
    'reveal' { @{ reflector = .44,.42,.56,.58 } }
    'cornell' {
        @{
            redSide = .35,.32,.42,.38; greenSide = .58,.32,.65,.38
            leftWall = .35,.40,.42,.45; rightWall = .58,.40,.65,.45
            tallBox = .38,.53,.45,.68; shortBox = .56,.73,.65,.84
            leftShadow = .327,.62,.35,.69; rightShadow = .704,.855,.727,.886
        }
    }
    'canopy' { @{ shade = .34,.84,.43,.90; sun = .06,.85,.15,.92 } }
    'window' { @{ inside = .19,.4,.26,.63; outside = .36,.48,.42,.56 } }
    { $_ -in 'atrium','war' } { @{ blue = .19,.36,.24,.51; red = .69,.46,.74,.58 } }
    'city' { @{ centre = .42,.42,.58,.58 } }
}
foreach ($path in $Image)
{
    $bitmap = [Drawing.Bitmap]::new((Resolve-Path -LiteralPath $path).Path)
    try
    {
        foreach ($key in $regions.Keys | Sort-Object)
        {
            $left,$top,$right,$bottom = $regions[$key]
            $r = $g = $b = $n = 0
            for ($y = [int]($top*$bitmap.Height); $y -lt $bottom*$bitmap.Height; ++$y)
            {
                for ($x = [int]($left*$bitmap.Width); $x -lt $right*$bitmap.Width; ++$x)
                {
                    $pixel = $bitmap.GetPixel($x,$y)
                    $r += $pixel.R
                    $g += $pixel.G
                    $b += $pixel.B
                    ++$n
                }
            }
            [pscustomobject]@{
                View = $View
                Region = $key
                R = [Math]::Round($r/$n,2)
                G = [Math]::Round($g/$n,2)
                B = [Math]::Round($b/$n,2)
                Image = $path
            }
        }
    }
    finally
    {
        $bitmap.Dispose()
    }
}
