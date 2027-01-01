// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Math/Headers/ScalarField.h"

namespace Divide
{
    namespace
    {
        /// A field with about one texel in fill set to one, the same on every run
        [[nodiscard]] ScalarField ScatteredField( const U16 width, const U16 height, const U32 fill )
        {
            ScalarField field( width, height );
            U32 state = 0x9E3779B9u;
            for ( F32& texel : field.texels() )
            {
                state = state * 1664525u + 1013904223u;
                texel = (state >> 16u) % fill == 0u ? 1.f : 0.f;
            }
            return field;
        }

        /// The distance from every texel to the nearest texel on the other side of region, by comparing every pair
        [[nodiscard]] F32 NearestBySearch( const ScalarField& field, const U16 x, const U16 y, const bool region, const float2 texelSize )
        {
            F32 nearest = SCALAR_FIELD_NO_DISTANCE;
            for ( U16 otherY = 0u; otherY < field.height(); ++otherY )
            {
                for ( U16 otherX = 0u; otherX < field.width(); ++otherX )
                {
                    if ( (field.at( otherX, otherY ) >= 0.5f) == region )
                    {
                        nearest = std::min( nearest, std::hypot( (to_F32( otherX ) - x) * texelSize.x, (to_F32( otherY ) - y) * texelSize.y ) );
                    }
                }
            }
            return nearest;
        }
    }

    TEST_CASE( "A scalar field reads its texels at their centres and blends between them", "[math][field]" )
    {
        ScalarField field( 4u, 2u );
        for ( U16 y = 0u; y < field.height(); ++y )
        {
            for ( U16 x = 0u; x < field.width(); ++x )
            {
                field.at( x, y ) = to_F32( x ) + 10.f * y;
            }
        }

        SECTION( "A texel's centre reads the texel" )
        {
            for ( U16 y = 0u; y < field.height(); ++y )
            {
                for ( U16 x = 0u; x < field.width(); ++x )
                {
                    CHECK( field.sample( { (x + 0.5f) / field.width(), (y + 0.5f) / field.height() } ) == Catch::Approx( field.at( x, y ) ) );
                }
            }
        }

        SECTION( "Between centres the value changes evenly along both axes" )
        {
            CHECK( field.sample( { 1.f / 4.f, 0.25f } ) == Catch::Approx( 0.5f ) );
            CHECK( field.sample( { 2.25f / 4.f, 0.25f } ) == Catch::Approx( 1.75f ) );
            CHECK( field.sample( { 1.5f / 4.f, 0.5f } ) == Catch::Approx( 6.f ) );
            CHECK( field.sample( { 2.f / 4.f, 0.625f } ) == Catch::Approx( 1.5f + 7.5f ) );
        }

        SECTION( "Past the outermost centres the edge texels hold" )
        {
            CHECK( field.sample( { 0.f, 0.f } ) == Catch::Approx( 0.f ) );
            CHECK( field.sample( { 1.f, 1.f } ) == Catch::Approx( 13.f ) );
            CHECK( field.sample( { -3.f, 0.25f } ) == Catch::Approx( 0.f ) );
            CHECK( field.sample( { 0.375f, 7.f } ) == Catch::Approx( 11.f ) );
            CHECK( field.clamped( -5, 9 ) == Catch::Approx( 10.f ) );
            CHECK( field.clamped( 40, -1 ) == Catch::Approx( 3.f ) );
        }

        SECTION( "A field without texels reads zero everywhere" )
        {
            const ScalarField none{};
            CHECK( none.clamped( 0, 0 ) == 0.f );
            CHECK( none.clamped( -3, 12 ) == 0.f );
            CHECK( none.sample( { 0.5f, 0.5f } ) == 0.f );
            CHECK( ScalarField( 0u, 4u ).clamped( 2, 2 ) == 0.f );
        }
    }

    TEST_CASE( "Blurring a scalar field averages each texel's square of neighbours", "[math][field]" )
    {
        SECTION( "A constant field stays constant up to its edges" )
        {
            ScalarField field( 9u, 5u, 3.25f );
            BlurField( field, 2u );
            for ( const F32 texel : field.texels() )
            {
                CHECK( texel == Catch::Approx( 3.25f ) );
            }
        }

        SECTION( "A radius of zero changes nothing" )
        {
            const ScalarField original = ScatteredField( 7u, 6u, 3u );
            ScalarField field = original;
            BlurField( field, 0u );
            CHECK( field == original );
        }

        SECTION( "A single texel spreads evenly over its square and keeps its total" )
        {
            ScalarField field( 11u, 9u );
            field.at( 5u, 4u ) = 50.f;
            BlurField( field, 2u );

            F32 total = 0.f;
            for ( U16 y = 0u; y < field.height(); ++y )
            {
                for ( U16 x = 0u; x < field.width(); ++x )
                {
                    const bool inSquare = x >= 3u && x <= 7u && y >= 2u && y <= 6u;
                    CHECK( field.at( x, y ) == Catch::Approx( inSquare ? 2.f : 0.f ).margin( 1e-5f ) );
                    total += field.at( x, y );
                }
            }
            CHECK( total == Catch::Approx( 50.f ) );
        }

        SECTION( "Texels past the edge count as the edge texel" )
        {
            ScalarField field( 4u, 1u );
            field.at( 0u, 0u ) = 6.f;
            BlurField( field, 1u );
            // The corner averages itself twice along the row and three times down the single row
            CHECK( field.at( 0u, 0u ) == Catch::Approx( 4.f ) );
            CHECK( field.at( 1u, 0u ) == Catch::Approx( 2.f ) );
            CHECK( field.at( 2u, 0u ) == Catch::Approx( 0.f ).margin( 1e-6f ) );
        }
    }

