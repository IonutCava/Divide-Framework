# 0029 · Scene tone mapping

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Scenes can need different exposure and tone curves. They share a renderer and a writable global configuration, and a scene can load while another is still visible.

## Decision

Keep explicit overrides in the [scene render state](../../Source/Scenes/Headers/SceneState.h). Resolve missing values from the current global settings when [recording PostFX](../../Source/Rendering/PostFX/PreRenderBatch.cpp). Save only authored fields with the scene. Transient effects such as fades remain independent of scene authoring.

## Consequences

Each pass pays a small lookup cost. Scene activation needs no backup or restoration of global values, and an inherited field follows later global edits. The [editor](../../Source/Editor/Widgets/DockedWindows/PostFXWindow.cpp) must distinguish scene edits from global edits even when the displayed values match.
