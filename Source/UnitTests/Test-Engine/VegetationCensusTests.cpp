// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Environment/Vegetation/Headers/VegetationCensus.h"

namespace Divide
{
    namespace
    {
        constexpr F32 CELL = 1.f / VegetationCensus::SIZE;

        /// A point inside the cell at a column and row, off its centre
        [[nodiscard]] float2 InCell( const U16 column, const U16 row ) noexcept
        {
            return float2{ (to_F32( column ) + 0.25f) * CELL, (to_F32( row ) + 0.75f) * CELL };
        }

        /// Bounds that hold the centres of the cells from one column and row to another, both included
        struct Bounds
        {
            float2 _min;
            float2 _max;
        };
        [[nodiscard]] Bounds Cells( const U16 firstColumn, const U16 firstRow, const U16 lastColumn, const U16 lastRow ) noexcept
        {
            return Bounds{ float2{ to_F32( firstColumn ) * CELL, to_F32( firstRow ) * CELL },
                           float2{ to_F32( lastColumn + 1u ) * CELL, to_F32( lastRow + 1u ) * CELL } };
        }
    }

    TEST_CASE( "A vegetation census counts each instance in the cell it stands in", "[vegetation][placement][census]" )
    {
        VegetationCensus census( 2u, 3u );
        census.add( VegetationPlacementKind::TREES, 0u, InCell( 3u, 5u ) );
        census.add( VegetationPlacementKind::TREES, 0u, InCell( 3u, 5u ) );
        census.add( VegetationPlacementKind::TREES, 0u, InCell( 4u, 5u ) );
        census.add( VegetationPlacementKind::GRASS, 2u, InCell( 3u, 5u ) );

        const Bounds cell = Cells( 3u, 5u, 3u, 5u );
        CHECK( census.count( VegetationPlacementKind::TREES, VegetationCensus::EVERY_SLOT, cell._min, cell._max ) == 2u );
        CHECK( census.count( VegetationPlacementKind::GRASS, VegetationCensus::EVERY_SLOT, cell._min, cell._max ) == 1u );

        const Bounds both = Cells( 3u, 5u, 4u, 5u );
        CHECK( census.count( VegetationPlacementKind::TREES, VegetationCensus::EVERY_SLOT, both._min, both._max ) == 3u );

        const Bounds elsewhere = Cells( 5u, 0u, VegetationCensus::SIZE - 1u, VegetationCensus::SIZE - 1u );
        CHECK( census.count( VegetationPlacementKind::TREES, VegetationCensus::EVERY_SLOT, elsewhere._min, elsewhere._max ) == 0u );

        CHECK( census.total( VegetationPlacementKind::TREES ) == 3u );
        CHECK( census.total( VegetationPlacementKind::GRASS ) == 1u );
    }

    TEST_CASE( "A vegetation census reads the slots a mask selects", "[vegetation][placement][census]" )
    {
        VegetationCensus census( 3u, 2u );
        census.add( VegetationPlacementKind::TREES, 0u, InCell( 10u, 10u ) );
        census.add( VegetationPlacementKind::TREES, 2u, InCell( 10u, 10u ) );
        census.add( VegetationPlacementKind::TREES, 2u, InCell( 40u, 20u ) );

        CHECK( census.total( VegetationPlacementKind::TREES, 1u << 0u ) == 1u );
        CHECK( census.total( VegetationPlacementKind::TREES, 1u << 1u ) == 0u );
        CHECK( census.total( VegetationPlacementKind::TREES, 1u << 2u ) == 2u );
        CHECK( census.total( VegetationPlacementKind::TREES, (1u << 0u) | (1u << 2u) ) == 3u );
        CHECK( census.total( VegetationPlacementKind::TREES, 0u ) == 0u );
    }

    TEST_CASE( "A vegetation census reads a cell by its centre", "[vegetation][placement][census]" )
    {
        VegetationCensus census( 1u, 1u );
        census.add( VegetationPlacementKind::GRASS, 0u, InCell( 8u, 8u ) );

        // Bounds that stop short of the cell's centre leave the cell out, wherever in the cell the clump stands
        const float2 min{ 8u * CELL, 8u * CELL };
        CHECK( census.count( VegetationPlacementKind::GRASS, VegetationCensus::EVERY_SLOT, min, min + float2{ CELL * 0.4f } ) == 0u );
        CHECK( census.count( VegetationPlacementKind::GRASS, VegetationCensus::EVERY_SLOT, min, min + float2{ CELL * 0.6f } ) == 1u );

        CHECK( VegetationCensus::cellCount( min, min + float2{ CELL * 0.4f } ) == 0u );
        CHECK( VegetationCensus::cellCount( min, min + float2{ CELL * 0.6f } ) == 1u );
        const Bounds block = Cells( 8u, 8u, 11u, 9u );
        CHECK( VegetationCensus::cellCount( block._min, block._max ) == 8u );
        CHECK( VegetationCensus::cellCount( float2{ 0.f }, float2{ 1.f } ) == to_U32( VegetationCensus::SIZE ) * VegetationCensus::SIZE );
    }

    TEST_CASE( "A vegetation census keeps instances on the terrain's border and drops slots it has no room for", "[vegetation][placement][census]" )
    {
        VegetationCensus census( 1u, 1u );
        census.add( VegetationPlacementKind::TREES, 0u, float2{ 0.f, 0.f } );
        census.add( VegetationPlacementKind::TREES, 0u, float2{ 1.f, 1.f } );
        census.add( VegetationPlacementKind::TREES, 0u, float2{ -0.01f, 1.01f } );
        census.add( VegetationPlacementKind::TREES, 1u, float2{ 0.5f, 0.5f } );
        census.add( VegetationPlacementKind::GRASS, 7u, float2{ 0.5f, 0.5f } );

        CHECK( census.total( VegetationPlacementKind::TREES ) == 3u );
        CHECK( census.total( VegetationPlacementKind::GRASS ) == 0u );
        const Bounds lastCell = Cells( VegetationCensus::SIZE - 1u, VegetationCensus::SIZE - 1u, VegetationCensus::SIZE - 1u, VegetationCensus::SIZE - 1u );
        CHECK( census.count( VegetationPlacementKind::TREES, VegetationCensus::EVERY_SLOT, lastCell._min, lastCell._max ) == 1u );
    }

    TEST_CASE( "A vegetation census cell stops counting at its limit", "[vegetation][placement][census]" )
    {
        VegetationCensus census( 0u, 1u );
        for ( U32 i = 0u; i < to_U32( VegetationCensus::CELL_LIMIT ) + 10u; ++i )
        {
            census.add( VegetationPlacementKind::GRASS, 0u, InCell( 1u, 1u ) );
        }
        CHECK( census.total( VegetationPlacementKind::GRASS ) == VegetationCensus::CELL_LIMIT );
        CHECK( census.slotCount( VegetationPlacementKind::TREES ) == 0u );
        CHECK( census.total( VegetationPlacementKind::TREES ) == 0u );
    }

    TEST_CASE( "An empty vegetation census counts nothing", "[vegetation][placement][census]" )
    {
        VegetationCensus census;
        census.add( VegetationPlacementKind::TREES, 0u, float2{ 0.5f, 0.5f } );
        CHECK( census.total( VegetationPlacementKind::TREES ) == 0u );
        CHECK( census.total( VegetationPlacementKind::GRASS ) == 0u );
    }
}
