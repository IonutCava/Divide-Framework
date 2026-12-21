# 0045 · Scene wind gusts and vegetation response as data

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

Grass and trees swayed on plane sine waves whose amplitudes and rates were shader constants, with a hand-copied
sum on the CPU for bounds. Every blade moved in step, nothing travelled across a meadow and no scene could tune
its wind without editing shaders. Shader motion also ran on game time, which advances once per fixed tick, so
it stepped at the simulation rate whatever the frame rate.

## Decision

The scene owns the wind. Next to its direction and speed it stores a gust field: patches of stronger wind that
travel downwind. Shaders sample the field by world position, so everything the wind moves meets the same gust at
the same place and time. The shared code knows positions and gusts only, never what is being moved.

The length of the wind's direction is its strength and the wind speed is a rate. Strength scales how far things
bend, and a zero direction is still air. Speed sets how fast gusts cross the scene and how fast water drifts,
does not change how far vegetation bends and cannot be negative. At zero speed the gusts stand still while
vegetation keeps swaying in them, and its shadows keep following it.

Each kind of vegetation owns how it answers the wind. Its amplitudes, rhythms and variety are terrain data, read
with the rest of the vegetation tuning. Vegetation derives its cull padding and bounds from that data, so the
shader and the CPU cannot drift apart. Shape constants that no scene needs to tune stay in the shader.

Shader-driven motion reads game time at the frame being rendered: the last tick minus the part of a tick that
frame interpolation has not reached. It advances every frame, stops with the simulation and stays deterministic
under a fixed capture step. Gameplay still advances only on the fixed tick and never reads the wind's pose.
The clock starts again from zero after a fixed period, so it stays precise in a 32-bit float however long a scene
runs. Periodic motion runs at whole cycles per period and carries on unbroken. The gusts' travel starts again with the
clock, so their layout recurs once a period and fades into its starting state over the period's last seconds.

Every pass that draws moving vegetation reads the same clock and field, so depth, shadows and colour agree.

## Consequences

Changing a scene's gusts or a terrain's response needs no shader edit. Other wind-driven effects can sample the
same field and stay in step with the vegetation. Vertex layouts do not change: variety comes from hashes of
position. Tree tuning reaches the shader as material defines, so changing it rebuilds the tree materials. Wind
poses are a function of time and position, with no stored state, so they cannot be driven by gameplay forces
without a further design.

See [scene wind](../../Source/Scenes/Headers/SceneWind.h), [vegetation wind](../../Source/Environment/Vegetation/Headers/VegetationWind.h),
the [gust field](../../Assets/Shaders/glsl/common/windGust.cmn) and the [tests](../../Source/UnitTests/Test-Engine/TerrainTests.cpp).
