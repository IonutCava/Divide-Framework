// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "AI/PathFinding/NavMeshes/Headers/NavMeshConfig.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshConfigParser.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshAtomicFile.h"
#include "Platform/File/Headers/FileManagement.h"

#include <cstdio>
#include <limits>
#include <string>

namespace Divide
{
    namespace
    {
        std::filesystem::path MakeTempDir( const char* name )
        {
            const std::filesystem::path dir = getTemporaryDirectory().fileSystemPath() / name;
            const FileError removeError = removeDirectory( ResourcePath{ dir } );
            DIVIDE_UNUSED( removeError );
            const FileError createError = createDirectory( ResourcePath{ dir } );
            DIVIDE_UNUSED( createError );
            return dir;
        }

        std::string ReadAll( const std::filesystem::path& path )
        {
            std::string result;
            if ( FILE* file = std::fopen( path.string().c_str(), "rb" ) )
            {
                char buffer[64];
                size_t read = 0u;
                while ( (read = std::fread( buffer, 1u, sizeof buffer, file )) > 0u )
                {
                    result.append( buffer, read );
                }
                std::fclose( file );
            }
            return result;
        }

        bool HasTemporaryFile( const std::filesystem::path& target )
        {
            const std::string prefix = target.filename().string() + ".tmp.";
            vector<DirectoryEntry> entries;
            REQUIRE( listDirectory( ResourcePath{ target.parent_path() }, false, entries ) == FileError::NONE );
            for ( const DirectoryEntry& entry : entries )
            {
                if ( entry._path.fileSystemPath().string().starts_with( prefix ) )
                {
                    return true;
                }
            }
            return false;
        }
    }

    TEST_CASE( "NavigationMeshConfig rejects invalid cell dimensions and keeps defaults", "[ai][navmesh]" )
    {
        using AI::NavigationMeshConfig;

        const NavigationMeshConfig defaults{};
        const F32 invalidValues[] = { 0.f,
                                      -1.f,
                                      std::numeric_limits<F32>::quiet_NaN(),
                                      std::numeric_limits<F32>::infinity(),
                                      -std::numeric_limits<F32>::infinity() };

        for ( const F32 value : invalidValues )
        {
            NavigationMeshConfig config{};
            CHECK_FALSE( config.setCellSize( value ) );
            CHECK_FALSE( config.setCellHeight( value ) );
            CHECK( config.getCellSize() == defaults.getCellSize() );
            CHECK( config.getCellHeight() == defaults.getCellHeight() );
            CHECK( config.base_getWalkableHeight() == defaults.base_getWalkableHeight() );
            CHECK( config.base_getWalkableRadius() == defaults.base_getWalkableRadius() );
        }

        NavigationMeshConfig config{};
        CHECK( config.setCellSize( 0.5f ) );
        CHECK( config.setCellHeight( 0.25f ) );
        CHECK( config.getCellSize() == 0.5f );
        CHECK( config.getCellHeight() == 0.25f );
    }

    TEST_CASE( "NavigationMeshConfig parser rejects trailing input and unsafe limits", "[ai][navmesh]" )
    {
        F32 cellSize = 0.f;
        CHECK( AI::NavigationMeshConfigParser::TryParseFloat( "0.25  ", cellSize ) );
        CHECK( cellSize == 0.25f );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseFloat( "0.25oops", cellSize ) );

