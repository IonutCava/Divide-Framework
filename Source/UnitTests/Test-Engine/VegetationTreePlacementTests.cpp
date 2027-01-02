// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Vegetation/Headers/VegetationTreePlacement.h"

namespace Divide
{
    namespace
    {
        constexpr U32 SEED = 42u;
        constexpr U16 GRID_SIZE = 32u;
        /// The ground every case below places trees on, in metres. It reaches west and south of the origin, as
        /// terrains do.
        constexpr F32 GROUND_MIN = -128.f;
        constexpr F32 GROUND_SIZE = 256.f;

        [[nodiscard]] float2 GroundUV( const float2 position ) noexcept
        {
            return (position - float2{ GROUND_MIN, GROUND_MIN }) / float2{ GROUND_SIZE, GROUND_SIZE };
        }

        /// Three meshes with crowns of different sizes. The last one gathers in stands.
        struct Forest
        {
            Forest()
            {
                _rules.push_back( TreePlacementRule{ ._crownRadius = 8.f, ._sizeMin = 0.5f, ._sizeMax = 1.2f, ._mesh = 0u } );
                _rules.push_back( TreePlacementRule{ ._crownRadius = 5.f, ._sizeMin = 0.6f, ._sizeMax = 1.f, ._mesh = 1u } );
                _rules.push_back( TreePlacementRule{ ._crownRadius = 3.f, ._sizeMin = 0.4f, ._sizeMax = 1.1f, ._clump = 0.8f, ._clumpSize = 40.f, ._mesh = 2u } );
                for ( TreePlacementRule& rule : _rules )
                {
                    rule._size.push_back( PlacementResponse{ ._fullTo = 0.f, ._zeroAbove = 30.f, ._field = PlacementField::SLOPE } );
                }
                _suitability.assign( _rules.size(), TreeMeshSuitability{ ._habitat = ScalarField( GRID_SIZE, GRID_SIZE, 1.f ), ._size = ScalarField( GRID_SIZE, GRID_SIZE, 1.f ) } );
            }

            /// The trees of a region where open( position ) is true
            template<typename Open>
            [[nodiscard]] vector<PlacedTree> place( const float2 min, const float2 max, Open&& open, const U32 seed = SEED ) const
            {
                const auto growAt = [&]( const TreeCandidate& candidate ) -> std::optional<TreeGrowth>
                {
                    return open( candidate._position ) ? GrowTree( _rules, _suitability, _densities, candidate, TreeSite{ ._uv = GroundUV( candidate._position ), ._forestShare = _forestShare } ) : std::nullopt;
                };
                const F32 reach = TreeSpacingReach( _rules, _layout );
                return PlaceTrees( _layout,  //layout
                                   seed,     //terrainSeed
                                   reach,    //reach
                                   min,      //regionMin
                                   max,      //regionMax
                                   growAt ); //growAt
            }
            [[nodiscard]] vector<PlacedTree> place( const float2 min, const float2 max, const U32 seed = SEED ) const
            {
                return place( min, max, []( const float2 ) { return true; }, seed );
            }
            /// What grows at every candidate of the whole ground, before any of them yields
            [[nodiscard]] vector<PlacedTree> grown() const
            {
                vector<PlacedTree> trees;
                const I32 last = to_I32( std::ceil( (GROUND_MIN + GROUND_SIZE) / _layout._cellSize ) );
                for ( I32 z = to_I32( std::floor( GROUND_MIN / _layout._cellSize ) ); z <= last; ++z )
                {
                    for ( I32 x = to_I32( std::floor( GROUND_MIN / _layout._cellSize ) ); x <= last; ++x )
                    {
                        const TreeCandidate candidate = TreeLatticeCandidate( SEED, x, z, _layout._cellSize );
                        const float2 uv = GroundUV( candidate._position );
                        if ( std::min( uv.x, uv.y ) < 0.f || std::max( uv.x, uv.y ) >= 1.f )
                        {
                            continue;
                        }
                        if ( const std::optional<TreeGrowth> growth = GrowTree( _rules, _suitability, _densities, candidate, TreeSite{ ._uv = uv, ._forestShare = _forestShare } ) )
                        {
                            trees.push_back( PlacedTree{ ._candidate = candidate, ._growth = *growth } );
                        }
                    }
                }
                return trees;
            }
            [[nodiscard]] F32 spacing( const PlacedTree& a, const PlacedTree& b ) const
            {
                return TreeSpacing( _layout, a._growth._crownRadius, b._growth._crownRadius );
            }

            TreePlacementRules _rules;
            TreeSuitability _suitability;
            std::array<F32, 3> _densities{ 3.f, 2.f, 1.f };
            TreeLayoutSettings _layout{};
            F32 _forestShare = 1.f;
        };

        /// A tree as a value two placements can be compared by
        using TreeKey = std::tuple<I32, I32, F32, F32, U32, F32>;
        [[nodiscard]] vector<TreeKey> Keys( const std::span<const PlacedTree> trees )
        {
            vector<TreeKey> keys;
            for ( const PlacedTree& tree : trees )
            {
                const TreeCandidate& candidate = tree._candidate;
                keys.push_back( TreeKey{ candidate._cellZ, candidate._cellX, candidate._position.x, candidate._position.y, tree._growth._mesh, tree._growth._size } );
            }
            std::ranges::sort( keys );
            return keys;
        }

        const float2 WHOLE_MIN{ GROUND_MIN, GROUND_MIN };
        const float2 WHOLE_MAX{ GROUND_MIN + GROUND_SIZE, GROUND_MIN + GROUND_SIZE };
    }

    TEST_CASE( "A tree lattice cell offers the same candidate to everyone who asks", "[vegetation][placement][trees]" )
    {
        constexpr F32 CELL_SIZE = 6.f;
        for ( I32 z = -40; z < 40; ++z )
        {
            for ( I32 x = -40; x < 40; ++x )
            {
                const TreeCandidate candidate = TreeLatticeCandidate( SEED, x, z, CELL_SIZE );
                // It stands inside its own cell, on both sides of the origin
                CHECK( to_I32( std::floor( candidate._position.x / CELL_SIZE ) ) == x );
                CHECK( to_I32( std::floor( candidate._position.y / CELL_SIZE ) ) == z );
                CHECK( candidate._priority == TreeLatticeCandidate( SEED, x, z, CELL_SIZE )._priority );
            }
        }
        const TreeCandidate here = TreeLatticeCandidate( SEED, 3, -2, CELL_SIZE );
        CHECK( TreeLatticeCandidate( SEED + 1u, 3, -2, CELL_SIZE )._position != here._position );

        // One of two always yields, even when their hashes tie
        TreeCandidate twin = here;
        twin._cellX += 1;
        CHECK( twin.outranks( here ) != here.outranks( twin ) );
        CHECK_FALSE( here.outranks( here ) );
    }

