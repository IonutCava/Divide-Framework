// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_TEST_NAVIGATION_ROUTE_H_
#define DVD_TEST_NAVIGATION_ROUTE_H_

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/Line.h"

/// Pure helpers for the TestNavigation scene: route endpoint selection and path visualisation. No engine state is touched.
namespace Divide::TestNavigationRoute
{
    struct Endpoints
    {
        float3 _start;
        float3 _end;
    };

    /// Opposite corners of the bounds on the XZ plane, pulled inwards by 'insetFraction' of the extent (clamped to [0, 0.45]).
    /// Y is the box centre height; callers snap the points onto the navmesh.
    [[nodiscard]] inline Endpoints ComputeEndpoints( const BoundingBox& bounds, const F32 insetFraction ) noexcept
    {
        const F32 fraction = std::clamp( insetFraction, 0.f, 0.45f );
        const float3 extent = bounds._max - bounds._min;
        const F32 insetX = extent.x * fraction;
        const F32 insetZ = extent.z * fraction;
        const F32 y = (bounds._min.y + bounds._max.y) * 0.5f;

        return Endpoints
        {
            ._start = float3( bounds._min.x + insetX, y, bounds._min.z + insetZ ),
            ._end   = float3( bounds._max.x - insetX, y, bounds._max.z - insetZ )
        };
    }

    /// Largest distance (XZ plane) between any path vertex and the straight segment start -> end.
    /// A path that routes around obstacles deviates from the straight line, a straight path does not.
    [[nodiscard]] inline F32 MaxLateralDeviation( const vector<float3>& path, const float3& start, const float3& end ) noexcept
    {
        const F32 dx = end.x - start.x;
        const F32 dz = end.z - start.z;
        const F32 lengthSq = dx * dx + dz * dz;

        F32 maxDeviation = 0.f;
        for ( const float3& point : path )
        {
            F32 t = 0.f;
            if ( lengthSq > 0.f )
            {
                t = std::clamp( ((point.x - start.x) * dx + (point.z - start.z) * dz) / lengthSq, 0.f, 1.f );
            }
            const F32 px = start.x + dx * t - point.x;
            const F32 pz = start.z + dz * t - point.z;
            maxDeviation = std::max( maxDeviation, std::sqrt( px * px + pz * pz ) );
        }
        return maxDeviation;
    }

    /// Converts a polyline to line segments, raised by 'lift' so the path does not z-fight with the terrain.
    [[nodiscard]] inline vector<Line> BuildPathLines( const vector<float3>& path, const F32 lift, const UColour4 colour, const F32 width )
    {
        vector<Line> lines;
        if ( path.size() < 2u )
        {
            return lines;
        }

        lines.reserve( path.size() - 1u );
        for ( size_t i = 1u; i < path.size(); ++i )
        {
            Line line{};
            line._positionStart = path[i - 1u] + float3( 0.f, lift, 0.f );
            line._positionEnd = path[i] + float3( 0.f, lift, 0.f );
            line._colourStart = colour;
            line._colourEnd = colour;
            line._widthStart = width;
            line._widthEnd = width;
            lines.push_back( line );
        }
        return lines;
    }
} //namespace Divide::TestNavigationRoute

#endif //DVD_TEST_NAVIGATION_ROUTE_H_
