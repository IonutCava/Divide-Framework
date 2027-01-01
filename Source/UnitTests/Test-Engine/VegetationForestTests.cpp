// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Vegetation/Headers/VegetationPlacement.h"
#include "Environment/Vegetation/Headers/VegetationPlacementRules.h"

namespace Divide
{
    namespace
    {
        constexpr U16 GRID_SIZE = 64u;
        const float2 TEXEL_SIZE{ 4.f, 4.f };

        /// A mask painted solid over its first columns and bare over the rest
        [[nodiscard]] ScalarField HalfPainted( const U16 paintedColumns )
        {
            ScalarField mask( GRID_SIZE, GRID_SIZE, 0.f );
            for ( U16 y = 0u; y < GRID_SIZE; ++y )
            {
                for ( U16 x = 0u; x < paintedColumns; ++x )
                {
                    mask.at( x, y ) = 1.f;
                }
            }
            return mask;
        }

        [[nodiscard]] PlacementFieldGrids GridsWith( const PlacementField field, const ScalarField& grid )
        {
            PlacementFieldGrids grids{};
            grids[to_base( field )] = &grid;
            return grids;
        }

        XML::Node AddResponse( const XML::Node& rule, const char* kind, const std::string_view field, const F32 zeroAbove )
        {
            const XML::Node response = rule.appendChild( kind );
            response.setAttribute( "field", field );
            response.setAttribute( "zeroAbove", zeroAbove );
            return response;
        }
    }

    TEST_CASE( "A forest grows where its mask is painted and measures the way to its edge", "[vegetation][placement][forest]" )
    {
        constexpr U16 PAINTED = 32u;
        ForestSettings settings{};
        settings._blur = 12.f;
        const ScalarField mask = HalfPainted( PAINTED );
        const ForestFields forest = BuildForestFields( mask, TEXEL_SIZE, settings );

        SECTION( "Solid paint is whole forest and bare ground has none, past the fade either side of the painted edge" )
        {
            // A blur of 12 m over 4 m texels fades across three texels each side
            for ( U16 y = 0u; y < GRID_SIZE; ++y )
            {
                for ( U16 x = 0u; x < GRID_SIZE; ++x )
                {
                    if ( x + 4u <= PAINTED )
                    {
                        CHECK( forest._forest.at( x, y ) == 1.f );
                    }
                    else if ( x >= PAINTED + 4u )
                    {
                        CHECK( forest._forest.at( x, y ) == 0.f );
                    }
                }
            }
            // Across the fade the forest only ever thins
            for ( U16 x = 1u; x < GRID_SIZE; ++x )
            {
                CHECK( forest._forest.at( x, 20u ) <= forest._forest.at( to_U16( x - 1u ), 20u ) );
            }
        }

        SECTION( "The edge is where half the forest stands: metres into the forest count up and metres out of it down" )
        {
            CHECK( forest._edge.at( 10u, 20u ) == Catch::Approx( to_F32( PAINTED - 10u ) * TEXEL_SIZE.x ).margin( TEXEL_SIZE.x ) );
            CHECK( forest._edge.at( 50u, 20u ) == Catch::Approx( -to_F32( 50u - PAINTED ) * TEXEL_SIZE.x ).margin( TEXEL_SIZE.x ) );
            CHECK( forest._edge.at( to_U16( PAINTED - 1u ), 20u ) > 0.f );
            CHECK( forest._edge.at( PAINTED, 20u ) < 0.f );
        }

        SECTION( "Without a blur the forest is the paint" )
        {
            settings._blur = 0.f;
            CHECK( BuildForestFields( mask, TEXEL_SIZE, settings )._forest == mask );
        }

        SECTION( "The same mask and settings grow the same forest" )
        {
            settings._wobble = 10.f;
            settings._clearings = 0.5f;
            const ForestFields first = BuildForestFields( mask, TEXEL_SIZE, settings );
            const ForestFields second = BuildForestFields( mask, TEXEL_SIZE, settings );
            CHECK( first._forest == second._forest );
            CHECK( first._edge == second._edge );
        }
    }

