---
applyTo: "Source/Geometry/**,Source/Utility/ImageTools*,Source/Utility/Headers/ImageTools*,Source/Platform/Video/Textures/**,Source/Platform/Video/Buffers/VertexBuffer/**"
---

Use the [asset map](../../Docs/Architecture/index.md#assets-and-world) to locate importers and caches. Preserve shared mesh and submesh ownership. Check cache versions and portability when changing stored data. Verify upload lifetimes on both backends.
