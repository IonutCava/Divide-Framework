// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/ObjectPool.h"

#include <future>

namespace Divide
{
    namespace
    {
        struct PoolProbe
        {
            explicit PoolProbe( const U32 value = 0u, std::function<void()> onDestroy = {} )
                : _value( value )
                , _onDestroy( MOV( onDestroy ) )
            {
                s_alive.fetch_add( 1 );
            }

            ~PoolProbe()
            {
                s_alive.fetch_sub( 1 );
                if ( _onDestroy )
                {
                    _onDestroy();
                }
            }

            U32 _value;
            std::function<void()> _onDestroy;
            static inline std::atomic_int s_alive{ 0 };
        };

        using ProbePool = ObjectPool<PoolProbe, 2u, true>;

        struct SingleSlotPool final : ObjectPool<PoolProbe, 1u, false>
        {
            static_assert( sizeof( Slot ) == 16u );

            [[nodiscard]] U32 generation() const noexcept
            {
                return _slots.find( 0u )->_generation.load( std::memory_order_acquire );
            }
        };
    }

    TEST_CASE( "Object pool handles go stale when their slot is freed and reused", "[object_pool]" )
    {
        ProbePool pool;
        const PoolHandle first = pool.allocate( 11u );
        const PoolHandle second = pool.allocate( 22u );
        REQUIRE( pool.find( first ) != nullptr );
        CHECK( pool.find( first )->_value == 11u );
        CHECK( pool.find( second )->_value == 22u );

        pool.deallocate( first );
        CHECK( pool.find( first ) == nullptr );
        CHECK( pool.find( second )->_value == 22u );

        const PoolHandle reused = pool.allocate( 33u );
        CHECK( reused._id == first._id );
        CHECK( reused._generation != first._generation );
        CHECK( pool.find( first ) == nullptr );
        REQUIRE( pool.find( reused ) != nullptr );
        CHECK( pool.find( reused )->_value == 33u );

        pool.deallocate( reused );
        pool.deallocate( second );
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Object pool stale handles survive more reuses than the generation can count", "[object_pool]" )
    {
        // With lowest-slot-first reuse, 256 allocate/free cycles hand the stale slot its old generation again.
        ObjectPool<PoolProbe, 64u, false> pool;
        const PoolHandle stale = pool.allocate( 0u );
        pool.deallocate( stale );

        constexpr U32 cycles = 1024u;
        U32 staleMatches = 0u;
        for ( U32 i = 1u; i <= cycles; ++i )
        {
            const PoolHandle current = pool.allocate( i );
            if ( pool.find( stale ) != nullptr )
            {
                ++staleMatches;
            }
            pool.deallocate( current );
        }

        CHECK( staleMatches == 0u );
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Object pool reuses freed slots oldest-first", "[object_pool]" )
    {
        ObjectPool<PoolProbe, 4u, false> pool;
        const PoolHandle a = pool.allocate( 1u );
        pool.deallocate( a );

        // The freed slot queues behind the slots that were never used.
        const PoolHandle b = pool.allocate( 2u );
        const PoolHandle c = pool.allocate( 3u );
        const PoolHandle d = pool.allocate( 4u );
        CHECK( b._id == 2u );
        CHECK( c._id == 3u );
        CHECK( d._id == 4u );

        const PoolHandle e = pool.allocate( 5u );
        CHECK( e._id == a._id );

        pool.deallocate( c );
        pool.deallocate( e );
        pool.deallocate( b );
        const PoolHandle first = pool.allocate( 6u );
        const PoolHandle second = pool.allocate( 7u );
        const PoolHandle third = pool.allocate( 8u );
        CHECK( first._id == c._id );
        CHECK( second._id == e._id );
        CHECK( third._id == b._id );
        CHECK( pool.find( first )->_value == 6u );
        CHECK( pool.find( second )->_value == 7u );
        CHECK( pool.find( third )->_value == 8u );
        CHECK( pool.find( d )->_value == 4u );

        for ( const PoolHandle handle : { first, second, third, d } )
        {
            pool.deallocate( handle );
        }
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Full fixed-size object pool keeps serving freed slots", "[object_pool]" )
    {
        // Allocating from a full pool without resize is a fatal programming error and cannot be exercised here.
        ObjectPool<PoolProbe, 4u, false> pool;
        std::array<PoolHandle, 4u> handles{};
        for ( U32 round = 0u; round < 3u; ++round )
        {
            for ( U32 i = 0u; i < handles.size(); ++i )
            {
                handles[i] = pool.allocate( round * 10u + i );
            }
            for ( U32 i = 0u; i < handles.size(); ++i )
            {
                REQUIRE( pool.find( handles[i] ) != nullptr );
                CHECK( pool.find( handles[i] )->_value == round * 10u + i );
            }
            for ( const PoolHandle handle : handles )
            {
                pool.deallocate( handle );
                CHECK( pool.find( handle ) == nullptr );
            }
        }
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Object pool grows only once its free slots run out", "[object_pool]" )
    {
        ProbePool pool;
        const PoolHandle a = pool.allocate( 1u );
        const PoolHandle b = pool.allocate( 2u );
        pool.deallocate( a );

        const PoolHandle reused = pool.allocate( 3u );
        CHECK( reused._id == a._id );

        const PoolHandle grown = pool.allocate( 4u );
        CHECK( grown._id == 3u );
        const PoolHandle next = pool.allocate( 5u );
        CHECK( next._id == 4u );

        pool.deallocate( grown );
        const PoolHandle afterGrowth = pool.allocate( 6u );
        CHECK( afterGrowth._id == grown._id );
        CHECK( pool.find( grown ) == nullptr );
        CHECK( pool.find( b )->_value == 2u );
        CHECK( pool.find( reused )->_value == 3u );
        CHECK( pool.find( next )->_value == 5u );
        CHECK( pool.find( afterGrowth )->_value == 6u );

        for ( const PoolHandle handle : { b, reused, next, afterGrowth } )
        {
            pool.deallocate( handle );
        }
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Object pool grows past its initial capacity", "[object_pool]" )
    {
        ProbePool pool;
        constexpr U32 count = 40u;
        vector<PoolHandle> handles;
        for ( U32 i = 0u; i < count; ++i )
        {
            handles.push_back( pool.allocate( i ) );
        }
        for ( U32 i = 0u; i < count; ++i )
        {
            REQUIRE( pool.find( handles[i] ) != nullptr );
            CHECK( pool.find( handles[i] )->_value == i );
        }
        for ( const PoolHandle handle : handles )
        {
            pool.deallocate( handle );
        }
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Registered objects stay owned by the caller", "[object_pool]" )
    {
        ProbePool pool;
        PoolProbe external{ 5u };
        const PoolHandle handle = pool.registerExisting( external );
        CHECK( pool.find( handle ) == &external );

        pool.unregisterExisting( handle );
        CHECK( pool.find( handle ) == nullptr );
        CHECK( external._value == 5u );
        CHECK( PoolProbe::s_alive.load() == 1 );
    }

    TEST_CASE( "Object pool destructors run outside the pool lock", "[object_pool][threading]" )
    {
        ProbePool pool;
        const PoolHandle survivor = pool.allocate( 7u );

        std::promise<bool> reachedPool;
        std::future<bool> reachedPoolResult = reachedPool.get_future();
        std::thread helper;
        const PoolHandle doomed = pool.allocate( 1u, [&]
        {
            // A destructor that needs the pool must not be blocked by the deallocation that is running it.
            helper = std::thread( [&pool, &reachedPool, survivor]
            {
                ProbePool::ScopedLocker lock( pool );
                reachedPool.set_value( pool.find( survivor ) != nullptr );
            } );
            auto ret = reachedPoolResult.wait_for( std::chrono::seconds( 5 ) );
            DIVIDE_UNUSED( ret );
        } );

        pool.deallocate( doomed );
        helper.join();
        REQUIRE( reachedPoolResult.wait_for( std::chrono::seconds( 0 ) ) == std::future_status::ready );
        CHECK( reachedPoolResult.get() );
        CHECK( pool.find( doomed ) == nullptr );

        pool.deallocate( survivor );
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Scoped lockers batch unlocked pool operations", "[object_pool][threading]" )
    {
        ProbePool pool;
        PoolHandle first;
        PoolHandle second;
        {
            ProbePool::ScopedLocker lock( pool );
            first = pool.allocateUnlocked( 100u );
            second = pool.allocateUnlocked( 200u );
            REQUIRE( pool.find( first ) != nullptr );
            CHECK( pool.find( first )->_value == 100u );
            CHECK( pool.find( second )->_value == 200u );
        }
        {
            ProbePool::ScopedLocker lock( pool );
            PoolProbe* detached = pool.unregisterExistingUnlocked( first );
            REQUIRE( detached != nullptr );
            CHECK( detached->_value == 100u );
            CHECK( pool.find( first ) == nullptr );
            delete detached;
            pool.deallocateUnlocked( second );
            CHECK( pool.find( second ) == nullptr );
        }
        CHECK( PoolProbe::s_alive.load() == 0 );
    }

    TEST_CASE( "Object pool lookups finish while another thread holds the lock", "[object_pool][threading]" )
    {
        ProbePool pool;
        const PoolHandle handle = pool.allocate( 9u );

        std::promise<bool> lookup;
        std::future<bool> lookupResult = lookup.get_future();
        std::thread reader;
        {
            ProbePool::ScopedLocker lock( pool );
            reader = std::thread( [&pool, &lookup, handle]
            {
                const PoolProbe* found = pool.find( handle );
                lookup.set_value( found != nullptr && found->_value == 9u );
            } );
            CHECK( lookupResult.wait_for( std::chrono::seconds( 5 ) ) == std::future_status::ready );
        }
        reader.join();
        CHECK( lookupResult.get() );
        pool.deallocate( handle );
    }

    TEST_CASE( "Object pool lookups find their object while another thread grows the pool", "[object_pool][threading]" )
    {
        constexpr U32 FILLER_COUNT = 8192u;

        ProbePool pool;
        PoolProbe kept{ 1u };
        const PoolHandle keptHandle = pool.registerExisting( kept );

        std::atomic_bool isGrowing{ true };
        std::atomic_uint readersStarted{ 0u };
        std::atomic_uint errors{ 0u };
        std::array<std::thread, 3u> readers;
        for ( std::thread& reader : readers )
        {
            reader = std::thread( [&pool, &kept, &isGrowing, &readersStarted, &errors, keptHandle]
            {
                readersStarted.fetch_add( 1u, std::memory_order_release );
                while ( isGrowing.load( std::memory_order_acquire ) )
                {
                    if ( pool.find( keptHandle ) != &kept )
                    {
                        errors.fetch_add( 1u, std::memory_order_relaxed );
                    }
                }
            } );
        }

        while ( readersStarted.load( std::memory_order_acquire ) < readers.size() )
        {
            std::this_thread::yield();
        }

        PoolProbe filler{ 2u };
        vector<PoolHandle> fillers;
        for ( U32 i = 0u; i < FILLER_COUNT; ++i )
        {
            fillers.push_back( pool.registerExisting( filler ) );
        }
        isGrowing.store( false, std::memory_order_release );
        for ( std::thread& reader : readers )
        {
            reader.join();
        }

        CHECK( errors.load() == 0u );
        CHECK( pool.find( keptHandle ) == &kept );
        for ( const PoolHandle handle : fillers )
        {
            pool.unregisterExisting( handle );
        }
        pool.unregisterExisting( keptHandle );
    }

    TEST_CASE( "Object pool distinguishes slot reuse across a handle generation wrap", "[object_pool]" )
    {
        SingleSlotPool pool;
        PoolProbe first{ 1u };
        PoolProbe replacement{ 2u };

        const PoolHandle original          = pool.registerExisting( first );
        const U32        initialGeneration = pool.generation();
        PoolHandle       current           = original;
        for ( U32 i = 0u; i <= U8_MAX; ++i )
        {
            pool.unregisterExisting( current );
            current = pool.registerExisting( replacement );
        }

        // A fresh lookup can use the repeated handle, but a reader paused across the wrap must see a change.
        CHECK( current == original );
        CHECK( pool.find( current ) == &replacement );
        CHECK( pool.generation() != initialGeneration );
        pool.unregisterExisting( current );
    }

    TEST_CASE( "Object pool lookups reject a replacement across handle generation wraps", "[object_pool][threading]" )
    {
        constexpr U32 ROUNDS = 32'768u;

        // The first object always gets an even generation and the second an odd one, including after a wrap.
        SingleSlotPool pool;
        PoolProbe first{ 1u };
        PoolProbe second{ 2u };

        // Keep looking up generation zero while the second object is removed at generation 255.
        const PoolHandle original = pool.registerExisting( first );

        std::atomic_bool isWriting{ true };
        std::atomic_uint readersStarted{ 0u };
        std::atomic_uint errors{ 0u };
        std::array<std::thread, 3u> readers;
        for ( std::thread& reader : readers )
        {
            reader = std::thread( [&pool, &first, original, &isWriting, &readersStarted, &errors]
            {
                readersStarted.fetch_add( 1u, std::memory_order_release );
                while ( isWriting.load( std::memory_order_acquire ) )
                {
                    const PoolProbe* found = pool.find( original );
                    if ( found != nullptr && found != &first )
                    {
                        errors.fetch_add( 1u, std::memory_order_relaxed );
                    }
                }
            } );
        }

        while ( readersStarted.load( std::memory_order_acquire ) < readers.size() )
        {
            std::this_thread::yield();
        }
        PoolHandle current = original;
        for ( U32 round = 0u; round < ROUNDS; ++round )
        {
            pool.unregisterExisting( current );
            const PoolHandle secondHandle = pool.registerExisting( second );
            pool.unregisterExisting( secondHandle );
            current = pool.registerExisting( first );
        }
        isWriting.store( false, std::memory_order_release );
        for ( std::thread& reader : readers )
        {
            reader.join();
        }

        CHECK( errors.load() == 0u );
        pool.unregisterExisting( current );
    }

    TEST_CASE( "Object pool survives concurrent allocation and deallocation", "[object_pool][threading]" )
    {
        // Each worker checks its freed handle after other workers may have reused the slot. Enough free slots keep
        // that slot's 8-bit generation from wrapping within the test's total allocation count.
        ObjectPool<PoolProbe, 256u, true> pool;
        constexpr U32 workerCount = 4u;
        constexpr U32 iterations = 500u;
        std::atomic_uint mismatches{ 0u };
        std::array<std::thread, workerCount> workers;
        for ( U32 worker = 0u; worker < workerCount; ++worker )
        {
            workers[worker] = std::thread( [&, worker]
            {
                for ( U32 i = 0u; i < iterations; ++i )
                {
                    const U32 value = worker * iterations + i;
                    const PoolHandle handle = pool.allocate( value );
                    const PoolProbe* found = pool.find( handle );
                    if ( found == nullptr || found->_value != value )
                    {
                        mismatches.fetch_add( 1u );
                    }
                    pool.deallocate( handle );
                    if ( pool.find( handle ) != nullptr )
                    {
                        mismatches.fetch_add( 1u );
                    }
                }
            } );
        }
        for ( std::thread& worker : workers )
        {
            worker.join();
        }

        CHECK( mismatches.load() == 0u );
        CHECK( PoolProbe::s_alive.load() == 0 );
    }
}