    TEST_CASE( "The same rules and seed place the same trees", "[vegetation][placement][trees]" )
    {
        const Forest forest{};
        const vector<TreeKey> trees = Keys( forest.place( WHOLE_MIN, WHOLE_MAX ) );
        REQUIRE( trees.size() > 100u );
        CHECK( trees == Keys( forest.place( WHOLE_MIN, WHOLE_MAX ) ) );
        CHECK( trees != Keys( forest.place( WHOLE_MIN, WHOLE_MAX, SEED + 1u ) ) );
    }

    TEST_CASE( "Chunks placed apart hold the trees of the ground placed at once", "[vegetation][placement][trees]" )
    {
        Forest forest{};
        // Chunk borders that fall inside cells as well as between them
        const F32 chunkSize = GENERATE( 128.f, 64.f, 32.f );
        forest._layout._cellSize = GENERATE( 6.f, 8.f );
        CAPTURE( chunkSize, forest._layout._cellSize );

        vector<PlacedTree> chunked;
        for ( F32 z = GROUND_MIN; z < GROUND_MIN + GROUND_SIZE; z += chunkSize )
        {
            for ( F32 x = GROUND_MIN; x < GROUND_MIN + GROUND_SIZE; x += chunkSize )
            {
                const float2 min{ x, z };
                const vector<PlacedTree> trees = forest.place( min, min + float2{ chunkSize, chunkSize } );
                CHECK( trees.size() <= TreeLatticeCapacity( chunkSize, forest._layout._cellSize ) );
                for ( const PlacedTree& tree : trees )
                {
                    CHECK( tree._candidate._position.x >= min.x );
                    CHECK( tree._candidate._position.x < min.x + chunkSize );
                    CHECK( tree._candidate._position.y >= min.y );
                    CHECK( tree._candidate._position.y < min.y + chunkSize );
                }
                chunked.insert( chunked.end(), trees.begin(), trees.end() );
            }
        }
        const vector<TreeKey> keys = Keys( chunked );
        // Equal as sorted lists: no tree is lost at a border, none stands twice and none differs
        CHECK( keys == Keys( forest.place( WHOLE_MIN, WHOLE_MAX ) ) );
        CHECK( std::ranges::adjacent_find( keys ) == keys.end() );

        // No pair is closer than its crowns allow, whichever chunks the two came from
        size_t tooClose = 0u;
        for ( size_t i = 0u; i < chunked.size(); ++i )
        {
            for ( size_t j = i + 1u; j < chunked.size(); ++j )
            {
                const float2 offset = chunked[i]._candidate._position - chunked[j]._candidate._position;
                tooClose += std::hypot( offset.x, offset.y ) < forest.spacing( chunked[i], chunked[j] ) * 0.9999f ? 1u : 0u;
            }
        }
        CHECK( tooClose == 0u );
    }

    TEST_CASE( "A tree yields only to a higher-ranked candidate that would grow", "[vegetation][placement][trees]" )
    {
        const Forest forest{};
        const vector<PlacedTree> spaced = forest.place( WHOLE_MIN, WHOLE_MAX );
        const vector<PlacedTree> grown = forest.grown();
        REQUIRE( grown.size() > spaced.size() );

        const vector<TreeKey> standing = Keys( spaced );
        size_t wrong = 0u;
        for ( const PlacedTree& tree : grown )
        {
            const bool yields = std::ranges::any_of( grown, [&]( const PlacedTree& other )
            {
                const float2 offset = tree._candidate._position - other._candidate._position;
                return other._candidate.outranks( tree._candidate ) &&
                       offset.x * offset.x + offset.y * offset.y < SQUARED( forest.spacing( tree, other ) );
            } );
            // Trees along the ground's border may also yield to candidates past it
            const F32 reach = TreeSpacingReach( forest._rules, forest._layout );
            const float2 position = tree._candidate._position;
            if ( std::min( position.x, position.y ) < GROUND_MIN + reach || std::max( position.x, position.y ) > GROUND_MIN + GROUND_SIZE - reach )
            {
                continue;
            }
            const bool stands = std::ranges::binary_search( standing, Keys( { &tree, 1u } ).front() );
            wrong += stands == yields ? 1u : 0u;
        }
        CHECK( wrong == 0u );
    }

    TEST_CASE( "Trunks keep their distance without any tree rule", "[vegetation][placement][trees]" )
    {
        // A terrain that opts in for its grass alone: its tree meshes get default rules, which have no crown
        VegetationPlacementRules rules{};
        rules._enabled = true;
        Forest forest{};
        forest._rules = TreeRulesByMesh( rules, 3u );
        // The finest lattice offers the closest candidates, and no share of a crown can be asked to space them
        forest._layout._cellSize = TreeLayoutSettings::MIN_CELL_SIZE;
        forest._layout._spacing = GENERATE( 0.f, TreeLayoutSettings{}._spacing, TreeLayoutSettings::MAX_SPACING );
        CAPTURE( forest._layout._spacing );

        const auto closest = []( const std::span<const PlacedTree> trees )
        {
            F32 distance = F32_MAX;
            for ( size_t i = 0u; i < trees.size(); ++i )
            {
                for ( size_t j = i + 1u; j < trees.size(); ++j )
                {
                    const float2 offset = trees[i]._candidate._position - trees[j]._candidate._position;
                    distance = std::min( distance, std::hypot( offset.x, offset.y ) );
                }
            }
            return distance;
        };
        const vector<PlacedTree> trees = forest.place( WHOLE_MIN, WHOLE_MAX );
        REQUIRE( trees.size() > 100u );
        REQUIRE( closest( forest.grown() ) < 0.5f * Config::Vegetation::TREE_MIN_TRUNK_SPACING );
        CHECK( closest( trees ) >= Config::Vegetation::TREE_MIN_TRUNK_SPACING * 0.9999f );
        // Chunks agree about it across their border
        vector<PlacedTree> halves = forest.place( WHOLE_MIN, float2{ 1.f, WHOLE_MAX.y } );
        const vector<PlacedTree> east = forest.place( float2{ 1.f, WHOLE_MIN.y }, WHOLE_MAX );
        halves.insert( halves.end(), east.begin(), east.end() );
        CHECK( Keys( halves ) == Keys( trees ) );
    }

