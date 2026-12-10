// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalPlaceholders.h"

namespace Divide::Decals
{
    namespace
    {
        constexpr F32 TWO_PI = 6.28318530718f;

        /// Hash of an integer lattice point to [0, 1)
        [[nodiscard]] F32 Hash01( const U32 x, const U32 y, const U32 seed ) noexcept
        {
            U32 h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ seed * 0xCB1AB31Fu;
            h ^= h >> 13u;
            h *= 0x5BD1E995u;
            h ^= h >> 15u;
            return to_F32( h & 0xFFFFFFu ) / to_F32( 0x1000000u );
        }

        [[nodiscard]] F32 SmoothStep( const F32 edge0, const F32 edge1, const F32 x ) noexcept
        {
            const F32 t = CLAMPED( (x - edge0) / (edge1 - edge0), 0.f, 1.f );
            return t * t * (3.f - 2.f * t);
        }

        [[nodiscard]] U8 ToByte( const F32 value ) noexcept
        {
            return to_U8( std::min( CLAMPED( value, 0.f, 1.f ) * 255.f + 0.5f, 255.f ) );
        }

        struct Texel
        {
            float4 _colour{ 0.f, 0.f, 0.f, 0.f };
            F32 _height{ 0.f };
            F32 _roughness{ 0.5f };
            F32 _occlusion{ 1.f };
            F32 _metalness{ 0.f };
            F32 _emissive{ 0.f };
        };

        /// u and v in [0, 1]
        [[nodiscard]] Texel Splat( const F32 u, const F32 v ) noexcept
        {
            const F32 x = u - 0.5f;
            const F32 y = v - 0.5f;
            const F32 angle = std::atan2( y, x );
            const F32 distance = std::sqrt( x * x + y * y );

            const F32 edge = 0.27f + 0.05f * std::sin( 5.f * angle + 0.7f ) + 0.035f * std::sin( 11.f * angle + 2.1f ) + 0.02f * std::sin( 23.f * angle );
            F32 coverage = 1.f - SmoothStep( edge - 0.02f, edge + 0.01f, distance );

            const std::array<float3, 5> droplets
            {
                float3{ 0.83f, 0.31f, 0.045f }, float3{ 0.21f, 0.82f, 0.035f }, float3{ 0.17f, 0.24f, 0.05f },
                float3{ 0.74f, 0.78f, 0.03f }, float3{ 0.88f, 0.58f, 0.02f }
            };
            for ( const float3& droplet : droplets )
            {
                const F32 dx = u - droplet.x;
                const F32 dy = v - droplet.y;
                coverage = std::max( coverage, 1.f - SmoothStep( droplet.z - 0.008f, droplet.z + 0.006f, std::sqrt( dx * dx + dy * dy ) ) );
            }

            Texel texel{};
            const F32 darkening = 0.75f + 0.25f * SmoothStep( 0.f, edge, distance );
            texel._colour.set( 0.42f * darkening, 0.03f, 0.03f, coverage );
            texel._height = coverage * 0.25f;
            texel._roughness = 0.12f;
            return texel;
        }

        [[nodiscard]] Texel BulletHole( const F32 u, const F32 v ) noexcept
        {
            const F32 x = u - 0.5f;
            const F32 y = v - 0.5f;
            const F32 distance = std::sqrt( x * x + y * y );
            const F32 angle = std::atan2( y, x ) / TWO_PI + 0.5f;

            const U32 crack = to_U32( angle * 24.f );
            const F32 crackLength = 0.24f + 0.16f * Hash01( crack, 0u, 7u );
            const F32 crackCentre = (to_F32( crack ) + 0.5f) / 24.f;
            constexpr F32 crackWidth = 0.012f;
            const bool onCrack = std::abs( angle - crackCentre ) * distance * TWO_PI < crackWidth && distance < crackLength;

            const F32 hole = 1.f - SmoothStep( 0.07f, 0.09f, distance );
            const F32 scorch = 1.f - SmoothStep( 0.12f, 0.3f, distance );
            const F32 coverage = std::max( { hole, scorch * 0.9f, onCrack ? 0.85f : 0.f } );

            Texel texel{};
            const F32 shade = hole > 0.5f ? 0.03f : 0.2f + 0.15f * SmoothStep( 0.09f, 0.3f, distance );
            texel._colour.set( shade, shade * 0.95f, shade * 0.9f, coverage );
            // Crater: a pit inside the hole, a raised rim just outside it, then the surface
            const F32 rim = std::exp( -((distance - 0.11f) * (distance - 0.11f)) / 0.0008f );
            texel._height = hole > 0.f ? 0.5f * (1.f - hole) : 0.5f + 0.4f * rim;
            texel._roughness = 0.85f;
            texel._occlusion = 0.35f + 0.65f * SmoothStep( 0.06f, 0.2f, distance );
            return texel;
        }

