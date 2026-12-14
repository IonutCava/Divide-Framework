---
applyTo: "Source/Rendering/**,Source/Platform/Video/**,Source/Managers/*RenderPass*,Source/Managers/Headers/*RenderPass*,Source/Core/Kernel.cpp,assets/shaders/**"
---

Start at the [rendering map](../../docs/architecture/index.md#rendering). Follow the [coordinate and colour conventions](../../docs/decisions/0016-rendering-conventions.md). For binding changes check declarations, reflection, cache versions, pipeline compatibility and both backend layouts. Run [shader tests](../../Source/UnitTests/Test-Engine/ShaderCompilerTests.cpp) and [smoke the affected scene](../skills/divide-smoke/SKILL.md).
