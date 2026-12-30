// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/HeatHaze.h"

#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/Camera/Headers/Frustum.h"

namespace Divide::HeatHaze
{
    namespace
    {
        [[nodiscard]] bool SphereInView( const CameraSnapshot& camera, const float3& centre, const F32 radius ) noexcept
        {
            return std::ranges::none_of( camera._frustumPlanes, [&]( const Plane<F32>& plane )
            {
                return PlaneSphereIntersect( plane, centre, radius ) == FrustumCollision::FRUSTUM_OUT;
            } );
        }

        [[nodiscard]] VolumeGPU Pack( const Volume& volume, const float3& eye, const F32 strength ) noexcept
        {
            const std::array<float3, 3> axes{ volume._orientation * WORLD_X_AXIS,
                                              volume._orientation * WORLD_Y_AXIS,
                                              volume._orientation * WORLD_Z_AXIS };
            const float3 centreToEye = eye - volume._centre;

            VolumeGPU ret{};
            for ( U8 i = 0u; i < 3u; ++i )
            {
                const float3 row = axes[i] / volume._halfExtents[i];
                ret._cameraToVolume[i].set( row.x, row.y, row.z, Dot( row, centreToEye ) );
            }
            ret._halfExtentsAndShape.set( volume._halfExtents.x, volume._halfExtents.y, volume._halfExtents.z, to_F32( to_base( volume._shape ) ) );
            ret._params.set( strength, volume._speed, 1.f / volume._rippleSize, volume._edgeSoftness );
            return ret;
        }
    }

    size_t CollectVisible( const std::span<const Volume> volumes,
                           const CameraSnapshot& camera,
                           const U16 viewportHeight,
                           VisibleVolumes& volumesOut )
    {
        if ( camera._isOrthoCamera )
        {
            return 0u;
        }

        std::array<F32, Config::HeatHaze::MAX_VISIBLE_VOLUMES> distances{};
        const F32 pixelsPerMetreAtOneMetre = 0.5f * to_F32( viewportHeight ) * std::abs( camera._projectionMatrix.m[1][1] );

        size_t count = 0u;
        for ( const Volume& volume : volumes )
        {
            const F32 radius   = volume._halfExtents.length();
            const F32 distance = std::max( camera._eye.distance( volume._centre ) - radius, 0.f );
            const F32 pixels   = volume._strength * pixelsPerMetreAtOneMetre / std::max( distance, Config::HeatHaze::MIN_SHIFT_DISTANCE );
            const F32 fade     = CLAMPED_01( pixels / Config::HeatHaze::MIN_VISIBLE_SHIFT_PIXELS - 1.f );
            if ( fade <= 0.f || !SphereInView( camera, volume._centre, radius ) )
            {
                continue;
            }

            size_t slot = count;
            if ( count == volumesOut.size() )
            {
                slot = to_size( std::ranges::max_element( distances ) - distances.begin() );
                if ( distance >= distances[slot] )
                {
                    continue;
                }
            }
            else
            {
                ++count;
            }
            distances[slot]  = distance;
            volumesOut[slot] = Pack( volume, camera._eye, volume._strength * fade );
        }

        return count;
    }

    Counters& GetCounters() noexcept
    {
        static Counters s_counters;
        return s_counters;
    }

} // namespace Divide::HeatHaze