    TEST_CASE( "A forest's edge wanders about the painted one without leaving the fade", "[vegetation][placement][forest]" )
    {
        constexpr U16 PAINTED = 32u;
        ForestSettings settings{};
        settings._blur = 24.f;
        settings._wobbleSize = 30.f;
        const ScalarField mask = HalfPainted( PAINTED );
        const ForestFields straight = BuildForestFields( mask, TEXEL_SIZE, settings );
        // More wobble than the fade can carry
        settings._wobble = ForestSettings::MAX_WOBBLE;
        const ForestFields wandering = BuildForestFields( mask, TEXEL_SIZE, settings );

        bool moved = false;
        for ( U16 y = 0u; y < GRID_SIZE; ++y )
        {
            for ( U16 x = 0u; x < GRID_SIZE; ++x )
            {
                moved = moved || (wandering._forest.at( x, y ) >= 0.5f) != (straight._forest.at( x, y ) >= 0.5f);
                // A blur of 24 m over 4 m texels fades across six texels each side: paint past that holds
                if ( x + 7u <= PAINTED )
                {
                    CHECK( wandering._forest.at( x, y ) == 1.f );
                }
                else if ( x >= PAINTED + 7u )
                {
                    CHECK( wandering._forest.at( x, y ) == 0.f );
                }
            }
        }
        CHECK( moved );
    }

    TEST_CASE( "Clearings open a forest by their share and give it edges of their own", "[vegetation][placement][forest]" )
    {
        const ScalarField mask( GRID_SIZE, GRID_SIZE, 1.f );
        ForestSettings settings{};
        settings._clearingSize = 40.f;

        SECTION( "A forest without clearings is whole and has no edge to measure to" )
        {
            const ForestFields forest = BuildForestFields( mask, TEXEL_SIZE, settings );
            for ( const F32 texel : forest._forest.texels() )
            {
                CHECK( texel == 1.f );
            }
            CHECK( forest._edge.at( 20u, 20u ) == SCALAR_FIELD_NO_DISTANCE );
        }

        SECTION( "Clearings take no more of the forest than their share" )
        {
            settings._clearings = 0.4f;
            const ForestFields forest = BuildForestFields( mask, TEXEL_SIZE, settings );
            F32 thinnest = 1.f;
            F32 thickest = 0.f;
            for ( const F32 texel : forest._forest.texels() )
            {
                thinnest = std::min( thinnest, texel );
                thickest = std::max( thickest, texel );
            }
            CHECK( thickest == 1.f );
            CHECK( thinnest >= 0.6f - EPSILON_F32 );
            CHECK( thinnest < 0.7f );
        }

        SECTION( "Full clearings are open ground inside the forest" )
        {
            settings._clearings = 1.f;
            const ForestFields forest = BuildForestFields( mask, TEXEL_SIZE, settings );
            size_t open = 0u;
            size_t outsideByEdge = 0u;
            for ( size_t i = 0u; i < forest._forest.texels().size(); ++i )
            {
                open += forest._forest.texels()[i] < 0.5f ? 1u : 0u;
                outsideByEdge += forest._edge.texels()[i] < 0.f ? 1u : 0u;
            }
            CHECK( open > 0u );
            CHECK( open < forest._forest.texels().size() / 2u );
            CHECK( outsideByEdge == open );
        }
    }

    TEST_CASE( "Trees thin out across a forest's edge by the share of forest there", "[vegetation][placement][forest]" )
    {
        constexpr U32 POINT_COUNT = 20000u;
        constexpr U64 SEED = 0x1234ABCDull;
        const auto grown = []( const F32 forestShare, const U64 seed )
        {
            vector<bool> grows( POINT_COUNT );
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                grows[i] = TreeGrowsInForest( forestShare, seed, i );
            }
            return grows;
        };
        const auto share = []( const vector<bool>& grows )
        {
            return to_F32( std::count( grows.begin(), grows.end(), true ) ) / to_F32( POINT_COUNT );
        };

        CHECK( share( grown( 1.f, SEED ) ) == 1.f );
        CHECK( share( grown( 0.f, SEED ) ) == 0.f );
        CHECK( share( grown( 0.3f, SEED ) ) == Catch::Approx( 0.3f ).margin( 0.02f ) );

        SECTION( "The same seed keeps the same trees and another seed keeps others" )
        {
            CHECK( grown( 0.3f, SEED ) == grown( 0.3f, SEED ) );
            CHECK( grown( 0.3f, SEED ) != grown( 0.3f, SEED + 1u ) );
        }

