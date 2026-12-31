/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_CORE_LOOP_TIMING_DATA_H_
#define DVD_CORE_LOOP_TIMING_DATA_H_

namespace Divide
{
/// Fixed simulation ticks per second
constexpr U32 TICKS_PER_SECOND = Config::TARGET_FRAME_RATE / Config::TICK_DIVISOR;
constexpr U64 FIXED_UPDATE_RATE_US = Time::SecondsToMicroseconds<U64>( 1 ) / TICKS_PER_SECOND;
constexpr U64 MAX_FRAME_TIME_US = Time::MillisecondsToMicroseconds<U64>( 250 );
constexpr U8 MAX_TICKS_PER_FRAME = 6u; // Real time down to 10 fps at 60 Hz; below that the simulation slows down
constexpr F32 MAX_TICK_RATE_CHANGE = 0.05f; // Either side of 1

/// Hands out the time of evenly paced frames from the uneven times at which the main loop starts them.
/// Stays close to the real time and never drifts from it. Frames of MAX_FRAME_TIME_US and longer keep their length.
class SmoothFrameClock
{
public:
    /// Never goes back, even if `nowUS` does.
    [[nodiscard]] U64 advance( U64 nowUS ) noexcept;

private:
    D64 _averageFrameUS = 0.0;
    D64 _behindUS       = 0.0; //< Real time still to be handed out
    U64 _lastUS         = 0u;
    U64 _smoothUS       = 0u;
    U32 _unusualFrames  = 0u; //< In a row
};

struct LoopTimingData
{
    PROPERTY_R( U64, appCurrentTimeUS, 0ULL );
    PROPERTY_R( U64, gameCurrentTimeUS, 0ULL );

    /// Real app delta time between frames. Can't be paused (e.g. used by editor)
    PROPERTY_R( U64, appTimeDeltaUS, 0ULL );
    /// Simulated app delta time between frames. Can be paused. (e.g. used by physics)
    PROPERTY_R( U64, gameTimeDeltaUS, 0ULL );

    PROPERTY_RW( U64, accumulator, 0ULL );

    /// Fixed ticks per FIXED_UPDATE_RATE_US of real time. With 1.01 they come 1% faster, so that a simulation can fall in step with
    /// one on another machine. Each of them still simulates FIXED_UPDATE_RATE_US, and frame deltas stay as they are. Fixed-step
    /// captures and editor steps count ticks themselves and ignore the rate.
    PROPERTY_R( F32, tickRate, 1.f );

    PROPERTY_RW( U8, updateLoops, 0u );
    PROPERTY_RW( bool, freezeGameTime, true );  //Pause scene processing

    /// Kept within MAX_TICK_RATE_CHANGE of 1. Holds until the next call.
    void tickRate( F32 rate ) noexcept;

    [[nodiscard]] F32 alpha() const noexcept;

    void update( U64 elapsedTimeUSApp, U64 fixedGameTickDurationUS ) noexcept;

    /// Counts a tick that ran. False once the frame has had MAX_TICKS_PER_FRAME, which leaves at most one tick for the next frame
    [[nodiscard]] bool finishTick() noexcept;

    /// How long a loop that draws nothing can sleep without delaying a tick. `elapsedUS` is the time since this frame's update().
    /// Never longer than a frame at TARGET_FRAME_RATE, because the network is served once per loop
    [[nodiscard]] U64 waitForNextTickUS( U64 elapsedUS ) const noexcept;

private:
    D64 _tickRateFractionUS = 0.0; // What the last update rounded away
};

} //namespace Divide

#endif //DVD_CORE_LOOP_TIMING_DATA_H_
