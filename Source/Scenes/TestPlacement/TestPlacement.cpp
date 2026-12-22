// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TestPlacement.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Console.h"
#include "Core/Headers/PlatformContext.h"

#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Vegetation/Headers/VegetationCensus.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{

namespace
{
    /// How often the scene looks for its terrain until the terrain has loaded
    constexpr U64 g_pollIntervalUS = 250'000u;

    /// A rectangle of ground, in metres from the terrain's centre. Every region below keeps at least 4 m inside the
    /// case it reads, which is one census cell of this terrain, so a cell that straddles a case's edge is never read.
    struct Ground
    {
        float2 _min;
        float2 _max;
    };

    const Ground g_meadow{ { -112.f, 24.f }, { -16.f, 48.f } };
    const Ground g_forest{ { 72.f, 16.f }, { 116.f, 48.f } };
    const Ground g_clearing{ { 20.f, 88.f }, { 40.f, 108.f } };
    const Ground g_road{ { -124.f, 60.f }, { 124.f, 64.f } };
    const Ground g_roadside{ { -112.f, 72.f }, { -16.f, 76.f } };
    const Ground g_pad{ { -92.f, 84.f }, { -68.f, 108.f } };
    const Ground g_outcrop{ { -44.f, 84.f }, { -36.f, 108.f } };
    const Ground g_shelf{ { -28.f, 84.f }, { -12.f, 108.f } };
    const Ground g_cuttingSouth{ { 56.f, 16.f }, { 60.f, 52.f } };
    const Ground g_cuttingNorth{ { 56.f, 72.f }, { 60.f, 120.f } };
    const Ground g_bareFloor{ { 88.f, 84.f }, { 112.f, 108.f } };
    const Ground g_lake{ { -84.f, -84.f }, { -44.f, -44.f } };
    const Ground g_shoreWood{ { -96.f, -20.f }, { -32.f, -8.f } };
    /// The strip of that wood nearest the water, wetter than the oak's habitat allows
    const Ground g_wetShore{ { -96.f, -32.f }, { -32.f, -24.f } };
    /// At least 24 m inside the painted forest, past the reach of the birch's habitat
    const Ground g_forestHeart{ { 72.f, 36.f }, { 100.f, 100.f } };

    /// The ramps stand side by side along z, steepest first. The grass density rule is full to 26 degrees and gone
    /// above 44, so the first ramp is bare, the next two thin out and the last two are full.
    constexpr size_t g_rampCount = 5u;
    constexpr F32 g_rampFirstZ = -124.f;
    constexpr F32 g_rampWidth = 24.f;
    constexpr std::array<F32, g_rampCount> g_rampDegrees{ 50.f, 40.f, 34.f, 26.f, 10.f };
    [[nodiscard]] Ground RampGround( const size_t ramp ) noexcept
    {
        const F32 z = g_rampFirstZ + g_rampWidth * to_F32( ramp );
        return Ground{ { 36.f, z + 4.f }, { 52.f, z + g_rampWidth - 4.f } };
    }

    /// The terrain's tree meshes and billboard layers, as census slot masks. The descriptor names four grass
    /// billboards, so its clutter cards take the layers after them.
    constexpr U32 g_oak = 1u << 0u;
    constexpr U32 g_birch = 1u << 1u;
    constexpr U32 g_meadowFlowers = 1u << 4u;
    constexpr U32 g_forestFloor = (1u << 6u) | (1u << 7u);

    /// Shares the counters are held to. Each sits well clear of what the rules give, so a change of pattern or seed
    /// does not trip a case and a rule that stops working does.
    constexpr F32 g_fullShare = 0.8f;
    constexpr F32 g_sharpEdgeShare = 0.6f;
    constexpr F32 g_shadedShare = 0.85f;
    constexpr F32 g_thinnedShare = 0.3f;
    constexpr F32 g_thinnedShareMax = 0.7f;
    constexpr F32 g_gapShare = 0.2f;
    constexpr F32 g_floorCardShare = 0.15f;
    constexpr F32 g_strayCardShare = 0.01f;
    constexpr U32 g_fewTrees = 5u;

