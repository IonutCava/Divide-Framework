# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [Parameter(Mandatory)][string]$Root,
    [Parameter(Mandatory)][ValidateSet('Vulkan','OpenGL')][string]$Backend,
    [Parameter(Mandatory)][ValidateSet('atrium','war','city','cold','control','cornell','window','canopy','travel','day','flight','reveal')][string[]]$View,
    [string]$ExpectedGPU = '',
    [int]$StopAfter = 0
)
$ErrorActionPreference = 'Stop'
foreach ($name in $View)
{
    $scene = switch ($name)
    {
        'atrium' { 'TestGLTF' }
        'war' { 'WarScene' }
        { $_ -in 'city','flight' } { 'GICity' }
        default { 'GIGreybox' }
    }
    $project = if ($scene -eq 'WarScene') { 'Games' } else { 'Rendering Experiments' }
    $sequence = $name -in 'travel','day','flight','cold','control','reveal'
    $count = if ($StopAfter) { $StopAfter } elseif ($name -in 'cold','control','reveal') { 150 } elseif ($sequence) { 300 } else { 60 }
    $out = Join-Path $Root "$name-$Backend"
    $options = @(
        '-NoProfile','-File',"$PSScriptRoot/../FrameworkSmokeTest.ps1",
        '-OutputRoot',$out,'-Backend',$Backend,'-Project',$project,'-Scene',$scene,
        '-DiagnosticPresents',$count,'-RenderTimeoutSeconds',600,'-SkipUnitTests',
        '-CameraScript',"$PSScriptRoot/$name.camtrack",'-CameraStepUS',16667,'-FreezeSimulation'
    )
    if ($Backend -eq 'OpenGL')
    {
        if (!$ExpectedGPU) { throw 'Pass the UUID from the Vulkan events.log' }
        $options += @('-ExpectedGPU',$ExpectedGPU)
    }
    elseif ($sequence)
    {
        $options += @('-CaptureRange',"1-$count",'-CaptureEvery',10)
    }
    pwsh @options
    if ($LASTEXITCODE) { throw "$name failed. Inspect $out/timeline.log before retrying." }
    $attempt = (Get-Content "$out/state.json" -Raw | ConvertFrom-Json).attempt
    if (!((Get-Content "$out/timeline.log" -Tail 5) -match 'diagnostic completed')) { throw 'Incomplete' }
    if (!(Select-String -Path "$attempt/result.txt" -Pattern '^status=success$') -or
        (Select-String -Path "$attempt/result.txt" -Pattern '^frame_capture_truncated=1'))
    {
        throw "Invalid result in $attempt"
    }
    Write-Host "$name saved under $attempt"
}
