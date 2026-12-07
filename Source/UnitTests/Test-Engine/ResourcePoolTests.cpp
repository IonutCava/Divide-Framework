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
}