    /// Reads a terrain's census by ground in metres
    class PlacementCounters
    {
      public:
        PlacementCounters( const VegetationCensus& census, const BoundingBox& terrainBounds ) noexcept
            : _census( census )
            , _size( terrainBounds._max.x - terrainBounds._min.x, terrainBounds._max.z - terrainBounds._min.z )
        {
        }

        [[nodiscard]] U32 trees( const Ground& ground, const U32 meshes = VegetationCensus::EVERY_SLOT ) const noexcept
        {
            return _census.count( VegetationPlacementKind::TREES, meshes, fraction( ground._min ), fraction( ground._max ) );
        }
        [[nodiscard]] U32 grass( const Ground& ground, const U32 layers = VegetationCensus::EVERY_SLOT ) const noexcept
        {
            return _census.count( VegetationPlacementKind::GRASS, layers, fraction( ground._min ), fraction( ground._max ) );
        }
        /// Grass clumps to the square metre of level ground
        [[nodiscard]] F32 grassDensity( const Ground& ground ) const noexcept
        {
            const U32 cells = _census.cellCount( fraction( ground._min ), fraction( ground._max ) );
            const F32 cellArea = _size.x * _size.y / to_F32( SQUARED( to_U32( VegetationCensus::SIZE ) ) );
            return cells == 0u ? 0.f : to_F32( grass( ground ) ) / (to_F32( cells ) * cellArea);
        }
        /// The share of a region's grass clumps that drew one of the layers
        [[nodiscard]] F32 grassShare( const Ground& ground, const U32 layers ) const noexcept
        {
            const U32 all = grass( ground );
            return all == 0u ? 0.f : to_F32( grass( ground, layers ) ) / to_F32( all );
        }

      private:
        [[nodiscard]] float2 fraction( const float2 metres ) const noexcept
        {
            return float2{ 0.5f + metres.x / _size.x, 0.5f + metres.y / _size.y };
        }

        const VegetationCensus& _census;
        float2 _size;
    };

    /// Logs what a case measured, as an error when placement got the case wrong
    void Expect( const bool met, U32& failuresInOut, const char* expectation, const string& measured )
    {
        if ( met )
        {
            Console::printfn( "TestPlacement: {} [ {} ]", expectation, measured.c_str() );
        }
        else
        {
            ++failuresInOut;
            Console::errorfn( "TestPlacement: FAILED: {} [ {} ]", expectation, measured.c_str() );
        }
    }

