# 0071 · Adding scene nodes from the editor

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Anyone, human or agent, should be able to build a whole scene in the editor. Each place that added nodes had its own dialog and its own code. They offered different node types, left some of them out, and made nodes that a saved scene did not bring back.

## Decision

- **One menu.** The hierarchy's add button, its context menu and the Object menu draw the same [entries](../../Source/Editor/NodeCatalogue.cpp). A test names any scene node type or component that has neither an entry nor a stated reason for its absence.
- **Templates are node files.** Each entry names a file in [NodeTemplates](../../Assets/NodeTemplates/), laid out like a saved node. The [creator](../../Source/Editor/NodeCreator.cpp) gives it to the [scene loader](../../Source/Scenes/Scene.cpp), so a new node and a reloaded one take the same path.
- **No questions first.** A node appears at once with default values and is edited in the property panel. Only an entry that needs files, such as a model or a terrain, asks before it creates the node.
- **Impossible entries stay visible.** They are disabled and say why, so the menu always has the same shape.
- **A terrain is a folder of files.** Its dialog and its settings in the property panel write [that folder](../../Source/Environment/Terrain/TerrainFolder.cpp) at once, not when the scene is saved. Every scene that uses the folder changes with it, and Undo writes the previous files back until another scene is opened. The [terrain editor](../../Source/Editor/TerrainEditor.cpp) loads the changed terrain next to the old one, which stays in the scene until the new one is ready.
- **Own ground materials use the shipped layout.** The terrain settings turn a user's colour, roughness, normal and height images into a [ground material](../../Source/Environment/Terrain/GroundMaterial.cpp): one folder for each texture quality, next to the shipped ones, so a terrain treats both the same. Every size is written even from smaller images, because one texture array holds all layers. Heights are centred, ready for the height blending in [decision 0009](0009-parallax-occlusion-mapping.md). The folders stay when a terrain is removed.
- **Deleted nodes stay in memory for Undo.** The editor keeps what the scene would save for a node and everything below it, and Undo gives that to the scene loader. The node that comes back is a new one, so other undo steps for its fields are gone. Deleting asks first only for a node that the scene doesn't save, because Undo can't bring that back. Duplicating uses the same data to make a copy under a new name.
- **The sky and the sun are optional.** A scene can have either, both or neither. The first directional light becomes the sun.

Nodes go to the selected node, or to the root. The scene graph changes at the end of the frame.

## Consequences

Defaults change without a build. A property that is not saved cannot be a template default either, which exposes missing serialisation early. A new node type needs loader support before it can have an entry.
