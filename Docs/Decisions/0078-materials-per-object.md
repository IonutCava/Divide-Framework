# 0078 · Materials are edited per object

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Every node gets its own copy of the material of its mesh or shape, and the scene stores what was changed on that copy. The property panel could also push a single setting to all copies and to the source material itself. That had no undo, changed nodes created later in the same session, and hit objects that had been styled on purpose.

## Decision

- **One place.** The [material window](../../Source/Editor/Widgets/DockedWindows/MaterialWindow.cpp) edits a material. The property panel names it and opens the window.
- **An edit changes one object.** "Apply to all" then gives chosen settings to the other objects of the scene that started with the same material, as one undo step. It never changes the source material.
- **"Unique" is saved.** It keeps a material out of "Apply to all" on another object. It changes nothing else.
- **One type for a look.** [MaterialAppearance](../../Source/Geometry/Material/Headers/MaterialAppearance.h) serves compare, reset, undo, copy and paste. It leaves out what belongs to the mesh or the placement, and the render states.
- **The last save is the reference.** The marks for changed settings and the resets both compare with it.
- **Locked while the game plays.** Stop does not restore materials.

Planned: material files that several scenes can share, built on the same type.

## Consequences

Objects that look the same still store their settings one by one, and a later change needs "Apply to all" again. A new material setting needs an entry in `MaterialSetting` and a row in the window. Without them it cannot be compared, undone or copied.