    TEST_CASE( "No rule grows a tree on ground that is closed to trees", "[vegetation][placement][trees][exclusion]" )
    {
        // A slanted road through ground every mesh thrives on
        const auto open = []( const float2 position ) { return std::abs( position.x - 0.5f * position.y ) >= 10.f; };
        Forest forest{};
        const vector<PlacedTree> trees = forest.place( WHOLE_MIN, WHOLE_MAX, open );
        REQUIRE( trees.size() > 100u );
        CHECK( std::ranges::all_of( trees, [&open]( const PlacedTree& tree ) { return open( tree._candidate._position ); } ) );

        // Closed ground holds nobody back either: away from the road's reach the trees stand as they did without it
        const F32 reach = TreeSpacingReach( forest._rules, forest._layout );
        const auto away = [reach]( const PlacedTree& tree )
        {
            return std::abs( tree._candidate._position.x - 0.5f * tree._candidate._position.y ) >= 10.f + 2.f * reach;
        };
        vector<PlacedTree> before = forest.place( WHOLE_MIN, WHOLE_MAX );
        vector<PlacedTree> after = trees;
        erase_if( before, [&away]( const PlacedTree& tree ) { return !away( tree ); } );
        erase_if( after, [&away]( const PlacedTree& tree ) { return !away( tree ); } );
        CHECK( Keys( before ) == Keys( after ) );
    }

    TEST_CASE( "Trees grow where the forest and a mesh's habitat allow, within their rules' sizes", "[vegetation][placement][trees]" )
    {
        Forest forest{};
        const auto count = [&forest]( const U32 mesh )
        {
            return std::ranges::count_if( forest.place( WHOLE_MIN, WHOLE_MAX ), [mesh]( const PlacedTree& tree ) { return tree._growth._mesh == mesh; } );
        };

        SECTION( "Sizes stay between the rule's bounds whatever the ground, and crowns follow them" )
        {
            const F32 ground = GENERATE( -5.f, 0.f, 0.4f, 1.f, 5.f );
            for ( TreeMeshSuitability& mesh : forest._suitability )
            {
                mesh._size = ScalarField( GRID_SIZE, GRID_SIZE, ground );
            }
            for ( const PlacedTree& tree : forest.place( WHOLE_MIN, WHOLE_MAX ) )
            {
                const TreePlacementRule& rule = forest._rules[tree._growth._mesh];
                CHECK( tree._growth._size >= rule._sizeMin );
                CHECK( tree._growth._size <= rule._sizeMax );
                CHECK( tree._growth._crownRadius == rule._crownRadius * tree._growth._size );
            }
        }

        SECTION( "Without a size response the painted size stands, inside the same bounds" )
        {
            forest._rules[0]._size.clear();
            const TreeCandidate candidate = TreeLatticeCandidate( SEED, 1, 1, forest._layout._cellSize );
            forest._densities = { 1.f, 0.f, 0.f };
            const auto sizeAt = [&]( const F32 painted )
            {
                return GrowTree( forest._rules, forest._suitability, forest._densities, candidate, TreeSite{ ._uv = { 0.5f, 0.5f }, ._paintedSize = painted } )->_size;
            };
            CHECK( sizeAt( 0.8f ) == 0.8f );
            CHECK( sizeAt( 0.1f ) == forest._rules[0]._sizeMin );
            CHECK( sizeAt( 3.f ) == forest._rules[0]._sizeMax );
        }

        SECTION( "A mesh without habitat or without density does not grow, and without any mesh nothing does" )
        {
            REQUIRE( count( 0u ) > 0 );
            REQUIRE( count( 1u ) > 0 );
            forest._suitability[0]._habitat = ScalarField( GRID_SIZE, GRID_SIZE, 0.f );
            CHECK( count( 0u ) == 0 );
            CHECK( count( 1u ) > 0 );
            forest._densities[1] = 0.f;
            CHECK( count( 1u ) == 0 );
            forest._densities[2] = 0.f;
            CHECK( forest.place( WHOLE_MIN, WHOLE_MAX ).empty() );
        }

        SECTION( "No tree stands outside the forest" )
        {
            forest._forestShare = 0.f;
            CHECK( forest.place( WHOLE_MIN, WHOLE_MAX ).empty() );
        }

        SECTION( "Poorer ground only ever loses trees before spacing, and leaves the rest as they were" )
        {
            const vector<TreeKey> rich = Keys( forest.grown() );
            for ( TreeMeshSuitability& mesh : forest._suitability )
            {
                mesh._habitat = ScalarField( GRID_SIZE, GRID_SIZE, 0.5f );
            }
            const vector<TreeKey> poor = Keys( forest.grown() );
            CHECK( poor.size() < rich.size() );
            CHECK( std::ranges::includes( rich, poor ) );
        }
    }

    TEST_CASE( "Clumping gathers a mesh in stands of its own", "[vegetation][placement][trees]" )
    {
        Forest forest{};
        // Two meshes alike but for their number, so only the clumping tells them apart
        forest._rules[1] = forest._rules[0];
        forest._rules[1]._mesh = 1u;
        forest._densities = { 1.f, 1.f, 0.f };
        const auto sameNeighbours = [&forest]( const F32 clump )
        {
            for ( TreePlacementRule& rule : forest._rules )
            {
                rule._clump = clump;
                rule._clumpSize = 60.f;
            }
            const vector<PlacedTree> trees = forest.place( WHOLE_MIN, WHOLE_MAX );
            size_t same = 0u;
            for ( const PlacedTree& tree : trees )
            {
                const PlacedTree* nearest = nullptr;
                F32 nearestDistance = F32_MAX;
                for ( const PlacedTree& other : trees )
                {
                    const float2 offset = other._candidate._position - tree._candidate._position;
                    const F32 distance = std::hypot( offset.x, offset.y );
                    if ( &other != &tree && distance < nearestDistance )
                    {
                        nearest = &other;
                        nearestDistance = distance;
                    }
                }
                REQUIRE( nearest != nullptr );
                same += nearest->_growth._mesh == tree._growth._mesh ? 1u : 0u;
            }
            return to_F32( same ) / to_F32( trees.size() );
        };
        CHECK( TreeClumpWeight( forest._rules[0], float2{ 12.f, 7.f } ) == 1.f );
        CHECK( sameNeighbours( 0.f ) < 0.65f );
        CHECK( sameNeighbours( 1.f ) > 0.8f );
    }