        I32 tileSize = 0;
        CHECK( AI::NavigationMeshConfigParser::TryParseInt( "48\t", tileSize ) );
        CHECK( tileSize == 48 );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseInt( "48px", tileSize ) );

        I32 size = 0;
        CHECK( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "25.0  ", size ) );
        CHECK( size == 25 );
        CHECK( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "-3", size ) );
        CHECK( size == -3 );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "25.5", size ) );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "25.0px", size ) );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "2147483648.0", size ) );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "nan", size ) );

        AI::NavigationMeshConfig config{};
        const AI::NavigationMeshConfig defaults{};
        config.setRegionMinSize( AI::NavigationMeshConfig::MAX_REGION_SIZE + 1 );
        config.setRegionMergeSize( AI::NavigationMeshConfig::MAX_REGION_SIZE + 1 );
        CHECK( config.getRegionMinSize() == defaults.getRegionMinSize() );
        CHECK( config.getRegionMergeSize() == defaults.getRegionMergeSize() );
        CHECK( config.base_getMinRegionArea() == defaults.base_getMinRegionArea() );
        CHECK( config.base_getMergeRegionArea() == defaults.base_getMergeRegionArea() );

        config.setAgentMaxSlope( 90.f );
        CHECK( config.getAgentMaxSlope() == defaults.getAgentMaxSlope() );
        config.setAgentMaxSlope( 0.f );
        CHECK( config.getAgentMaxSlope() == 0.f );
        config.setAgentMaxSlope( -1.f );
        CHECK( config.getAgentMaxSlope() == 0.f );
        config.setTileSize( 17 );
        CHECK( config.getTileSize() == defaults.getTileSize() );
    }

    TEST_CASE( "Navigation triangle classification retains walkable obstacle tops", "[ai][navmesh]" )
    {
        using namespace AI::Navigation;
        const F32 vertices[] = {
            0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f,
            2.f, 0.f, 0.f, 2.f, 0.f, 1.f, 3.f, 1.f, 0.f
        };
        const I32 triangles[] = { 0, 1, 2, 3, 4, 5 };
        const SamplePolyAreas types[] = { SamplePolyAreas::SAMPLE_AREA_OBSTACLE, SamplePolyAreas::SAMPLE_AREA_OBSTACLE };
        U8 areas[2]{};
        rcContext context;
        MarkNavigationTriangles( &context, 0.f, vertices, 6, triangles, 2, types, areas );
        CHECK( areas[0] == to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) + 1u ) );
        CHECK( areas[1] == RC_NULL_AREA );

        areas[0] = areas[1] = RC_NULL_AREA;
        MarkNavigationTriangles( &context, 60.f, vertices, 6, triangles, 2, types, areas );
        CHECK( areas[0] == to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) + 1u ) );
        CHECK( areas[1] == areas[0] );
    }

    TEST_CASE( "WriteFileAtomically replaces the target only after a complete write", "[ai][navmesh]" )
    {
        const std::filesystem::path dir = MakeTempDir( "divide_navmesh_atomic_write" );
        const std::filesystem::path target = dir / "mesh.nm";

        const auto writeText = []( const char* text )
        {
            return [text]( FILE* file ) { return std::fputs( text, file ) >= 0; };
        };

        REQUIRE( AI::Navigation::WriteFileAtomically( ResourcePath{ target }, writeText( "first" ) ) );
        CHECK( ReadAll( target ) == "first" );

        // A failing writer must preserve the previous contents and leave no temporary file behind
        CHECK_FALSE( AI::Navigation::WriteFileAtomically( ResourcePath{ target }, []( FILE* file )
        {
            std::fputs( "partial", file );
            return false;
        } ) );
        CHECK( ReadAll( target ) == "first" );

        CHECK_FALSE( HasTemporaryFile( target ) );

        REQUIRE( AI::Navigation::WriteFileAtomically( ResourcePath{ target }, writeText( "second" ) ) );
        CHECK( ReadAll( target ) == "second" );
        CHECK_FALSE( HasTemporaryFile( target ) );

        // Missing directory: nothing to write into, no file created
        CHECK_FALSE( AI::Navigation::WriteFileAtomically( ResourcePath{ dir / "missing" / "mesh.nm" }, writeText( "x" ) ) );

        const FileError removeError = removeDirectory( ResourcePath{ dir } );
        DIVIDE_UNUSED( removeError );
    }
}  // namespace Divide
