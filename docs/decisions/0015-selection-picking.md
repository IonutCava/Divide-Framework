# 0015 · Selection and picking

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Planned.

## Context

Using the previous rendered frame for drag selection ties input to visibility, camera timing and a GPU. A single bounds sample can miss partly visible objects or let an oversized box obscure its contents.

## Decision

Use one headless point and rectangle query service with physics occlusion. Sample rectangle candidates at multiple points. Only real or query-only shapes occlude. Ignore hits containing the ray origin. Reuse rigid bodies and give selection hulls a separate bounded reserve. Fall back to pickable, non-occluding bounds when needed.

Give the editor a saved viewport filter independent of game eligibility. Gameplay requires an enabled [SelectionComponent](../../Source/ECS/Components/Headers/SelectionComponent.h), ignores editor-only shapes and owns filters and priorities. Resolve ties deterministically by distance and GUID. Record resolved selections with commands.

## Consequences

Accuracy depends on collider authoring. Budget zero warmed allocations, 0.05 ms per point and 1 ms for a 512-candidate rectangle on release. Target at most 16 MiB for editor selection bodies and hulls. Validate in [TestPhysics](../../Projects/Feature%20Tests/Scenes/TestPhysics/).