    TEST_CASE( "Habitat moves a forest's edge and never past its fade", "[vegetation][placement][trees][forest]" )
    {
        constexpr U16 SIZE = 64u;
        constexpr U16 PAINTED = 32u;
        const float2 texelSize{ 4.f, 4.f };
        ScalarField mask( SIZE, SIZE, 0.f );
        for ( U16 y = 0u; y < SIZE; ++y )
        {
            for ( U16 x = 0u; x < PAINTED; ++x )
            {
                mask.at( x, y ) = 1.f;
            }
        }
        ForestSettings settings{};
        settings._blur = 24.f;
        const ScalarField rich( SIZE, SIZE, 1.f );
        const ScalarField poor( SIZE, SIZE, 0.f );
        const ScalarField middling( SIZE, SIZE, 0.5f );

        const ForestFields still = BuildForestFields( mask, texelSize, settings );
        CHECK( BuildForestFields( mask, texelSize, settings, &rich )._forest == still._forest );
        settings._habitatPush = 8.f;
        CHECK( BuildForestFields( mask, texelSize, settings )._forest == still._forest );
        CHECK( BuildForestFields( mask, texelSize, settings, &middling )._forest == still._forest );
        // Neither does a forest that no tree mesh is in the mix for
        const ScalarField unasked = BuildBestHabitat( TreeRulesByMesh( {}, 2u ), std::array{ 0.f, 0.f }, {}, SIZE, SIZE );
        CHECK( BuildForestFields( mask, texelSize, settings, &unasked )._forest == still._forest );

        const auto edgeColumn = [&]( const ScalarField& habitat )
        {
            const ForestFields forest = BuildForestFields( mask, texelSize, settings, &habitat );
            const std::span<const F32> row = forest._forest.texels().first( SIZE );
            return std::ranges::count_if( row, []( const F32 share ) { return share >= 0.5f; } );
        };
        CHECK( edgeColumn( rich ) == PAINTED + 2 );
        CHECK( edgeColumn( poor ) == PAINTED - 2 );

        // More push and wobble than the fade can carry: a blur of 24 m over 4 m texels fades across six texels each side
        settings._habitatPush = ForestSettings::MAX_HABITAT_PUSH;
        settings._wobble = ForestSettings::MAX_WOBBLE;
        for ( const ScalarField* habitat : { &rich, &poor } )
        {
            const ForestFields forest = BuildForestFields( mask, texelSize, settings, habitat );
            for ( U16 x = 0u; x < SIZE; ++x )
            {
                if ( x + 7u <= PAINTED )
                {
                    CHECK( forest._forest.at( x, 20u ) == 1.f );
                }
                else if ( x >= PAINTED + 7u )
                {
                    CHECK( forest._forest.at( x, 20u ) == 0.f );
                }
            }
        }
    }

    TEST_CASE( "Every tree mesh has a rule, and the best of them make the ground's habitat", "[vegetation][placement][trees]" )
    {
        VegetationPlacementRules rules{};
        rules._trees.push_back( TreePlacementRule{ ._crownRadius = 4.f, ._mesh = 1u } );
        rules._trees[0]._habitat.push_back( PlacementResponse{ ._zeroBelow = 20.f, ._fullFrom = 30.f, ._field = PlacementField::SLOPE } );
        rules._trees[0]._habitat.push_back( PlacementResponse{ ._zeroBelow = 0.f, ._field = PlacementField::EDGE } );
        const TreePlacementRules byMesh = TreeRulesByMesh( rules, 2u );
        REQUIRE( byMesh.size() == 2u );
        CHECK( byMesh[0]._mesh == 0u );
        CHECK( byMesh[1] == rules._trees[0] );

        // Level ground, ground just past the fixed slope limit and a cliff
        ScalarField slope( 3u, 1u );
        slope.at( 0u, 0u ) = 0.f;
        slope.at( 1u, 0u ) = Config::Vegetation::TREE_SLOPE_LIMIT_DEGREES + 0.1f;
        slope.at( 2u, 0u ) = 40.f;
        PlacementFieldGrids grids{};
        grids[to_base( PlacementField::SLOPE )] = &slope;

        const TreeSuitability suitability = BuildTreeSuitability( byMesh, grids, 3u, 1u );
        REQUIRE( suitability.size() == 2u );
        CHECK( std::ranges::equal( suitability[0]._habitat.texels(), std::array{ 1.f, 0.f, 0.f } ) );
        CHECK( std::ranges::equal( suitability[1]._habitat.texels(), std::array{ 0.f, 0.f, 1.f } ) );

        // The edge is not known yet, so the response to it counts for nothing. A mesh that is not in the mix has no say.
        CHECK( std::ranges::equal( BuildBestHabitat( byMesh, std::array{ 1.f, 1.f }, grids, 3u, 1u ).texels(), std::array{ 1.f, 0.f, 1.f } ) );
        CHECK( std::ranges::equal( BuildBestHabitat( byMesh, std::array{ 1.f, 0.f }, grids, 3u, 1u ).texels(), std::array{ 1.f, 0.f, 0.f } ) );
    }

