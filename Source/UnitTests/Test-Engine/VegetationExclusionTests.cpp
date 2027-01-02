// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Vegetation/Headers/VegetationPlacement.h"
#include "Environment/Vegetation/Headers/VegetationPlacementRules.h"

namespace Divide
{
    namespace
    {
        /// A synthetic exclusion map: a grid of texels that exclude or do not
        struct ExclusionGrid
        {
            ExclusionGrid( const U16 width, const U16 height )
                : _excluded( to_size( width ) * height, false )
                , _width( width )
                , _height( height )
            {
            }

            void exclude( const U16 x, const U16 y ) { _excluded[to_size( y ) * _width + x] = true; }
            [[nodiscard]] bool at( const U16 x, const U16 y ) const { return _excluded[to_size( y ) * _width + x]; }

            [[nodiscard]] bool within( const float2 terrainSize, const float2 position, const F32 clearance ) const
            {
                return ExcludedWithin( _width, _height, terrainSize, position, clearance, [this]( const U16 x, const U16 y ) { return at( x, y ); } );
            }

            /// Distance in metres from position to the nearest point of any excluded texel, measured the slow way
            [[nodiscard]] F32 distanceToExcluded( const float2 terrainSize, const float2 position ) const
            {
                const float2 texelSize{ terrainSize.x / _width, terrainSize.y / _height };
                F32 nearest = F32_MAX;
                for ( U16 y = 0u; y < _height; ++y )
                {
                    for ( U16 x = 0u; x < _width; ++x )
                    {
                        if ( !at( x, y ) )
                        {
                            continue;
                        }
                        const F32 offsetX = position.x - std::clamp( position.x, x * texelSize.x, (x + 1) * texelSize.x );
                        const F32 offsetY = position.y - std::clamp( position.y, y * texelSize.y, (y + 1) * texelSize.y );
                        nearest = std::min( nearest, std::hypot( offsetX, offsetY ) );
                    }
                }
                return nearest;
            }

            vector<bool> _excluded;
            U16 _width = 0u;
            U16 _height = 0u;
        };

        XML::Node AddExclusion( const XML::Node& placement, const std::string_view file )
        {
            const XML::Node exclusion = placement.appendChild( "exclusion" );
            exclusion.setText( file );
            return exclusion;
        }
    }

    TEST_CASE( "An exclusion source excludes where its strongest selected channel reaches the threshold", "[vegetation][placement][exclusion]" )
    {
        const UColour4 colour{ 200u, 40u, 128u, 0u };

        SECTION( "The mask picks the channels that count" )
        {
            CHECK( ExclusionCovers( colour, 1u, 0.5f ) );
            CHECK_FALSE( ExclusionCovers( colour, 2u, 0.5f ) );
            CHECK( ExclusionCovers( colour, 2u | 1u, 0.5f ) );
            CHECK_FALSE( ExclusionCovers( colour, 8u, PlacementExclusion::MIN_THRESHOLD ) );
            CHECK( ExclusionCovers( colour, 15u, 0.75f ) );
        }

        SECTION( "The threshold is a share of the channel's range that the value must reach" )
        {
            CHECK( ExclusionCovers( colour, 4u, 0.5f ) );
            CHECK_FALSE( ExclusionCovers( UColour4{ 0u, 0u, 127u, 0u }, 4u, 0.5f ) );
            CHECK( ExclusionCovers( UColour4{ 0u, 1u, 0u, 0u }, 2u, PlacementExclusion::MIN_THRESHOLD ) );
            CHECK_FALSE( ExclusionCovers( UColour4{ 0u, 0u, 0u, 0u }, 15u, PlacementExclusion::MIN_THRESHOLD ) );
            CHECK( ExclusionCovers( UColour4{ 255u, 0u, 0u, 0u }, 1u, 1.f ) );
            CHECK_FALSE( ExclusionCovers( UColour4{ 254u, 0u, 0u, 0u }, 1u, 1.f ) );
        }
    }

