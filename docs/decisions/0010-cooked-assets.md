# 0010 · Cooked assets

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Partly adopted. [Source identity](../../Source/Utility/SourceIndex.cpp) is in use. Texture profiles, editor recooking and offline shipping are design intent.

## Context

Settings alone cannot invalidate an asset when its source changes. Bypassing a cache should still exercise the same conversion used for shipping.

## Decision

Key cooked data by version, settings and every source's path and content. In development, disabling the cache means rebuilding and writing the cooked result. Use a versioned profile per texture descriptor because slots serve several purposes. Map separate or packed channels at cook time, with [glTF defaults](0011-gltf-asset-conventions.md) and author overrides.

Plan for background recooking in the editor, publication at frame boundaries and headless offline cooking for shipping. Shipped games should need neither sources nor a cooker. Report missing content once and use a visible placeholder.

## Consequences

Pay conversion costs at load or build time. Release temporary uncompressed data after replacement. Change profiles, shaders and cache versions together.
