/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_FRAME_ARENA_H_
#define DVD_FRAME_ARENA_H_

#include "LinearArena.h"

namespace Divide::Memory
{
    constexpr U8 INVALID_FRAME_RING_SLOT = 0xFFu;

    struct FrameArenaStats
    {
        U64    _epoch{ 0u };
        U32    _threadCount{ 0u };
        size_t _totalCapacityBytes{ 0u };
        size_t _mainUsedBytesLastFrame{ 0u };
        size_t _mainPeakBytes{ 0u };
        size_t _maxWorkerPeakBytes{ 0u };
        U64    _growthEvents{ 0u };
        U64    _oversizeEvents{ 0u };
        U64    _pinClamps{ 0u };
        size_t _ringCapacityBytes{ 0u };
        size_t _ringUsedBytes[Config::MAX_FRAMES_IN_FLIGHT]{};
        U32    _staleThreads{ 0u };
    };

    /// The calling thread's frame arena. Pool workers must be inside a ScopedFrameArenaWorkUnit.
    [[nodiscard]] LinearArena& ThreadFrameArena() noexcept;
    /// False on threads that do not participate in the frame system (and after thread-local destruction)
    [[nodiscard]] bool ThreadFrameArenaAvailable() noexcept;

    /// Bracket every unit of work (task callback, parallel-for helper) that uses ThreadFrameArena()
    struct ScopedFrameArenaWorkUnit final : private NonCopyable, private NonMovable
    {
        ScopedFrameArenaWorkUnit() noexcept;
        ~ScopedFrameArenaWorkUnit() noexcept;

    private:
        size_t _entryPosition{ 0u };
        U64    _previousUnitEpoch{ 0u };
        bool   _nested{ false };
        bool   _active{ false };
    };

    /// Worker idle hook: resets the thread's arena lazily if an epoch passed while it had no live unit
    void OnThreadIdle() noexcept;
    /// Main thread, once per frame after workers joined: advances the epoch and resets the main arena
    void OnFrameEnd() noexcept;

    [[nodiscard]] U64 CurrentFrameEpoch() noexcept;
    [[nodiscard]] U64 CurrentUnitEpoch() noexcept;

    [[nodiscard]] ConcurrentLinearArena& FrameRingArena( U8 slot ) noexcept;
    [[nodiscard]] U8 CurrentFrameRingSlot() noexcept;
    void ResetFrameRingSlot( U8 slot, U64 frameNumber ) noexcept;
    void EndFrameRingSlot( U8 slot ) noexcept;

    void Shutdown() noexcept;

    [[nodiscard]] FrameArenaStats GetFrameArenaStats() noexcept;
} // namespace Divide::Memory

#endif //DVD_FRAME_ARENA_H_