    TEST_CASE( "Undergrowth stands on its own lattice, by its habitat and density alone", "[vegetation][placement][trees][undergrowth]" )
    {
        // Two kinds of undergrowth and a tree, which none of this may grow
        TreePlacementRules rules;
        rules.push_back( TreePlacementRule{ ._crownRadius = 1.f, ._sizeMin = 0.4f, ._sizeMax = 1.2f, ._mesh = 0u, ._layer = TreeLayer::UNDERGROWTH } );
        rules.push_back( TreePlacementRule{ ._crownRadius = 2.f, ._sizeMin = 0.6f, ._sizeMax = 1.f, ._mesh = 1u, ._layer = TreeLayer::UNDERGROWTH } );
        rules.push_back( TreePlacementRule{ ._crownRadius = 9.f, ._mesh = 2u } );
        TreeSuitability suitability( rules.size(), TreeMeshSuitability{ ._habitat = ScalarField( GRID_SIZE, GRID_SIZE, 1.f ), ._size = ScalarField( GRID_SIZE, GRID_SIZE, 1.f ) } );
        std::array<F32, 3> densities{ 0.2f, 0.1f, 0.f };
        const TreeLayoutSettings layout{ ._cellSize = 4.f, ._spacing = 1.f };

        const F32 reach = TreeSpacingReach( rules, layout, TreeLayer::UNDERGROWTH );
        const auto place = [&]( const float2 min, const float2 max, const std::span<const PlacedTree> trunks = {} )
        {
            const auto growAt = [&]( const TreeCandidate& candidate ) -> std::optional<TreeGrowth>
            {
                const std::optional<TreeGrowth> growth = GrowUndergrowth( rules, suitability, densities, candidate, GroundUV( candidate._position ) );
                return growth && !UndergrowthMeetsTrunk( trunks, Forest{}._layout._cellSize, candidate._position, UndergrowthTrunkDistance( layout, growth->_crownRadius ) ) ? growth : std::nullopt;
            };
            return PlaceTrees( layout,   //layout
                               SEED,     //terrainSeed
                               reach,    //reach
                               min,      //regionMin
                               max,      //regionMax
                               growAt ); //growAt
        };
        // What the rules grow before anything yields to its neighbours
        const auto share = [&]( const U32 mesh )
        {
            constexpr I32 CELLS = 200;
            size_t grown = 0u;
            for ( I32 cell = 0; cell < CELLS * CELLS; ++cell )
            {
                const std::optional<TreeGrowth> growth = GrowUndergrowth( rules, suitability, densities, TreeLatticeCandidate( SEED, cell % CELLS, cell / CELLS, 4.f ), float2{ 0.5f, 0.5f } );
                grown += growth && growth->_mesh == mesh ? 1u : 0u;
            }
            return to_F32( grown ) / to_F32( CELLS * CELLS );
        };

        SECTION( "Only the crowns of its own layer decide how far it reaches" )
        {
            CHECK( LargestCrownRadius( rules, TreeLayer::UNDERGROWTH ) == 2.f );
            CHECK( LargestCrownRadius( rules, TreeLayer::TREES ) == 9.f * Config::Vegetation::TREE_MAX_SIZE );
            CHECK( reach == 4.f );
        }

        SECTION( "A mesh takes its density's share of the cells, less where its habitat is poor" )
        {
            CHECK( share( 0u ) == Catch::Approx( 0.2f ).margin( 0.01f ) );
            CHECK( share( 1u ) == Catch::Approx( 0.1f ).margin( 0.01f ) );
            CHECK( share( 2u ) == 0.f );
            // One mesh's ground says nothing about the other's
            suitability[0]._habitat = ScalarField( GRID_SIZE, GRID_SIZE, 0.5f );
            CHECK( share( 0u ) == Catch::Approx( 0.1f ).margin( 0.01f ) );
            CHECK( share( 1u ) == Catch::Approx( 0.1f ).margin( 0.01f ) );
            densities = { 4.f, 0.f, 0.f };
            suitability[0]._habitat = ScalarField( GRID_SIZE, GRID_SIZE, 1.f );
            CHECK( share( 0u ) == 1.f );
        }

        SECTION( "Only a mesh whose rule reaches deeper than the water stands in it" )
        {
            rules[1]._waterDepth = 0.5f;
            const auto growsUnder = [&]( const F32 waterDepth )
            {
                std::array<size_t, 2> grown{};
                for ( I32 cell = 0; cell < 10000; ++cell )
                {
                    const std::optional<TreeGrowth> growth = GrowUndergrowth( rules,                                                     // rules
                                                                              suitability,                                               // suitability
                                                                              densities,                                                 // densities
                                                                              TreeLatticeCandidate( SEED, cell % 100, cell / 100, 4.f ), // candidate
                                                                              float2{ 0.5f, 0.5f },                                      // uv
                                                                              waterDepth );                                              // waterDepth
                    if ( growth )
                    {
                        ++grown[growth->_mesh];
                    }
                }
                return std::array<bool, 2>{ grown[0] > 0u, grown[1] > 0u };
            };
            CHECK( growsUnder( -0.1f ) == std::array<bool, 2>{ true, true } );
            CHECK( growsUnder( 0.f ) == std::array<bool, 2>{ false, true } );
            CHECK( growsUnder( 0.4f ) == std::array<bool, 2>{ false, true } );
            CHECK( growsUnder( 0.5f ) == std::array<bool, 2>{ false, false } );
        }

        SECTION( "Sizes cover the rule's range and never leave it" )
        {
            F32 smallest = F32_MAX;
            F32 largest = 0.f;
            for ( const PlacedTree& stone : place( WHOLE_MIN, WHOLE_MAX ) )
            {
                const TreePlacementRule& rule = rules[stone._growth._mesh];
                CHECK( stone._growth._size >= rule._sizeMin );
                CHECK( stone._growth._size <= rule._sizeMax );
                CHECK( stone._growth._crownRadius == rule._crownRadius * stone._growth._size );
                if ( stone._growth._mesh == 0u )
                {
                    smallest = std::min( smallest, stone._growth._size );
                    largest  = std::max( largest, stone._growth._size );
                }
            }
            CHECK( smallest < 0.5f );
            CHECK( largest > 1.1f );
        }

        SECTION( "Plants of a tight layout stand closer than trunks may, and lean on the trunks beside them" )
        {
            const TreeLayoutSettings thicket{ ._cellSize = 1.f, ._spacing = 0.3f, ._leastDistance = Config::Vegetation::UNDERGROWTH_MIN_SPACING };
            CHECK( TreeSpacing( thicket, 1.f, 1.f ) == Catch::Approx( 0.6f ) );
            CHECK( TreeSpacing( thicket, 0.f, 0.f ) == Config::Vegetation::UNDERGROWTH_MIN_SPACING );
            CHECK( TreeSpacing( TreeLayoutSettings{ ._spacing = 0.3f }, 1.f, 1.f ) == Config::Vegetation::TREE_MIN_TRUNK_SPACING );
            CHECK( UndergrowthTrunkDistance( thicket, 2.f ) == Catch::Approx( 0.6f + Config::Vegetation::UNDERGROWTH_TRUNK_CLEARANCE ) );
            CHECK( UndergrowthTrunkDistance( layout, 2.f ) == Catch::Approx( 2.f + Config::Vegetation::UNDERGROWTH_TRUNK_CLEARANCE ) );
            CHECK( UndergrowthTrunkDistance( TreeLayoutSettings{ ._spacing = 2.f }, 2.f ) == Catch::Approx( 4.f + Config::Vegetation::UNDERGROWTH_TRUNK_CLEARANCE ) );
        }

        SECTION( "It keeps clear of the trunks" )
        {
            const Forest forest{};
            const vector<PlacedTree> trunks = forest.place( WHOLE_MIN, WHOLE_MAX );
            const vector<PlacedTree> between = place( WHOLE_MIN, WHOLE_MAX, trunks );
            REQUIRE( between.size() > 50u );
            CHECK( between.size() < place( WHOLE_MIN, WHOLE_MAX ).size() );
            for ( const PlacedTree& stone : between )
            {
                for ( const PlacedTree& trunk : trunks )
                {
                    const float2 offset = stone._candidate._position - trunk._candidate._position;
                    CHECK( std::hypot( offset.x, offset.y ) >= (stone._growth._crownRadius + Config::Vegetation::UNDERGROWTH_TRUNK_CLEARANCE) * 0.9999f );
                }
            }

        }
    }

