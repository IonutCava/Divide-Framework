// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_MOVED_SHADOW_CASTERS_H_
#define DVD_MOVED_SHADOW_CASTERS_H_

#include "Core/Headers/HighWaterCapacity.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"

namespace Divide
{
    struct MovedShadowCaster
    {
        BoundingSphere _volume;
        bool _isStatic         = false;
        bool _poseInterpolates = false; ///< The rendered pose changes on every frame until the next simulation tick
    };

    /// Collects the shadow casters that workers find to have moved, so the light pool can take them all at once.
    /// Storage only grows, and only in beginFill().
    class MovedShadowCasters
    {
      public:
        /// One thread, before the workers start: empties the list and makes room for maxCasters calls to add().
        void beginFill( const size_t maxCasters )
        {
            if ( maxCasters > _casters.size() )
            {
                _casters.resize( HighWaterCapacity( _casters.size(), maxCasters ) );
            }
            _count.store( 0u, std::memory_order_relaxed );
        }

        /// Any number of threads at once, between beginFill() and casters()
        void add( const MovedShadowCaster& caster )
        {
            const size_t index = _count.fetch_add( 1u, std::memory_order_relaxed );
            DIVIDE_ASSERT( index < _casters.size(), "More moved shadow casters than beginFill() made room for" );
            _casters[index] = caster;
        }

        /// One thread, after waiting for the workers. Valid until the next beginFill().
        [[nodiscard]] std::span<const MovedShadowCaster> casters() const noexcept
        {
            return { _casters.data(), _count.load( std::memory_order_relaxed ) };
        }

      private:
        vector<MovedShadowCaster> _casters;
        std::atomic<size_t>       _count{ 0u };
    };

} //namespace Divide

#endif //DVD_MOVED_SHADOW_CASTERS_H_