        SECTION( "More forest only ever adds trees" )
        {
            const vector<bool> sparse = grown( 0.3f, SEED );
            const vector<bool> dense = grown( 0.6f, SEED );
            bool lost = false;
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                lost = lost || (sparse[i] && !dense[i]);
            }
            CHECK_FALSE( lost );
        }
    }

    TEST_CASE( "The canopy is the ground under the crowns of the placed trees", "[vegetation][placement][forest]" )
    {
        constexpr U16 SIZE = 32u;
        const TreeCrown oak{ ._position = float2{ 64.f, 64.f }, ._radius = 20.f };

        SECTION( "One tree covers a disc of its crown's radius: whole to two thirds of it and nothing past its rim" )
        {
            const ScalarField canopy = BuildCanopyField( SIZE, SIZE, TEXEL_SIZE, { &oak, 1u } );
            for ( U16 y = 0u; y < SIZE; ++y )
            {
                for ( U16 x = 0u; x < SIZE; ++x )
                {
                    // The points of the texel nearest to and furthest from the trunk
                    const float2 low{ to_F32( x ) * TEXEL_SIZE.x, to_F32( y ) * TEXEL_SIZE.y };
                    const float2 high{ low.x + TEXEL_SIZE.x, low.y + TEXEL_SIZE.y };
                    const F32 nearX = std::clamp( oak._position.x, low.x, high.x ) - oak._position.x;
                    const F32 nearY = std::clamp( oak._position.y, low.y, high.y ) - oak._position.y;
                    const F32 farX = std::max( std::abs( low.x - oak._position.x ), std::abs( high.x - oak._position.x ) );
                    const F32 farY = std::max( std::abs( low.y - oak._position.y ), std::abs( high.y - oak._position.y ) );
                    const F32 cover = canopy.at( x, y );
                    if ( std::hypot( farX, farY ) <= oak._radius * 2.f / 3.f )
                    {
                        CHECK( cover == 1.f );
                    }
                    else if ( std::hypot( nearX, nearY ) >= oak._radius )
                    {
                        CHECK( cover == 0.f );
                    }
                    else
                    {
                        CHECK( cover >= 0.f );
                        CHECK( cover <= 1.f );
                    }
                }
            }
        }

        SECTION( "A crown smaller than a texel covers its share of the texel it stands in" )
        {
            const TreeCrown sapling{ ._position = float2{ 21.f, 21.f }, ._radius = 1.5f };
            const ScalarField canopy = BuildCanopyField( SIZE, SIZE, TEXEL_SIZE, { &sapling, 1u } );
            CHECK( canopy.at( 5u, 5u ) > 0.f );
            CHECK( canopy.at( 5u, 5u ) < 1.f );
            CHECK( canopy.at( 4u, 5u ) == 0.f );
            CHECK( canopy.at( 6u, 6u ) == 0.f );
        }

        SECTION( "Crowns overlap without adding up, in whatever order the trees come" )
        {
            const std::array<TreeCrown, 3> crowns
            { {
                oak,
                { ._position = float2{ 70.f, 60.f }, ._radius = 12.f },
                { ._position = float2{ 20.f, 100.f }, ._radius = 7.f }
            } };
            std::array<TreeCrown, 3> reversed = crowns;
            std::ranges::reverse( reversed );
            const ScalarField canopy = BuildCanopyField( SIZE, SIZE, TEXEL_SIZE, crowns );
            CHECK( canopy == BuildCanopyField( SIZE, SIZE, TEXEL_SIZE, reversed ) );
            for ( const F32 texel : canopy.texels() )
            {
                CHECK( texel <= 1.f );
            }
            CHECK( canopy.at( 5u, 25u ) > 0.f );
        }

        SECTION( "A tree without a crown, or one that stands off the terrain, covers nothing" )
        {
            const std::array<TreeCrown, 3> crowns
            { {
                { ._position = float2{ 64.f, 64.f }, ._radius = 0.f },
                { ._position = float2{ -400.f, 64.f }, ._radius = 10.f },
                { ._position = float2{ 64.f, 9000.f }, ._radius = 10.f }
            } };
            const ScalarField canopy = BuildCanopyField( SIZE, SIZE, TEXEL_SIZE, crowns );
            for ( const F32 texel : canopy.texels() )
            {
                CHECK( texel == 0.f );
            }
        }

        SECTION( "A response to the canopy thins exactly where the crowns are" )
        {
            const ScalarField canopy = BuildCanopyField( SIZE, SIZE, TEXEL_SIZE, { &oak, 1u } );
            const PlacementResponse shade{ ._fullTo = 0.f, ._zeroAbove = 1.f, ._field = PlacementField::CANOPY };
            const ScalarField suitability = BuildSuitabilityMap( { &shade, 1u }, GridsWith( PlacementField::CANOPY, canopy ), SIZE, SIZE );
            for ( size_t i = 0u; i < canopy.texels().size(); ++i )
            {
                CHECK( suitability.texels()[i] == Catch::Approx( 1.f - canopy.texels()[i] ) );
            }
            CHECK( suitability.at( 16u, 16u ) == 0.f );
            CHECK( suitability.at( 0u, 0u ) == 1.f );
        }
    }

    TEST_CASE( "A response to a field the terrain does not have answers one", "[vegetation][placement][forest]" )
    {
        const PlacementResponse shade{ ._fullTo = 0.f, ._zeroAbove = 1.f, ._field = PlacementField::CANOPY };
        const ScalarField suitability = BuildSuitabilityMap( { &shade, 1u }, PlacementFieldGrids{}, 4u, 4u );
        for ( const F32 texel : suitability.texels() )
        {
            CHECK( texel == 1.f );
        }
    }

    TEST_CASE( "Rules weigh single grass billboards and clutter cards where the clump is chosen", "[vegetation][placement][forest]" )
    {
        constexpr U32 POINT_COUNT = 4000u;
        constexpr U8 FIRST_CARD_LAYER = MAX_GRASS_BILLBOARDS;
        VegetationDescriptor descriptor{};
        descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.3f, ._layer = FIRST_CARD_LAYER } );
        descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.3f, ._layer = to_U8( FIRST_CARD_LAYER + 1u ) } );

        const auto layers = [&descriptor]( const GrassSlotWeights& weights )
        {
            vector<U8> drawn( POINT_COUNT );
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                VegetationPlacementRandom random = VegetationPointRandom( 77u, i );
                drawn[i] = ChooseGrassClump( random, descriptor, float2{ to_F32( i ), 3.f }, 1u, 255u, weights )._layer;
            }
            return drawn;
        };
        const auto count = []( const vector<U8>& drawn, const U8 layer )
        {
            return std::count( drawn.begin(), drawn.end(), layer );
        };
        const vector<U8> unweighed = layers( GrassSlotWeights{} );

        SECTION( "Weights of one change nothing" )
        {
            bool same = true;
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                VegetationPlacementRandom first = VegetationPointRandom( 77u, i );
                VegetationPlacementRandom second = VegetationPointRandom( 77u, i );
                const GrassClump clump = ChooseGrassClump( first, descriptor, float2{ to_F32( i ), 3.f }, 1u, 255u );
                const GrassClump weighed = ChooseGrassClump( second, descriptor, float2{ to_F32( i ), 3.f }, 1u, 255u, GrassSlotWeights{} );
                // The draws that follow stand where they stood
                same = same && clump._layer == weighed._layer && clump._scale == weighed._scale && first.unit() == second.unit();
            }
            CHECK( same );
        }

        SECTION( "A clutter card's weight scales its share" )
        {
            GrassSlotWeights weights{};
            weights._clutter[0] = 0.f;
            CHECK( count( unweighed, FIRST_CARD_LAYER ) > 0 );
            CHECK( count( layers( weights ), FIRST_CARD_LAYER ) == 0 );

            weights._clutter[0] = 0.5f;
            CHECK( to_F32( count( layers( weights ), FIRST_CARD_LAYER ) ) == Catch::Approx( 0.5f * to_F32( count( unweighed, FIRST_CARD_LAYER ) ) ).epsilon( 0.15 ) );
        }

        SECTION( "A billboard's weight takes it out of the mix, and with every billboard out the channel's own mix stands" )
        {
            GrassSlotWeights weights{};
            weights._billboards[1] = 0.f;
            CHECK( count( unweighed, 1u ) > 0 );
            CHECK( count( layers( weights ), 1u ) == 0 );

            weights._billboards.fill( 0.f );
            CHECK( layers( weights ) == unweighed );
        }

        SECTION( "Each rule's map is read at the point for its own billboard or card" )
        {
            GrassSuitability suitability{};
            suitability._slots.push_back( GrassSlotSuitability{ ._map = ScalarField( 2u, 2u, 0.25f ), ._slot = 1u, ._clutter = true } );
            suitability._slots.push_back( GrassSlotSuitability{ ._map = ScalarField( 2u, 2u, 0.f ), ._slot = 2u, ._clutter = false } );
            // Past what a terrain can name: read by nothing
            suitability._slots.push_back( GrassSlotSuitability{ ._map = ScalarField( 2u, 2u, 0.f ), ._slot = 200u, ._clutter = true } );
            const GrassSlotWeights weights = SampleGrassSlotWeights( suitability, float2{ 0.5f, 0.5f } );
            CHECK( weights._clutter[1] == 0.25f );
            CHECK( weights._billboards[2] == 0.f );
            CHECK( weights._clutter[0] == 1.f );
            CHECK( weights._billboards[0] == 1.f );
        }
    }

    TEST_CASE( "The last grass billboard's rule holds for every clump that lands on it", "[vegetation][placement][forest]" )
    {
        const auto ruleFor = []( const U8 slot, const bool clutter, const F32 fullTo )
        {
            GrassSlotRule rule{ ._slot = slot, ._clutter = clutter };
            rule._habitat.push_back( PlacementResponse{ ._fullTo = fullTo, ._zeroAbove = 1.f, ._field = PlacementField::CANOPY } );
            return rule;
        };
        VegetationPlacementRules rules{};
        rules._grass._slots.push_back( ruleFor( 0u, false, 0.1f ) );
        rules._grass._slots.push_back( ruleFor( 1u, false, 0.2f ) );
        rules._grass._slots.push_back( ruleFor( 2u, false, 0.3f ) );
        rules._grass._slots.push_back( ruleFor( 0u, true, 0.4f ) );
        rules._grass._slots.push_back( ruleFor( 1u, true, 0.5f ) );

        SECTION( "Rules past the terrain's billboards and cards go, and the last billboard's repeats for the rolls past it" )
        {
            ResolveGrassSlotRules( rules, 2u, 1u );
            GrassSlotRules expected{};
            expected.push_back( ruleFor( 0u, false, 0.1f ) );
            expected.push_back( ruleFor( 1u, false, 0.2f ) );
            expected.push_back( ruleFor( 0u, true, 0.4f ) );
            expected.push_back( ruleFor( 2u, false, 0.2f ) );
            expected.push_back( ruleFor( 3u, false, 0.2f ) );
            CHECK( rules._grass._slots == expected );
        }

        SECTION( "A terrain with every billboard keeps its rules" )
        {
            const GrassSlotRules before = rules._grass._slots;
            ResolveGrassSlotRules( rules, MAX_GRASS_BILLBOARDS, 2u );
            CHECK( rules._grass._slots == before );
        }

        SECTION( "Without a rule for the last billboard there is nothing to repeat" )
        {
            rules._grass._slots.resize( 2u );
            const GrassSlotRules before = rules._grass._slots;
            ResolveGrassSlotRules( rules, 3u, 0u );
            CHECK( rules._grass._slots == before );
        }
    }

    TEST_CASE( "Every billboard layer has a place in the vectors that hold one value per layer", "[vegetation][placement][forest]" )
    {
        constexpr U8 LAST_LAYER = MAX_GRASS_BILLBOARD_LAYERS - 1u;
        const GrassClutterCard card{ ._bend = 0.25f, ._heightScale = 0.5f, ._layer = LAST_LAYER };
        REQUIRE( to_size( LAST_LAYER / 4u ) < BuildGrassLayerBends( { &card, 1u } ).size() );
        CHECK( BuildGrassLayerBends( { &card, 1u } )[LAST_LAYER / 4u][LAST_LAYER % 4u] == 0.25f );
        CHECK( BuildGrassLayerHeights( float4{ 1.f }, { &card, 1u } )[LAST_LAYER / 4u][LAST_LAYER % 4u] == 0.5f );
    }

    TEST_CASE( "A forest, tree rules and grass rules read their settings and drop what they cannot use", "[terrain][vegetation][placement][forest][serialization]" )
    {
        XML::Document node;
        const XML::Node placement = node.root().appendChild( "placement" );
        const auto addForest = [&placement]( const std::string_view file )
        {
            const XML::Node forest = placement.appendChild( "forest" );
            forest.setText( file );
            return forest;
        };
        const auto addTreeRule = [&placement]( const U32 mesh, const F32 crownRadius )
        {
            const XML::Node rule = placement.appendChild( "treeRule" );
            rule.setAttribute( "mesh", mesh );
            rule.setAttribute( "crownRadius", crownRadius );
            return rule;
        };

        SECTION( "A descriptor without the elements has no forest and no rules" )
        {
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            CHECK_FALSE( rules.thinsTrees() );
            CHECK( rules._trees.empty() );
            CHECK( rules._grass._slots.empty() );
            CHECK_FALSE( rules.readsGrassSuitability() );
        }

        SECTION( "A mask alone is a forest with the default settings, read by its colour channels" )
        {
            addForest( "forest.png" );
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            CHECK( rules.thinsTrees() );
            ForestSettings expected{};
            expected._file = "forest.png";
            expected._enabled = true;
            CHECK( rules._forest == expected );
            CHECK( rules._forest._channelMask == 7u );
        }

        SECTION( "Present values replace the defaults and values out of range are clamped" )
        {
            const XML::Node forest = addForest( "forest.png" );
            forest.setAttribute( "channelMask", 2u );
            forest.setAttribute( "blur", 30.f );
            forest.setAttribute( "wobble", 900.f );
            forest.setAttribute( "wobbleSize", 0.5f );
            forest.setAttribute( "clearings", 3.f );
            forest.setAttribute( "clearingSize", 200.f );
            const ForestSettings read = ReadVegetationPlacementRules( node.root(), "test" )._forest;
            CHECK( read._channelMask == 2u );
            CHECK( read._blur == 30.f );
            CHECK( read._wobble == ForestSettings::MAX_WOBBLE );
            CHECK( read._wobbleSize == ForestSettings::MIN_FEATURE_SIZE );
            CHECK( read._clearings == 1.f );
            CHECK( read._clearingSize == 200.f );
        }

        SECTION( "A forest without a mask is no forest" )
        {
            placement.appendChild( "forest" ).setAttribute( "blur", 30.f );
            CHECK_FALSE( ReadVegetationPlacementRules( node.root(), "test" ).thinsTrees() );
        }

        SECTION( "A forest whose mask selects no channel is no forest" )
        {
            addForest( "forest.png" ).setAttribute( "channelMask", 0u );
            CHECK_FALSE( ReadVegetationPlacementRules( node.root(), "test" ).thinsTrees() );
        }

        SECTION( "Tree rules give meshes their crowns, one rule to a mesh" )
        {
            addTreeRule( 1u, 6.f );
            addTreeRule( 3u, 900.f );
            addTreeRule( 1u, 2.f );
            addTreeRule( 0u, 4.f );
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._trees.size() == 2u );
            CHECK( rules.crownRadius( 0u ) == 6.f );
            CHECK( rules.crownRadius( 1u ) == 0.f );
            CHECK( rules.crownRadius( 2u ) == TreePlacementRule::MAX_CROWN_RADIUS );
        }

        SECTION( "Grass answers to the forest, its edge and the canopy only on a terrain that has them" )
        {
            const XML::Node grass = placement.appendChild( "grass" );
            AddResponse( grass, "density", "forest", 1.f );
            AddResponse( grass, "density", "edge", 20.f );
            AddResponse( grass, "size", "canopy", 1.f );
            AddResponse( grass, "density", "slope", 30.f );

            SECTION( "Without a forest or a crown the responses to them are dropped" )
            {
                const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
                REQUIRE( rules._grass._density.size() == 1u );
                CHECK( rules._grass._density[0]._field == PlacementField::SLOPE );
                CHECK( rules._grass._size.empty() );
                CHECK( rules.grassFields() == PlacementFieldBit( PlacementField::SLOPE ) );
            }

            SECTION( "A forest gives the terrain its forest and edge, wherever the element stands" )
            {
                addForest( "forest.png" );
                const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
                CHECK( rules._grass._density.size() == 3u );
                CHECK( rules._grass._size.empty() );
            }

            SECTION( "A tree rule with a crown gives it a canopy, and one without does not" )
            {
                addTreeRule( 2u, 0.f );
                CHECK( ReadVegetationPlacementRules( node.root(), "test" )._grass._size.empty() );
                addTreeRule( 1u, 5.f );
                const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
                REQUIRE( rules._grass._size.size() == 1u );
                CHECK( (rules.grassFields() & PlacementFieldBit( PlacementField::CANOPY )) != 0u );
            }
        }

        SECTION( "A grass rule names one billboard or one clutter card, counted from one" )
        {
            const XML::Node billboard = placement.appendChild( "grassRule" );
            billboard.setAttribute( "billboard", 2u );
            AddResponse( billboard, "habitat", "slope", 30.f );
            const XML::Node card = placement.appendChild( "grassRule" );
            card.setAttribute( "clutter", 5u );
            AddResponse( card, "habitat", "wetness", 0.5f );
            AddResponse( card, "habitat", "height", 40.f );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._grass._slots.size() == 2u );
            CHECK( rules._grass._slots[0]._slot == 1u );
            CHECK_FALSE( rules._grass._slots[0]._clutter );
            CHECK( rules._grass._slots[0]._habitat.size() == 1u );
            CHECK( rules._grass._slots[1]._slot == 4u );
            CHECK( rules._grass._slots[1]._clutter );
            CHECK( rules._grass._slots[1]._habitat.size() == 2u );
            CHECK( rules.weighsGrassSlots() );
            CHECK( rules.readsGrassSuitability() );
            // A rule for one billboard or card leaves the fixed slope rules in place
            CHECK_FALSE( rules.thinsGrass() );
            CHECK_FALSE( rules.sizesGrass() );
        }

        SECTION( "A grass rule that names both, neither, no slot, a slot twice or no habitat is dropped" )
        {
            const XML::Node both = placement.appendChild( "grassRule" );
            both.setAttribute( "billboard", 1u );
            both.setAttribute( "clutter", 1u );
            AddResponse( both, "habitat", "slope", 30.f );
            AddResponse( placement.appendChild( "grassRule" ), "habitat", "slope", 30.f );
            const XML::Node noSlot = placement.appendChild( "grassRule" );
            noSlot.setAttribute( "clutter", 0u );
            AddResponse( noSlot, "habitat", "slope", 30.f );
            placement.appendChild( "grassRule" ).setAttribute( "billboard", 3u );
            const XML::Node kept = placement.appendChild( "grassRule" );
            kept.setAttribute( "clutter", 2u );
            AddResponse( kept, "habitat", "slope", 30.f );
            const XML::Node again = placement.appendChild( "grassRule" );
            again.setAttribute( "clutter", 2u );
            AddResponse( again, "habitat", "slope", 10.f );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._grass._slots.size() == 1u );
            CHECK( rules._grass._slots[0]._slot == 1u );
            CHECK( rules._grass._slots[0]._clutter );
            CHECK( rules._grass._slots[0]._habitat[0]._zeroAbove == 30.f );
        }
    }

    TEST_CASE( "Forest and slot rules rename the caches of what they place", "[vegetation][placement][forest]" )
    {
        VegetationPlacementRules rules{};
        rules._enabled = true;
        const U64 grass = HashGrassPlacementRules( rules, 0u );
        const U64 trees = HashTreePlacementRules( rules, 0u );
        const PlacementResponse onForest{ ._zeroAbove = 1.f, ._field = PlacementField::FOREST };
        const PlacementResponse onCanopy{ ._zeroAbove = 1.f, ._field = PlacementField::CANOPY };
        const PlacementResponse onSlope{ ._zeroAbove = 30.f, ._field = PlacementField::SLOPE };

        VegetationPlacementRules forested = rules;
        forested._forest._enabled = true;
        forested._forest._file = "forest.png";

        SECTION( "A forest renames the trees' caches and leaves alone grass that does not answer to it" )
        {
            CHECK( HashTreePlacementRules( forested, 0u ) != trees );
            CHECK( HashGrassPlacementRules( forested, 0u ) == grass );
        }

        SECTION( "Every forest setting that is read renames the trees' caches" )
        {
            const U64 base = HashTreePlacementRules( forested, 0u );
            const auto changes = [&]( const auto& change )
            {
                VegetationPlacementRules other = forested;
                change( other._forest );
                return HashTreePlacementRules( other, 0u ) != base;
            };
            CHECK( changes( []( ForestSettings& forest ) { forest._file = "woods.png"; } ) );
            CHECK( changes( []( ForestSettings& forest ) { forest._channelMask = 1u; } ) );
            CHECK( changes( []( ForestSettings& forest ) { forest._blur = 30.f; } ) );
            CHECK( changes( []( ForestSettings& forest ) { forest._wobble = 5.f; } ) );
            CHECK( changes( []( ForestSettings& forest ) { forest._clearings = 0.2f; } ) );
            // An edge that does not wander has no bends to space, and a forest without clearings has none to space either
            CHECK_FALSE( changes( []( ForestSettings& forest ) { forest._wobbleSize = 90.f; } ) );
            CHECK_FALSE( changes( []( ForestSettings& forest ) { forest._clearingSize = 90.f; } ) );
        }

        SECTION( "Grass that answers to the forest is renamed with it" )
        {
            VegetationPlacementRules answering = forested;
            answering._grass._density.push_back( onForest );
            const U64 base = HashGrassPlacementRules( answering, 0u );
            answering._forest._blur = 30.f;
            CHECK( HashGrassPlacementRules( answering, 0u ) != base );
        }

        SECTION( "Grass that answers to the canopy is renamed with the tree rules, and other grass is not" )
        {
            VegetationPlacementRules shaded = forested;
            shaded._trees.push_back( TreePlacementRule{ ._crownRadius = 5.f, ._mesh = 0u } );
            VegetationPlacementRules open = shaded;
            shaded._grass._density.push_back( onCanopy );
            open._grass._density.push_back( onSlope );
            const U64 shadedBase = HashGrassPlacementRules( shaded, 0u );
            const U64 openBase = HashGrassPlacementRules( open, 0u );

            shaded._trees[0]._crownRadius = 7.f;
            open._trees[0]._crownRadius = 7.f;
            CHECK( HashGrassPlacementRules( shaded, 0u ) != shadedBase );
            CHECK( HashGrassPlacementRules( open, 0u ) == openBase );

            const U64 shadedWider = HashGrassPlacementRules( shaded, 0u );
            shaded._forest._blur = 30.f;
            open._forest._blur = 30.f;
            CHECK( HashGrassPlacementRules( shaded, 0u ) != shadedWider );
            CHECK( HashGrassPlacementRules( open, 0u ) == openBase );
            // A crown never moves a tree
            CHECK( HashTreePlacementRules( shaded, 0u ) == HashTreePlacementRules( open, 0u ) );
        }

        SECTION( "A rule for a billboard or card renames the grass caches and leaves the trees' alone" )
        {
            VegetationPlacementRules weighed = rules;
            weighed._grass._slots.push_back( GrassSlotRule{ ._habitat = {}, ._slot = 1u, ._clutter = true } );
            weighed._grass._slots[0]._habitat.push_back( onSlope );
            const U64 base = HashGrassPlacementRules( weighed, 0u );
            CHECK( base != grass );
            CHECK( HashTreePlacementRules( weighed, 0u ) == trees );

            VegetationPlacementRules other = weighed;
            other._grass._slots[0]._clutter = false;
            CHECK( HashGrassPlacementRules( other, 0u ) != base );
            other = weighed;
            other._grass._slots[0]._slot = 2u;
            CHECK( HashGrassPlacementRules( other, 0u ) != base );
            other = weighed;
            other._grass._slots[0]._habitat[0]._zeroAbove = 20.f;
            CHECK( HashGrassPlacementRules( other, 0u ) != base );
        }
    }

    TEST_CASE( "Grass that answers to the canopy keeps its caches only for runs that place the trees", "[vegetation][placement][forest]" )
    {
        const PlacementResponse onSlope{ ._zeroAbove = 30.f, ._field = PlacementField::SLOPE };
        const PlacementResponse onCanopy{ ._zeroAbove = 1.f, ._field = PlacementField::CANOPY };

        VegetationPlacementRules open{};
        open._grass._density.push_back( onSlope );
        CHECK( VegetationGrassCachesUsable( open, true ) );
        CHECK( VegetationGrassCachesUsable( open, false ) );
        CHECK( VegetationGrassCachesUsable( VegetationPlacementRules{}, false ) );

        // Whichever rule reads the canopy, grass placed without the trees is not what a run with them would place
        VegetationPlacementRules thinned = open;
        thinned._grass._density.push_back( onCanopy );
        VegetationPlacementRules sized = open;
        sized._grass._size.push_back( onCanopy );
        VegetationPlacementRules weighed = open;
        weighed._grass._slots.push_back( GrassSlotRule{ ._habitat = {}, ._slot = 1u, ._clutter = true } );
        weighed._grass._slots[0]._habitat.push_back( onCanopy );
        for ( const VegetationPlacementRules& shaded : { thinned, sized, weighed } )
        {
            CHECK( VegetationGrassCachesUsable( shaded, true ) );
            CHECK_FALSE( VegetationGrassCachesUsable( shaded, false ) );
        }
    }

} //namespace Divide
