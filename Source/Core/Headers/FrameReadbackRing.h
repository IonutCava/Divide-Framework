// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_FRAME_READBACK_RING_H_
#define DVD_FRAME_READBACK_RING_H_

#include "Core/Headers/FrameCaptureWriter.h"

namespace Divide
{
    /// Captured frames whose pixels the GPU may still be copying to readback memory, oldest first.
    /// Slot holds one backend's buffer and completion fence. Every callback has the signature
    ///     bool complete( Slot& slot, const FrameCaptureInfo& info, bool wait )
    /// and returns true once the fence has signalled and the pixels are handed over, or false while the GPU is still working.
    /// With wait set it must not return before the frame is complete.
    template<typename Slot>
    class FrameReadbackRing final : private NonCopyable
    {
    public:
        /// Slot for a new frame. If every slot is in flight, the oldest frame is completed first.
        template<typename Complete>
        [[nodiscard]] Slot& acquire( Complete&& complete )
        {
            if ( _next - _oldest == _entries.size() )
            {
                completeOldest( complete, true );
            }
            return entry( _next )._slot;
        }

        /// Puts the acquired slot in flight
        void submit( const FrameCaptureInfo& info, const U64 frameIndex ) noexcept
        {
            Entry& target = entry( _next++ );
            target._info       = info;
            target._frameIndex = frameIndex;
        }

        /// Hands over finished frames in capture order. Waits only for frames captured MAX_FRAMES_IN_FLIGHT or more frames ago,
        /// because the renderer may release the image they read after that.
        template<typename Complete>
        void poll( const U64 frameIndex, Complete&& complete )
        {
            while ( _oldest != _next &&
                    completeOldest( complete, frameIndex >= entry( _oldest )._frameIndex + Config::MAX_FRAMES_IN_FLIGHT ) )
            {
            }
        }

        /// Waits for every frame in flight
        template<typename Complete>
        void drain( Complete&& complete )
        {
            while ( _oldest != _next )
            {
                completeOldest( complete, true );
            }
        }

        /// Visits every slot. The ring must be drained first.
        template<typename Visitor>
        void forEachSlot( Visitor&& visitor )
        {
            DIVIDE_ASSERT( _oldest == _next );
            for ( Entry& it : _entries )
            {
                visitor( it._slot );
            }
        }

    private:
        struct Entry
        {
            Slot             _slot{};
            FrameCaptureInfo _info{};
            U64              _frameIndex{ 0u };
        };

        [[nodiscard]] Entry& entry( const U64 sequence ) noexcept
        {
            return _entries[sequence % _entries.size()];
        }

        template<typename Complete>
        bool completeOldest( Complete& complete, const bool wait )
        {
            Entry& source = entry( _oldest );
            const bool isComplete = complete( source._slot, source._info, wait );
            DIVIDE_ASSERT( isComplete || !wait );
            _oldest += isComplete ? 1u : 0u;
            return isComplete;
        }

        std::array<Entry, Config::MAX_FRAMES_IN_FLIGHT> _entries{};
        // Frame sequence numbers
        U64 _oldest{ 0u };
        U64 _next{ 0u };
    };
}

#endif // DVD_FRAME_READBACK_RING_H_
