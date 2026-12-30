# 0053 · Split-screen shadow cache slots

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. Extends [0047](0047-per-cascade-shadow-refresh.md) and [0026](0026-cached-directional-shadow-coverage.md) for split-screen views.

## Context

Directional shadows keep cascade content between frames. A live cascade is redrawn only when its view changes, and its static base is cached. Both belong to the light. With several local players, each player's pass fits the cascades to its own camera. Every pass therefore overwrites what the previous player left, nothing is reused, and shadow cost grows much faster than the number of views.

## Decision

Assign [cascade layers](../../Source/Rendering/Lighting/ShadowMapping/ShadowMap.cpp) to slots. A slot is one shadow-casting directional light seen by one local player.

- A player's pass draws and samples only its own slots. The refresh and cache state of 0047 belongs to the slot, not the light.
- The live and cached cascades hold the same slots at the same resolution. A slot holds one layer per cascade.
- There are at least two slots. When the active light and player pairs need more, the slot count doubles to the next power of two and every directional cascade halves its resolution, down to a fixed floor ([`MIN_CSM_SLOT_RESOLUTION`](../../Source/EngineConfig.h)). When fewer pairs are active, the count shrinks and the resolution returns.
- A player who leaves and a light that is removed give up their slots at once. A returning player starts with an empty slot, because nothing kept the old one up to date.
- The rule follows `Config::MAX_LOCAL_PLAYER_COUNT` and the directional light limit. No player count is special-cased.
- A change in the slot count, the cascade resolution or the number of cascades per light recreates the cascade targets and drops every cached base.

## Consequences

- One player keeps the single-player layout and resolution. Three or more players, or two players with two shadow-casting lights, halve the cascade resolution once or more. Views shrink as they multiply, so on-screen texel density stays close to the single-view level.
- Cascade memory never exceeds the two-slot layout at the configured resolution and cascade count while the resolution stays above the floor.
- Joining or leaving causes a hitch and one uncached refresh per slot. Players join from the lobby, not mid-match.
- Code that reads the configured cascade resolution or cascade count must read the effective values instead.
