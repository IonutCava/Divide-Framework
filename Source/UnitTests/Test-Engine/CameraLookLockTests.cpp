// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Scenes/Headers/CameraLookLock.h"

namespace Divide
{
    using Transition = CameraLookLock::Transition;

    TEST_CASE( "Camera look lock reports first lock and last unlock for one player", "[scene][input]" )
    {
        CameraLookLock lock;
        CHECK_FALSE( lock.anyLocked() );

        CHECK( lock.setLocked( 0u, true ) == Transition::FIRST_LOCK );
        CHECK( lock.isLocked( 0u ) );
        CHECK( lock.anyLocked() );

        CHECK( lock.setLocked( 0u, true ) == Transition::NONE );

        CHECK( lock.setLocked( 0u, false ) == Transition::LAST_UNLOCK );
        CHECK_FALSE( lock.isLocked( 0u ) );
        CHECK_FALSE( lock.anyLocked() );

        CHECK( lock.setLocked( 0u, false ) == Transition::NONE );
    }

    TEST_CASE( "Camera look lock keeps relative mode while another player still looks", "[scene][input]" )
    {
        CameraLookLock lock;

        CHECK( lock.setLocked( 0u, true ) == Transition::FIRST_LOCK );
        CHECK( lock.setLocked( 1u, true ) == Transition::PLAYER_ONLY );

        CHECK( lock.setLocked( 0u, false ) == Transition::PLAYER_ONLY );
        CHECK_FALSE( lock.isLocked( 0u ) );
        CHECK( lock.isLocked( 1u ) );
        CHECK( lock.anyLocked() );

        CHECK( lock.setLocked( 0u, true ) == Transition::PLAYER_ONLY );
        CHECK( lock.setLocked( 1u, false ) == Transition::PLAYER_ONLY );
        CHECK( lock.setLocked( 0u, false ) == Transition::LAST_UNLOCK );
        CHECK_FALSE( lock.anyLocked() );
    }

    TEST_CASE( "Camera look lock changes relative mode exactly once per session for every player and release order", "[scene][input]" )
    {
        std::array<PlayerIndex, Config::MAX_LOCAL_PLAYER_COUNT> releaseOrder{};
        for ( U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            releaseOrder[i] = i;
        }

        do
        {
            CameraLookLock lock;
            size_t firstLocks = 0u;
            size_t lastUnlocks = 0u;

            for ( PlayerIndex idx = 0u; idx < Config::MAX_LOCAL_PLAYER_COUNT; ++idx )
            {
                CAPTURE( idx );
                const Transition transition = lock.setLocked( idx, true );
                CHECK( transition != Transition::NONE );
                CHECK( transition != Transition::LAST_UNLOCK );
                firstLocks += transition == Transition::FIRST_LOCK ? 1u : 0u;
                CHECK( lock.isLocked( idx ) );
            }

            for ( const PlayerIndex idx : releaseOrder )
            {
                CAPTURE( idx );
                const Transition transition = lock.setLocked( idx, false );
                CHECK( transition != Transition::NONE );
                CHECK( transition != Transition::FIRST_LOCK );
                lastUnlocks += transition == Transition::LAST_UNLOCK ? 1u : 0u;
                CHECK_FALSE( lock.isLocked( idx ) );
            }

            CHECK( firstLocks == 1u );
            CHECK( lastUnlocks == 1u );
            CHECK_FALSE( lock.anyLocked() );
        }
        while ( std::next_permutation( releaseOrder.begin(), releaseOrder.end() ) );
    }

    TEST_CASE( "Camera look lock releaseAll clears a lock held by a non-zero player index", "[scene][input]" )
    {
        CameraLookLock lock;

        CHECK( lock.setLocked( 0u, true ) == Transition::FIRST_LOCK );
        CHECK( lock.setLocked( 1u, true ) == Transition::PLAYER_ONLY );
        CHECK( lock.releaseAll() == Transition::LAST_UNLOCK );
        CHECK_FALSE( lock.anyLocked() );
        CHECK_FALSE( lock.isLocked( 0u ) );
        CHECK_FALSE( lock.isLocked( 1u ) );
        CHECK( lock.releaseAll() == Transition::NONE );

        CHECK( lock.setLocked( 1u, true ) == Transition::FIRST_LOCK );
        CHECK( lock.releaseAll() == Transition::LAST_UNLOCK );
        CHECK_FALSE( lock.anyLocked() );
    }

} //namespace Divide
