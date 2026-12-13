// Copyright (c) 2026 DIVIDE-Studio

#pragma once

#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    struct CameraEditTarget
    {
        U64 _nameHash;
        I64 _guid;

        template<typename Value, typename Writer>
            requires std::is_empty_v<Writer>
        [[nodiscard]] auto setter( Writer ) const
        {
            return [*this]( const void* data, void* )
            {
                if ( Camera* camera = Camera::FindCamera( _nameHash ); camera != nullptr && camera->getGUID() == _guid )
                {
                    Writer{}( *camera, *static_cast<const Value*>(data) );
                }
            };
        }
    };

    [[nodiscard]] inline FColour3 WithEmissiveStrength( const FColour3& colour, const F32 requested ) noexcept
    {
        constexpr F32 minTintedStrength = 1e-4f;
        const F32 strength = std::max( requested, 0.f );
        const F32 previous = std::max( { colour.r, colour.g, colour.b } );
        if ( previous <= 0.f )
        {
            return FColour3{ strength };
        }

        const auto scaled = [previous, peak = std::max( strength, minTintedStrength )]( const F32 channel )
        {
            return to_F32( (to_D64( channel ) / previous) * peak );
        };
        return FColour3{ scaled( colour.r ), scaled( colour.g ), scaled( colour.b ) };
    }
}
