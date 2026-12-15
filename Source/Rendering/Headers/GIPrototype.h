// Copyright (c) 2026 DIVIDE-Studio
#pragma once

#include "Core/Headers/RenderSmokeTest.h"

namespace Divide::GIPrototype
{
    inline U32 Setting( const char* key, const U32 fallback )
    {
        const char* value = SDL_getenv( key );
        return value ? to_U32( std::atoi( value ) ) : fallback;
    }

    inline U32 Tier()
    {
        static const U32 tier = RenderSmokeTest::Enabled() ? std::min( 3u, Setting( "DVD_GI", 0u ) ) : 0u;
        return tier;
    }

    inline U32 Grid()
    {
        return std::clamp( Setting( "DVD_GI_GRID", 4u + 4u * Tier() ), 4u, 16u ) & ~3u;
    }

    inline U32 Count()
    {
        return Grid() * Grid() * Grid() * 5u;
    }

    inline U32 ProbeBufferElements()
    {
        // Two histories and a header per probe. Two RG32 samples per uint4,
        // six faces. The inner two cascades use 7x7, the other three use 3x3.
        const U32 nearCount = (Count()/5u)*2u;
        return 4u + 34u * Count() + 120u * nearCount + (512u*512u + 8u*6u*128u*128u)/4u;
    }

    struct World
    {
        vector<U32> cells;
        std::array<F32, 256 * 256> heights{};
        std::array<U8, 256 * 256> trees{};
        U32 triangles = 0;
        void triangle( const float3& a, const float3& b, const float3& c, const I32 surface )
        {
            for ( const auto& v : { a, b, c } )
            {
                cells.push_back( std::bit_cast<U32>( v.x ) );
                cells.push_back( std::bit_cast<U32>( v.y ) );
                cells.push_back( std::bit_cast<U32>( v.z ) );
            }
            cells.push_back( std::bit_cast<U32>( surface ) );
            ++triangles;
        }

        void terrain()
        {
            const auto vertex = [&]( const U32 x, const U32 z )
            {
                return float3{ 621.f + x, heights[x+256*z], -80.f + z };
            };
            for ( U32 z = 0; z < 255; z += 8 )
            {
                for ( U32 x = 0; x < 255; x += 8 )
                {
                    const U32 i = std::min(x+8,255u), j = std::min(z+8,255u);
                    triangle(vertex(x,z),vertex(i,z),vertex(x,j),-1);
                    triangle(vertex(i,j),vertex(i,z),vertex(x,j),-1);
                    bool tree = false;
                    for ( U32 v = z; v < z+8; ++v )
                    {
                        for ( U32 u = x; u < x+8; ++u )
                        {
                            tree |= std::atomic_ref<U8>( trees[u+256*v] ).load() != 0;
                        }
                    }
                    if ( !tree ) continue;
                    const float3 p = vertex(x+4,z+4);
                    const float3 up{0.f,4.f,0.f};
                    for ( const float3& axis : { float3{1.f,0.f,0.f}, float3{0.f,0.f,1.f} } )
                    {
                        triangle(p-axis*.55f,p+axis*.55f,p+up,-2);
                        triangle(p+up-axis*3.f,p+up+axis*3.f,p+up*2.25f,-3);
                    }
                    const float3 a{3.f,0.f,0.f}, b{0.f,0.f,3.f}, centre = p + up*1.5f;
                    triangle(centre+a,centre+b,centre-a,-3);
                    triangle(centre+a,centre-b,centre-a,-3);
                }
            }
        }
        std::atomic_bool ready = false;
    };

    inline World& Data()
    {
        static World world;
        return world;
    }
}