        [[nodiscard]] Texel Checker( const F32 u, const F32 v ) noexcept
        {
            // Neighbour samples for the normals reach just outside [0, 1]
            const bool magenta = ((to_I32( std::floor( u * 8.f ) ) + to_I32( std::floor( v * 8.f ) )) & 1) == 0;
            Texel texel{};
            texel._colour = magenta ? float4( 1.f, 0.f, 1.f, 1.f ) : float4( 0.02f, 0.02f, 0.02f, 1.f );
            texel._height = 0.5f;
            texel._roughness = magenta ? 0.7f : 0.15f;
            texel._metalness = magenta ? 0.f : 1.f;
            return texel;
        }

        [[nodiscard]] Texel Sample( const PlaceholderLayer layer, const F32 u, const F32 v ) noexcept
        {
            switch ( layer )
            {
                case PlaceholderLayer::SPLAT: return Splat( u, v );
                case PlaceholderLayer::BULLET_HOLE: return BulletHole( u, v );
                case PlaceholderLayer::CHECKER: return Checker( u, v );
                case PlaceholderLayer::COUNT:
                default: break;
            }
            return {};
        }
    }

    bool GeneratePlaceholderLayer( const PlaceholderLayer layer, const U16 size, const PlaceholderTexels& texelsOut ) noexcept
    {
        const size_t bytes = to_size( size ) * size * 4u;
        if ( layer >= PlaceholderLayer::COUNT || size < 2u ||
             texelsOut._colour.size() < bytes || texelsOut._normal.size() < bytes || texelsOut._surface.size() < bytes )
        {
            return false;
        }

        const F32 texelSize = 1.f / to_F32( size );
        // Normals come from central differences of the height, scaled so a full height step spans a few texels
        const F32 bumpScale = 0.08f * to_F32( size );
        for ( U16 row = 0u; row < size; ++row )
        {
            for ( U16 column = 0u; column < size; ++column )
            {
                const F32 u = (to_F32( column ) + 0.5f) * texelSize;
                const F32 v = (to_F32( row ) + 0.5f) * texelSize;
                const Texel texel = Sample( layer, u, v );
                const F32 dHdU = (Sample( layer, u + texelSize, v )._height - Sample( layer, u - texelSize, v )._height) * 0.5f;
                const F32 dHdV = (Sample( layer, u, v + texelSize )._height - Sample( layer, u, v - texelSize )._height) * 0.5f;
                const float3 normal = Normalized( float3( -dHdU * bumpScale, -dHdV * bumpScale, 1.f ) );

                const size_t offset = (to_size( row ) * size + column) * 4u;
                // The colour array is sRGB; the generator works in linear values
                texelsOut._colour[offset + 0u] = ToByte( std::pow( texel._colour.r, 1.f / 2.2f ) );
                texelsOut._colour[offset + 1u] = ToByte( std::pow( texel._colour.g, 1.f / 2.2f ) );
                texelsOut._colour[offset + 2u] = ToByte( std::pow( texel._colour.b, 1.f / 2.2f ) );
                texelsOut._colour[offset + 3u] = ToByte( texel._colour.a );

                texelsOut._normal[offset + 0u] = ToByte( normal.x * 0.5f + 0.5f );
                texelsOut._normal[offset + 1u] = ToByte( normal.y * 0.5f + 0.5f );
                texelsOut._normal[offset + 2u] = ToByte( texel._roughness );
                texelsOut._normal[offset + 3u] = ToByte( texel._height );

                texelsOut._surface[offset + 0u] = ToByte( texel._occlusion );
                texelsOut._surface[offset + 1u] = ToByte( texel._metalness );
                texelsOut._surface[offset + 2u] = ToByte( texel._emissive );
                texelsOut._surface[offset + 3u] = 255u;
            }
        }
        return true;
    }

} // namespace Divide::Decals
