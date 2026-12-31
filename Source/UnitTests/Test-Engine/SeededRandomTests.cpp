// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Math/Headers/SeededRandom.h"
#include "Dynamics/Entities/Particles/Headers/ParticleGenerator.h"

namespace Divide
{
    TEST_CASE( "The bit mixer gives the reference values", "[math][random]" )
    {
        CHECK( MixBits( 0u ) == 0u );
        CHECK( MixBits( 1u ) == 0x5692161D100B05E5ull );
        CHECK( MixBits( U64_MAX ) == 0xB4D055FCF2CBBD7Bull );
    }

    TEST_CASE( "A random stream gives the reference sequence", "[math][random]" )
    {
        RandomStream stream( 0u );
        CHECK( stream.next() == 0xE220A8397B1DCDAFull );
        CHECK( stream.next() == 0x6E789E6AA1B965F4ull );
        CHECK( stream.next() == 0x06C45D188009454Full );
        CHECK( stream.next() == 0xF88BB8A8724C81ECull );
    }

    TEST_CASE( "A stateless draw equals the same draw of a stream", "[math][random]" )
    {
        CHECK( RandomBits( 7u, 100u ) == 0xCB6C0A554FAB024Bull );
        CHECK( RandomBits( U64_MAX, 0u ) == 0xE4D971771B652C20ull );
        CHECK( RandomBits( RandomBits( 7u, 100u ), 3u ) == 0x6D696F72191F8A20ull );

        RandomStream stream( 42u );
        for ( U64 i = 0u; i < 16u; ++i )
        {
            CHECK( stream.next() == RandomBits( 42u, i ) );
        }
    }

    TEST_CASE( "Random floats are exact and stay in their range", "[math][random]" )
    {
        CHECK( RandomUnit( 0u ) == 0.f );
        CHECK( RandomUnit( U64_MAX ) == 0x1.FFFFFEp-1f );
        CHECK( RandomRange( 0u, 0.1f, 0.7f ) == 0.1f );
        CHECK( RandomRange( U64_MAX, 0.1f, 0.7f ) <= 0.7f );
        CHECK( RandomRange( U64_MAX, 0.1f, 0.1f ) == 0.1f );

        RandomStream stream( 42u );
        CHECK( stream.unit() == 0xBDD732p-24f );
        CHECK( stream.range( 0.1f, 0.7f ) == 0x1.914C42p-3f );

        // min + (max - min) * unit in F32 misses the first two without a fused multiply-add and the last with one
        CHECK( RandomRange( RandomBits( 42u, 6u ), 0.1f, 0.7f ) == 0x1.D92D22p-3f );
        CHECK( RandomRange( RandomBits( 42u, 13u ), 0.1f, 0.7f ) == 0x1.A5E56Ap-2f );
        CHECK( RandomRange( RandomBits( 42u, 19u ), 0.1f, 0.7f ) == 0x1.06D826p-1f );
        CHECK( RandomRange( RandomBits( 42u, 1u ), -1000.f, 0.3f ) == -0x1.A40554p+9f );
    }

    TEST_CASE( "Bounded random integers stay below their count", "[math][random]" )
    {
        CHECK( RandomBelow( U64_MAX, 0u ) == 0u );
        CHECK( RandomBelow( U64_MAX, 1u ) == 0u );
        CHECK( RandomBelow( U64_MAX, 6u ) == 5u );
        CHECK( RandomBelow( U64_MAX, U32_MAX ) == U32_MAX - 1u );

        RandomStream stream( 42u );
        for ( const U32 expected : { 4u, 0u, 1u, 2u, 0u, 5u, 1u, 4u, 2u, 3u, 1u, 2u } )
        {
            CHECK( stream.below( 6u ) == expected );
        }
        CHECK( RandomBelow( RandomBits( 42u, 0u ), U32_MAX ) == 3184996901u );
    }

    TEST_CASE( "Particle draws keep their sequence", "[particles][random]" )
    {
        const ParticleSpawnSampler sampler
        {
            ._firstSequence = 5u,
            ._startIndex    = 10u,
            ._seed          = 71u,
            ._stream        = 3u
        };
        ParticleRandom random = sampler.random( 12u );
        CHECK( random.range( 0.f, 1.f ) == 0xA59CA4p-24f );
        CHECK( random.range( 2.f, 2.f ) == 2.f );
        CHECK( random.range( -1.f, 1.f ) == 0x308F41p-23f - 1.f );
    }
} // namespace Divide
