# 0025 · Scene View and gameplay camera ownership

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted 2026-12-13.

## Context

The editor used to show its own camera by installing it as the first player's gameplay override. Scenes use the same override for their own views, so pausing or stepping could clear or replace a camera the scene had chosen. Rendering and picking could not tell which camera the user was looking through.

## Decision

Gameplay owns every player camera and its override. The [editor](../../Source/Editor/Headers/Editor.h) never writes an override, and a player camera never resolves to the editor camera. Rendering, picking and viewport tools use the display camera ([`ProjectManager::displayCamera`](../../Source/Managers/Headers/ProjectManager.h)): the gameplay cameras during Play and standalone runs, and a single editor view while editing. [Scene View](../../Source/Editor/Widgets/DockedWindows/SceneViewWindow.cpp) controls may copy or link poses between the two cameras, but never transfer ownership or write an overridden, scripted or target-driven camera. Copying or linking transfers position and orientation only: the editor camera has its own lens, and framing a shot must not change the game's field of view or clip planes.

## Consequences

Code that persists or simulates asks for the gameplay camera; code that draws or picks asks for the display camera. Saves and resets during a simulation keep the captured player pose. Editing collapses split screen to one view. Separate simultaneous editor and game views are future intent and would add an editor render stage rather than another player.
