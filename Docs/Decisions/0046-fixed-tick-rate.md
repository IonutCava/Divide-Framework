# 0046 · Fixed tick rate

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The fixed tick ran at 30 Hz while the target display rate is 60 Hz. Input reaches gameplay only on a tick, so a key press or mouse movement could wait up to 33 ms before it changed the simulation, and rendering interpolated between poses 33 ms apart. Fast first-person movement needs a shorter interval. Collision already substepped at 60 Hz, so the slower tick saved little physics work.

## Decision

Tick the simulation at the target display rate, 60 Hz, set by `TICK_DIVISOR` in [EngineConfig.h](../../Source/EngineConfig.h). Input, gameplay, physics, AI and scene updates advance on this tick. Collision substeps keep their own rate per second.

## Consequences

Work done once per tick runs twice as often, including scene and AI updates and anything refreshed on the tick, such as shadows of moving casters. The frame-skip limit now covers less simulated time, so a slow CPU slows the simulation at a higher frame rate than before. Replays, recorded commands and tuning counted in ticks must use `TICKS_PER_SECOND` instead of assuming a rate. Tuning expressed in seconds is unaffected.
