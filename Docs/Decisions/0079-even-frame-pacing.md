# 0079 · Even frame pacing

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The [main loop](../../Source/Core/Kernel.cpp) measures how much time has passed when it starts a frame. The display shows frames at an even pace, but the loop starts them a little early or late, often short and long in turn. Moving the world by the measured times then shows as jitter, most of all when the camera turns or moves steadily.

## Decision

Pass the measured time through a [smooth clock](../../Source/Core/Headers/LoopTimingData.h) before it reaches the simulation accumulator and the application delta. The clock moves by an average frame and gives back a small share of what it is off by on every frame.

- **No drift.** Every measured microsecond is handed out, some of them a fraction of a frame early or late. The number of ticks over time stays the same. A frame at or above the loop's frame time limit passes unchanged and leaves the outstanding correction to later frames, so the limit cuts only measured time. Only around frames that reach the limit of ticks per frame, where the simulation already drops time, can the number of ticks differ from what the measured times would give.
- **Only noise is smoothed.** A frame much shorter or longer than the average takes its real time at once. This covers hitches, pauses and, while a frame usually lasts one or two display refreshes, frames that miss a refresh and stay on the screen for longer. Several such frames in a row are a new frame rate, and the average starts again from there. From three refreshes per frame on, one more is a small enough difference to be smoothed.
- **It always moves.** While time passes, no frame gets a delta of zero.
- **Pacing stays elsewhere.** The clock never waits. The frame rate limit, VSync and [low-latency mode](0067-low-latency-mode.md) decide when a frame starts.
- **Not for sessions without pictures or offline captures.** The first [sleep until the next tick is due](0064-sessions-without-rendering.md), and that needs the real time. The second [count presents](0030-offline-capture-timing.md).

It is always on. A setting would only choose between even motion and jitter.

## Consequences

- What a frame shows can be a fraction of a frame older or newer than the measured time says.
- Application time in frame events is smooth time. Measure durations with the application timer instead.
- Without VSync a finished frame can appear at any moment, so there is less to gain. Frames there are as uneven as before, but the world moves by the average.
- The clock can't make a frame rate steady. Frames that miss refreshes still look uneven.