    TEST_CASE( "The layers of a terrain are placed together, chunk by chunk", "[vegetation][placement][trees][undergrowth]" )
    {
        // The forest's three trees and two kinds of undergrowth on the same ground
        Forest forest{};
        forest._rules.push_back( TreePlacementRule{ ._crownRadius = 1.f, ._sizeMin = 0.4f, ._sizeMax = 1.2f, ._mesh = 3u, ._layer = TreeLayer::UNDERGROWTH } );
        forest._rules.push_back( TreePlacementRule{ ._crownRadius = 3.f, ._sizeMin = 0.6f, ._sizeMax = 1.f, ._mesh = 4u, ._layer = TreeLayer::UNDERGROWTH } );
        // Copied first: EASTL moves the elements to their new storage before it copies the value they are filled with
        const TreeMeshSuitability everywhere = forest._suitability.front();
        forest._suitability.resize( forest._rules.size(), everywhere );
        constexpr std::array<F32, 5> DENSITIES{ 3.f, 2.f, 1.f, 0.4f, 0.3f };
        const TreeLayoutSettings undergrowthLayout{ ._cellSize = 4.f, ._spacing = 0.5f };

        const std::array<F32, MAX_PLACEMENT_TREE_RULES> treeDensities = LayerDensities( forest._rules, DENSITIES, TreeLayer::TREES );
        const std::array<F32, MAX_PLACEMENT_TREE_RULES> undergrowthDensities = LayerDensities( forest._rules, DENSITIES, TreeLayer::UNDERGROWTH );
        const auto place = [&]( const float2 min, const float2 max )
        {
            const auto growTreeAt = [&]( const TreeCandidate& candidate )
            {
                return GrowTree( forest._rules, forest._suitability, treeDensities, candidate, TreeSite{ ._uv = GroundUV( candidate._position ) } );
            };
            const auto growUndergrowthAt = [&]( const TreeCandidate& candidate )
            {
                return GrowUndergrowth( forest._rules, forest._suitability, undergrowthDensities, candidate, GroundUV( candidate._position ) );
            };
            return PlaceTreeLayers( forest._rules,       //rules
                                    forest._layout,      //treeLayout
                                    undergrowthLayout,   //undergrowthLayout
                                    SEED,                //terrainSeed
                                    min,                 //regionMin
                                    max,                 //regionMax
                                    growTreeAt,          //growTreeAt
                                    growUndergrowthAt ); //growUndergrowthAt
        };
        const vector<PlacedTree> whole = place( WHOLE_MIN, WHOLE_MAX );
        const auto ofLayer = [&forest]( vector<PlacedTree> placed, const TreeLayer layer )
        {
            erase_if( placed, [&forest, layer]( const PlacedTree& tree ) { return forest._rules[tree._growth._mesh]._layer != layer; } );
            return placed;
        };
        const vector<PlacedTree> trees = ofLayer( whole, TreeLayer::TREES );
        const vector<PlacedTree> between = ofLayer( whole, TreeLayer::UNDERGROWTH );
        REQUIRE( trees.size() > 100u );
        REQUIRE( between.size() > 100u );

        // The trees are the ones the terrain grows without any undergrowth
        CHECK( Keys( trees ) == Keys( Forest{}.place( WHOLE_MIN, WHOLE_MAX ) ) );

        size_t touching = 0u;
        for ( const PlacedTree& stone : between )
        {
            touching += UndergrowthMeetsTrunk( trees, forest._layout._cellSize, stone._candidate._position, UndergrowthTrunkDistance( undergrowthLayout, stone._growth._crownRadius ) ) ? 1u : 0u;
        }
        CHECK( touching == 0u );

        // Chunks lose nothing at a border, place nothing twice and see the trunks on its other side
        const F32 chunkSize = GENERATE( 128.f, 32.f );
        vector<PlacedTree> chunked;
        for ( F32 z = GROUND_MIN; z < GROUND_MIN + GROUND_SIZE; z += chunkSize )
        {
            for ( F32 x = GROUND_MIN; x < GROUND_MIN + GROUND_SIZE; x += chunkSize )
            {
                const vector<PlacedTree> chunk = place( float2{ x, z }, float2{ x + chunkSize, z + chunkSize } );
                CHECK( chunk.size() <= TreeLatticeCapacity( chunkSize, forest._layout._cellSize ) + TreeLatticeCapacity( chunkSize, undergrowthLayout._cellSize ) );
                chunked.insert( chunked.end(), chunk.begin(), chunk.end() );
            }
        }
        CHECK( Keys( chunked ) == Keys( whole ) );
    }

    TEST_CASE( "Undergrowth turns towards the ground's normal by its align", "[vegetation][placement][trees][undergrowth]" )
    {
        // Quaternions are normalised with the fast reciprocal square root
        constexpr F32 TOLERANCE = 1e-3f;
        const float3 normal = Normalized( float3{ 0.5f, 1.f, -0.25f } );
        const auto upOf = []( const quatf& tilt ) { return tilt * WORLD_Y_AXIS; };
        CHECK( upOf( UndergrowthTilt( normal, 0.f ) ).compare( WORLD_Y_AXIS, TOLERANCE ) );
        CHECK( upOf( UndergrowthTilt( normal, 1.f ) ).compare( normal, TOLERANCE ) );
        const float3 half = upOf( UndergrowthTilt( normal, 0.5f ) );
        CHECK( Dot( half, normal ) > Dot( WORLD_Y_AXIS, normal ) );
        CHECK( Dot( half, WORLD_Y_AXIS ) > Dot( normal, WORLD_Y_AXIS ) );
        CHECK( upOf( UndergrowthTilt( WORLD_Y_AXIS, 1.f ) ).compare( WORLD_Y_AXIS, TOLERANCE ) );
    }

