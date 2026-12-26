// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{
    // A cube is sampled by direction, so every capture of one must store its faces the way the sampler
    // reads them, whichever stage renders it: shadow, reflection and sky light cubes share this basis.

    // Where the camera that captures a face looks. Faces follow the sampler's order: +X, -X, +Y, -Y, +Z, -Z.
    [[nodiscard]] inline const float3& CubeFaceDirection( const U8 face ) noexcept
    {
        static const float3 directions[] = { WORLD_X_AXIS, WORLD_X_NEG_AXIS, WORLD_Y_AXIS, WORLD_Y_NEG_AXIS, WORLD_Z_AXIS, WORLD_Z_NEG_AXIS };
        return directions[face];
    }

    // That camera's up vector. A cube sampler's T axis points down on all four side faces. The polar faces
    // point along +/-Z so their edge texels meet the corresponding side faces.
    [[nodiscard]] inline float3 CubeFaceUp( const float3& faceDirection ) noexcept
    {
        if ( faceDirection.y != 0.f )
        {
            return faceDirection.y > 0.f ? WORLD_Z_AXIS : WORLD_Z_NEG_AXIS;
        }
        return WORLD_Y_NEG_AXIS;
    }
}
