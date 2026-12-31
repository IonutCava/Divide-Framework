# 0041 · Navigation tile cache compression

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The navigation tile cache keeps every heightfield layer of a navigation mesh resident, so tiles can be rebuilt when obstacles or geometry change, and saves the layers to disk. Detour leaves layer compression to the engine. Divide stored layers uncompressed. On a large outdoor terrain at walkable resolution, the cache then held far more memory than the navigation mesh itself. Most layers describe flat ground and compress very well.

A layer is compressed once when it is baked and decompressed every time its tile is rebuilt, which can happen during play.

## Decision

Compress tile cache layers with LZ4: the high-compression encoder when a layer is baked and the standard decoder when a tile is rebuilt. The level is a navigation setting in `EngineConfig.h`. Store each baked layer in a buffer of its compressed size. Detour allocates for incompressible data, and the cache would otherwise keep that allocation.

LZ4 was chosen because its decoder is among the fastest available, and rebuilds can run during play. It has a long record in the runtime asset archives of shipped games across PC, console and mobile. It is small, portable and BSD-2-Clause licensed, and vcpkg provides it on every supported platform. Formats that compress further decode more slowly, for a smaller gain than the step from uncompressed layers.

## Consequences

Tile cache memory and file size drop to a fraction of the uncompressed layers. Baking pays the high-compression encoder once per layer on worker threads. Changing the codec or its stream format requires a tile cache version bump, which rejects old caches and rebuilds them once. The navigation grid limit also grew from 2,048 to 8,192 tiles. An older engine refuses to build a larger grid, so rolling back the executable also means restoring a navigation cell or tile size that the older engine accepts. See the [tile cache](../../Source/AI/PathFinding/NavMeshes/DetourTileCache/DivideTileCache.cpp) and its [tests](../../Source/UnitTests/Test-Engine/NavMeshTileCacheTests.cpp).
