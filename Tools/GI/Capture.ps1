# Copyright (c) 2026 DIVIDE-Studio
#requires -Version 7
param(
    [Parameter(Mandatory)][string]$Root,
    [Parameter(Mandatory)][ValidateSet('Vulkan','OpenGL')][string]$Backend,
    [Parameter(Mandatory)][ValidateSet('atrium','war','city','cold','control','cornell','window','canopy','travel','day','flight','reveal')][string[]]$View,
    [string]$ExpectedGPU = '',
    [ValidateRange(0,3)][int]$Tier = [int]$env:DVD_GI,
    [switch]$Perf,
    [switch]$Scopes,
    [switch]$At1440,
    [string]$Adapter = '',
    [switch]$DenseTravel,
    [int]$StopAfter = 0
)
$ErrorActionPreference = 'Stop'
if ($env:DVD_GI_SCREEN -eq '8' -and (!$Tier -or !$Perf -or !$Scopes -or $StopAfter -lt 1440))
{
    throw 'The timing sweep needs world probes, -Perf -Scopes and at least 1440 presents.'
}
$env:DVD_GI = "$Tier"
$env:DVD_GI_1440 = if ($At1440) { '1' } else { $null }
$env:DVD_GI_GPU = if ($Adapter) { $Adapter } else { $null }
foreach ($name in $View)
{
    $scene = switch ($name)
    {
        { $_ -eq 'canopy' -and $env:DVD_GI_CONTACT_ID -eq '99' } { 'GIContacts'; break }
        'atrium' { 'GIAtrium' }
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
    if ($Perf)
    {
        $options += @('-Configuration','Release','-PerfMode')
        if ($Scopes) { $options += '-GpuScopeTimings' }
    }
    if ($Backend -eq 'OpenGL')
    {
        if (!$ExpectedGPU) { throw 'Pass the UUID from the Vulkan events.log' }
        $options += @('-ExpectedGPU',$ExpectedGPU)
    }
    elseif ($DenseTravel -and $name -eq 'travel' -and !$Perf)
    {
        $options += @('-CaptureRange','120-195','-CaptureEvery',1)
    }
    elseif (($sequence -or $env:DVD_GI_SCREEN -eq 9 -or $env:DVD_GI_CONTACT_ID -eq 99) -and !$Perf)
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
