// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "GUI/CEGUIAddons/Renderer/Headers/GeometryUploadState.h"

namespace Divide
{
    TEST_CASE( "Geometry built from many pieces uploads once, at its first draw", "[gui][geometry-upload]" )
    {
        constexpr U32 verticesPerLetter = 6u;

        GeometryUploadState state{ 256u };
        CHECK_FALSE( state.next( 0u, 1u )._isNeeded );

        U32 vertexCount = 0u;
        for ( U32 letter = 0u; letter < 12u; ++letter )
        {
            vertexCount += verticesPerLetter;
            state.markChanged();
        }

        const GeometryUploadState::Upload upload = state.next( vertexCount, 1u );
        CHECK( upload._isNeeded );
        CHECK( upload._advancesRing );
        CHECK_FALSE( upload._needsNewBuffer );

        // Further views and frames draw the same geometry again
        CHECK_FALSE( state.next( vertexCount, 1u )._isNeeded );
        CHECK_FALSE( state.next( vertexCount, 2u )._isNeeded );

        // Emptied geometry has nothing to send, and its replacement must still go out
        state.markChanged();
        CHECK_FALSE( state.next( 0u, 3u )._isNeeded );
        CHECK( state.next( verticesPerLetter, 4u )._isNeeded );
    }

    TEST_CASE( "Geometry uploads grow the buffer with spare room", "[gui][geometry-upload]" )
    {
        GeometryUploadState state{ 256u };

        state.markChanged();
        CHECK_FALSE( state.next( 256u, 1u )._needsNewBuffer );

        U32 replacements = 0u;
        U64 frame = 2u;
        for ( U32 vertexCount = 257u; vertexCount <= 4096u; ++vertexCount, ++frame )
        {
            state.markChanged();
            const GeometryUploadState::Upload upload = state.next( vertexCount, frame );
            REQUIRE( upload._isNeeded );
            REQUIRE( state.capacity() >= vertexCount );
            if ( upload._needsNewBuffer )
            {
                CHECK( state.capacity() > vertexCount );
                ++replacements;
            }
        }
        CHECK( replacements < 10u );

        // Shrinking keeps the larger buffer
        const U32 capacity = state.capacity();
        state.markChanged();
        CHECK_FALSE( state.next( 6u, frame )._needsNewBuffer );
        CHECK( state.capacity() == capacity );
    }

    TEST_CASE( "Geometry uploads never write a slot that a frame in flight may read", "[gui][geometry-upload]" )
    {
        // The length DVDGeometryBuffer gives its ring
        constexpr size_t slotCount = Config::MAX_FRAMES_IN_FLIGHT + 1u;
        constexpr U64 notRead = U64_MAX;

        // How often the geometry changes, in draws, and how many views draw it per frame
        const U32 drawsPerChange = GENERATE( 1u, 2u, 3u, 7u );
        const U32 viewCount = GENERATE( 1u, 2u, 4u );
        CAPTURE( drawsPerChange, viewCount );

        GeometryUploadState state{ 256u };
        std::array<U64, slotCount> lastReadFrame{};
        lastReadFrame.fill( notRead );

        size_t slot = 0u;
        U32 draw = 0u;
        U32 uploads = 0u;
        for ( U64 frame = 0u; frame < 64u; ++frame )
        {
            for ( U32 view = 0u; view < viewCount; ++view, ++draw )
            {
                if ( draw % drawsPerChange == 0u )
                {
                    state.markChanged();
                }

                const GeometryUploadState::Upload upload = state.next( 60u, frame );
                if ( upload._isNeeded )
                {
                    ++uploads;
                    if ( upload._advancesRing )
                    {
                        slot = ( slot + 1u ) % slotCount;
                    }

                    const bool isFree = lastReadFrame[slot] == notRead ||
                                        lastReadFrame[slot] + Config::MAX_FRAMES_IN_FLIGHT <= frame;
                    REQUIRE( isFree );
                }
            }

            // Every draw of the frame reads the slot that is current when the frame is submitted
            lastReadFrame[slot] = frame;
        }
        CHECK( uploads == ( draw + drawsPerChange - 1u ) / drawsPerChange );
    }
} // namespace Divide
