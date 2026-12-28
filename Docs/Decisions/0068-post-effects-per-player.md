# 0068 · Post effects per local player

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Local players share one window and one renderer. An effect that belongs to one player's eye, such as aiming down sights or being under water, must not show in the other views. Post effects had one state for every view. All views are also recorded before the first one is submitted, so a value shared by address reaches every view with the last player's content.

## Decision

- The configuration, the editor and the scene stay the base. The camera of a view adds the effects it causes. A [player's own effects](../../Source/Rendering/PostFX/Headers/ViewEffects.h) win over both, except that the depth of field of a camera track wins while the track plays, because the shot was composed with it.
- Keep a player's effects in the [per-player scene state](../../Source/Scenes/Headers/SceneState.h). They end with the player or the scene, and a scene loading in the background cannot reach the visible one.
- Global, one setting for the scene that every view computes with its own camera: ambient occlusion, screen-space shadows, god rays, fog and volumetric scattering, screen-space reflections, bloom, base tone mapping, the scene's colour grading and its look by time of day, and every anti-aliasing, quality or sample count setting. Engine and scene fades cover the whole window.
- Per player, on top of the global base: depth of field, motion blur and any later full-view blur, noise and flash, vignette, underwater, a player's own fade, exposure adaptation and the depth of field of a camera track playing in that view.
- [Scripts](../../Source/Scripting/Headers/SceneScriptBindings.h) can set and clear every one of a player's effects. A script's value ends when the script clears it, fails, is reloaded or is destroyed, and when the simulation is reset, so no broken script leaves a view blurred or faded. Native and script code write the same value and the last write wins, so give each value one owner.
- Planned: a player's colour grading offset on top of the scene's grading.
- Whoever sets the focus, the shared settings, a camera track or a player, also picks the [look of the blur](../../Source/Rendering/PostFX/Headers/DepthOfFieldBlur.h). The standard look stays even and calm for play. Bokeh, with discs in the shape of the lens, is a choice for cutscenes and showcases and never a default. A track without a look of its own takes the shared one.
- Express a player's effects as strengths, so games can fade them. A strength of zero removes the pass from that view.
- Copy per-view values into the command that uses them. Never record a pointer to state that the next view changes.
- Draw the optional passes behind the splash, so that turning one on during play builds no pipeline.

## Consequences

A new post effect must pick a side. Clearing a player's effects needs no backup of the base, and later edits to the base still show. Engine and scene fades keep covering the whole window, on top of a player's own. A game that owns several effects on one player combines them itself, because each player has one set. Launches without a splash build a pipeline the first time an effect is used.
