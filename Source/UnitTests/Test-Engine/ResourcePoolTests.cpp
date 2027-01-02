// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Resources/Headers/ResourceCache.h"

namespace Divide
{
    namespace
    {
        struct PoolTestResource final : CachedResource
        {
            explicit PoolTestResource( const std::string_view name )
                : CachedResource( ResourceDescriptorBase( name ), "PoolTestResource" )
            {
            }
        };

        using TestPool = ResourcePool<PoolTestResource>;

        // The pool registers itself with ResourceCache and never unregisters, so it must outlive every test.
        TestPool& SharedPool()
        {
            static TestPool s_pool{ RenderAPI::None };
            return s_pool;
        }

        struct ConsoleCaptureScope
        {
            ConsoleCaptureScope()
            {
#if defined(IS_WINDOWS_BUILD)
                constexpr std::string_view nullDevice = "NUL";
#else
                constexpr std::string_view nullDevice = "/dev/null";
#endif
                _previousStdFlag = Console::IsFlagSet( Console::Flags::PRINT_TO_STD_CONSOLE );
                Console::Start( ResourcePath{}, nullDevice, nullDevice, false );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, false );
                _id = Console::BindConsoleOutput( [this]( const Console::OutputEntry& entry )
                {
                    LockGuard<Mutex> lock( _textLock );
                    _text.append( entry._text.c_str(), entry._text.length() );
                } );
            }

            ~ConsoleCaptureScope()
            {
                Console::Flush();
                [[maybe_unused]] const bool unbound = Console::UnbindConsoleOutput( _id );
                CHECK( unbound );
                Console::ToggleFlag( Console::Flags::PRINT_TO_STD_CONSOLE, _previousStdFlag );
                Console::Stop();
            }

            [[nodiscard]] std::string Capture( const std::function<void()>& work )
            {
                work();
                Console::Flush();
                LockGuard<Mutex> lock( _textLock );
                return _text;
            }

            Mutex _textLock;
            std::string _text;
            size_t _id = SIZE_MAX;
            bool _previousStdFlag = false;
        };

        void ReleaseHandle( TestPool& pool, Handle<PoolTestResource>& handle )
        {
            // Clear the committed pointer first so deallocate() never reaches the typed memory pools:
            // these test resources live on the stack.
            {
                LockGuard<SharedMutex> lock( pool._lock );
                pool.commitLocked( handle, nullptr );
            }
            pool.deallocate( handle );
        }

        [[nodiscard]] Handle<PoolTestResource> AddResource( TestPool& pool, PoolTestResource& resource )
        {
            const Handle<PoolTestResource> handle = pool.allocate( 4u );
            LockGuard<SharedMutex> lock( pool._lock );
            pool.commitLocked( handle, &resource );
            return handle;
        }

        /// Calls lookup() on a few threads, over and over, for as long as the scope lives
        struct ReaderScope
        {
            explicit ReaderScope( const std::function<void()>& lookup )
            {
                for ( size_t i = 0u; i < READER_COUNT; ++i )
                {
                    _readers[i] = std::thread( [this, &lookup, i]()
                    {
                        while ( !_stop.load( std::memory_order_relaxed ) )
                        {
                            lookup();
                            _lookupCounts[i].fetch_add( 1u );
                        }
                    } );
                }
                waitForLookups();
            }

            ~ReaderScope()
            {
                _stop.store( true, std::memory_order_relaxed );
                for ( std::thread& reader : _readers )
                {
                    reader.join();
                }
            }

            /// Returns once every thread has started and finished a lookup after this call
            void waitForLookups() const
            {
                for ( const std::atomic<size_t>& lookupCount : _lookupCounts )
                {
                    // The lookup already running at the time of the call may have started too early
                    const size_t target = lookupCount.load() + 2u;
                    while ( lookupCount.load() < target )
                    {
                        std::this_thread::yield();
                    }
                }
            }