    TEST_CASE( "Excluded ground is found at the map's own resolution, under a point or within a clearance of it", "[vegetation][placement][exclusion]" )
    {
        // An 8 x 4 map over 80 m x 20 m of ground: texels 10 m by 5 m
        const float2 terrainSize{ 80.f, 20.f };
        ExclusionGrid grid( 8u, 4u );
        grid.exclude( 3u, 1u );

        SECTION( "Without a clearance only the texel under the point counts" )
        {
            CHECK( grid.within( terrainSize, { 35.f, 7.5f }, 0.f ) );
            CHECK( grid.within( terrainSize, { 30.f, 5.f }, 0.f ) );
            CHECK( grid.within( terrainSize, { 39.99f, 9.99f }, 0.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 29.99f, 7.5f }, 0.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 35.f, 10.01f }, 0.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 5.f, 2.f }, 0.f ) );
        }

        SECTION( "A clearance reaches the nearest point of an excluded texel, not its centre" )
        {
            CHECK( grid.within( terrainSize, { 28.1f, 7.5f }, 2.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 27.9f, 7.5f }, 2.f ) );
            CHECK( grid.within( terrainSize, { 35.f, 11.9f }, 2.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 35.f, 12.1f }, 2.f ) );
            // Ground exactly the clearance away is clear, on either side
            CHECK_FALSE( grid.within( terrainSize, { 28.f, 7.5f }, 2.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 35.f, 12.f }, 2.f ) );
            // Off a corner the reach is round
            CHECK( grid.within( terrainSize, { 41.4f, 11.4f }, 2.f ) );
            CHECK_FALSE( grid.within( terrainSize, { 41.5f, 11.5f }, 2.f ) );
        }

        SECTION( "The map's border ends the search without excluding anything" )
        {
            ExclusionGrid corner( 8u, 4u );
            corner.exclude( 0u, 0u );
            corner.exclude( 7u, 3u );
            CHECK( corner.within( terrainSize, { 0.f, 0.f }, 3.f ) );
            CHECK( corner.within( terrainSize, { 80.f, 20.f }, 3.f ) );
            CHECK( corner.within( terrainSize, { 12.f, 2.f }, 3.f ) );
            CHECK_FALSE( corner.within( terrainSize, { 40.f, 10.f }, 3.f ) );
        }

        SECTION( "A map without texels or ground without size excludes nothing" )
        {
            CHECK_FALSE( ExcludedWithin( 0u, 4u, terrainSize, float2{ 1.f, 1.f }, 2.f, []( U16, U16 ) { return true; } ) );
            CHECK_FALSE( ExcludedWithin( 8u, 4u, float2{ 0.f, 20.f }, float2{ 1.f, 1.f }, 2.f, []( U16, U16 ) { return true; } ) );
        }
    }

    TEST_CASE( "Exclusion is absolute: nothing stands on excluded ground and no trunk within its clearance of it", "[vegetation][placement][exclusion]" )
    {
        // A road two texels wide that crosses the ground at a slant, and a building pad
        const float2 terrainSize{ 128.f, 96.f };
        ExclusionGrid grid( 64u, 48u );
        for ( U16 y = 0u; y < 48u; ++y )
        {
            const U16 road = to_U16( 10u + y / 2u );
            grid.exclude( road, y );
            grid.exclude( to_U16( road + 1u ), y );
        }
        for ( U16 y = 30u; y < 36u; ++y )
        {
            for ( U16 x = 48u; x < 56u; ++x )
            {
                grid.exclude( x, y );
            }
        }

        constexpr F32 TRUNK_CLEARANCE = 3.5f;
        U32 grassKept = 0u;
        U32 grassDropped = 0u;
        U32 trunksKept = 0u;
        U32 trunksDropped = 0u;
        VegetationPlacementRandom random( 0x5EEDull );
        for ( U32 i = 0u; i < 20000u; ++i )
        {
            const float2 position{ random.unit() * terrainSize.x, random.unit() * terrainSize.y };
            const F32 distance = grid.distanceToExcluded( terrainSize, position );
            // Positions a rounding step from the limit could fall either way
            if ( std::abs( distance - TRUNK_CLEARANCE ) < 1e-3f )
            {
                continue;
            }

            const bool onExcludedGround = grid.within( terrainSize, position, 0.f );
            CHECK( onExcludedGround == (distance == 0.f) );
            (onExcludedGround ? grassDropped : grassKept) += 1u;

            const bool trunkTooClose = grid.within( terrainSize, position, TRUNK_CLEARANCE );
            CHECK( trunkTooClose == (distance < TRUNK_CLEARANCE) );
            (trunkTooClose ? trunksDropped : trunksKept) += 1u;
        }
        // Both answers were exercised, and trunks keep further off than grass
        CHECK( grassDropped > 500u );
        CHECK( trunksDropped > grassDropped + 500u );
        CHECK( trunksKept > 5000u );
        CHECK( grassKept > trunksKept );
    }

    TEST_CASE( "Nothing grows at or below a terrain's declared water level", "[vegetation][placement][exclusion]" )
    {
        VegetationPlacementRules rules{};
        rules._enabled = true;
        rules._fields._hasWater = true;
        rules._fields._waterLevel = 4.f;
        CHECK( rules.submerges( -10.f ) );
        CHECK( rules.submerges( 4.f ) );
        CHECK_FALSE( rules.submerges( 4.01f ) );

        SECTION( "A terrain without water or without rules submerges nothing" )
        {
            rules._fields._hasWater = false;
            CHECK_FALSE( rules.submerges( -10.f ) );
            rules._fields._hasWater = true;
            rules._enabled = false;
            CHECK_FALSE( rules.submerges( -10.f ) );
        }
    }

    TEST_CASE( "Exclusion maps read their settings, keep their defaults and drop what excludes nothing", "[terrain][vegetation][placement][exclusion][serialization]" )
    {
        XML::Document node;
        const XML::Node placement = node.root().appendChild( "placement" );

        SECTION( "A descriptor without the element excludes nothing" )
        {
            CHECK( ReadVegetationPlacementRules( node.root(), "test" )._exclusions.empty() );
        }

        SECTION( "A file alone excludes trees and grass by its colour channels" )
        {
            AddExclusion( placement, "roads.png" );
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._exclusions.size() == 1u );
            CHECK( rules._exclusions[0] == PlacementExclusion{ ._file = "roads.png" } );
            // Not by alpha: an image without an alpha channel reads as opaque everywhere
            CHECK( rules._exclusions[0]._channelMask == 7u );
            CHECK( rules._exclusions[0]._trees );
            CHECK( rules._exclusions[0]._grass );
        }

        SECTION( "Present values replace the defaults, in the order the descriptor lists the maps" )
        {
            const XML::Node roads = AddExclusion( placement, "roads.png" );
            roads.setAttribute( "channelMask", 4u );
            roads.setAttribute( "threshold", 0.25f );
            roads.setAttribute( "trunkClearance", 3.f );
            roads.setAttribute( "grass", false );
            const XML::Node blend = AddExclusion( placement, "blend_map_1.png" );
            blend.setAttribute( "channelMask", 3u );
            blend.setAttribute( "trees", false );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._exclusions.size() == 2u );
            CHECK( rules._exclusions[0] == PlacementExclusion{ ._file = "roads.png", ._threshold = 0.25f, ._trunkClearance = 3.f, ._channelMask = 4u, ._trees = true, ._grass = false } );
            CHECK( rules._exclusions[1] == PlacementExclusion{ ._file = "blend_map_1.png", ._channelMask = 3u, ._trees = false, ._grass = true } );
        }

        SECTION( "Values out of range are clamped" )
        {
            const XML::Node roads = AddExclusion( placement, "roads.png" );
            roads.setAttribute( "threshold", 0.f );
            roads.setAttribute( "trunkClearance", 500.f );
            const XML::Node pads = AddExclusion( placement, "pads.png" );
            pads.setAttribute( "threshold", 7.f );
            pads.setAttribute( "trunkClearance", -2.f );
            pads.setAttribute( "trees", std::string_view{ "sometimes" } );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._exclusions.size() == 2u );
            CHECK( rules._exclusions[0]._threshold == Catch::Approx( PlacementExclusion::MIN_THRESHOLD ) );
            CHECK( rules._exclusions[0]._trunkClearance == Catch::Approx( PlacementExclusion::MAX_TRUNK_CLEARANCE ) );
            CHECK( rules._exclusions[1]._threshold == Catch::Approx( 1.f ) );
            CHECK( rules._exclusions[1]._trunkClearance == Catch::Approx( 0.f ) );
            CHECK( rules._exclusions[1]._trees );
        }

        SECTION( "A map that could exclude nothing is dropped and the rest kept" )
        {
            placement.appendChild( "exclusion" );
            AddExclusion( placement, "none.png" ).setAttribute( "channelMask", 0u );
            AddExclusion( placement, "many.png" ).setAttribute( "channelMask", 16u );
            const XML::Node neither = AddExclusion( placement, "neither.png" );
            neither.setAttribute( "trees", false );
            neither.setAttribute( "grass", false );
            AddExclusion( placement, "kept.png" ).setAttribute( "channelMask", 15u );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._exclusions.size() == 1u );
            CHECK( rules._exclusions[0]._file == "kept.png" );
            CHECK( rules._exclusions[0]._channelMask == 15u );
        }

        SECTION( "A terrain keeps no more maps than the cap" )
        {
            for ( U32 i = 0u; i < MAX_PLACEMENT_EXCLUSIONS + 2u; ++i )
            {
                AddExclusion( placement, Util::StringFormat( "map{}.png", i ) );
            }
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._exclusions.size() == MAX_PLACEMENT_EXCLUSIONS );
            CHECK( rules._exclusions.back()._file == Util::StringFormat( "map{}.png", MAX_PLACEMENT_EXCLUSIONS - 1u ) );
        }
    }

    TEST_CASE( "Exclusion rules rename the caches of the vegetation they keep off the ground", "[vegetation][placement][exclusion]" )
    {
        VegetationPlacementRules rules{};
        rules._enabled = true;
        const U64 grass = HashGrassPlacementRules( rules, 0u );
        const U64 trees = HashTreePlacementRules( rules, 0u );

        SECTION( "A map renames the caches of each kind it names" )
        {
            VegetationPlacementRules both = rules;
            both._exclusions.push_back( PlacementExclusion{ ._file = "roads.png" } );
            CHECK( HashGrassPlacementRules( both, 0u ) != grass );
            CHECK( HashTreePlacementRules( both, 0u ) != trees );

            VegetationPlacementRules treesOnly = rules;
            treesOnly._exclusions.push_back( PlacementExclusion{ ._file = "roads.png", ._grass = false } );
            CHECK( HashGrassPlacementRules( treesOnly, 0u ) == grass );
            CHECK( HashTreePlacementRules( treesOnly, 0u ) == HashTreePlacementRules( both, 0u ) );

            VegetationPlacementRules grassOnly = rules;
            grassOnly._exclusions.push_back( PlacementExclusion{ ._file = "roads.png", ._trees = false } );
            CHECK( HashGrassPlacementRules( grassOnly, 0u ) == HashGrassPlacementRules( both, 0u ) );
            CHECK( HashTreePlacementRules( grassOnly, 0u ) == trees );
        }

        SECTION( "Every value that decides what a map excludes renames them" )
        {
            VegetationPlacementRules base = rules;
            base._exclusions.push_back( PlacementExclusion{ ._file = "roads.png" } );
            const U64 baseGrass = HashGrassPlacementRules( base, 0u );
            const U64 baseTrees = HashTreePlacementRules( base, 0u );
            const auto changed = [&]( const auto& change )
            {
                VegetationPlacementRules other = base;
                change( other._exclusions[0] );
                return std::pair{ HashGrassPlacementRules( other, 0u ) != baseGrass, HashTreePlacementRules( other, 0u ) != baseTrees };
            };
            CHECK( changed( []( PlacementExclusion& exclusion ) { exclusion._file = "pads.png"; } ) == std::pair{ true, true } );
            CHECK( changed( []( PlacementExclusion& exclusion ) { exclusion._channelMask = 1u; } ) == std::pair{ true, true } );
            CHECK( changed( []( PlacementExclusion& exclusion ) { exclusion._threshold = 0.2f; } ) == std::pair{ true, true } );
            // Only trunks keep a clearance
            CHECK( changed( []( PlacementExclusion& exclusion ) { exclusion._trunkClearance = 4.f; } ) == std::pair{ false, true } );
        }

        SECTION( "The water level renames both, since nothing grows under it" )
        {
            VegetationPlacementRules wet = rules;
            wet._fields._hasWater = true;
            CHECK( HashGrassPlacementRules( wet, 0u ) != grass );
            CHECK( HashTreePlacementRules( wet, 0u ) != trees );
            VegetationPlacementRules deeper = wet;
            deeper._fields._waterLevel = -3.f;
            CHECK( HashGrassPlacementRules( deeper, 0u ) != HashGrassPlacementRules( wet, 0u ) );
            CHECK( HashTreePlacementRules( deeper, 0u ) != HashTreePlacementRules( wet, 0u ) );
            // Trees do not read how far the water wets the ground
            VegetationPlacementRules reach = wet;
            reach._fields._waterReach = 90.f;
            CHECK( HashGrassPlacementRules( reach, 0u ) != HashGrassPlacementRules( wet, 0u ) );
            CHECK( HashTreePlacementRules( reach, 0u ) == HashTreePlacementRules( wet, 0u ) );
        }
    }

    TEST_CASE( "A cached placement notices which of the descriptor's exclusion and rock maps could be read", "[vegetation][placement][exclusion]" )
    {
        const auto imageOf = []( const std::array<Byte, 4u>& texels )
        {
            auto picture = std::make_shared<ImageTools::ImageData>();
            REQUIRE( picture->loadFromMemory( texels, vec3<U16>( 2u, 2u, 1u ), 1u, 1u ) );
            return picture;
        };
        const auto image = imageOf( std::array<Byte, 4u>{ { Byte{ 0u }, Byte{ 255u }, Byte{ 0u }, Byte{ 255u } } } );
        const auto other = imageOf( std::array<Byte, 4u>{ { Byte{ 255u }, Byte{ 0u }, Byte{ 0u }, Byte{ 255u } } } );

        constexpr U64 before = 7u;
        const auto hashOf = [&image]( const U8 source )
        {
            const std::array<PlacementExclusionMap, 1u> maps{ PlacementExclusionMap{ ._image = image, ._source = source } };
            return HashPlacementExclusionMaps( maps, before );
        };

        // The same picture under the first entry's name and then under the second's: the rules did not change
        CHECK( hashOf( 0u ) == hashOf( 0u ) );
        CHECK( hashOf( 0u ) != hashOf( 1u ) );
        CHECK( hashOf( 0u ) != before );
        CHECK( HashPlacementExclusionMaps( {}, before ) == before );

        // Two maps that swap both their pictures and their places keep the pictures in order but change what each keeps out
        const auto pairHashOf = [&image, &other]( const bool treesFirst )
        {
            const std::array<PlacementExclusionMap, 2u> maps
            {
                PlacementExclusionMap{ ._image = image, ._source = 0u, ._trees = treesFirst, ._grass = !treesFirst },
                PlacementExclusionMap{ ._image = other, ._source = 1u, ._trees = !treesFirst, ._grass = treesFirst }
            };
            return HashPlacementExclusionMaps( maps, before );
        };
        CHECK( pairHashOf( true ) != pairHashOf( false ) );

        const auto rockHashOf = [&image]( const U8 source )
        {
            const std::array<PlacementRockImage, 1u> maps{ PlacementRockImage{ ._image = image, ._source = source } };
            return HashPlacementRockMaps( maps, before );
        };
        CHECK( rockHashOf( 0u ) == rockHashOf( 0u ) );
        CHECK( rockHashOf( 0u ) != rockHashOf( 1u ) );
        CHECK( rockHashOf( 0u ) != hashOf( 0u ) );
        CHECK( HashPlacementRockMaps( {}, before ) == before );
    }

} //namespace Divide
