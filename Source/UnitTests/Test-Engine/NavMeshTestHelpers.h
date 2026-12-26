// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_UNIT_TESTS_NAV_MESH_TEST_HELPERS_H_
#define DVD_UNIT_TESTS_NAV_MESH_TEST_HELPERS_H_

#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"

#include <recastnavigation/DetourNavMeshBuilder.h>

namespace Divide::UnitTests
{
    inline constexpr F32 TEST_AGENT_RADIUS = 0.32f;
    inline constexpr F32 TEST_AGENT_HEIGHT = 1.8f;

    /// A flat navigation mesh of square polygons at height 0, without a scene. It spans cells x cells squares from the origin
    /// corner towards +x and +z. isOpen( column, row ) says which squares exist.
    template<typename IsOpen>
    [[nodiscard]] AI::Navigation::NavMeshSnapshotPtr MakeGridNavMesh( const float2 origin, const F32 cellMetres, const U16 cells, IsOpen&& isOpen )
    {
        static constexpr U16 NONE = 0xFFFFu;
        constexpr I32 CORNERS = 4;
        // Vertices are stored in whole steps
        constexpr U16 STEPS_PER_CELL = 4u;

        const U32 verticesPerSide = cells + 1u;
        vector<U16> vertices;
        vertices.reserve( to_size( verticesPerSide ) * verticesPerSide * 3u );
        for ( U32 row = 0u; row < verticesPerSide; ++row )
        {
            for ( U32 column = 0u; column < verticesPerSide; ++column )
            {
                vertices.push_back( to_U16( column * STEPS_PER_CELL ) );
                vertices.push_back( 0u );
                vertices.push_back( to_U16( row * STEPS_PER_CELL ) );
            }
        }

        vector<U16> polyOfCell( to_size( cells ) * cells, NONE );
        U16 polyCount = 0u;
        for ( size_t i = 0u; i < polyOfCell.size(); ++i )
        {
            if ( isOpen( to_U16( i % cells ), to_U16( i / cells ) ) )
            {
                polyOfCell[i] = polyCount++;
            }
        }
        const auto polyAt = [&polyOfCell, cells]( const I32 column, const I32 row )
        {
            const bool inside = column >= 0 && row >= 0 && column < cells && row < cells;
            return inside ? polyOfCell[to_size( column ) + to_size( row ) * cells] : NONE;
        };

        vector<U16> polys;
        polys.reserve( to_size( polyCount ) * CORNERS * 2u );
        for ( I32 row = 0; row < cells; ++row )
        {
            for ( I32 column = 0; column < cells; ++column )
            {
                if ( polyAt( column, row ) == NONE )
                {
                    continue;
                }
                const U32 corner = to_U32( column ) + to_U32( row ) * verticesPerSide;
                for ( const U32 vertex : { corner, corner + verticesPerSide, corner + verticesPerSide + 1u, corner + 1u } )
                {
                    polys.push_back( to_U16( vertex ) );
                }
                // Across the edge that starts at each of those vertices
                polys.push_back( polyAt( column - 1, row ) );
                polys.push_back( polyAt( column, row + 1 ) );
                polys.push_back( polyAt( column + 1, row ) );
                polys.push_back( polyAt( column, row - 1 ) );
            }
        }
        vector<U16> flags( polyCount, to_U16( AI::Navigation::SamplePolyFlags::SAMPLE_POLYFLAGS_WALK ) );
        vector<U8> areas( polyCount, to_U8( AI::Navigation::SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) );

        dtNavMeshCreateParams params{};
        params.verts          = vertices.data();
        params.vertCount      = to_I32( vertices.size() / 3u );
        params.polys          = polys.data();
        params.polyFlags      = flags.data();
        params.polyAreas      = areas.data();
        params.polyCount      = polyCount;
        params.nvp            = CORNERS;
        params.walkableHeight = TEST_AGENT_HEIGHT;
        params.walkableRadius = TEST_AGENT_RADIUS;
        params.walkableClimb  = 0.4f;
        params.cs             = cellMetres / STEPS_PER_CELL;
        params.ch             = 0.1f;
        params.buildBvTree    = true;
        params.bmin[0]        = origin.x;
        params.bmin[2]        = origin.y;
        params.bmax[0]        = origin.x + cellMetres * cells;
        params.bmax[1]        = 1.f;
        params.bmax[2]        = origin.y + cellMetres * cells;

        const auto snapshot = std::make_shared<AI::Navigation::NavMeshSnapshot>();
        U8* data = nullptr;
        I32 dataSize = 0;
        REQUIRE( dtCreateNavMeshData( &params, &data, &dataSize ) );
        snapshot->_navMesh = dtAllocNavMesh();
        REQUIRE( dtStatusSucceed( snapshot->_navMesh->init( data, dataSize, DT_TILE_FREE_DATA ) ) );
        snapshot->_navQuery = dtAllocNavMeshQuery();
        REQUIRE( dtStatusSucceed( snapshot->_navQuery->init( snapshot->_navMesh, 2048 ) ) );
        snapshot->_extents.set( 2.f, 4.f, 2.f );
        return snapshot;
    }

    /// Gives these flags to the squares of a grid mesh whose centre ( x, z ) is in the area
    template<typename IsInArea>
    void SetGridFlags( const AI::Navigation::NavMeshSnapshot& snapshot, const AI::Navigation::SamplePolyFlags flags, IsInArea&& isInArea )
    {
        const dtNavMesh& mesh  = *snapshot._navMesh;
        const dtMeshTile& tile = *mesh.getTile( 0 );
        for ( I32 i = 0; i < tile.header->polyCount; ++i )
        {
            const dtPoly& poly = tile.polys[i];
            float2 centre{ 0.f };
            for ( U8 corner = 0u; corner < poly.vertCount; ++corner )
            {
                const F32* vertex = &tile.verts[poly.verts[corner] * 3u];
                centre += float2{ vertex[0], vertex[2] } / to_F32( poly.vertCount );
            }
            if ( isInArea( centre ) )
            {
                REQUIRE( dtStatusSucceed( snapshot._navMesh->setPolyFlags( mesh.getPolyRefBase( &tile ) | to_U32( i ), to_U16( flags ) ) ) );
            }
        }
    }
} // namespace Divide::UnitTests

#endif // DVD_UNIT_TESTS_NAV_MESH_TEST_HELPERS_H_
