# 0046 · Fixed tick rate

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The fixed tick ran at 30 Hz while the target display rate is 60 Hz. Input reaches gameplay only on a tick, so a key press or mouse movement could wait up to 33 ms before it changed the simulation, and rendering interpolated between poses 33 ms apart. Fast first-person movement needs a shorter interval. Collision already substepped at 60 Hz, so the slower tick saved little physics work.

## Decision

Tick the simulation at the target display rate, 60 Hz, set by `TICK_DIVISOR` in [EngineConfig.h](../../Source/EngineConfig.h). Input, gameplay, physics, AI and scene updates advance on this tick. Collision substeps keep their own rate per second.

## Consequences

Work done once per tick runs twice as often, including scene and AI updates and anything refreshed on the tick, such as shadows of moving casters. A frame catches up at most six ticks, up from four, so the simulation keeps real time down to 10 fps (7.5 fps before). A frame that hits the limit runs up to 100 ms of simulation at once, and below 10 fps the simulation slows down. Replays, recorded commands and tuning counted in ticks must use `TICKS_PER_SECOND` instead of assuming a rate. Tuning expressed in seconds is unaffected.