    TEST_CASE( "A tree mesh is drawn no further than its own distance, except into the world AO bake", "[vegetation][trees][undergrowth]" )
    {
        const RenderStagePass display{ RenderStage::DISPLAY, RenderPassType::MAIN_PASS };
        CHECK( VegetationTreeMeshDistance( display, 500.f, 0.f ) == 500.f );
        CHECK( VegetationTreeMeshDistance( display, 500.f, 120.f ) == 120.f );
        CHECK( VegetationTreeMeshDistance( display, 90.f, 120.f ) == 90.f );
        CHECK( VegetationTreeMeshDistance( display, 0.f, 120.f ) == 0.f );
        CHECK( VegetationTreeMeshDistance( ShadowMap::WorldAOStagePass(), 500.f, 120.f ) == 500.f );
    }

    TEST_CASE( "Tree rules find their meshes past a gap in the mesh numbers", "[terrain][vegetation][placement][trees]" )
    {
        TerrainDescriptor descriptor;
        Init( descriptor, "TreeRuleMeshNumbers" );
        AddVariable( descriptor, "treeMesh1", "oak.glb" );
        AddVariable( descriptor, "treeMesh3", "birch.glb" );
        const vector<U8> numbers = TreeMeshNumbers( descriptor );
        REQUIRE( numbers.size() == 2u );
        CHECK( numbers[0] == 0u );
        CHECK( numbers[1] == 2u );

        VegetationPlacementRules rules{};
        for ( const U8 number : { U8{ 2u }, U8{ 1u }, U8{ 0u } } )
        {
            rules._trees.push_back( TreePlacementRule{ ._crownRadius = to_F32( number ) + 1.f, ._mesh = number } );
        }
        AssignTreeRules( rules, numbers, "Tests" );
        CHECK( rules._trees.size() == 2u );
        const TreePlacementRules byMesh = TreeRulesByMesh( rules, numbers.size() );
        REQUIRE( byMesh.size() == 2u );
        CHECK( byMesh[0]._crownRadius == 1.f );
        CHECK( byMesh[1]._crownRadius == 3.f );
    }

    TEST_CASE( "Tree rules read their settings and drop what they cannot use", "[terrain][vegetation][placement][trees][serialization]" )
    {
        const auto readRules = []( const char* placement )
        {
            XML::Document document{};
            REQUIRE( document.parse( placement, XML::Whitespace::TRIM, "trees" ) );
            return ReadVegetationPlacementRules( document.root().child( "vegetation" ), "trees.xml" );
        };

        SECTION( "Present values replace the defaults" )
        {
            const VegetationPlacementRules rules = readRules( R"(<vegetation><placement>
    <trees cellSize="7.5" spacing="0.4"/>
    <forest habitatPush="9">forest.png</forest>
    <treeRule mesh="2" crownRadius="6" clump="0.7" clumpSize="45" sizeMin="0.6" sizeMax="1.1">
        <habitat field="slope" fullTo="14" zeroAbove="26"/>
        <habitat field="edge" zeroBelow="-8" fullFrom="4"/>
        <size field="edge" zeroBelow="0" fullFrom="14"/>
    </treeRule>
</placement></vegetation>)" );
            CHECK( rules._treeLayout == TreeLayoutSettings{ ._cellSize = 7.5f, ._spacing = 0.4f } );
            CHECK( rules._forest._habitatPush == 9.f );
            REQUIRE( rules._trees.size() == 1u );
            const TreePlacementRule& rule = rules._trees[0];
            CHECK( rule._mesh == 1u );
            CHECK( rule._clump == 0.7f );
            CHECK( rule._clumpSize == 45.f );
            CHECK( rule._sizeMin == 0.6f );
            CHECK( rule._sizeMax == 1.1f );
            REQUIRE( rule._habitat.size() == 2u );
            CHECK( rule._habitat[1]._field == PlacementField::EDGE );
            CHECK( rule._size.size() == 1u );
            CHECK( rules.treeFields() == (PlacementFieldBit( PlacementField::SLOPE ) | PlacementFieldBit( PlacementField::EDGE )) );
        }

        SECTION( "Values out of range are clamped, and the largest size never falls under the smallest" )
        {
            const VegetationPlacementRules rules = readRules( R"(<vegetation><placement>
    <trees cellSize="0.1" spacing="90"/>
    <treeRule mesh="1" clump="4" clumpSize="0" sizeMin="1.1" sizeMax="0.5"/>
    <treeRule mesh="2" sizeMin="0" sizeMax="7"/>
</placement></vegetation>)" );
            CHECK( rules._treeLayout == TreeLayoutSettings{ ._cellSize = TreeLayoutSettings::MIN_CELL_SIZE, ._spacing = TreeLayoutSettings::MAX_SPACING } );
            REQUIRE( rules._trees.size() == 2u );
            CHECK( rules._trees[0]._clump == 1.f );
            CHECK( rules._trees[0]._clumpSize == TreePlacementRule::MIN_CLUMP_SIZE );
            CHECK( rules._trees[0]._sizeMin == 1.1f );
            CHECK( rules._trees[0]._sizeMax == 1.1f );
            CHECK( rules._trees[1]._sizeMin == TreePlacementRule::MIN_SIZE );
            CHECK( rules._trees[1]._sizeMax == Config::Vegetation::TREE_MAX_SIZE );
        }

        SECTION( "Undergrowth has a layout, an align, a sink and a water depth of its own and shades nothing" )
        {
            const VegetationPlacementRules rules = readRules( R"(<vegetation><placement>
    <undergrowth cellSize="5" spacing="0.8"/>
    <treeRule mesh="1" align="1" sink="1" waterDepth="1"/>
    <treeRule mesh="2" layer="undergrowth" crownRadius="2" align="0.6" sink="0.3" waterDepth="0.4"/>
    <treeRule mesh="3" layer="rocks"/>
    <grass><density field="canopy" zeroAbove="0.5"/></grass>
</placement></vegetation>)" );
            CHECK( rules._undergrowthLayout == TreeLayoutSettings{ ._cellSize = 5.f, ._spacing = 0.8f, ._leastDistance = Config::Vegetation::UNDERGROWTH_MIN_SPACING } );
            CHECK( rules._treeLayout == TreeLayoutSettings{} );
            CHECK( rules.growsUndergrowth() );
            REQUIRE( rules._trees.size() == 3u );
            // Trees stand upright on the ground
            CHECK( rules._trees[0]._align == 0.f );
            CHECK( rules._trees[0]._sink == 0.f );
            CHECK( rules._trees[0]._waterDepth == 0.f );
            CHECK( rules.layer( 1u ) == TreeLayer::UNDERGROWTH );
            CHECK( rules._trees[1]._align == 0.6f );
            CHECK( rules._trees[1]._sink == 0.3f );
            CHECK( rules._trees[1]._waterDepth == 0.4f );
            // An unknown layer and a mesh without a rule are trees
            CHECK( rules.layer( 2u ) == TreeLayer::TREES );
            CHECK( rules.layer( 7u ) == TreeLayer::TREES );
            CHECK( rules.crownRadius( 1u ) == 0.f );
            CHECK( rules._grass._density.empty() );
        }

        SECTION( "A tree cannot answer to the canopy, nor to a forest the terrain does not have" )
        {
            const VegetationPlacementRules rules = readRules( R"(<vegetation><placement>
    <treeRule mesh="1" crownRadius="6">
        <habitat field="canopy" zeroAbove="0.5"/>
        <habitat field="edge" zeroBelow="0"/>
        <habitat field="shade" zeroAbove="0.5"/>
        <size field="height" fullTo="40"/>
    </treeRule>
</placement></vegetation>)" );
            REQUIRE( rules._trees.size() == 1u );
            CHECK( rules._trees[0]._habitat.empty() );
            CHECK( rules._trees[0]._size.size() == 1u );
        }
    }

