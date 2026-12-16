# 0010 · Cooked assets

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Partly adopted. [Source identity](../../Source/Utility/SourceIndex.cpp) is in use. Texture profiles, editor recooking and offline shipping are design intent.

## Context

Settings alone cannot invalidate an asset when its source changes. Bypassing a cache should still exercise the same conversion used for shipping.

## Decision

Key cooked data by version, settings and every source's path and content. In development, disabling the cache means rebuilding and writing the cooked result. Use a versioned profile per texture descriptor because slots serve several purposes. Map separate or packed channels at cook time, with [glTF defaults](0011-gltf-asset-conventions.md) and author overrides. A block-compressed texture load waits for its cook and never uploads the source.

Treat every file an import looked up as a dependency, including lookups that found nothing, so adding a file the lookup prefers invalidates the entry. Never publish an entry whose sources could not be pinned to one content hash, such as a file that changed between reads in one import. Publish entries atomically, by writing a temporary file and renaming it over the entry, so a reader never sees a partial entry.

Plan for background recooking in the editor, publication at frame boundaries and headless offline cooking for shipping. Shipped games should need neither sources nor a cooker. Report missing content once and use a visible placeholder.

## Consequences

Pay conversion costs at load or build time. Release temporary uncompressed data after replacement. Change profiles, shaders and cache versions together. An unreadable or unpinned source costs a recook on every load until it settles, instead of serving stale data.