    TEST_CASE( "A distance field holds the exact distance to the nearest texel of a region", "[math][field]" )
    {
        SECTION( "Every texel measures to the nearest region texel, whatever the texels' shape" )
        {
            const ScalarField field = ScatteredField( 37u, 23u, 40u );
            const float2 texelSize = GENERATE( float2{ 1.f, 1.f }, float2{ 4.f, 4.f }, float2{ 2.f, 0.5f } );
            const ScalarField distances = DistanceField( field, 0.5f, texelSize );
            REQUIRE( distances.width() == field.width() );
            REQUIRE( distances.height() == field.height() );

            bool matches = true;
            for ( U16 y = 0u; y < field.height(); ++y )
            {
                for ( U16 x = 0u; x < field.width(); ++x )
                {
                    const F32 expected = NearestBySearch( field, x, y, true, texelSize );
                    matches = matches && std::abs( distances.at( x, y ) - expected ) <= 1e-3f * std::max( expected, 1.f );
                }
            }
            CHECK( matches );
        }

        SECTION( "Region texels are zero away and the threshold decides what the region is" )
        {
            ScalarField field( 5u, 1u );
            field.at( 1u, 0u ) = 0.4f;
            field.at( 4u, 0u ) = 0.9f;
            const ScalarField loose = DistanceField( field, 0.25f );
            const ScalarField strict = DistanceField( field, 0.5f );
            CHECK( loose.at( 1u, 0u ) == 0.f );
            CHECK( loose.at( 2u, 0u ) == Catch::Approx( 1.f ) );
            CHECK( strict.at( 1u, 0u ) == Catch::Approx( 3.f ) );
            CHECK( strict.at( 4u, 0u ) == 0.f );
        }

        SECTION( "A field without a region has nothing to measure to" )
        {
            const ScalarField distances = DistanceField( ScalarField( 6u, 4u ), 0.5f );
            for ( const F32 texel : distances.texels() )
            {
                CHECK( texel == SCALAR_FIELD_NO_DISTANCE );
            }
            CHECK( DistanceField( ScalarField{}, 0.5f ).empty() );
        }
    }

    TEST_CASE( "A signed distance field is positive inside a region and negative outside it", "[math][field]" )
    {
        SECTION( "Each side measures to the nearest texel of the other" )
        {
            const ScalarField field = ScatteredField( 29u, 31u, 2u );
            const float2 texelSize{ 4.f, 4.f };
            const ScalarField distances = SignedDistanceField( field, 0.5f, texelSize );

            bool matches = true;
            for ( U16 y = 0u; y < field.height(); ++y )
            {
                for ( U16 x = 0u; x < field.width(); ++x )
                {
                    const bool inside = field.at( x, y ) >= 0.5f;
                    const F32 expected = inside ? NearestBySearch( field, x, y, false, texelSize ) : -NearestBySearch( field, x, y, true, texelSize );
                    matches = matches && std::abs( distances.at( x, y ) - expected ) <= 1e-3f * std::max( std::abs( expected ), 1.f );
                }
            }
            CHECK( matches );
        }

        SECTION( "A straight outline lies midway between the texels either side of it" )
        {
            ScalarField field( 8u, 4u );
            for ( U16 y = 0u; y < field.height(); ++y )
            {
                for ( U16 x = 4u; x < field.width(); ++x )
                {
                    field.at( x, y ) = 1.f;
                }
            }
            const ScalarField distances = SignedDistanceField( field, 0.5f, float2{ 2.f, 2.f } );
            CHECK( distances.at( 3u, 1u ) == Catch::Approx( -2.f ) );
            CHECK( distances.at( 4u, 1u ) == Catch::Approx( 2.f ) );
            CHECK( distances.at( 7u, 2u ) == Catch::Approx( 8.f ) );
            CHECK( distances.sample( { 0.5f, 0.5f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        }

        SECTION( "A field that is all region or none of it is far from any outline" )
        {
            const ScalarField allRegion = SignedDistanceField( ScalarField( 3u, 3u, 1.f ), 0.5f );
            for ( const F32 texel : allRegion.texels() )
            {
                CHECK( texel == SCALAR_FIELD_NO_DISTANCE );
            }

            const ScalarField noRegion = SignedDistanceField( ScalarField( 3u, 3u ), 0.5f );
            for ( const F32 texel : noRegion.texels() )
            {
                CHECK( texel == -SCALAR_FIELD_NO_DISTANCE );
            }
        }
    }

} //namespace Divide
