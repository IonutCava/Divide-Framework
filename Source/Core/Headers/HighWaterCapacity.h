// Copyright (c) 2026 DIVIDE-Studio

#pragma once

namespace Divide
{
    /// Capacity for a container that must hold at least `demand` elements.
    /// Returns `current` when it already does, so a steady demand never reallocates and capacity only ever grows.
    /// A larger demand gets headroom, rounded up to a multiple of the growth granularity.
    /// Call it where growth is legal (frame start, frame end, or before a parallel fill) and never while workers write into the storage.
    [[nodiscard]] constexpr size_t HighWaterCapacity( const size_t current, const size_t demand ) noexcept
    {
        if ( demand <= current )
        {
            return current;
        }

        constexpr size_t granularity = Config::NodeCapacity::GROWTH_GRANULARITY;
        static_assert( (granularity & (granularity - 1u)) == 0u, "Growth granularity must be a power of two" );

        const size_t padded = demand + demand * Config::NodeCapacity::GROWTH_HEADROOM_PERCENT / 100u;
        const size_t rounded = (padded + granularity - 1u) & ~(granularity - 1u);
        return std::max( rounded, size_t{ Config::NodeCapacity::INITIAL_NODE_CAPACITY } );
    }
}
