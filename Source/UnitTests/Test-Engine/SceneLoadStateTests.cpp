// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Scenes/Headers/SceneLoadState.h"

namespace Divide
{
    TEST_CASE( "A scene load starts idle and moves to loading when requested", "[scene_load]" )
    {
        SceneLoadState load;
        CHECK( load.phase() == SceneLoadPhase::IDLE );
        CHECK_FALSE( load.inFlight() );
        CHECK_FALSE( load.finished() );

        REQUIRE( load.begin() );
        CHECK( load.phase() == SceneLoadPhase::LOADING );
        CHECK( load.inFlight() );
        CHECK_FALSE( load.finished() );
    }

    TEST_CASE( "A running or unconsumed scene load rejects a second request", "[scene_load]" )
    {
        SceneLoadState load;
        REQUIRE( load.begin() );
        CHECK_FALSE( load.begin() );

        load.finish( true );
        CHECK_FALSE( load.begin() );
        CHECK( load.phase() == SceneLoadPhase::SUCCEEDED );

        REQUIRE( load.consume().has_value() );
        CHECK( load.begin() );
    }

    TEST_CASE( "A scene load reports success and failure exactly once", "[scene_load]" )
    {
        SceneLoadState load;

        REQUIRE( load.begin() );
        CHECK_FALSE( load.consume().has_value() );
        load.finish( true );
        CHECK( load.finished() );
        const std::optional<bool> succeeded = load.consume();
        REQUIRE( succeeded.has_value() );
        CHECK( *succeeded );
        CHECK( load.phase() == SceneLoadPhase::IDLE );
        CHECK_FALSE( load.consume().has_value() );

        REQUIRE( load.begin() );
        load.finish( false );
        CHECK( load.phase() == SceneLoadPhase::FAILED );
        const std::optional<bool> failed = load.consume();
        REQUIRE( failed.has_value() );
        CHECK_FALSE( *failed );
        CHECK_FALSE( load.inFlight() );
    }

    TEST_CASE( "A duplicate completion report cannot change a scene load result", "[scene_load]" )
    {
        SceneLoadState load;
        REQUIRE( load.begin() );
        load.finish( false );
        load.finish( true );
        CHECK( load.phase() == SceneLoadPhase::FAILED );

        CHECK_FALSE( *load.consume() );
        load.finish( true );
        CHECK( load.phase() == SceneLoadPhase::IDLE );
    }

    TEST_CASE( "A cancel request is visible to the loader and cleared by the next load", "[scene_load]" )
    {
        SceneLoadState load;
        REQUIRE( load.begin() );
        CHECK_FALSE( load.cancelRequested() );
        load.requestCancel();
        CHECK( load.cancelRequested() );

        load.finish( false );
        REQUIRE( load.consume().has_value() );
        REQUIRE( load.begin() );
        CHECK_FALSE( load.cancelRequested() );
    }

    TEST_CASE( "A loader thread result reaches the main thread after consume", "[scene_load]" )
    {
        SceneLoadState load;
        std::atomic_bool loaderRan{ false };
        REQUIRE( load.begin() );

        std::thread loader( [&load, &loaderRan]
        {
            loaderRan.store( true );
            load.finish( true );
        } );

        std::optional<bool> result;
        while ( !( result = load.consume() ).has_value() )
        {
            std::this_thread::yield();
        }
        loader.join();

        CHECK( loaderRan.load() );
        CHECK( *result );
        CHECK_FALSE( load.inFlight() );
    }
}
