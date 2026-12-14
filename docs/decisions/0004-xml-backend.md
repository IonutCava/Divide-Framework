# 0004 · XML backend

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for engine serialisation.

## Context

Boost property trees exposed a second path grammar to serializers. Expat alone could neither provide an editable tree nor write files.

## Decision

Use pugixml behind Divide's typed [XML nodes and documents](../../Source/Utility/Headers/XMLNode.h). Preserve valid data, numeric precision and whitespace modes across round trips. Keep case-insensitive lookup for configuration and the launcher. Require non-throwing reads, an unchanged destination on parse failure and tracked allocations.

## Consequences

Formatting may change. Accept only valid XML and keep member-path shortcuts local to configuration and tests. Use [round-trip fixtures](../../Source/UnitTests/Test-Engine/XMLSerializerTests.cpp) to judge compatibility.
