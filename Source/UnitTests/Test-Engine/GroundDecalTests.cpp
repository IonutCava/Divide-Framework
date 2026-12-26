// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Rendering/Decals/Headers/DecalStore.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] Decals::ScatteredDecal DecalAt( const F32 x, const F32 z, const U16 definition = 0u )
        {
            Decals::ScatteredDecal decal{};
            decal._position.set( x, 0.f, z );
            decal._definition = definition;
            return decal;
        }

        /// A store with one definition and room in its authored slots
        [[nodiscard]] std::unique_ptr<Decals::DecalStore> MakeStore()
        {
            auto store = std::make_unique<Decals::DecalStore>();
            REQUIRE( store->addDefinition( Decals::Definition{} ) == 0u );
            return store;
        }

        [[nodiscard]] std::optional<GroundDecals::Ground> LevelGround( const float2 position )
        {
            return GroundDecals::Ground{ ._position = float3{ position.x, 0.f, position.y } };
        }
    }

    TEST_CASE( "Scattered decals hold a slot only near a viewer", "[decals][terrain]" )
    {
        const auto store = MakeStore();
        const std::array<Str<64>, 1> names{ "leaves" };
        const std::array<Decals::ScatteredDecal, 3> decals
        {
            DecalAt( 0.f, 0.f ),
            DecalAt( 100.f, 0.f ),
            DecalAt( 200.f, 50.f )
        };
        const std::array<Decals::ScatterDefinition, 1> definitions
        {
            Decals::ScatterDefinition{ ._range = 20.f, ._index = 0u }
        };

        Decals::DecalScatter scatter;
        scatter.add( names, decals );
        scatter.build( definitions );

        std::array<float3, 2> viewers{ float3{ 0.f, 1.7f, 0.f }, float3{ 200.f, 1.7f, 50.f } };
        scatter.update( *store, viewers );
        CHECK( scatter.activeCount() == 2u );
        CHECK( store->liveCount() == 2u );

        viewers[0].x = 100.f;
        scatter.update( *store, viewers );
        CHECK( store->liveCount() == 2u );

        scatter.update( *store, std::span{ viewers }.first( 1u ) );
        CHECK( store->liveCount() == 1u );

        viewers[0].set( 1000.f, 0.f, -1000.f );
        scatter.update( *store, viewers );
        scatter.update( *store, std::span{ viewers }.first( 1u ) );
        CHECK( store->liveCount() == 0u );
    }

    TEST_CASE( "A crowd of scattered decals keeps the nearest and leaves authored slots free", "[decals][terrain]" )
    {
        const auto store = MakeStore();
        const std::array<Str<64>, 1> names{ "leaves" };
        vector<Decals::ScatteredDecal> decals;
        for ( U32 i = 0u; i < Config::Decals::MAX_SCATTERED_DECALS * 2u; ++i )
        {
            decals.push_back( DecalAt( i * 0.01f, 0.f ) );
        }
        const std::array<Decals::ScatterDefinition, 1> definitions
        {
            Decals::ScatterDefinition{ ._range = 50.f, ._index = 0u }
        };

        Decals::DecalScatter scatter;
        scatter.add( names, decals );
        scatter.build( definitions );
        const U32 freeBefore = store->freeAuthoredCount();
        const std::array<float3, 1> viewer{ float3{ 0.f, 0.f, 0.f } };
        scatter.update( *store, viewer );
        CHECK( scatter.activeCount() == Config::Decals::MAX_SCATTERED_DECALS );
        CHECK( store->freeAuthoredCount() == freeBefore - Config::Decals::MAX_SCATTERED_DECALS );

        F32 furthest = 0.f;
        for ( U32 slot = 0u; slot < Config::Decals::MAX_ACTIVE_DECALS; ++slot )
        {
            if ( store->isLive( slot ) )
            {
                furthest = std::max( furthest, store->placement( slot )._position.x );
            }
        }
        CHECK( furthest == Catch::Approx( (Config::Decals::MAX_SCATTERED_DECALS - 1u) * 0.01f ) );
    }

    TEST_CASE( "Scattered decals keep the nearest when authored decals leave few slots", "[decals][terrain]" )
    {
        constexpr U32 FREE_SLOTS = 10u;

        const auto store = MakeStore();
        while ( store->freeAuthoredCount() > FREE_SLOTS )
        {
            const Decals::Placement authored = Decals::ScatterPlacement( DecalAt( -500.f, 0.f ), 0u );
            REQUIRE( store->addAuthored( authored ) != Decals::INVALID_SLOT );
        }
        const std::array<Str<64>, 1> names{ "leaves" };
        vector<Decals::ScatteredDecal> decals;
        for ( U32 i = 0u; i < 100u; ++i )
        {
            decals.push_back( DecalAt( to_F32( i ), 0.f ) );
        }
        const std::array<Decals::ScatterDefinition, 1> definitions
        {
            Decals::ScatterDefinition{ ._range = 50.f, ._index = 0u }
        };
        Decals::DecalScatter scatter;
        scatter.add( names, decals );
        scatter.build( definitions );

        for ( const F32 viewerX : { 0.f, 4.f, 99.f } )
        {
            const std::array<float3, 1> viewer{ float3{ viewerX, 0.f, 0.f } };
            scatter.update( *store, viewer );
            CHECK( scatter.activeCount() == FREE_SLOTS );
            for ( U32 slot = 0u; slot < Config::Decals::MAX_ACTIVE_DECALS; ++slot )
            {
                if ( store->isLive( slot ) && store->placement( slot )._position.x >= 0.f )
                {
                    CHECK( std::abs( store->placement( slot )._position.x - viewerX ) < FREE_SLOTS );
                }
            }
        }
    }

    TEST_CASE( "Decals whose definition did not load get no slot", "[decals][terrain]" )
    {
        const auto store = MakeStore();
        const std::array<Str<64>, 2> names{ "missing", "leaves" };
        const std::array<Decals::ScatteredDecal, 2> decals{ DecalAt( 0.f, 0.f, 0u ), DecalAt( 1.f, 0.f, 1u ) };
        const std::array<Decals::ScatterDefinition, 2> definitions
        {
            Decals::ScatterDefinition{},
            Decals::ScatterDefinition{ ._range = 0.f, ._index = 0u }
        };

        Decals::DecalScatter scatter;
        scatter.add( names, decals );
        scatter.build( definitions );
        const std::array<float3, 1> viewer{ float3{ 0.f, 0.f, 0.f } };
        scatter.update( *store, viewer );
        CHECK( store->liveCount() == 1u );
    }

    TEST_CASE( "A scattered decal's box stands on its ground at any slope and turn", "[decals][terrain]" )
    {
        Decals::ScatteredDecal decal{};
        const std::array<float3, 4> normals
        {
            float3{ 0.f, 1.f, 0.f },
            float3{ 0.6f, 0.8f, 0.f },
            float3{ 1.f, 0.f, 0.f },
            float3{ 0.f, 0.f, -1.f }
        };
        for ( const float3& normal : normals )
        {
            decal._normal = normal;
            decal._spin = Angle::RADIANS_F{ 0.7f };
            const Decals::Placement placement = Decals::ScatterPlacement( decal, 3u );
            CHECK( placement._definition == 3u );
            CHECK( placement._axisX.length() == Catch::Approx( 1.f ) );
            CHECK( placement._axisY.length() == Catch::Approx( 1.f ) );
            CHECK( Dot( placement._axisX, placement._axisY ) == Catch::Approx( 0.f ).margin( 1e-5 ) );
            CHECK( Dot( Cross( placement._axisX, placement._axisY ), normal ) == Catch::Approx( 1.f ) );
        }
    }

    TEST_CASE( "Ground decal rules read their plants and edges and drop what names nothing", "[terrain][serialization]" )
    {
        XML::Document document;
        REQUIRE( document.parse( R"(<groundDecals>
            <plants meshes="1 3 99 x"><decal name="ring" sizeMin="2" sizeMax="1" share="7" offsetMax="0.5"/><decal share="1"/></plants>
            <plants meshes=""><decal name="ring"/></plants>
            <plants><decal name="ring"/></plants>
            <plants meshes="2"/>
            <edge map="paint.png"/>
            <edge map="paint.png" channelMask="8"><decal name="gravel" alongEdge="true" spacing="0"/></edge>
            <edge><decal name="gravel"/></edge>
        </groundDecals>)", XML::Whitespace::TRIM, "ground decals" ) );
        const GroundDecalRules rules = ReadGroundDecals( document.root(), "test" );

        REQUIRE( rules._plants.size() == 1u );
        CHECK( rules._plants[0]._meshMask == 0b101u );
        REQUIRE( rules._plants[0]._styles.size() == 1u );
        const GroundDecalStyle& ring = rules._plants[0]._styles[0];
        CHECK( ring._size._max == Catch::Approx( 2.f ) );
        CHECK( ring._share == Catch::Approx( 1.f ) );
        CHECK( ring._offset._min == Catch::Approx( 0.f ) );
        CHECK( ring._offset._max == Catch::Approx( 0.5f ) );

        REQUIRE( rules._edges.size() == 1u );
        CHECK( rules._edges[0]._file == "paint.png" );
        CHECK( rules._edges[0]._channelMask == 8u );
        CHECK( rules._edges[0]._styles[0]._alongEdge );
        CHECK( rules._edges[0]._styles[0]._spacing == Catch::Approx( GroundDecalRules::MIN_SPACING ) );
    }

    TEST_CASE( "Ground decal rules find their plants past a gap in the mesh numbers", "[terrain][vegetation]" )
    {
        TerrainDescriptor descriptor;
        Init( descriptor, "GroundDecalMeshNumbers" );
        AddVariable( descriptor, "treeMesh1", "oak.glb" );
        AddVariable( descriptor, "treeMesh3", "stump.glb" );
        const vector<U8> numbers = TreeMeshNumbers( descriptor );
        REQUIRE( numbers.size() == 2u );
        CHECK( numbers[0] == 0u );
        CHECK( numbers[1] == 2u );

        GroundDecalRules rules{};
        GroundDecalPlants& plantsRule = rules._plants.emplace_back();
        plantsRule._meshMask = 0b110u;
        plantsRule._styles.push_back( GroundDecalStyle{ ._definition = "ring" } );
        CHECK( MissingPlantMeshes( rules, numbers ) == 0b010u );

        const std::array<PlantFoot, 2> plants{ PlantFoot{ ._position = float3{ 1.f, 0.f, 0.f }, ._mesh = numbers[0] },
                                               PlantFoot{ ._position = float3{ 2.f, 0.f, 0.f }, ._mesh = numbers[1] } };
        GroundDecals decals;
        decals.addPlants( plantsRule, plants, LevelGround );
        REQUIRE( decals.decals().size() == 1u );
        CHECK( decals.decals()[0]._position.x == Catch::Approx( 2.f ) );
    }

    TEST_CASE( "Two rules with the same decal do not stack it on one plant", "[terrain]" )
    {
        GroundDecalPlants rule{ ._meshMask = 0b1u };
        rule._styles.push_back( GroundDecalStyle{ ._definition = "ring", ._offset = { 1.f, 2.f } } );
        const std::array<PlantFoot, 1> plants{ PlantFoot{ ._position = float3{ 5.f, 0.f, 5.f } } };
        GroundDecals decals;
        decals.addPlants( rule, plants, LevelGround );
        decals.addPlants( rule, plants, LevelGround );
        REQUIRE( decals.decals().size() == 2u );
        CHECK( decals.decals()[0]._position.distance( decals.decals()[1]._position ) > 0.01f );
    }

    TEST_CASE( "A plant's decals follow its place and size, not its neighbours", "[terrain]" )
    {
        GroundDecalPlants rule{ ._meshMask = 0b10u };
        rule._styles.push_back( GroundDecalStyle
        {
            ._definition = "ring",
            ._size       = { 1.f, 2.f },
            ._offset     = { 0.5f, 1.f }
        } );
        const std::array<PlantFoot, 3> plants{ PlantFoot{ ._position = float3{ 5.f, 0.f, 5.f }, ._mesh = 0u },
                                               PlantFoot{ ._position = float3{ 9.f, 0.f, -3.f }, ._growth = 2.f, ._mesh = 1u },
                                               PlantFoot{ ._position = float3{ -4.f, 0.f, 2.f }, ._mesh = 1u } };
        GroundDecals all;
        all.addPlants( rule, plants, LevelGround );
        REQUIRE( all.decals().size() == 2u );
        const Decals::ScatteredDecal& grown = all.decals()[0];
        CHECK( grown._size.x >= 2.f );
        CHECK( grown._size.x <= 4.f );
        const F32 distance = grown._position.xz().distance( float2{ 9.f, -3.f } );
        CHECK( distance >= 1.f - 1e-4f );
        CHECK( distance <= 2.f + 1e-4f );

        GroundDecals alone;
        alone.addPlants( rule, std::span{ plants }.last( 1u ), LevelGround );
        REQUIRE( alone.decals().size() == 1u );
        CHECK( alone.decals()[0]._position == all.decals()[1]._position );

        GroundDecals steep;
        steep.addPlants( rule, plants, []( const float2 position ) -> std::optional<GroundDecals::Ground>
        {
            return GroundDecals::Ground
            {
                ._position = float3{ position.x, 0.f, position.y },
                ._normal   = float3{ 0.8f, 0.6f, 0.f }
            };
        } );
        CHECK( steep.decals().empty() );
    }

    TEST_CASE( "Edge decals run along the outline of the paint and keep apart", "[terrain]" )
    {
        // A road 8 m wide along Z in the middle of 64 m of ground
        GroundPaint paint{ ._origin = float2{ -32.f, -32.f }, ._width = 64u, ._height = 64u };
        paint._texels.resize( 64u * 64u, 0u );
        for ( size_t y = 0u; y < 64u; ++y )
        {
            for ( size_t x = 28u; x < 36u; ++x )
            {
                paint._texels[y * 64u + x] = 1u;
            }
        }
        const vector<GroundEdgePoint> edge = TraceGroundEdge( paint );
        REQUIRE( edge.size() == 128u );
        for ( const GroundEdgePoint& point : edge )
        {
            CHECK( std::abs( point._position.x ) == Catch::Approx( 4.f ) );
            CHECK( point._outward.x * point._position.x == Catch::Approx( 4.f ) );
        }

        GroundDecalEdge rule{};
        rule._styles.push_back( GroundDecalStyle
        {
            ._definition = "gravel",
            ._offset     = { 1.f, 1.f },
            ._spacing    = 4.f,
            ._alongEdge  = true
        } );
        GroundDecals decals;
        decals.addEdge( rule, edge, LevelGround );
        REQUIRE( decals.decals().size() > 16u );
        for ( size_t i = 0u; i < decals.decals().size(); ++i )
        {
            const Decals::ScatteredDecal& decal = decals.decals()[i];
            CHECK( std::abs( decal._position.x ) == Catch::Approx( 5.f ) );
            CHECK( std::abs( Decals::ScatterPlacement( decal, 0u )._axisX.z ) == Catch::Approx( 1.f ) );
            for ( size_t j = 0u; j < i; ++j )
            {
                CHECK( decal._position.distance( decals.decals()[j]._position ) > 2.f );
            }
        }
    }

    TEST_CASE( "Edge decals keep apart where the gap is shorter than a texel", "[terrain]" )
    {
        // Paint in steps, so its outline turns at every texel
        GroundPaint paint{ ._origin = float2{ 0.f, 0.f }, ._width = 32u, ._height = 32u };
        paint._texels.resize( 32u * 32u, 0u );
        for ( size_t y = 0u; y < 32u; ++y )
        {
            for ( size_t x = 0u; x < y; ++x )
            {
                paint._texels[y * 32u + x] = 1u;
            }
        }
        const vector<GroundEdgePoint> edge = TraceGroundEdge( paint );
        REQUIRE( edge.size() > 32u );
        CHECK( std::ranges::is_sorted( edge, {}, []( const GroundEdgePoint& point ) { return point._position.y; } ) );

        paint._texelSize = float2{ 0.5f, 0.5f };
        GroundDecalEdge rule{};
        rule._styles.push_back( GroundDecalStyle{ ._definition = "gravel", ._spacing = 0.5f } );
        GroundDecals decals;
        decals.addEdge( rule, TraceGroundEdge( paint ), LevelGround );
        REQUIRE( decals.decals().size() > 8u );
        for ( size_t i = 0u; i < decals.decals().size(); ++i )
        {
            for ( size_t j = 0u; j < i; ++j )
            {
                CHECK( decals.decals()[i]._position.distance( decals.decals()[j]._position ) > 0.29f );
            }
        }
    }
}
