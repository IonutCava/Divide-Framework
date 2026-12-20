---
applyTo: "Source/Rendering/**,Source/Platform/Video/**,Source/Managers/*RenderPass*,Source/Managers/Headers/*RenderPass*,Source/Core/Kernel.cpp,Assets/Shaders/**"
---

Start at the [rendering map](../../Docs/Architecture/index.md#rendering). Follow the [coordinate and colour conventions](../../Docs/Decisions/0016-rendering-conventions.md). For binding changes check declarations, reflection, cache versions, pipeline compatibility and both backend layouts. Run [shader tests](../../Source/UnitTests/Test-Engine/ShaderCompilerTests.cpp) and [smoke the affected scene](../skills/divide-smoke/SKILL.md).
