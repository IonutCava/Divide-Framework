// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/InputConsumerLock.h"

namespace Divide
{
    namespace
    {
        constexpr std::array<InputConsumerType, to_base( InputConsumerType::COUNT ) + 1u> g_lockOwners
        {
            InputConsumerType::Editor,
            InputConsumerType::GUI,
            InputConsumerType::Scene,
            InputConsumerType::COUNT
        };

        static_assert(g_lockOwners.size() == to_base( InputConsumerType::COUNT ) + 1u, "Cover every consumer type plus the lock-all owner");

        [[nodiscard]] InputConsumerType ConsumerAt( const size_t index ) noexcept
        {
            return static_cast<InputConsumerType>(index);
        }
    }

    TEST_CASE( "Input consumer lock starts with every consumer let in", "[kernel][input]" )
    {
        const InputConsumerLock lock;
        CHECK_FALSE( lock.anyLockedOut() );
        for ( size_t i = 0u; i < to_base( InputConsumerType::COUNT ); ++i )
        {
            CHECK_FALSE( lock.isLockedOut( ConsumerAt( i ) ) );
        }
    }

    TEST_CASE( "Input consumer lock shuts out every consumer except its owner", "[kernel][input]" )
    {
        for ( const InputConsumerType owner : g_lockOwners )
        {
            CAPTURE( to_base( owner ) );

            InputConsumerLock lock;
            lock.lockTo( owner );

            for ( size_t i = 0u; i < to_base( InputConsumerType::COUNT ); ++i )
            {
                CAPTURE( i );
                CHECK( lock.isLockedOut( ConsumerAt( i ) ) == (ConsumerAt( i ) != owner) );
            }
        }
    }

    // Regression: Kernel::unlockInputFromConsumer skipped consumers whose processInput() was false, which is exactly
    // what the lock had set, so a scene drag-selection left the editor and the GUI deaf to all input.
    TEST_CASE( "Input consumer unlock lets back in every consumer its lock shut out", "[kernel][input]" )
    {
        for ( const InputConsumerType owner : g_lockOwners )
        {
            CAPTURE( to_base( owner ) );

            InputConsumerLock lock;
            lock.lockTo( owner );
            lock.unlockFrom( owner );

            CHECK_FALSE( lock.anyLockedOut() );
            for ( size_t i = 0u; i < to_base( InputConsumerType::COUNT ); ++i )
            {
                CAPTURE( i );
                CHECK_FALSE( lock.isLockedOut( ConsumerAt( i ) ) );
            }
        }
    }

    TEST_CASE( "Input consumer lock repeated every frame needs a single unlock", "[kernel][input]" )
    {
        InputConsumerLock lock;
        for ( U8 frame = 0u; frame < 4u; ++frame )
        {
            lock.lockTo( InputConsumerType::Scene );
        }

        CHECK( lock.isLockedOut( InputConsumerType::Editor ) );
        CHECK( lock.isLockedOut( InputConsumerType::GUI ) );
        CHECK_FALSE( lock.isLockedOut( InputConsumerType::Scene ) );

        lock.unlockFrom( InputConsumerType::Scene );
        CHECK_FALSE( lock.anyLockedOut() );
    }

    TEST_CASE( "Input consumer unlock without a lock changes nothing", "[kernel][input]" )
    {
        for ( const InputConsumerType owner : g_lockOwners )
        {
            CAPTURE( to_base( owner ) );

            InputConsumerLock lock;
            lock.unlockFrom( owner );
            CHECK_FALSE( lock.anyLockedOut() );
        }
    }

    TEST_CASE( "Input consumer lock-all is released by unlock-all", "[kernel][input]" )
    {
        InputConsumerLock lock;
        lock.lockTo( InputConsumerType::Scene );
        lock.lockTo( InputConsumerType::COUNT );
        CHECK( lock.isLockedOut( InputConsumerType::Scene ) );

        lock.unlockFrom( InputConsumerType::COUNT );
        CHECK_FALSE( lock.anyLockedOut() );
    }
}
