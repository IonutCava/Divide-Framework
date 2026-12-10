// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Scenes/Headers/Scene.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] Selections MakeSelections( const std::initializer_list<I64> guids )
        {
            Selections selections{};
            for ( const I64 guid : guids )
            {
                selections._selections[selections._selectionCount++] = guid;
            }
            return selections;
        }
    }

    TEST_CASE( "Removing a destroyed node keeps the other selected nodes", "[scene][selection]" )
    {
        SECTION( "First of two" )
        {
            Selections selections = MakeSelections( { 10, 20 } );
            selections.remove( 10 );
            REQUIRE( selections._selectionCount == 1u );
            CHECK( selections._selections[0] == 20 );
            CHECK( selections._selections[1] == -1 );
        }
        SECTION( "Last of three" )
        {
            Selections selections = MakeSelections( { 10, 20, 30 } );
            selections.remove( 30 );
            REQUIRE( selections._selectionCount == 2u );
            CHECK( selections._selections[0] == 10 );
            CHECK( selections._selections[1] == 20 );
            CHECK( selections._selections[2] == -1 );
        }
        SECTION( "A GUID that is not selected changes nothing" )
        {
            Selections selections = MakeSelections( { 10, 20 } );
            selections.remove( 99 );
            REQUIRE( selections._selectionCount == 2u );
            CHECK( selections._selections[0] == 10 );
            CHECK( selections._selections[1] == 20 );
        }
        SECTION( "Every entry for a GUID selected more than once is removed" )
        {
            Selections selections = MakeSelections( { 10, 20, 10, 10 } );
            selections.remove( 10 );
            REQUIRE( selections._selectionCount == 1u );
            CHECK( selections._selections[0] == 20 );
        }
        SECTION( "An empty selection stays empty" )
        {
            Selections selections{};
            selections.remove( 10 );
            CHECK( selections._selectionCount == 0u );
        }
        SECTION( "A stale entry past the count is never pulled back in" )
        {
            Selections selections = MakeSelections( { 10, 20, 30 } );
            selections._selectionCount = 2u;
            selections.remove( 10 );
            REQUIRE( selections._selectionCount == 1u );
            CHECK( selections._selections[0] == 20 );
        }
        SECTION( "A full selection removes its first entry without reading past the end" )
        {
            Selections selections{};
            for ( U8 i = 0u; i < Selections::MAX_SELECTIONS; ++i )
            {
                selections._selections[selections._selectionCount++] = i + 1;
            }
            selections.remove( 1 );
            REQUIRE( selections._selectionCount == Selections::MAX_SELECTIONS - 1u );
            CHECK( selections._selections[0] == Selections::MAX_SELECTIONS );
            CHECK( selections._selections[Selections::MAX_SELECTIONS - 1u] == -1 );
        }
    }

} //namespace Divide
