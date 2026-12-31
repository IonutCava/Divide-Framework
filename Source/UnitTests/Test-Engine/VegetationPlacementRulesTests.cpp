// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/TaskPool.h"
#include "Environment/Terrain/Headers/TerrainFields.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Vegetation/Headers/VegetationPlacement.h"
#include "Environment/Vegetation/Headers/VegetationPlacementRules.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        const float2 TEXEL_SIZE{ 4.f, 4.f };

        /// Heights from a function of each texel centre's position in metres
        template<typename HeightAt>
        [[nodiscard]] ScalarField HeightsFrom( const U16 width, const U16 height, HeightAt&& heightAt )
        {
            ScalarField heights( width, height );
            for ( U16 y = 0u; y < height; ++y )
            {
                for ( U16 x = 0u; x < width; ++x )
                {
                    heights.at( x, y ) = heightAt( (x + 0.5f) * TEXEL_SIZE.x, (y + 0.5f) * TEXEL_SIZE.y );
                }
            }
            return heights;
        }

        /// Fields that hold one value each over a small grid
        [[nodiscard]] TerrainFields UniformFields( const F32 height, const F32 slope, const F32 hollow, const F32 wetness, const F32 water )
        {
            TerrainFields fields{};
            fields[TerrainField::HEIGHT]  = ScalarField( 2u, 2u, height );
            fields[TerrainField::SLOPE]   = ScalarField( 2u, 2u, slope );
            fields[TerrainField::HOLLOW]  = ScalarField( 2u, 2u, hollow );
            fields[TerrainField::WETNESS] = ScalarField( 2u, 2u, wetness );
            fields[TerrainField::WATER]   = ScalarField( 2u, 2u, water );
            return fields;
        }

        /// Collects the warnings logged while it lives, in the order they were logged
        struct ConsoleWarningCapture
        {
            ConsoleWarningCapture()
                : _out( std::cout.rdbuf() )
                , _err( std::cerr.rdbuf() )
                , _previousPrintToConsole( Console::IsFlagSet( Console::Flags::PRINT_TO_STD_CONSOLE ) )
            {
#if defined(IS_WINDOWS_BUILD)
                constexpr const char* nullDevice = "NUL";
#else
                constexpr const char* nullDevice = "/dev/null";
#endif
                REQUIRE( Locale::Init() == ErrorCode::NO_ERR ); // the warnings' texts
                Console::Start( ResourcePath{}, nullDevice, nullDevice, false );
                std::cout.rdbuf( _out );
                std::cerr.rdbuf( _err );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, false );
                _id = Console::BindConsoleOutput( [this]( const Console::OutputEntry& entry )
                {
                    if ( entry._type == Console::EntryType::WARNING )
                    {
                        _warnings.emplace_back( entry._text.c_str() );
                    }
                } );
            }

            ~ConsoleWarningCapture()
            {
                auto ret = Console::UnbindConsoleOutput( _id );
                DIVIDE_UNUSED( ret );
                Console::Flush();
                Console::Stop();
                std::cout.rdbuf( _out );
                std::cerr.rdbuf( _err );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, _previousPrintToConsole );
                Locale::Clear();
            }

            vector<string> _warnings;
            size_t _id{ SIZE_MAX };
            std::streambuf* _out{ nullptr };
            std::streambuf* _err{ nullptr };
            bool _previousPrintToConsole{ false };
        };

        [[nodiscard]] size_t WarningsNaming( const vector<string>& warnings, const std::string_view text )
        {
            return to_size( std::ranges::count_if( warnings, [text]( const string& warning ) { return warning.find( text ) != string::npos; } ) );
        }

        XML::Node AddResponse( const XML::Node& rule, const char* kind, const char* field )
        {
            const XML::Node response = rule.appendChild( kind );
            response.setAttribute( "field", std::string_view{ field } );
            return response;
        }
    }

    TEST_CASE( "A terrain's slope and hollow follow its heights over the smoothing distance", "[terrain][field]" )
    {
        TerrainFieldSettings settings{};
        settings._smoothing = 12.f;

        SECTION( "A tilted plane has one slope everywhere and is neither ridge nor hollow away from its edges" )
        {
            const ScalarField heights = HeightsFrom( 32u, 24u, []( const F32 x, const F32 z ) { return 0.5f * x + 0.25f * z; } );
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            const F32 expectedSlope = Angle::to_DEGREES( Angle::RADIANS_F( std::atan( std::hypot( 0.5f, 0.25f ) ) ) ).value;
            for ( const F32 slope : fields[TerrainField::SLOPE].texels() )
            {
                CHECK( slope == Catch::Approx( expectedSlope ).margin( 0.01f ) );
            }
            for ( U16 y = 3u; y < 21u; ++y )
            {
                for ( U16 x = 3u; x < 29u; ++x )
                {
                    CHECK( fields[TerrainField::HOLLOW].at( x, y ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
                }
            }
        }

        SECTION( "A bowl is a hollow at its centre and a ridge on its rim" )
        {
            constexpr F32 RIM_RADIUS = 40.f;
            const ScalarField heights = HeightsFrom( 33u, 33u, []( const F32 x, const F32 z )
            {
                const F32 radius = std::hypot( x - 66.f, z - 66.f );
                return radius < RIM_RADIUS ? 0.01f * radius * radius : 16.f - 0.5f * (radius - RIM_RADIUS);
            } );
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            const ScalarField& hollow = fields[TerrainField::HOLLOW];
            CHECK( hollow.at( 16u, 16u ) > 0.05f );
            // Ten texels out along a row is the rim
            CHECK( hollow.at( 26u, 16u ) < -0.05f );
            CHECK( hollow.at( 6u, 16u ) < -0.05f );
            CHECK( fields[TerrainField::SLOPE].at( 16u, 16u ) == Catch::Approx( 0.f ).margin( 0.01f ) );
            CHECK( fields[TerrainField::SLOPE].at( 21u, 16u ) > 10.f );
        }

        SECTION( "Slope is measured across the smoothing distance, not between neighbouring texels" )
        {
            // One raised texel in a level plain
            ScalarField heights( 21u, 21u, 5.f );
            heights.at( 10u, 10u ) = 9.f;
            settings._smoothing = 4.f;
            const TerrainFields fine = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( fine[TerrainField::SLOPE].at( 11u, 10u ) == Catch::Approx( 26.565f ).margin( 0.01f ) );
            settings._smoothing = 20.f;
            const TerrainFields broad = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( broad[TerrainField::SLOPE].at( 11u, 10u ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
            // Five texels away the raised texel is one end of the measurement
            CHECK( broad[TerrainField::SLOPE].at( 15u, 10u ) == Catch::Approx( 5.711f ).margin( 0.01f ) );
        }

        SECTION( "No heights give no fields" )
        {
            const TerrainFields fields = BuildTerrainFields( ScalarField{}, TEXEL_SIZE, settings );
            for ( const ScalarField& field : fields._fields )
            {
                CHECK( field.empty() );
            }
        }
    }

    TEST_CASE( "A terrain measures its water from the declared level", "[terrain][field]" )
    {
        // Ground that climbs half a metre per metre from x = 40 m, with everything west of that two metres under water
        const ScalarField heights = HeightsFrom( 40u, 8u, []( const F32 x, [[maybe_unused]] const F32 z )
        {
            return x < 40.f ? -2.f : 0.5f * (x - 40.f) + 0.25f;
        } );
        TerrainFieldSettings settings{};
        settings._hasWater   = true;
        settings._waterLevel = 0.f;
        settings._waterReach = 40.f;
        settings._waterRise  = 100.f;

        SECTION( "Distance to water is zero under it and grows by the metre inland" )
        {
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            const ScalarField& water = fields[TerrainField::WATER];
            CHECK( water.at( 0u, 3u ) == 0.f );
            CHECK( water.at( 9u, 3u ) == 0.f );
            CHECK( water.at( 10u, 3u ) == Catch::Approx( 4.f ) );
            CHECK( water.at( 15u, 3u ) == Catch::Approx( 24.f ) );
            CHECK( water.at( 39u, 7u ) == Catch::Approx( 120.f ) );
        }

        SECTION( "Height is measured from the water level" )
        {
            settings._waterLevel = -1.f;
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( fields[TerrainField::HEIGHT].at( 0u, 0u ) == Catch::Approx( -1.f ) );
            CHECK( fields[TerrainField::HEIGHT].at( 10u, 0u ) == Catch::Approx( heights.at( 10u, 0u ) + 1.f ) );
        }

        SECTION( "The ground is wet at the shore and dries out over the water's reach" )
        {
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            const ScalarField& wetness = fields[TerrainField::WETNESS];
            CHECK( wetness.at( 4u, 3u ) == Catch::Approx( 1.f ) );
            CHECK( wetness.at( 10u, 3u ) > wetness.at( 13u, 3u ) );
            CHECK( wetness.at( 13u, 3u ) > wetness.at( 17u, 3u ) );
            CHECK( wetness.at( 17u, 3u ) > 0.f );
            // 60 m from the shore, on the even climb
            CHECK( wetness.at( 24u, 3u ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        }

        SECTION( "Ground high above the water stays dry however far the water reaches" )
        {
            settings._waterReach = 400.f;
            const TerrainFields low = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( low[TerrainField::WETNESS].at( 24u, 3u ) > 0.5f );
            // That ground is 28 m above the water
            settings._waterRise = 1.f;
            const TerrainFields high = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( high[TerrainField::WETNESS].at( 24u, 3u ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
            CHECK( high[TerrainField::WETNESS].at( 4u, 3u ) == Catch::Approx( 1.f ) );
        }

        SECTION( "A terrain without water is far from any, measures height from its lowest point and is wet only in hollows" )
        {
            settings._hasWater = false;
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( fields[TerrainField::WATER].at( 0u, 0u ) == SCALAR_FIELD_NO_DISTANCE );
            CHECK( fields[TerrainField::WATER].at( 30u, 5u ) == SCALAR_FIELD_NO_DISTANCE );
            CHECK( fields[TerrainField::HEIGHT].at( 0u, 0u ) == Catch::Approx( 0.f ) );
            CHECK( fields[TerrainField::HEIGHT].at( 10u, 0u ) == Catch::Approx( heights.at( 10u, 0u ) + 2.f ) );
            // The even climb far inland is no hollow
            CHECK( fields[TerrainField::WETNESS].at( 25u, 4u ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
            // The foot of the climb lies below what surrounds it
            CHECK( fields[TerrainField::WETNESS].at( 9u, 4u ) > 0.f );
        }
    }

    TEST_CASE( "A hollow is measured over the ground its ring really reaches", "[terrain][field]" )
    {
        TerrainFieldSettings settings{};
        settings._smoothing = 12.f;

        SECTION( "The same ground reads the same hollow whatever the size of the texels" )
        {
            // A cone that climbs 0.3 m per metre away from the centre of texel (16, 16). No whole number of texels
            // lies 12 m away in every direction, so the ring falls nearer or farther than asked for.
            constexpr F32 CLIMB = 0.3f;
            for ( const float2 texelSize : { float2{ 4.f, 4.f }, float2{ 8.f, 8.f }, float2{ 5.f, 5.f }, float2{ 3.f, 7.f }, float2{ 7.f, 3.f } } )
            {
                ScalarField heights( 33u, 33u );
                for ( U16 y = 0u; y < heights.height(); ++y )
                {
                    for ( U16 x = 0u; x < heights.width(); ++x )
                    {
                        heights.at( x, y ) = CLIMB * std::hypot( (x - 16) * texelSize.x, (y - 16) * texelSize.y );
                    }
                }
                const TerrainFields fields = BuildTerrainFields( heights, texelSize, settings );
                INFO( "Texels of " << texelSize.x << " by " << texelSize.y << " m" );
                CHECK( fields[TerrainField::HOLLOW].at( 16u, 16u ) == Catch::Approx( CLIMB ).margin( 1e-4f ) );
            }
        }

        SECTION( "A slope that runs off the terrain is no hollow and no wet ground at its border" )
        {
            // The grid ends on a slope: the ground past it is unknown, not level
            const ScalarField heights = HeightsFrom( 40u, 40u, []( const F32 x, [[maybe_unused]] const F32 z ) { return 0.5f * x; } );
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            const ScalarField& hollow = fields[TerrainField::HOLLOW];
            const ScalarField& wetness = fields[TerrainField::WETNESS];
            for ( U16 i = 0u; i < 40u; ++i )
            {
                CHECK( hollow.at( 0u, i ) == 0.f );
                CHECK( hollow.at( 39u, i ) == 0.f );
                CHECK( hollow.at( i, 0u ) == 0.f );
                CHECK( hollow.at( i, 39u ) == 0.f );
                CHECK( wetness.at( 0u, i ) == 0.f );
                CHECK( wetness.at( i, 0u ) == 0.f );
                CHECK( wetness.at( i, 39u ) == 0.f );
            }
            for ( const F32 wet : wetness.texels() )
            {
                CHECK( wet < 0.05f );
            }
            for ( const F32 value : hollow.texels() )
            {
                CHECK( std::abs( value ) < 0.05f );
            }
            CHECK( hollow.at( 20u, 20u ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        }

        SECTION( "A hollow away from the border is read in full" )
        {
            // A cone-shaped pit whose tip is 13 texels from every border, past the 48 m the broad hollow reaches
            ScalarField heights( 27u, 27u );
            for ( U16 y = 0u; y < heights.height(); ++y )
            {
                for ( U16 x = 0u; x < heights.width(); ++x )
                {
                    heights.at( x, y ) = 0.25f * std::hypot( (x - 13) * TEXEL_SIZE.x, (y - 13) * TEXEL_SIZE.y );
                }
            }
            const TerrainFields fields = BuildTerrainFields( heights, TEXEL_SIZE, settings );
            CHECK( fields[TerrainField::HOLLOW].at( 13u, 13u ) == Catch::Approx( 0.25f ).margin( 1e-4f ) );
            CHECK( fields[TerrainField::WETNESS].at( 13u, 13u ) == Catch::Approx( 0.25f ).margin( 1e-4f ) );
        }
    }

    TEST_CASE( "A terrain's heights are sampled at the texel centres its fields are read at", "[terrain][field]" )
    {
        constexpr U16 SIZE = 8u;
        const auto heightAt = []( const F32 u, const F32 v ) { return 100.f * u + 10.f * v; };

        std::atomic_uint calls{ 0u };
        const ScalarField heights = SampleTerrainHeights( SIZE, [&]( const F32 u, const F32 v )
        {
            calls.fetch_add( 1u );
            CHECK( ( u > 0.f && u < 1.f && v > 0.f && v < 1.f ) );
            return heightAt( u, v );
        } );
        REQUIRE( heights.width() == SIZE );
        REQUIRE( heights.height() == SIZE );
        CHECK( calls.load() == to_U32( SIZE ) * SIZE );

        // Corners, borders and the middle: a texel holds the height at its centre, and a rule reading the field at
        // the coordinates the terrain was asked for gets that height back
        constexpr std::array<std::array<U16, 2u>, 7u> TEXELS{ { { 0u, 0u }, { 7u, 0u }, { 0u, 7u }, { 7u, 7u }, { 3u, 0u }, { 7u, 4u }, { 2u, 5u } } };
        for ( const std::array<U16, 2u>& texel : TEXELS )
        {
            const float2 uv{ (texel[0] + 0.5f) / SIZE, (texel[1] + 0.5f) / SIZE };
            INFO( "Texel " << texel[0] << ", " << texel[1] );
            CHECK( heights.at( texel[0], texel[1] ) == Catch::Approx( heightAt( uv.x, uv.y ) ) );
            CHECK( heights.sample( uv ) == Catch::Approx( heightAt( uv.x, uv.y ) ) );
        }
        // Between centres the field follows even ground exactly
        CHECK( heights.sample( { 0.5f, 0.25f } ) == Catch::Approx( heightAt( 0.5f, 0.25f ) ) );
    }

    TEST_CASE( "Terrain fields measured across a task pool equal the ones measured on one thread", "[terrain][field]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "TERRAIN_FIELDS" };
        REQUIRE( pool.init( 2u ) );

        // More rows than one task takes, with ridges, basins and a shoreline
        constexpr U16 SIZE = 96u;
        const auto heightAt = []( const F32 u, const F32 v )
        {
            return 6.f * std::sin( 9.f * u ) * std::cos( 7.f * v ) + 20.f * u - 4.f;
        };
        TerrainFieldSettings settings{};
        settings._smoothing = 9.f;
        settings._hasWater = true;
        settings._waterLevel = 1.f;
        const float2 texelSize{ 3.f, 4.f };

        const ScalarField heights = SampleTerrainHeights( SIZE, heightAt );
        const ScalarField pooledHeights = SampleTerrainHeights( SIZE, heightAt, &pool );
        const TerrainFields fields = BuildTerrainFields( heights, texelSize, settings );
        const TerrainFields pooledFields = BuildTerrainFields( pooledHeights, texelSize, settings, &pool );
        pool.shutdown();

        CHECK( pooledHeights == heights );
        CHECK( pooledFields == fields );
        // The comparison has something to compare
        CHECK( std::ranges::any_of( fields[TerrainField::WETNESS].texels(), []( const F32 wet ) { return wet > 0.5f; } ) );
        CHECK( std::ranges::any_of( fields[TerrainField::HOLLOW].texels(), []( const F32 value ) { return value < -0.01f; } ) );
    }

    TEST_CASE( "A placement response rises to its best range and falls away past it", "[vegetation][placement]" )
    {
        SECTION( "Four bounds make a trapezoid" )
        {
            const PlacementResponse response{ ._zeroBelow = 10.f, ._fullFrom = 20.f, ._fullTo = 30.f, ._zeroAbove = 50.f };
            CHECK( EvaluatePlacementResponse( response, 0.f ) == 0.f );
            CHECK( EvaluatePlacementResponse( response, 10.f ) == 0.f );
            CHECK( EvaluatePlacementResponse( response, 15.f ) == Catch::Approx( 0.5f ) );
            CHECK( EvaluatePlacementResponse( response, 20.f ) == 1.f );
            CHECK( EvaluatePlacementResponse( response, 30.f ) == 1.f );
            CHECK( EvaluatePlacementResponse( response, 35.f ) == Catch::Approx( 0.75f ) );
            CHECK( EvaluatePlacementResponse( response, 50.f ) == 0.f );
            CHECK( EvaluatePlacementResponse( response, 900.f ) == 0.f );
        }

        SECTION( "An open side answers its best however far the field goes" )
        {
            const PlacementResponse upTo{ ._fullTo = 18.f, ._zeroAbove = 34.f };
            CHECK( EvaluatePlacementResponse( upTo, -1.e30f ) == 1.f );
            CHECK( EvaluatePlacementResponse( upTo, 26.f ) == Catch::Approx( 0.5f ) );
            CHECK( EvaluatePlacementResponse( upTo, 34.f ) == 0.f );

            const PlacementResponse from{ ._zeroBelow = 0.25f, ._fullFrom = 0.75f };
            CHECK( EvaluatePlacementResponse( from, 0.5f ) == Catch::Approx( 0.5f ) );
            CHECK( EvaluatePlacementResponse( from, SCALAR_FIELD_NO_DISTANCE ) == 1.f );

            CHECK( EvaluatePlacementResponse( PlacementResponse{}, 123.f ) == 1.f );
        }

        SECTION( "The weight takes the answer towards making no difference" )
        {
            PlacementResponse response{ ._fullTo = 10.f, ._zeroAbove = 20.f };
            response._weight = 0.25f;
            CHECK( EvaluatePlacementResponse( response, 5.f ) == 1.f );
            CHECK( EvaluatePlacementResponse( response, 15.f ) == Catch::Approx( 0.875f ) );
            CHECK( EvaluatePlacementResponse( response, 25.f ) == Catch::Approx( 0.75f ) );
            response._weight = 0.f;
            CHECK( EvaluatePlacementResponse( response, 25.f ) == 1.f );
        }
    }

    TEST_CASE( "Every placement field has a descriptor name and every terrain field a rule can name it by", "[vegetation][placement]" )
    {
        const TerrainFields fields = UniformFields( 12.f, 20.f, -0.5f, 0.3f, 80.f );
        const PlacementFieldGrids grids = TerrainFieldGrids( fields );
        std::array<bool, to_base( TerrainField::COUNT )> terrainFieldRead{};
        for ( U8 i = 0u; i < to_base( PlacementField::COUNT ); ++i )
        {
            const PlacementField field = static_cast<PlacementField>( i );
            const std::string_view name = PlacementFieldName( field );
            INFO( "PlacementField " << to_U32( i ) << " has no name of its own in VegetationPlacementRules.cpp" );
            REQUIRE_FALSE( name.empty() );
            CHECK( PlacementFieldFromName( name ) == field );

            // The terrain's fields are the ones it hands rules a grid for, and no others
            const bool measuredByTerrain = (TERRAIN_PLACEMENT_FIELDS & PlacementFieldBit( field )) != 0u;
            CHECK( (grids[i] != nullptr) == measuredByTerrain );
            for ( U8 j = 0u; j < to_base( TerrainField::COUNT ); ++j )
            {
                terrainFieldRead[j] = terrainFieldRead[j] || grids[i] == &fields[static_cast<TerrainField>( j )];
            }
        }
        for ( U8 i = 0u; i < to_base( TerrainField::COUNT ); ++i )
        {
            INFO( "TerrainField " << to_U32( i ) << " is measured but no placement rule can name it" );
            CHECK( terrainFieldRead[i] );
        }
        CHECK( PlacementFieldName( PlacementField::COUNT ).empty() );
        CHECK( PlacementFieldFromName( "canopies" ) == PlacementField::COUNT );
        CHECK( PlacementFieldFromName( "" ) == PlacementField::COUNT );
    }

    TEST_CASE( "Vegetation placement rules are off when absent, read their values and correct broken ones", "[terrain][vegetation][placement][serialization]" )
    {
        SECTION( "A descriptor without the element has no rules" )
        {
            XML::Document node;
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            CHECK_FALSE( rules._enabled );
            CHECK( rules == VegetationPlacementRules{} );
        }

        SECTION( "An empty element turns the rules on with no water and no responses" )
        {
            XML::Document node;
            node.root().appendChild( "placement" );
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            CHECK( rules._enabled );
            CHECK_FALSE( rules._fields._hasWater );
            CHECK( rules._fields._smoothing == Catch::Approx( TerrainFieldSettings{}._smoothing ) );
            CHECK( rules._grass._density.empty() );
            CHECK( rules._grass._size.empty() );
        }

        SECTION( "Present values replace the defaults, in the order the descriptor lists them" )
        {
            XML::Document node;
            const XML::Node placement = node.root().appendChild( "placement" );
            placement.setAttribute( "smoothing", 6.f );
            const XML::Node water = placement.appendChild( "water" );
            water.setAttribute( "level", -3.5f );
            water.setAttribute( "reach", 25.f );
            water.setAttribute( "rise", 2.f );
            const XML::Node grass = placement.appendChild( "grass" );
            grass.setAttribute( "sizeMin", 0.3f );
            const XML::Node slope = AddResponse( grass, "density", "slope" );
            slope.setAttribute( "fullTo", 24.f );
            slope.setAttribute( "zeroAbove", 38.f );
            const XML::Node wet = AddResponse( grass, "density", "wetness" );
            wet.setAttribute( "zeroBelow", 0.1f );
            wet.setAttribute( "fullFrom", 0.4f );
            wet.setAttribute( "weight", 0.5f );
            const XML::Node size = AddResponse( grass, "size", "hollow" );
            size.setAttribute( "zeroBelow", -0.5f );
            size.setAttribute( "fullFrom", 0.f );
            size.setAttribute( "fullTo", 0.25f );
            size.setAttribute( "zeroAbove", 1.f );
            AddResponse( grass, "blades", "wetness" ).setAttribute( "zeroAbove", 0.9f );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._enabled );
            CHECK( rules._fields._smoothing == Catch::Approx( 6.f ) );
            CHECK( rules._fields._hasWater );
            CHECK( rules._fields._waterLevel == Catch::Approx( -3.5f ) );
            CHECK( rules._fields._waterReach == Catch::Approx( 25.f ) );
            CHECK( rules._fields._waterRise == Catch::Approx( 2.f ) );
            CHECK( rules._grass._sizeMin == Catch::Approx( 0.3f ) );

            REQUIRE( rules._grass._density.size() == 2u );
            CHECK( rules._grass._density[0] == PlacementResponse{ ._fullTo = 24.f, ._zeroAbove = 38.f, ._field = PlacementField::SLOPE } );
            CHECK( rules._grass._density[1] == PlacementResponse{ ._zeroBelow = 0.1f, ._fullFrom = 0.4f, ._weight = 0.5f, ._field = PlacementField::WETNESS } );
            CHECK( rules.thinsBlades() );
            REQUIRE( rules._grass._blades.size() == 1u );
            CHECK( rules._grass._blades[0] == PlacementResponse{ ._fullTo = 0.9f, ._zeroAbove = 0.9f, ._field = PlacementField::WETNESS } );
            REQUIRE( rules._grass._size.size() == 1u );
            CHECK( rules._grass._size[0] == PlacementResponse{ ._zeroBelow = -0.5f, ._fullFrom = 0.f, ._fullTo = 0.25f, ._zeroAbove = 1.f, ._field = PlacementField::HOLLOW } );
        }

        SECTION( "A side with one bound steps at it" )
        {
            XML::Document node;
            const XML::Node grass = node.root().appendChild( "placement" ).appendChild( "grass" );
            AddResponse( grass, "density", "height" ).setAttribute( "fullFrom", 2.f );
            AddResponse( grass, "density", "water" ).setAttribute( "zeroAbove", 30.f );
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._grass._density.size() == 2u );
            CHECK( EvaluatePlacementResponse( rules._grass._density[0], 2.f ) == 0.f );
            CHECK( EvaluatePlacementResponse( rules._grass._density[0], 2.01f ) == 1.f );
            CHECK( EvaluatePlacementResponse( rules._grass._density[1], 29.99f ) == 1.f );
            CHECK( EvaluatePlacementResponse( rules._grass._density[1], 30.f ) == 0.f );
        }

        SECTION( "Values out of range are clamped and bounds out of order follow the earlier ones" )
        {
            XML::Document node;
            const XML::Node placement = node.root().appendChild( "placement" );
            placement.setAttribute( "smoothing", 0.f );
            const XML::Node water = placement.appendChild( "water" );
            water.setAttribute( "reach", -4.f );
            water.setAttribute( "rise", std::string_view{ "deep" } );
            const XML::Node grass = placement.appendChild( "grass" );
            grass.setAttribute( "sizeMin", 0.f );
            const XML::Node response = AddResponse( grass, "size", "slope" );
            response.setAttribute( "zeroBelow", 20.f );
            response.setAttribute( "fullFrom", 10.f );
            response.setAttribute( "fullTo", 5.f );
            response.setAttribute( "zeroAbove", 40.f );
            response.setAttribute( "weight", 3.f );

            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            CHECK( rules._fields._smoothing == Catch::Approx( TerrainFieldSettings::MIN_SMOOTHING ) );
            CHECK( rules._fields._waterReach == Catch::Approx( TerrainFieldSettings::MIN_WATER_FADE ) );
            CHECK( rules._fields._waterRise == Catch::Approx( TerrainFieldSettings{}._waterRise ) );
            CHECK( rules._grass._sizeMin == Catch::Approx( GrassPlacementRules::MIN_SIZE ) );
            REQUIRE( rules._grass._size.size() == 1u );
            CHECK( rules._grass._size[0] == PlacementResponse{ ._zeroBelow = 20.f, ._fullFrom = 20.f, ._fullTo = 20.f, ._zeroAbove = 40.f, ._field = PlacementField::SLOPE } );
        }

        SECTION( "A response to no known field is dropped and the rest of its rule kept" )
        {
            XML::Document node;
            const XML::Node grass = node.root().appendChild( "placement" ).appendChild( "grass" );
            AddResponse( grass, "density", "shade" ).setAttribute( "fullTo", 1.f );
            grass.appendChild( "density" ).setAttribute( "fullTo", 1.f );
            AddResponse( grass, "density", "slope" ).setAttribute( "zeroAbove", 30.f );
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._grass._density.size() == 1u );
            CHECK( rules._grass._density[0]._field == PlacementField::SLOPE );
        }

        SECTION( "Rules answer to rock on a terrain that says what paints it, and to none without a rock map" )
        {
            XML::Document node;
            const XML::Node placement = node.root().appendChild( "placement" );
            const XML::Node grass = placement.appendChild( "grass" );
            AddResponse( grass, "density", "rock" ).setAttribute( "zeroAbove", 0.7f );
            CHECK( ReadVegetationPlacementRules( node.root(), "test" )._grass._density.empty() );

            // A map without a file and one whose mask selects no channel are dropped
            placement.appendChild( "rock" ).setAttribute( "channelMask", 4 );
            const XML::Node noChannel = placement.appendChild( "rock" );
            noChannel.setAttribute( "channelMask", 0 );
            noChannel.setText( "blend.png" );
            CHECK( ReadVegetationPlacementRules( node.root(), "test" )._grass._density.empty() );

            const XML::Node rock = placement.appendChild( "rock" );
            rock.setAttribute( "channelMask", 4 );
            rock.setText( "blend.png" );
            for ( U32 i = 0u; i < MAX_PLACEMENT_ROCK_MAPS; ++i )
            {
                placement.appendChild( "rock" ).setText( "more.png" );
            }
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._grass._density.size() == 1u );
            CHECK( rules._grass._density[0]._field == PlacementField::ROCK );
            REQUIRE( rules._rocks.size() == MAX_PLACEMENT_ROCK_MAPS );
            CHECK( rules._rocks[0] == PlacementRockMap{ ._file = "blend.png", ._channelMask = 4u } );
            CHECK( rules._rocks[1] == PlacementRockMap{ ._file = "more.png" } );
        }

        SECTION( "A rule keeps no more responses than its cap" )
        {
            XML::Document node;
            const XML::Node grass = node.root().appendChild( "placement" ).appendChild( "grass" );
            for ( U32 i = 0u; i < MAX_PLACEMENT_RESPONSES + 3u; ++i )
            {
                AddResponse( grass, "density", "slope" ).setAttribute( "zeroAbove", 30.f + to_F32( i ) );
            }
            const VegetationPlacementRules rules = ReadVegetationPlacementRules( node.root(), "test" );
            REQUIRE( rules._grass._density.size() == MAX_PLACEMENT_RESPONSES );
            CHECK( rules._grass._density.back()._zeroAbove == Catch::Approx( 30.f + MAX_PLACEMENT_RESPONSES - 1u ) );
        }
    }

    TEST_CASE( "Vegetation placement rules read past a descriptor's mistakes and report each one", "[terrain][vegetation][placement][serialization]" )
    {
        platformInitRunListener::PlatformInit();

        SECTION( "Misspelt names, repeated elements and broken numbers load with the defaults and a warning each" )
        {
            XML::Document document{};
            REQUIRE( document.parse( R"(<vegetation>
    <placement smoothing="8" smoothng="3">
        <water level="2" Level="9" reach="deep"/>
        <water level="50"/>
        <Grass sizeMin="0.9"/>
        <grass sizeMin="0.3" sizemin="0.9">
            <density field="slope" zeroabove="38"/>
            <density field="slope" fullTo="20" zeroAbove="40" wieght="0.2"/>
            <size field="hollow" fullFrom="oops"/>
            <sise field="slope" zeroAbove="10"/>
        </grass>
        <grass sizeMin="0.7"><density field="height" fullFrom="5"/></grass>
    </placement>
    <placement smoothing="99"/>
</vegetation>)", XML::Whitespace::TRIM, "mistakes" ) );

            VegetationPlacementRules rules{};
            vector<string> warnings;
            {
                ConsoleWarningCapture capture{};
                rules = ReadVegetationPlacementRules( document.root().child( "vegetation" ), "mistakes.xml" );
                Console::Flush();
                warnings = capture._warnings;
            }

            CHECK( rules._enabled );
            CHECK( rules._fields._smoothing == Catch::Approx( 8.f ) );
            CHECK( rules._fields._hasWater );
            CHECK( rules._fields._waterLevel == Catch::Approx( 2.f ) );
            CHECK( rules._fields._waterReach == Catch::Approx( TerrainFieldSettings{}._waterReach ) );
            CHECK( rules._fields._waterRise == Catch::Approx( TerrainFieldSettings{}._waterRise ) );
            CHECK( rules._grass._sizeMin == Catch::Approx( 0.3f ) );
            REQUIRE( rules._grass._density.size() == 1u );
            CHECK( rules._grass._density[0] == PlacementResponse{ ._fullTo = 20.f, ._zeroAbove = 40.f, ._field = PlacementField::SLOPE } );
            CHECK( rules._grass._size.empty() );

            for ( const std::string_view misspelt : { "[ smoothng ]", "[ Level ]", "<Grass>", "[ sizemin ]", "[ zeroabove ]", "[ wieght ]", "<sise>" } )
            {
                INFO( "Misspelt " << misspelt );
                CHECK( WarningsNaming( warnings, misspelt ) == 1u );
            }
            for ( const std::string_view repeated : { "more than one <placement>", "more than one <water>", "more than one <grass>" } )
            {
                INFO( "Repeated " << repeated );
                CHECK( WarningsNaming( warnings, repeated ) == 1u );
            }
            for ( const std::string_view broken : { "[ deep ]", "[ oops ]" } )
            {
                INFO( "Broken " << broken );
                CHECK( WarningsNaming( warnings, broken ) == 1u );
            }
            // The response whose only bound was misspelt and the one whose only bound was no number
            CHECK( WarningsNaming( warnings, "without a bound" ) == 2u );
            // Every warning names the file
            CHECK( WarningsNaming( warnings, "mistakes.xml" ) + 2u == warnings.size() );
        }

        SECTION( "A correct descriptor reads without a warning" )
        {
            XML::Document document{};
            REQUIRE( document.parse( R"(<vegetation>
    <placement smoothing="12">
        <!-- the lake -->
        <water level="0" reach="40" rise="6"/>
        <grass sizeMin="0.55">
            <density field="slope" fullTo="26" zeroAbove="44"/>
            <size field="slope" zeroBelow="-1" fullFrom="0" fullTo="16" zeroAbove="42" weight="0.8"/>
        </grass>
    </placement>
</vegetation>)", XML::Whitespace::TRIM, "correct" ) );

            vector<string> warnings;
            {
                ConsoleWarningCapture capture{};
                const VegetationPlacementRules rules = ReadVegetationPlacementRules( document.root().child( "vegetation" ), "correct.xml" );
                Console::Flush();
                warnings = capture._warnings;
                CHECK( rules.thinsGrass() );
                CHECK( rules.sizesGrass() );
            }
            CHECK( warnings.empty() );
        }

        SECTION( "A fixed slope rule holds until the terrain lists a response in its place" )
        {
            XML::Document document{};
            REQUIRE( document.parse( R"(<vegetation>
    <placement>
        <grass>
            <density field="slope" zeroabove="38"/>
            <size field="slope" fullTo="16" zeroAbove="42"/>
        </grass>
    </placement>
</vegetation>)", XML::Whitespace::TRIM, "typo" ) );

            VegetationPlacementRules rules{};
            {
                ConsoleWarningCapture capture{};
                rules = ReadVegetationPlacementRules( document.root().child( "vegetation" ), "typo.xml" );
            }
            // The misspelt bound leaves no density response, so the fixed slope limit stays
            CHECK_FALSE( rules.thinsGrass() );
            CHECK( rules.sizesGrass() );
            CHECK( rules.readsGrassSuitability() );

            rules._enabled = false;
            CHECK_FALSE( rules.sizesGrass() );
            CHECK_FALSE( rules.readsGrassSuitability() );

            VegetationPlacementRules empty{};
            empty._enabled = true;
            CHECK_FALSE( empty.thinsGrass() );
            CHECK_FALSE( empty.sizesGrass() );
            CHECK_FALSE( empty.readsGrassSuitability() );
        }
    }

    TEST_CASE( "A suitability map multiplies its rule's responses texel by texel", "[vegetation][placement]" )
    {
        const TerrainFields fields = UniformFields( 12.f, 20.f, -0.5f, 0.3f, 80.f );
        const std::array<PlacementResponse, 3> responses
        { {
            // Half way down its fall at a slope of 20
            { ._fullTo = 10.f, ._zeroAbove = 30.f, ._field = PlacementField::SLOPE },
            // A quarter of the way up its rise at a wetness of 0.3
            { ._zeroBelow = 0.2f, ._fullFrom = 0.6f, ._field = PlacementField::WETNESS },
            // Past its range, at half weight
            { ._fullTo = 40.f, ._zeroAbove = 60.f, ._weight = 0.5f, ._field = PlacementField::WATER }
        } };

        SECTION( "No response suits everything" )
        {
            const ScalarField suitability = BuildSuitabilityMap( {}, TerrainFieldGrids( fields ), 2u, 2u );
            REQUIRE( suitability.width() == 2u );
            REQUIRE( suitability.height() == 2u );
            for ( const F32 texel : suitability.texels() )
            {
                CHECK( texel == 1.f );
            }
        }

        SECTION( "Responses multiply" )
        {
            for ( const F32 texel : BuildSuitabilityMap( responses, TerrainFieldGrids( fields ), 2u, 2u ).texels() )
            {
                CHECK( texel == Catch::Approx( 0.5f * 0.25f * 0.5f ) );
            }
        }

        SECTION( "Each texel reads the fields at that texel" )
        {
            TerrainFields varied = fields;
            varied[TerrainField::SLOPE].at( 1u, 0u ) = 5.f;
            varied[TerrainField::SLOPE].at( 0u, 1u ) = 45.f;
            const ScalarField suitability = BuildSuitabilityMap( { responses.data(), 1u }, TerrainFieldGrids( varied ), 2u, 2u );
            CHECK( suitability.at( 0u, 0u ) == Catch::Approx( 0.5f ) );
            CHECK( suitability.at( 1u, 0u ) == 1.f );
            CHECK( suitability.at( 0u, 1u ) == 0.f );
        }

        SECTION( "The grass rules build one map for density and one for size" )
        {
            GrassPlacementRules rules{};
            rules._density.push_back( responses[0] );
            rules._size.push_back( responses[1] );
            const GrassSuitability suitability = BuildGrassSuitability( rules, TerrainFieldGrids( fields ), 2u, 2u );
            CHECK( suitability._density.at( 0u, 0u ) == Catch::Approx( 0.5f ) );
            CHECK( suitability._size.at( 0u, 0u ) == Catch::Approx( 0.25f ) );
        }
    }

    TEST_CASE( "Painted rock adds up the channels its mask selects", "[vegetation][placement]" )
    {
        const UColour4 colour{ 51u, 102u, 204u, 255u };
        CHECK( PaintedShare( colour, 1u ) == Catch::Approx( 0.2f ) );
        CHECK( PaintedShare( colour, 3u ) == Catch::Approx( 0.6f ) );
        // Paint past the whole of the ground is still the whole of it, and alpha counts only when asked for
        CHECK( PaintedShare( colour, 7u ) == 1.f );
        CHECK( PaintedShare( UColour4{ 0u, 0u, 0u, 255u }, 7u ) == 0.f );

        VegetationPlacementFields fields{};
        fields._terrain = UniformFields( 0.f, 0.f, 0.f, 0.f, 0.f );
        CHECK( fields.grids()[to_base( PlacementField::ROCK )] == nullptr );
        fields._rock = ScalarField( 2u, 2u, 0.5f );
        CHECK( fields.grids()[to_base( PlacementField::ROCK )] == &fields._rock );
    }

    TEST_CASE( "Placement rules thin and size grass without disturbing the placements they keep", "[vegetation][placement]" )
    {
        constexpr U32 POINT_COUNT = 20000u;
        static const float2 ANYWHERE{ 0.4f, 0.6f };
        GrassPlacementRules rules{};
        rules._sizeMin = 0.4f;

        const auto suitabilityOf = []( const F32 density, const F32 size )
        {
            return GrassSuitability{ ._density = ScalarField( 4u, 4u, density ), ._size = ScalarField( 4u, 4u, size ), ._slots = {} };
        };
        const auto grown = [&rules]( const GrassSuitability& suitability, const U64 placementSeed )
        {
            vector<bool> grows( POINT_COUNT );
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                grows[i] = ApplyGrassRules( rules, suitability, placementSeed, i, ANYWHERE )._grows;
            }
            return grows;
        };
        const auto share = []( const vector<bool>& grows )
        {
            return to_F32( std::ranges::count( grows, true ) ) / to_F32( grows.size() );
        };
        const U64 seed = VegetationPlacementSeed( 7u, 12u, VegetationPlacementKind::GRASS );

        SECTION( "The density is the share of the placements that grow" )
        {
            CHECK( share( grown( suitabilityOf( 0.f, 1.f ), seed ) ) == 0.f );
            CHECK( share( grown( suitabilityOf( 0.3f, 1.f ), seed ) ) == Catch::Approx( 0.3f ).margin( 0.02f ) );
            CHECK( share( grown( suitabilityOf( 0.8f, 1.f ), seed ) ) == Catch::Approx( 0.8f ).margin( 0.02f ) );
            CHECK( share( grown( suitabilityOf( 1.f, 1.f ), seed ) ) == 1.f );
        }

        SECTION( "The same seed, chunk and rules grow the same placements on every run" )
        {
            CHECK( grown( suitabilityOf( 0.5f, 1.f ), seed ) == grown( suitabilityOf( 0.5f, 1.f ), seed ) );
        }

        SECTION( "Another seed or chunk grows other placements" )
        {
            const vector<bool> placements = grown( suitabilityOf( 0.5f, 1.f ), seed );
            CHECK( placements != grown( suitabilityOf( 0.5f, 1.f ), VegetationPlacementSeed( 8u, 12u, VegetationPlacementKind::GRASS ) ) );
            CHECK( placements != grown( suitabilityOf( 0.5f, 1.f ), VegetationPlacementSeed( 7u, 13u, VegetationPlacementKind::GRASS ) ) );
        }

        SECTION( "Raising a density adds placements and takes none away" )
        {
            const vector<bool> sparse = grown( suitabilityOf( 0.3f, 1.f ), seed );
            const vector<bool> dense = grown( suitabilityOf( 0.6f, 1.f ), seed );
            bool keptAll = true;
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                keptAll = keptAll && (!sparse[i] || dense[i]);
            }
            CHECK( keptAll );
        }

        SECTION( "Thinning the blades takes its share of the grass billboards and moves no other draw" )
        {
            GrassSuitability suitability = suitabilityOf( 0.5f, 1.f );
            const vector<bool> placements = grown( suitability, seed );
            rules._blades.push_back( PlacementResponse{ ._zeroAbove = 0.5f, ._field = PlacementField::CANOPY } );
            suitability._blades = ScalarField( 4u, 4u, 0.25f );
            CHECK( grown( suitability, seed ) == placements );

            U32 blades = 0u;
            for ( U32 i = 0u; i < POINT_COUNT; ++i )
            {
                blades += ApplyGrassRules( rules, suitability, seed, i, ANYWHERE )._growsBlades ? 1u : 0u;
            }
            CHECK( to_F32( blades ) / to_F32( POINT_COUNT ) == Catch::Approx( 0.25f ).margin( 0.02f ) );
        }

        SECTION( "Size responses scale a clump between the smallest size and its own and never decide whether it grows" )
        {
            CHECK( ApplyGrassRules( rules, suitabilityOf( 1.f, 0.f ), seed, 3u, ANYWHERE )._sizeScale == Catch::Approx( 0.4f ) );
            CHECK( ApplyGrassRules( rules, suitabilityOf( 1.f, 0.5f ), seed, 3u, ANYWHERE )._sizeScale == Catch::Approx( 0.7f ) );
            CHECK( ApplyGrassRules( rules, suitabilityOf( 1.f, 1.f ), seed, 3u, ANYWHERE )._sizeScale == Catch::Approx( 1.f ) );
            CHECK( grown( suitabilityOf( 0.5f, 0.f ), seed ) == grown( suitabilityOf( 0.5f, 1.f ), seed ) );
        }

        SECTION( "A placement reads the maps where it stands" )
        {
            GrassSuitability suitability = suitabilityOf( 1.f, 1.f );
            suitability._density.at( 3u, 0u ) = 0.f;
            suitability._size.at( 0u, 3u ) = 0.f;
            CHECK_FALSE( ApplyGrassRules( rules, suitability, seed, 5u, float2{ 0.875f, 0.125f } )._grows );
            CHECK( ApplyGrassRules( rules, suitability, seed, 5u, float2{ 0.125f, 0.125f } )._grows );
            CHECK( ApplyGrassRules( rules, suitability, seed, 5u, float2{ 0.125f, 0.875f } )._sizeScale == Catch::Approx( 0.4f ) );
            CHECK( ApplyGrassRules( rules, suitability, seed, 5u, float2{ 0.125f, 0.125f } )._sizeScale == Catch::Approx( 1.f ) );
        }
    }

    TEST_CASE( "Placement rules rename the grass caches of the terrains that have them and of no other", "[vegetation][placement]" )
    {
        VegetationDescriptor descriptor{};
        descriptor.grassClutter.push_back( GrassClutterCard{ ._share = 0.2f, ._scale = 0.7f, ._patchSize = 9.f, ._layer = 4u } );
        const U64 withoutRules = VegetationGrassPlacementHash( descriptor );

        SECTION( "Rules that are off keep the caches whatever they hold" )
        {
            VegetationDescriptor unused = descriptor;
            unused.placementRules._fields._smoothing = 30.f;
            unused.placementRules._fields._hasWater = true;
            unused.placementRules._grass._sizeMin = 0.2f;
            unused.placementRules._grass._density.push_back( PlacementResponse{ ._zeroAbove = 20.f, ._field = PlacementField::SLOPE } );
            CHECK( VegetationGrassPlacementHash( unused ) == withoutRules );
        }

        SECTION( "Turning rules on renames the caches" )
        {
            VegetationDescriptor ruled = descriptor;
            ruled.placementRules._enabled = true;
            CHECK( VegetationGrassPlacementHash( ruled ) != withoutRules );
        }

        SECTION( "Every value that decides where grass grows or how large renames them" )
        {
            VegetationDescriptor ruled = descriptor;
            ruled.placementRules._enabled = true;
            ruled.placementRules._fields._hasWater = true;
            ruled.placementRules._grass._density.push_back( PlacementResponse{ ._fullTo = 24.f, ._zeroAbove = 38.f, ._field = PlacementField::SLOPE } );
            ruled.placementRules._grass._size.push_back( PlacementResponse{ ._zeroBelow = 0.f, ._fullFrom = 0.5f, ._field = PlacementField::WETNESS } );
            const U64 placed = VegetationGrassPlacementHash( ruled );
            const auto renames = [&ruled, placed]( const auto change )
            {
                VegetationDescriptor moved = ruled;
                change( moved.placementRules );
                return VegetationGrassPlacementHash( moved ) != placed;
            };
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._smoothing = 8.f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._hasWater = false; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._waterLevel = 1.f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._waterReach = 10.f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._waterRise = 1.f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._sizeMin = 0.25f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._density[0]._zeroAbove = 40.f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._density[0]._weight = 0.5f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._density[0]._field = PlacementField::HOLLOW; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._size[0]._fullFrom = 0.75f; } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._size.clear(); } ) );
            CHECK( renames( []( VegetationPlacementRules& rules ) { rules._grass._blades = rules._grass._density; } ) );
            // The same response sizes clumps instead of thinning them
            CHECK( renames( []( VegetationPlacementRules& rules ) { std::swap( rules._grass._density[0], rules._grass._size[0] ); } ) );
        }

        SECTION( "Rock maps rename the caches only while a rule answers to rock" )
        {
            VegetationDescriptor ruled = descriptor;
            VegetationPlacementRules& rules = ruled.placementRules;
            rules._enabled = true;
            const U64 grassWithoutRock = VegetationGrassPlacementHash( ruled );
            const U64 treesWithoutRock = HashTreePlacementRules( rules, 0u );
            rules._rocks.push_back( PlacementRockMap{ ._file = "blend.png", ._channelMask = 4u } );
            CHECK_FALSE( rules.readsRock() );
            CHECK( VegetationGrassPlacementHash( ruled ) == grassWithoutRock );
            CHECK( HashTreePlacementRules( rules, 0u ) == treesWithoutRock );

            rules._grass._density.push_back( PlacementResponse{ ._zeroAbove = 0.5f, ._field = PlacementField::ROCK } );
            CHECK( rules.readsRock() );
            const U64 placed = VegetationGrassPlacementHash( ruled );
            CHECK( HashTreePlacementRules( rules, 0u ) == treesWithoutRock );
            VegetationDescriptor moved = ruled;
            moved.placementRules._rocks[0]._channelMask = 1u;
            CHECK( VegetationGrassPlacementHash( moved ) != placed );
            moved = ruled;
            moved.placementRules._rocks[0]._file = "other.png";
            CHECK( VegetationGrassPlacementHash( moved ) != placed );
            moved = ruled;
            moved.placementRules._rocks.push_back( PlacementRockMap{ ._file = "blend.png", ._channelMask = 1u } );
            CHECK( VegetationGrassPlacementHash( moved ) != placed );

            // The trees' identity follows their own rules
            TreePlacementRule tree{};
            tree._habitat.push_back( PlacementResponse{ ._zeroAbove = 0.5f, ._field = PlacementField::ROCK } );
            rules._trees.push_back( tree );
            const U64 treesOnRock = HashTreePlacementRules( rules, 0u );
            rules._rocks[0]._channelMask = 2u;
            CHECK( HashTreePlacementRules( rules, 0u ) != treesOnRock );
        }

        SECTION( "Settings no rule reads keep the caches" )
        {
            VegetationDescriptor ruled = descriptor;
            ruled.placementRules._enabled = true;
            const U64 placed = VegetationGrassPlacementHash( ruled );
            // Without water its level and fades are unread, and without a size response so is the smallest size
            ruled.placementRules._fields._waterLevel = 4.f;
            ruled.placementRules._fields._waterReach = 9.f;
            ruled.placementRules._grass._sizeMin = 0.3f;
            CHECK( VegetationGrassPlacementHash( ruled ) == placed );
        }
    }

} //namespace Divide