    void ReportPlacement( const VegetationCensus& census, const BoundingBox& terrainBounds )
    {
        const PlacementCounters counters( census, terrainBounds );
        U32 failures = 0u;

        const F32 open = counters.grassDensity( g_meadow );
        Console::printfn( "TestPlacement: {} trees ({} oak, {} birch) and {} grass clumps, {:.2f} clumps per square metre of open meadow",
                          census.total( VegetationPlacementKind::TREES ),
                          census.total( VegetationPlacementKind::TREES, g_oak ),
                          census.total( VegetationPlacementKind::TREES, g_birch ),
                          census.total( VegetationPlacementKind::GRASS ),
                          open );
        Expect( open > 0.f, failures, "grass grows in the open meadow", Util::StringFormat( "{:.2f} clumps per square metre", open ) );

        // Forest mask: the tree map asks for trees everywhere, so only the mask keeps the meadow and the clearing open
        Expect( counters.trees( g_forest ) >= g_fewTrees, failures, "trees stand in the painted forest",
                Util::StringFormat( "{} trees", counters.trees( g_forest ) ) );
        Expect( counters.trees( g_meadow ) == 0u, failures, "no tree stands in the meadow the forest mask leaves out",
                Util::StringFormat( "{} trees", counters.trees( g_meadow ) ) );
        Expect( counters.trees( g_clearing ) == 0u, failures, "no tree stands in the painted clearing",
                Util::StringFormat( "{} trees", counters.trees( g_clearing ) ) );
        Expect( census.total( VegetationPlacementKind::TREES, g_oak ) > census.total( VegetationPlacementKind::TREES, g_birch ) &&
                    census.total( VegetationPlacementKind::TREES, g_birch ) > 0u,
                failures, "both tree meshes grow and the oak leads the mix",
                Util::StringFormat( "{} oak, {} birch", census.total( VegetationPlacementKind::TREES, g_oak ), census.total( VegetationPlacementKind::TREES, g_birch ) ) );

        // Exclusion: a terrain blend layer, an authored mask, and masks that exclude only trees or only grass
        Expect( counters.grass( g_road ) == 0u && counters.trees( g_road ) == 0u, failures, "nothing grows on the road's blend layer",
                Util::StringFormat( "{} clumps, {} trees", counters.grass( g_road ), counters.trees( g_road ) ) );
        Expect( counters.grassDensity( g_roadside ) >= open * g_sharpEdgeShare, failures, "the road's exclusion stops at its edge",
                Util::StringFormat( "{:.2f} clumps per square metre beside it", counters.grassDensity( g_roadside ) ) );
        Expect( counters.grass( g_pad ) == 0u && counters.trees( g_pad ) == 0u, failures, "nothing grows on the excluded pad",
                Util::StringFormat( "{} clumps, {} trees", counters.grass( g_pad ), counters.trees( g_pad ) ) );
        const U32 cuttingTrees = counters.trees( g_cuttingSouth ) + counters.trees( g_cuttingNorth );
        const F32 cuttingGrass = std::min( counters.grassDensity( g_cuttingSouth ), counters.grassDensity( g_cuttingNorth ) );
        Expect( cuttingTrees == 0u && cuttingGrass >= open * g_gapShare, failures, "the cutting excludes trees and keeps its grass",
                Util::StringFormat( "{} trees, {:.2f} clumps per square metre", cuttingTrees, cuttingGrass ) );
        Expect( counters.grass( g_bareFloor ) == 0u && counters.trees( g_bareFloor ) > 0u, failures, "the bare floor excludes grass and keeps its trees",
                Util::StringFormat( "{} clumps, {} trees", counters.grass( g_bareFloor ), counters.trees( g_bareFloor ) ) );

        // Rock: its channels add up, and grass thins by its density rule until none is left
        const F32 shelf = counters.grassDensity( g_shelf );
        Expect( counters.grass( g_outcrop ) == 0u && shelf >= open * g_thinnedShare && shelf <= open * g_thinnedShareMax, failures,
                "grass thins on the rocky shelf and leaves the outcrop bare",
                Util::StringFormat( "{:.2f} clumps per square metre on the shelf, {} clumps on the outcrop", shelf, counters.grass( g_outcrop ) ) );

        // Water: nothing below the declared level, and the wood painted across the shore stops at it
        Expect( counters.grass( g_lake ) == 0u && counters.trees( g_lake ) == 0u, failures, "nothing grows below the water level",
                Util::StringFormat( "{} clumps, {} trees", counters.grass( g_lake ), counters.trees( g_lake ) ) );
        Expect( counters.trees( g_shoreWood ) > 0u, failures, "the shore wood keeps its trees above the water",
                Util::StringFormat( "{} trees", counters.trees( g_shoreWood ) ) );

        // Tree rules: the birch lives by the forest's edge and the oak off wet ground
        Expect( counters.trees( g_forestHeart, g_birch ) == 0u && counters.trees( g_forestHeart, g_oak ) >= g_fewTrees, failures,
                "only the oak grows at the heart of the forest",
                Util::StringFormat( "{} oak, {} birch", counters.trees( g_forestHeart, g_oak ), counters.trees( g_forestHeart, g_birch ) ) );
        Expect( counters.trees( g_wetShore, g_oak ) == 0u && counters.trees( g_wetShore, g_birch ) >= g_fewTrees, failures,
                "only the birch grows along the wet shore",
                Util::StringFormat( "{} oak, {} birch", counters.trees( g_wetShore, g_oak ), counters.trees( g_wetShore, g_birch ) ) );

        // Forest floor: grass thins under the crowns and the floor cards take over from the meadow's
        Expect( counters.grassDensity( g_forest ) < open * g_shadedShare, failures, "grass thins under the canopy",
                Util::StringFormat( "{:.2f} clumps per square metre", counters.grassDensity( g_forest ) ) );
        Expect( counters.grassShare( g_forest, g_forestFloor ) >= g_floorCardShare && counters.grassShare( g_meadow, g_forestFloor ) <= g_strayCardShare,
                failures, "forest floor cards grow under the canopy and not in the open",
                Util::StringFormat( "{:.1f}% of the forest's clumps, {:.1f}% of the meadow's",
                                    counters.grassShare( g_forest, g_forestFloor ) * 100.f, counters.grassShare( g_meadow, g_forestFloor ) * 100.f ) );
        Expect( counters.grassShare( g_meadow, g_meadowFlowers ) > counters.grassShare( g_forest, g_meadowFlowers ), failures,
                "meadow flowers favour the open",
                Util::StringFormat( "{:.1f}% of the meadow's clumps, {:.1f}% of the forest's",
                                    counters.grassShare( g_meadow, g_meadowFlowers ) * 100.f, counters.grassShare( g_forest, g_meadowFlowers ) * 100.f ) );
        Expect( counters.grassDensity( g_clearing ) >= open * g_sharpEdgeShare, failures, "grass fills the painted clearing",
                Util::StringFormat( "{:.2f} clumps per square metre", counters.grassDensity( g_clearing ) ) );

        // Slope: the density rule's trapezoid, read down the ramps from steepest to gentlest
        std::array<F32, g_rampCount> ramps{};
        string rampReport;
        for ( size_t i = 0u; i < g_rampCount; ++i )
        {
            ramps[i] = counters.grassDensity( RampGround( i ) );
            rampReport.append( Util::StringFormat( "{}{:.0f} degrees {:.2f}", i == 0u ? "" : ", ", g_rampDegrees[i], ramps[i] ) );
        }
        Expect( ramps[0] == 0.f && ramps[1] < ramps[2] && ramps[2] < ramps[3] * g_fullShare && ramps[3] >= ramps[4] * g_fullShare && ramps[4] >= open * g_fullShare,
                failures, "grass thins with slope as its density rule says", rampReport + " clumps per square metre" );

        if ( failures == 0u )
        {
            Console::printfn( "TestPlacement: every placement case holds" );
        }
    }
}