            static constexpr size_t READER_COUNT = 3u;
            std::array<std::thread, READER_COUNT> _readers;
            std::array<std::atomic<size_t>, READER_COUNT> _lookupCounts{};
            std::atomic_bool _stop{ false };
        };
    }

    TEST_CASE( "Resource pool live count rises on allocate and falls on free", "[resource][resource_pool]" )
    {
        TestPool& pool = SharedPool();
        REQUIRE( pool._liveCount.load() == 0u );

        Handle<PoolTestResource> first = pool.allocate( 1u );
        CHECK( pool._liveCount.load() == 1u );

        Handle<PoolTestResource> second = pool.allocate( 2u );
        CHECK( pool._liveCount.load() == 2u );

        pool.deallocate( first );
        CHECK( pool._liveCount.load() == 1u );

        pool.deallocate( second );
        CHECK( pool._liveCount.load() == 0u );
    }

    TEST_CASE( "Empty resource pool skips the leak scan at shutdown", "[resource][resource_pool]" )
    {
        TestPool& pool = SharedPool();
        REQUIRE( pool._liveCount.load() == 0u );

        ConsoleCaptureScope console;
        const std::string text = console.Capture( [&pool]() { pool.printResources( true ); } );

        CHECK( text.find( "leak-scan skipped (live=0" ) != std::string::npos );
        CHECK( text.find( "remain before platform terminate" ) == std::string::npos );
    }

    TEST_CASE( "Resource pool still reports live entries at shutdown", "[resource][resource_pool]" )
    {
        TestPool& pool = SharedPool();
        REQUIRE( pool._liveCount.load() == 0u );

        PoolTestResource resource{ "pool-test-live" };
        Handle<PoolTestResource> handle = pool.allocate( 3u );
        {
            LockGuard<SharedMutex> lock( pool._lock );
            pool.commitLocked( handle, &resource );
        }
        REQUIRE( pool._liveCount.load() == 1u );

        {
            ConsoleCaptureScope console;
            const std::string text = console.Capture( [&pool]() { pool.printResources( true ); } );

            CHECK( text.find( "1 live PoolTestResource resource(s) remain" ) != std::string::npos );
            CHECK( text.find( "leak-scan skipped" ) == std::string::npos );
        }

        ReleaseHandle( pool, handle );
        CHECK( pool._liveCount.load() == 0u );
    }

    TEST_CASE( "Resource pool only finds committed resources through their current handle", "[resource][resource_pool]" )
    {
        TestPool& pool = SharedPool();
        PoolTestResource first{ "pool-test-first" };
        PoolTestResource second{ "pool-test-second" };

        Handle<PoolTestResource> handle = pool.allocate( 4u );
        CHECK( pool.get( handle ) == nullptr );
        {
            LockGuard<SharedMutex> lock( pool._lock );
            pool.commitLocked( handle, &first );
        }
        CHECK( pool.get( handle ) == &first );

        const Handle<PoolTestResource> staleHandle = handle;
        ReleaseHandle( pool, handle );
        CHECK( pool.get( staleHandle ) == nullptr );

        // The next resource reuses the freed slot under a new generation
        Handle<PoolTestResource> reusedHandle = AddResource( pool, second );
        CHECK( reusedHandle._index == staleHandle._index );
        CHECK( reusedHandle != staleHandle );
        CHECK( pool.get( reusedHandle ) == &second );
        CHECK( pool.get( staleHandle ) == nullptr );

        Handle<PoolTestResource> outOfRangeHandle = reusedHandle;
        outOfRangeHandle._index = 0xFFFFFEu;
        CHECK( pool.get( outOfRangeHandle ) == nullptr );
        CHECK( pool.get( INVALID_HANDLE<PoolTestResource> ) == nullptr );

        ReleaseHandle( pool, reusedHandle );
        CHECK( pool._liveCount.load() == 0u );
    }

    TEST_CASE( "Resource pool lookups stay valid while the pool grows", "[resource][resource_pool]" )
    {
        // Fills the first three blocks and starts the fourth
        constexpr size_t resourceCount = TestPool::ResourcePoolSize * 7u + 1u;

        TestPool& pool = SharedPool();
        REQUIRE( pool._liveCount.load() == 0u );

        PoolTestResource resource{ "pool-test-reader" };
        PoolTestResource filler{ "pool-test-filler" };
        Handle<PoolTestResource> handle = AddResource( pool, resource );

        std::atomic<Handle<PoolTestResource>> newestFiller{ INVALID_HANDLE<PoolTestResource> };
        std::atomic<size_t> wrongLookups{ 0u };
        const std::function<void()> lookup = [&pool, &resource, &filler, &newestFiller, &wrongLookups, handle]()
        {
            // The relaxed load doesn't order anything, so the lookup alone has to make a new block's slots visible
            const PoolTestResource* foundFiller = pool.get( newestFiller.load( std::memory_order_relaxed ) );
            if ( pool.get( handle ) != &resource || ( foundFiller != nullptr && foundFiller != &filler ) )
            {
                wrongLookups.fetch_add( 1u, std::memory_order_relaxed );
            }
        };

        vector<Handle<PoolTestResource>> fillerHandles;
        fillerHandles.reserve( resourceCount );
        {
            const ReaderScope readers( lookup );
            for ( size_t i = 0u; i < resourceCount; ++i )
            {
                fillerHandles.push_back( AddResource( pool, filler ) );
                newestFiller.store( fillerHandles.back(), std::memory_order_relaxed );
                // The first handles of the second, third and fourth block
                const U32 index = fillerHandles.back()._index;
                if ( index == TestPool::ResourcePoolSize || index == TestPool::ResourcePoolSize * 3u || index == TestPool::ResourcePoolSize * 7u )
                {
                    readers.waitForLookups();
                }
            }
        }
        CHECK( wrongLookups.load() == 0u );

        std::unordered_set<U32> uniqueIndices;
        size_t missingResources = 0u;
        for ( Handle<PoolTestResource>& fillerHandle : fillerHandles )
        {
            uniqueIndices.insert( fillerHandle._index );
            if ( pool.get( fillerHandle ) != &filler )
            {
                ++missingResources;
            }
            ReleaseHandle( pool, fillerHandle );
        }
        CHECK( missingResources == 0u );
        CHECK( uniqueIndices.size() == resourceCount );

        ReleaseHandle( pool, handle );
        CHECK( pool._liveCount.load() == 0u );
    }

    TEST_CASE( "Resource pool distinguishes slot reuse across a handle generation wrap", "[resource][resource_pool]" )
    {
        TestPool& pool = SharedPool();
        REQUIRE( pool._liveCount.load() == 0u );

        PoolTestResource first{ "pool-test-first" };
        PoolTestResource replacement{ "pool-test-replacement" };

        const Handle<PoolTestResource> original = AddResource( pool, first );
        Handle<PoolTestResource>       handle   = original;

        // Save what a reader saw before it was preempted. Slots remain at a stable address across reuse.
        const TestPool::Slot* slot = nullptr;
        {
            SharedLock<SharedMutex> lock( pool._lock );
            slot = pool.findLiveSlotLocked( handle );
        }
        REQUIRE( slot != nullptr );
        const U32 initialState = slot->_state.load( std::memory_order_acquire );

        constexpr U32 GENERATION_COUNT = 256u;
        for ( U32 i = 0u; i < GENERATION_COUNT; ++i )
        {
            ReleaseHandle( pool, handle );
            handle = AddResource( pool, replacement );
        }

        // A fresh lookup can use the same handle bits again, but the in-flight lookup must detect the change.
        CHECK( handle == original );
        CHECK( pool.get( handle ) == &replacement );
        CHECK( slot->_state.load( std::memory_order_relaxed ) != initialState );
        ReleaseHandle( pool, handle );
    }

    TEST_CASE( "Resource pool never returns a reused slot's resource for a stale handle", "[resource][resource_pool]" )
    {
        constexpr U32 reuseCount = 200'000u;

        TestPool& pool = SharedPool();
        REQUIRE( pool._liveCount.load() == 0u );

        // The slot's generation picks the resource, so a reader can tell which one its handle stands for
        PoolTestResource evenResource{ "pool-test-even" };
        PoolTestResource oddResource{ "pool-test-odd" };
        const std::array<PoolTestResource*, 2> resources{ &evenResource, &oddResource };

        std::atomic<Handle<PoolTestResource>> sharedHandle{ INVALID_HANDLE<PoolTestResource> };
        std::atomic<size_t> wrongLookups{ 0u };
        const std::function<void()> lookup = [&pool, &resources, &sharedHandle, &wrongLookups]()
        {
            const Handle<PoolTestResource> handle = sharedHandle.load( std::memory_order_relaxed );
            const PoolTestResource* found = pool.get( handle );
            if ( found != nullptr && found != resources[handle._generation % 2u] )
            {
                wrongLookups.fetch_add( 1u, std::memory_order_relaxed );
            }
        };

        {
            const ReaderScope readers( lookup );
            for ( U32 i = 0u; i < reuseCount; ++i )
            {
                Handle<PoolTestResource> handle = pool.allocate( 4u );
                {
                    LockGuard<SharedMutex> lock( pool._lock );
                    pool.commitLocked( handle, resources[handle._generation % 2u] );
                }
                sharedHandle.store( handle, std::memory_order_relaxed );
                if ( i % 10'000u == 0u )
                {
                    // Makes sure that the lookups and the reuse overlap, even on a single core
                    readers.waitForLookups();
                }
                ReleaseHandle( pool, handle );
            }
        }
        CHECK( wrongLookups.load() == 0u );
        CHECK( pool._liveCount.load() == 0u );
    }
}
