// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide::GLUtil
{
    /// True once an end-frame fence is old enough that its frame slot is needed again, so the CPU must wait for it.
    [[nodiscard]] constexpr bool EndFrameFenceMustWait( const U64 fenceFrame, const U64 frameNumber, const U64 framesInFlight ) noexcept
    {
        return frameNumber >= framesInFlight && fenceFrame <= frameNumber - framesInFlight;
    }

    template<typename Fence, size_t Extent, typename Wait, typename Finish, typename Destroy>
    [[nodiscard]] bool FinishFenceGroups( const std::span<vector<Fence>, Extent> groups, Wait&& wait,
                                          Finish&& finish, Destroy&& destroy )
    {
        for ( auto& fences : groups )
        {
            for ( const Fence fence : fences )
            {
                if ( fence != nullptr && !wait( fence ) )
                {
                    return false;
                }
            }
        }

        if ( !finish() )
        {
            return false;
        }
        for ( auto& fences : groups )
        {
            for ( Fence& fence : fences )
            {
                if ( fence != nullptr )
                {
                    destroy( fence );
                }
            }
            fences.clear();
        }
        return true;
    }
}