    TEST_CASE( "Tree rules rename the caches of the trees and of the grass that follows them", "[vegetation][placement][trees]" )
    {
        VegetationPlacementRules base{};
        base._enabled = true;
        base._forest._enabled = true;
        base._forest._file = "forest.png";
        base._fields._hasWater = true;
        base._trees.push_back( TreePlacementRule{ ._crownRadius = 5.f, ._clump = 0.5f, ._mesh = 0u } );
        base._trees[0]._habitat.push_back( PlacementResponse{ ._zeroAbove = 30.f, ._field = PlacementField::SLOPE } );
        const auto renames = [&base]( const auto& change )
        {
            VegetationPlacementRules other = base;
            change( other );
            return HashTreePlacementRules( other, 0u ) != HashTreePlacementRules( base, 0u );
        };
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._treeLayout._cellSize = 9.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._treeLayout._spacing = 0.9f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._smoothing = 30.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._forest._habitatPush = 3.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._mesh = 1u; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._crownRadius = 6.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._sizeMin = 0.2f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._sizeMax = 0.9f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._clump = 0.6f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._clumpSize = 20.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._habitat[0]._zeroAbove = 20.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { std::swap( rules._trees[0]._habitat, rules._trees[0]._size ); } ) );
        // Only undergrowth reads its layout, how it lies and how deep
        CHECK_FALSE( renames( []( VegetationPlacementRules& rules ) { rules._undergrowthLayout._cellSize = 9.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[0]._layer = TreeLayer::UNDERGROWTH; } ) );
        base._trees.push_back( TreePlacementRule{ ._mesh = 1u, ._layer = TreeLayer::UNDERGROWTH } );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._undergrowthLayout._cellSize = 9.f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._undergrowthLayout._spacing = 0.3f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[1]._align = 0.5f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[1]._sink = 0.5f; } ) );
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._trees[1]._waterDepth = 0.5f; } ) );
        base._trees.pop_back();
        // Only wetness reads how far the water wets the ground
        CHECK_FALSE( renames( []( VegetationPlacementRules& rules ) { rules._fields._waterReach = 9.f; } ) );
        base._trees[0]._habitat[0]._field = PlacementField::WETNESS;
        CHECK( renames( []( VegetationPlacementRules& rules ) { rules._fields._waterReach = 9.f; } ) );

        SECTION( "Grass under the trees' canopy keeps its caches when only the undergrowth changes" )
        {
            base._grass._density.push_back( PlacementResponse{ ._zeroAbove = 0.5f, ._field = PlacementField::CANOPY } );
            const U64 bare = HashGrassPlacementRules( base, 0u );
            base._trees.push_back( TreePlacementRule{ ._crownRadius = 1.f, ._sink = 0.2f, ._mesh = 1u, ._layer = TreeLayer::UNDERGROWTH } );
            base._trees[1]._habitat.push_back( PlacementResponse{ ._zeroBelow = 0.1f, ._field = PlacementField::ROCK } );
            CHECK( HashGrassPlacementRules( base, 0u ) == bare );
            base._trees[1]._crownRadius = 3.f;
            base._trees[1]._sink = 0.4f;
            base._trees[1]._align = 0.5f;
            base._undergrowthLayout._cellSize = 9.f;
            CHECK( HashGrassPlacementRules( base, 0u ) == bare );
            base._trees[0]._crownRadius = 7.f;
            CHECK( HashGrassPlacementRules( base, 0u ) != bare );
        }

        SECTION( "Grass that answers to the forest's edge follows the tree rules once they move it" )
        {
            base._grass._density.push_back( PlacementResponse{ ._zeroAbove = 20.f, ._field = PlacementField::EDGE } );
            const auto grassFollows = [&base]
            {
                VegetationPlacementRules other = base;
                other._trees[0]._habitat[0]._zeroAbove = 20.f;
                return HashGrassPlacementRules( other, 0u ) != HashGrassPlacementRules( base, 0u );
            };
            CHECK_FALSE( base.grassFollowsTrees() );
            CHECK_FALSE( grassFollows() );
            base._forest._habitatPush = 5.f;
            CHECK( base.grassFollowsTrees() );
            CHECK( grassFollows() );
        }

        SECTION( "Tall grass that alone answers to the forest's edge follows the tree rules as well" )
        {
            base._forest._habitatPush = 5.f;
            CHECK_FALSE( base.grassFollowsTrees() );
            base._grass._blades.push_back( PlacementResponse{ ._zeroAbove = 20.f, ._field = PlacementField::EDGE } );
            CHECK( (base.grassFields() & PlacementFieldBit( PlacementField::EDGE )) != 0u );
            CHECK( base.grassFollowsTrees() );
        }
    }

} //namespace Divide