TestPlacement::TestPlacement(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
}

TestPlacement::~TestPlacement() = default;

bool TestPlacement::unload()
{
    _reported = false;
    _nextPollUS = 0u;
    return Scene::unload();
}

void TestPlacement::updateSceneStateInternal(const U64 deltaTimeUS)
{
    Scene::updateSceneStateInternal(deltaTimeUS);

    if (_reported || getState() != ResourceState::RES_LOADED || !loadComplete())
    {
        return;
    }

    // The terrain places its vegetation as it loads, off this thread: look for it at a low rate until it has
    const U64 now = sceneRuntimeUS();
    if (now < _nextPollUS)
    {
        return;
    }
    _nextPollUS = now + g_pollIntervalUS;

    const vector<SceneGraphNode*>& terrains = sceneGraph()->getNodesByType(SceneNodeType::TYPE_TERRAIN);
    if (terrains.empty())
    {
        return;
    }
    const Terrain& terrain = terrains.front()->getNode<Terrain>();
    if (terrain.getState() != ResourceState::RES_LOADED)
    {
        return;
    }
    _reported = true;

    const auto& filter = _context.config().debug.renderFilter;
    const std::shared_ptr<const VegetationCensus> census = terrain.vegetationCensus();
    if (!filter.treeInstances || !filter.grassInstances)
    {
        Console::warnfn("TestPlacement: trees or grass are filtered out, so the placement cases were not checked");
        return;
    }
    if (census == nullptr)
    {
        // A fixture that placed nothing fails every case: say so where a smoke run looks
        Console::errorfn("TestPlacement: the terrain kept no vegetation census, so no placement case could be checked");
        return;
    }
    ReportPlacement(*census, terrain.getBounds());
}

} // namespace Divide
