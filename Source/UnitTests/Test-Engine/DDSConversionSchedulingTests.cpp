// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/ThreadPoolSizing.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Utility/Headers/DDSCache.h"

namespace Divide
{
    namespace
    {
        using namespace std::chrono_literals;

        void WaitUntil( const std::atomic_bool& flag )
        {
            const auto deadline = std::chrono::steady_clock::now() + 5s;
            while ( !flag.load() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            REQUIRE( flag.load() );
        }

        // Keeps a pool's only worker busy until released, so later tasks stay queued
        struct WorkerBlock
        {
            std::atomic_bool _started{ false };
            std::atomic_bool _release{ false };
            Task* _task{ nullptr };

            void start( TaskPool& pool )
            {
                _task = CreateTask( [this]( const Task& )
                {
                    _started = true;
                    while ( !_release.load() )
                    {
                        std::this_thread::yield();
                    }
                } );
                pool.enqueue( *_task, TaskPriority::HIGH );
                WaitUntil( _started );
            }
        };
    }

    TEST_CASE( "Background DDS conversions run on a lane that frame work never waits on", "[dds_cache][threading]" )
    {
        using namespace ImageTools::DDSCache;

        CHECK( ConversionPool() == TaskPoolType::LOW_PRIORITY );
        CHECK( ConversionPool() != TaskPoolType::HIGH_PRIORITY );
        CHECK( ConversionPool() != TaskPoolType::RENDERER );
        CHECK( ConversionPriority() == TaskPriority::DONT_CARE_NO_IDLE );
        STATIC_REQUIRE( ThreadPoolSizing::MIN_LOW_PRIORITY_WORKERS >= 2u );
    }

    TEST_CASE( "Task waits never start a queued conversion and deferred saves jump the backlog", "[dds_cache][threading]" )
    {
        using namespace ImageTools::DDSCache;

        platformInitRunListener::PlatformInit();
        // Declared before the pool so tasks that shutdown still runs after a failed REQUIRE write to live objects
        std::atomic_uint sequence{ 0u };
        std::atomic_uint finished{ 0u };
        std::atomic_uint saveOrder{ 0u };
        std::array<std::atomic_uint, 3u> conversionOrder{};
        std::array<std::atomic_bool, 3u> conversionOnMain{};
        WorkerBlock block;
        TaskPool pool{ "DDS conversion lane" };
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            block._release = true;
            pool.shutdown();
        };

        block.start( pool );

        std::array<Task*, 3u> conversions{};
        for ( size_t i = 0u; i < conversions.size(); ++i )
        {
            conversions[i] = CreateTask( [&, i]( const Task& )
            {
                conversionOrder[i] = ++sequence;
                conversionOnMain[i] = Runtime::isMainThread();
                ++finished;
            } );
            pool.enqueue( *conversions[i], ConversionPriority() );
        }

        CHECK_FALSE( pool.threadWaiting() );
        CHECK( sequence.load() == 0u );

        Task* save = CreateTask( [&]( const Task& )
        {
            saveOrder = ++sequence;
            ++finished;
        } );
        pool.enqueue( *save, TaskPriority::HIGH );

        // Spin on the callbacks' own counter: a pool wait could run the save on this thread
        block._release = true;
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while ( finished.load() < conversions.size() + 1u && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::yield();
        }
        REQUIRE( finished.load() == conversions.size() + 1u );

        CHECK( saveOrder.load() == 1u );
        for ( size_t i = 0u; i < conversions.size(); ++i )
        {
            CHECK( conversionOrder[i].load() > saveOrder.load() );
            CHECK_FALSE( conversionOnMain[i].load() );
        }

        for ( Task* conversion : conversions )
        {
            pool.wait( *conversion );
        }
        pool.wait( *save );
        pool.wait( *block._task );
    }

    TEST_CASE( "Abandoned DDS conversions leave no cache file and no temporary file", "[dds_cache][threading][render_smoke]" )
    {
        using namespace ImageTools::DDSCache;

        platformInitRunListener::PlatformInit();

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath directory{ ( getTemporaryDirectory().fileSystemPath() / ( "divide-dds-abandon-" + std::to_string( suffix ) ) ).string() };
        REQUIRE( createDirectory( directory ) == FileError::NONE );
        SCOPE_EXIT
        {
            ResumeWrites();
            const FileError removeError = removeDirectory( directory );
            DIVIDE_UNUSED( removeError );
        };

        TaskPool pool{ "DDS abandon" };
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            CancelWrites();
            pool.shutdown();
        };

        constexpr size_t conversionCount = 4u;
        std::atomic_uint generatorCalls{ 0u };
        std::atomic_bool firstGenerating{ false };
        std::array<WriteResult, conversionCount> results{};
        results.fill( WriteResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE } );

        const auto cacheName = []( const size_t index )
        {
            return "folder/texture" + std::to_string( index ) + ".dds";
        };

        std::array<Task*, conversionCount> tasks{};
        for ( size_t i = 0u; i < conversionCount; ++i )
        {
            tasks[i] = CreateTask( [&, i]( const Task& )
            {
                results[i] = Write( directory, cacheName( i ), [&]( const ResourcePath& stagingPath )
                {
                    ++generatorCalls;
                    const ResourcePath stagingDirectory{ stagingPath.fileSystemPath().parent_path().generic_string() };
                    const string stagingName{ stagingPath.fileSystemPath().filename().string().c_str() };
                    const FileError error = writeFile( stagingDirectory, stagingName, "partial", 7u, FileType::BINARY );
                    firstGenerating = true;
                    while ( !WritesCancelled() )
                    {
                        std::this_thread::yield();
                    }
                    return error == FileError::NONE;
                } );
            } );
            pool.enqueue( *tasks[i], ConversionPriority() );
        }

        WaitUntil( firstGenerating );
        CancelWrites();
        for ( Task* task : tasks )
        {
            pool.wait( *task );
        }

        CHECK( generatorCalls.load() == 1u );
        for ( size_t i = 0u; i < conversionCount; ++i )
        {
            CHECK( results[i]._status == WriteStatus::CANCELLED );
            CHECK_FALSE( entryExists( directory / cacheName( i ) ) );
        }
        // Cancelled writers must leave no staging temps under the cache directory
        vector<ResourcePath> leftover;
        if ( getFilesInDirectory( directory / "folder", leftover ) )
        {
            for ( const ResourcePath& leftoverFile : leftover )
            {
                CHECK_FALSE( leftoverFile.string().ends_with( ".tmp" ) );
            }
        }

        ResumeWrites();
        const WriteResult resumed = Write( directory, cacheName( 0u ), [&]( const ResourcePath& stagingPath )
        {
            const ResourcePath stagingDirectory{ stagingPath.fileSystemPath().parent_path().generic_string() };
            const string stagingName{ stagingPath.fileSystemPath().filename().string().c_str() };
            return writeFile( stagingDirectory, stagingName, "cache-data", 10u, FileType::BINARY ) == FileError::NONE;
        } );
        CHECK( resumed._status == WriteStatus::CREATED );
        CHECK( fileExists( directory / cacheName( 0u ) ) );
    }
}
