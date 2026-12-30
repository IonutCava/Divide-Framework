// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/ParallelSort.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/ThreadPoolSizing.h"
#include "Managers/Headers/RenderStageSchedule.h"
#include "Managers/Headers/RenderViewSchedule.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    TEST_CASE( "A rejected standalone task publishes its result and releases its captures", "[threading][warmup]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "STOPPED_LOADER" };
        U32 calls = 0u;
        auto value = std::make_shared<U32>( 1u );
        const std::weak_ptr<U32> lifetime = value;
        Task* const task = CreateTask( nullptr, [value = MOV( value ), &calls]( const Task& )
        {
            calls += *value;
        } );
        pool.enqueue( *task, TaskPriority::HIGH, {}, TaskPool::QueueFailure::RUN_INLINE );
        REQUIRE( calls == 1u );
        REQUIRE( Finished( *task ) );
        CHECK( lifetime.expired() );
        pool.wait( *task );
    }

    TEST_CASE( "Shutdown drains accepted standalone jobs before restarting workers", "[threading][warmup]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "DRAIN_LOADER" };
        REQUIRE( pool.init( 1u ) );

        constexpr U32 JOBS = 32u;
        std::atomic_uint calls{ 0u };
        std::atomic_bool submitted{ false };
        std::atomic_bool expired{ false };
        std::weak_ptr<U32> lifetime;
        Task* const seed = CreateTask( []( const Task& ) {} );
        bool completed = false;
        pool.enqueue( *seed, TaskPriority::HIGH, [&pool, &submitted, &expired, &lifetime, &calls, &completed]
        {
            // Occupy the only worker while the final shutdown callback submits the batch.
            pool.enqueue( *CreateTask( [&submitted, &expired]( const Task& )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
                while ( !submitted.load() && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
                expired = !submitted.load();
            } ), TaskPriority::HIGH, [&completed] { completed = true; } );
            auto value = std::make_shared<U32>( 1u );
            lifetime = value;
            for ( U32 i = 0u; i < JOBS; ++i )
            {
                Task* const task = CreateTask( [value, &calls]( const Task& )
                {
                    calls.fetch_add( *value );
                } );
                pool.enqueue( *task, TaskPriority::HIGH, {}, TaskPool::QueueFailure::RUN_INLINE );
            }
            submitted = true;
        } );
        pool.waitForAllTasks();
        if ( GENERATE( false, true ) )
        {
            pool.waitForAllTasks( true );
            CHECK( completed );
            CHECK( calls.load() == JOBS );
        }
        pool.shutdown();
        CHECK( completed );
        CHECK_FALSE( expired.load() );
        CHECK( calls.load() == JOBS );
        CHECK( lifetime.expired() );

        REQUIRE( pool.init( 1u ) );
        pool.shutdown();
        CHECK( calls.load() == JOBS );
    }

    TEST_CASE( "Task callable storage preserves empty and oversized targets", "[threading]" )
    {
        struct Work
        {
            std::array<U32, 16u> _offsets;
            std::shared_ptr<U32> _value;
            U32& _result;

            void operator()( Task& ) const
            {
                _result = *_value + _offsets[0];
            }
        };

        U32 result = 0u;
        auto value = std::make_shared<U32>( 42u );
        const std::weak_ptr<U32> lifetime = value;
        const std::function<int( Task& )> empty;
        CHECK_FALSE( Task::Body{ empty } );

        platformInitRunListener::PlatformInit();
        TaskPool pool{ "TASK_BOXED_BODY" };
        REQUIRE( pool.init( 1u ) );
        Task* task = CreateTask( Work{ { 1u }, MOV( value ), result } );
        pool.enqueueJoined( *task, TaskPriority::DONT_CARE_NO_IDLE );
        pool.wait( *task );
        pool.shutdown();

        CHECK( result == 43u );
        CHECK( lifetime.expired() );
    }

    TEST_CASE( "Parallel_For uses available workers", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "Parallel workers" };
        REQUIRE( pool.init( 2u ) );
        const auto caller = std::this_thread::get_id();
        std::atomic_bool workerVisited{ false };
        std::array<std::atomic_uint, 512u> visits{};
        ParallelForDescriptor descriptor{};
        descriptor._iterCount = to_U32( visits.size() );
        descriptor._partitionSize = 16u;
        descriptor._priority = TaskPriority::HIGH;
        Parallel_For( pool, descriptor, [&]( const U32 start, const U32 end )
        {
            if ( std::this_thread::get_id() == caller )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
                while ( !workerVisited.load() && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
            }
            else
            {
                workerVisited = true;
            }
            for ( U32 i = start; i < end; ++i )
            {
                visits[i].fetch_add( 1u );
            }
        } );
        pool.shutdown();
        CHECK( workerVisited.load() );
        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 1u );
        }
    }

    TEST_CASE( "Parallel_For finishes when its pool is saturated", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "Parallel saturation" };
        REQUIRE( pool.init( 2u ) );
        std::atomic_uint started{ 0u };
        std::atomic_bool release{ false };
        std::atomic_bool watchdogExpired{ false };
        Task* blockers[2];
        for ( Task*& blocker : blockers )
        {
            blocker = CreateTask( [&]( const Task& )
            {
                started.fetch_add( 1u );
                while ( !release.load() )
                {
                    std::this_thread::yield();
                }
            } );
            pool.enqueue( *blocker, TaskPriority::HIGH );
        }

        std::thread watchdog{ [&]
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
            while ( !release.load() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
            }
            if ( !release.exchange( true ) )
            {
                watchdogExpired = true;
            }
        } };

        const auto startDeadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
        while ( started.load() != 2u && std::chrono::steady_clock::now() < startDeadline )
        {
            std::this_thread::yield();
        }

        std::array<std::atomic_uint, 1000u> visits{};
        ParallelForDescriptor descriptor{};
        descriptor._iterCount = to_U32( visits.size() );
        descriptor._partitionSize = 16u;
        descriptor._priority = TaskPriority::HIGH;
        Parallel_For( pool, descriptor, [&]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                visits[i].fetch_add( 1u );
            }
        } );
        const bool finishedWithWorkersBlocked = !release.exchange( true );
        watchdog.join();
        for ( Task* blocker : blockers )
        {
            pool.wait( *blocker );
        }
        pool.shutdown();

        CHECK( started.load() == 2u );
        CHECK( finishedWithWorkersBlocked );
        CHECK_FALSE( watchdogExpired.load() );
        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 1u );
        }
    }

    TEST_CASE( "Nested worker Parallel_For drains queued pool work without deadlocking", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "Nested parallel drain" };
        REQUIRE( pool.init( 2u ) );

        std::atomic_bool helperStarted{ false };
        std::atomic_bool subTaskRan{ false };
        std::atomic_bool release{ false };
        std::atomic_bool watchdogExpired{ false };
        std::atomic_bool outerFinished{ false };

        std::thread watchdog( [&]
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            while ( !release.load() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
            }
            if ( !release.exchange( true ) )
            {
                watchdogExpired = true;
            }
        } );

        Task* outerTask = CreateTask( [&]( const Task& )
        {
            const auto outerThread = std::this_thread::get_id();
            ParallelForDescriptor descriptor{};
            descriptor._iterCount = 2u;
            descriptor._partitionSize = 1u;
            descriptor._priority = TaskPriority::HIGH;
            Parallel_For( pool, descriptor, [&]( const U32, const U32 )
            {
                if ( std::this_thread::get_id() == outerThread )
                {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
                    while ( !helperStarted.load() && !release.load() && std::chrono::steady_clock::now() < deadline )
                    {
                        std::this_thread::yield();
                    }
                    return;
                }

                // Helper worker waits on a sub-task queued to the same saturated pool, matching
                // nested Scene::loadAsset() Parallel_For + WAIT_FOR_CONDITION waits.
                helperStarted = true;
                Task* subTask = CreateTask( [&]( const Task& )
                {
                    subTaskRan = true;
                } );
                pool.enqueue( *subTask, TaskPriority::HIGH );
                while ( !subTaskRan.load() && !release.load() )
                {
                    std::this_thread::yield();
                }
            } );
            outerFinished = true;
        } );

        pool.enqueue( *outerTask, TaskPriority::DONT_CARE_NO_IDLE );
        pool.wait( *outerTask );
        release = true;
        watchdog.join();
        pool.shutdown();

        CHECK( helperStarted.load() );
        CHECK( subTaskRan.load() );
        CHECK( outerFinished.load() );
        CHECK_FALSE( watchdogExpired.load() );
    }

    namespace
    {
        thread_local U32 g_partitionDepth = 0u;
    }

    TEST_CASE( "Blocked waits leave Parallel_For partitions to their caller and helpers", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "Helper block" };
        REQUIRE( pool.init( 2u ) );

        std::atomic_uint nestedPartitions{ 0u };
        std::array<std::atomic_uint, 64u> visits{};
        ParallelForDescriptor descriptor{};
        descriptor._iterCount = to_U32( visits.size() );
        descriptor._partitionSize = 1u;
        descriptor._priority = TaskPriority::HIGH;
        Parallel_For( pool, descriptor, [&]( const U32 start, const U32 end )
        {
            if ( ++g_partitionDepth > 1u )
            {
                nestedPartitions.fetch_add( 1u );
            }

            // Mirrors a resource load that holds its ResourceLoadLock while waiting on other work
            TaskPool::PushParallelForHelperBlock();
            for ( U32 i = 0u; i < 8u; ++i )
            {
                pool.threadWaiting();
            }
            TaskPool::PopParallelForHelperBlock();

            for ( U32 i = start; i < end; ++i )
            {
                visits[i].fetch_add( 1u );
            }
            --g_partitionDepth;
        } );
        pool.shutdown();

        CHECK( nestedPartitions.load() == 0u );
        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 1u );
        }
    }

    TEST_CASE( "DONT_CARE_NO_IDLE tasks stay on workers during main-thread waits", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "No-idle isolation" };
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        std::atomic_bool blockerStarted{ false };
        std::atomic_bool releaseBlocker{ false };
        std::atomic_bool ranOnMain{ false };
        std::atomic_bool noIdleCompleted{ false };

        Task* blocker = CreateTask( [&]( const Task& )
        {
            blockerStarted = true;
            while ( !releaseBlocker.load() )
            {
                std::this_thread::yield();
            }
        } );
        pool.enqueue( *blocker, TaskPriority::HIGH );

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
        while ( !blockerStarted.load() && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::yield();
        }
        REQUIRE( blockerStarted.load() );

        Task* noIdle = CreateTask( [&]( const Task& )
        {
            ranOnMain = Runtime::isMainThread();
            noIdleCompleted = true;
        } );
        pool.enqueue( *noIdle, TaskPriority::DONT_CARE_NO_IDLE );

        CHECK_FALSE( pool.threadWaiting() );
        CHECK_FALSE( noIdleCompleted.load() );

        releaseBlocker = true;
        pool.wait( *blocker );
        pool.wait( *noIdle );

        CHECK( noIdleCompleted.load() );
        CHECK_FALSE( ranOnMain.load() );
    }

    TEST_CASE( "A single recording lane stays on its caller without dispatching tasks", "[threading][render_stage][render_smoke]" )
    {
        TaskPool pool{ "Inline recording" };
        RenderViewSchedule schedule;
        schedule.add( 3u );
        schedule.add( 7u );
        schedule.add( 3u );
        const auto caller = std::this_thread::get_id();
        size_t visits = 0u;
        schedule.record( pool, [&]( const size_t lane, const size_t view )
        {
            CHECK( std::this_thread::get_id() == caller );
            CHECK( lane == 3u % RenderViewSchedule::LANE_COUNT );
            CHECK( view == visits++ );
        } );
        CHECK( visits == 3u );
    }

    TEST_CASE( "View recording lanes retain package affinity and deterministic reuse", "[threading][render_stage][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( TaskPoolType::RENDERER );
        REQUIRE( pool.init( 4u ) );
        SCOPE_EXIT { pool.shutdown(); };
        InitConditionalWait( context );

        RenderViewSchedule schedule;
        bool called = false;
        schedule.record( pool, [&]( size_t, size_t ) { called = true; } );
        CHECK_FALSE( called );

        constexpr std::array<U16, 12u> keys{{ 3u, 0u, 7u, 1u, 2u, 3u, 1u, 6u, 0u, 7u, 2u, 3u }};
        schedule.reserve( keys.size() );
        for ( U32 frame = 0u; frame < 32u; ++frame )
        {
            schedule.reset();
            for ( const U16 key : keys )
            {
                schedule.add( key );
            }
            std::array<size_t, keys.size()> recordedLanes{};
            std::array<U32, keys.size()> visits{};
            std::array<size_t, RenderViewSchedule::LANE_COUNT> previous{};
            std::array<bool, RenderViewSchedule::LANE_COUNT> ordered{};
            ordered.fill( true );
            schedule.record( pool, [&]( const size_t lane, const size_t view )
            {
                ordered[lane] = ordered[lane] && (previous[lane] == 0u || previous[lane] < view + 1u);
                previous[lane] = view + 1u;
                recordedLanes[view] = lane;
                ++visits[view];
                TaskGroup nested{ pool };
                nested.enqueue( []( const Task& ) {} );
            } );
            for ( size_t view = 0u; view < keys.size(); ++view )
            {
                CHECK( visits[view] == 1u );
                CHECK( recordedLanes[view] == keys[view] % RenderViewSchedule::LANE_COUNT );
            }
            for ( const bool value : ordered )
            {
                CHECK( value );
            }
            size_t serialCount = 0u;
            schedule.record( pool, [&]( const size_t lane, const size_t view )
            {
                CHECK( view == serialCount++ );
                CHECK( lane == recordedLanes[view] );
            }, false );
            CHECK( serialCount == keys.size() );
        }
        schedule.reset();
        for ( size_t lane = 0u; lane < RenderViewSchedule::LANE_COUNT; ++lane )
        {
            CHECK_FALSE( schedule.usesLane( lane ) );
        }
    }

    TEST_CASE( "Empty render task groups never reserve pooled parent slots", "[threading][render_stage][render_smoke]" )
    {
        TaskPool pool{ "Empty groups" };
        bool allEmpty = true;
        for ( U32 i = 0u; i < Config::MAX_POOLED_TASKS + 1u; ++i )
        {
            TaskGroup group{ pool };
            allEmpty = allEmpty && group.empty();
            group.wait();
            allEmpty = allEmpty && group.empty();
        }
        CHECK( allEmpty );
    }

    TEST_CASE( "Render task groups join children and can be reused after waiting", "[threading][render_stage][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( TaskPoolType::RENDERER );
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT { pool.shutdown(); };
        InitConditionalWait( context );

        std::atomic_uint completed{ 0u };
        TaskGroup group{ pool };
        for ( U32 iteration = 0u; iteration < 128u; ++iteration )
        {
            CHECK( group.empty() );
            group.enqueue( [&]( const Task& ) { completed.fetch_add( 1u ); } );
            group.enqueue( [&]( const Task& )
            {
                TaskGroup nested{ pool };
                nested.enqueue( [&]( const Task& ) { completed.fetch_add( 1u ); } );
            } );
            CHECK_FALSE( group.empty() );
            group.wait();
            CHECK( completed.load() == 2u * (iteration + 1u) );
            CHECK( group.empty() );
            group.wait();
        }
        {
            TaskGroup joinedOnExit{ pool };
            joinedOnExit.enqueue( [&]( const Task& ) { completed.fetch_add( 1u ); } );
        }
        CHECK( completed.load() == 257u );
    }

    TEST_CASE( "Asset-loader sizing respects the worker budget", "[threading][configuration]" )
    {
        using namespace ThreadPoolSizing;
        struct TestCase
        {
            U32 _total;
            U32 _requested;
            U32 _asset;
            U32 _high;
            U32 _low;
        };
        constexpr std::array cases{
            TestCase{ 0u,  0u, 4u,  4u, 2u },
            TestCase{ 16u, 0u, 4u,  4u, 2u },
            TestCase{ 19u, 0u, 4u,  4u, 2u },
            TestCase{ 20u, 0u, 5u,  4u, 2u },
            TestCase{ 22u, 0u, 7u,  4u, 2u },
            TestCase{ 23u, 0u, 8u,  4u, 2u },
            TestCase{ 24u, 0u, 8u,  4u, 3u },
            TestCase{ 26u, 0u, 8u,  6u, 3u },
            TestCase{ 32u, 0u, 8u, 11u, 4u },
            TestCase{ 32u, 4u, 4u, 15u, 4u },
            TestCase{ 32u, 1u, 4u, 15u, 4u },
            TestCase{ 32u, 9u, 8u, 11u, 4u },
            TestCase{ 40u, 0u, 8u, 19u, 4u },
            TestCase{ 128u, 0u, 8u, 107u, 4u },
            TestCase{ 20u, 8u, 5u,  4u, 2u }
        };

        for ( const TestCase& test : cases )
        {
            const Counts counts = Calculate( test._total, test._requested );
            INFO( "total=" << test._total << ", requested=" << test._requested );
            CHECK( counts._asset == test._asset );
            CHECK( counts._highPriority == test._high );
            CHECK( counts._render == RENDER_WORKERS );
            CHECK( counts._lowPriority == test._low );
            CHECK( counts._lowPriority >= MIN_LOW_PRIORITY_WORKERS );
            CHECK( counts._lowPriority <= MAX_LOW_PRIORITY_WORKERS );
        }
    }

    TEST_CASE( "Load-time asset workers grow only when boosted and not configured", "[threading][configuration]" )
    {
        using namespace ThreadPoolSizing;
        struct TestCase
        {
            U32 _total;
            U32 _requested;
            bool _boost;
            U32 _assetLoad;
        };
        constexpr std::array cases{
            TestCase{ 0u,   0u, true,   4u },
            TestCase{ 16u,  0u, true,   8u },
            TestCase{ 24u,  0u, true,  12u },
            TestCase{ 32u,  0u, true,  16u },
            TestCase{ 32u,  0u, false,  8u },
            TestCase{ 32u,  4u, true,   4u },
            TestCase{ 64u,  0u, true,  16u },
            TestCase{ 128u, 0u, true,  16u }
        };

        for ( const TestCase& test : cases )
        {
            const Counts boosted = Calculate( test._total, test._requested, test._boost );
            const Counts runtime = Calculate( test._total, test._requested );
            INFO( "total=" << test._total << ", requested=" << test._requested << ", boost=" << test._boost );
            CHECK( boosted._assetLoad == test._assetLoad );
            CHECK( boosted._assetLoad >= boosted._asset );
            CHECK( boosted._asset == runtime._asset );
            CHECK( boosted._highPriority == runtime._highPriority );
            CHECK( boosted._lowPriority == runtime._lowPriority );
            CHECK( runtime._assetLoad == runtime._asset );
        }
    }

    TEST_CASE( "Parked workers run no tasks until the worker limit rises", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        constexpr U32 threadCount = 4u;
        std::array<std::thread::id, threadCount> workerIds{};
        TaskPool pool{ "Worker limit" };
        REQUIRE( pool.init( threadCount, [&workerIds]( const size_t index, const std::thread::id& id )
        {
            workerIds[index] = id;
        } ) );
        CHECK( pool.activeWorkerCount() == threadCount );

        pool.activeWorkerLimit( 0u );
        CHECK( pool.activeWorkerCount() == 1u );

        const auto caller = std::this_thread::get_id();
        constexpr U32 taskCount = 64u;
        std::array<std::thread::id, taskCount> ranOn{};
        {
            TaskGroup group{ pool };
            for ( U32 i = 0u; i < taskCount; ++i )
            {
                group.enqueue( [&ranOn, i]( const Task& )
                {
                    ranOn[i] = std::this_thread::get_id();
                } );
            }
            group.wait();
        }
        // Even a worker that was asleep when the limit dropped leaves these tasks to the others
        for ( U32 worker = 1u; worker < threadCount; ++worker )
        {
            INFO( "worker=" << worker );
            CHECK( std::ranges::count( ranOn, workerIds[worker] ) == 0 );
        }
        for ( const std::thread::id& id : ranOn )
        {
            CHECK( ( id == caller || std::ranges::find( workerIds, id ) != workerIds.end() ) );
        }

        std::array<std::atomic_uint, 256u> visits{};
        ParallelForDescriptor descriptor{};
        descriptor._iterCount = to_U32( visits.size() );
        descriptor._partitionSize = 8u;
        Parallel_For( pool, descriptor, [&visits]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                visits[i].fetch_add( 1u );
            }
        } );
        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 1u );
        }

        pool.activeWorkerLimit( U32_MAX );
        CHECK( pool.activeWorkerCount() == threadCount );

        std::atomic_uint started{ 0u };
        std::atomic_uint finished{ 0u };
        std::array<std::thread::id, threadCount> concurrentIds{};
        for ( U32 i = 0u; i < threadCount; ++i )
        {
            pool.enqueue( *CreateTask( [&, i]( const Task& )
            {
                concurrentIds[i] = std::this_thread::get_id();
                started.fetch_add( 1u );
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
                while ( started.load() < threadCount && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
                finished.fetch_add( 1u );
            } ) );
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
        while ( finished.load() < threadCount && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::yield();
        }
        REQUIRE( finished.load() == threadCount );
        CHECK( started.load() == threadCount );
        for ( const std::thread::id& id : workerIds )
        {
            CHECK( std::ranges::find( concurrentIds, id ) != concurrentIds.end() );
        }

        pool.activeWorkerLimit( 1u );
        pool.shutdown();
        CHECK( pool.threads().empty() );
    }

    TEST_CASE( "Sleeping workers wake for work of any priority", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        using Clock = std::chrono::steady_clock;

        TaskPool pool{ "Wake up" };
        REQUIRE( pool.init( 2u ) );

        for ( const TaskPriority priority : { TaskPriority::HIGH, TaskPriority::DONT_CARE, TaskPriority::DONT_CARE_NO_IDLE } )
        {
            INFO( "priority=" << to_base( priority ) );
            std::array<Clock::duration, 15u> delays{};
            for ( Clock::duration& delay : delays )
            {
                // Long enough for both workers to stop spinning and sleep
                std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );

                std::atomic_bool finished{ false };
                const Clock::time_point submitted = Clock::now();
                pool.enqueue( *CreateTask( [&delay, &finished, submitted]( const Task& )
                {
                    delay = Clock::now() - submitted;
                    finished.store( true );
                } ), priority );
                while ( !finished.load() )
                {
                    std::this_thread::yield();
                }
            }

            // Each task must wake a worker, not wait for its sleep to run out
            std::ranges::sort( delays );
            CHECK( delays[delays.size() / 2u] < std::chrono::milliseconds( Config::TASK_WORKER_IDLE_WAIT_MS ) / 4 );
        }

        pool.shutdown();
    }

    TEST_CASE( "Idle checks of an empty pool return without waiting", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "Idle checks" };
        REQUIRE( pool.init( 1u ) );

        constexpr U32 checkCount = 64u;
        const auto start = std::chrono::steady_clock::now();
        for ( U32 i = 0u; i < checkCount; ++i )
        {
            CHECK_FALSE( pool.threadWaiting() );
        }
        CHECK( std::chrono::steady_clock::now() - start < std::chrono::milliseconds( Config::TASK_WORKER_IDLE_WAIT_MS ) );

        pool.shutdown();
    }

    TEST_CASE( "A restarted pool runs exactly the work it is given", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "Restart" };
        const U32 totalStates = pool.freeParallelForStateCount();

        for ( const size_t threadCount : { 4u, 1u, 3u } )
        {
            INFO( "threads=" << threadCount );
            REQUIRE( pool.init( threadCount ) );
            // The last shutdown left finished helpers queued, and each keeps its state referenced until it is taken.
            // A signal left without a task would make this look for that task forever.
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            while ( pool.threadWaiting() || ( pool.freeParallelForStateCount() != totalStates && std::chrono::steady_clock::now() < deadline ) )
            {
                std::this_thread::yield();
            }
            CHECK( pool.freeParallelForStateCount() == totalStates );

            // Hold every worker so the helpers stay queued after their Parallel_For returns
            std::atomic_size_t held{ 0u };
            std::atomic_bool release{ false };
            for ( size_t i = 0u; i < threadCount; ++i )
            {
                pool.enqueue( *CreateTask( [&held, &release]( const Task& )
                {
                    held.fetch_add( 1u );
                    while ( !release.load() )
                    {
                        std::this_thread::yield();
                    }
                } ), TaskPriority::DONT_CARE_NO_IDLE );
            }
            while ( held.load() < threadCount )
            {
                std::this_thread::yield();
            }

            std::atomic_uint visits{ 0u };
            ParallelForDescriptor descriptor{};
            descriptor._iterCount = 64u;
            descriptor._partitionSize = 8u;
            descriptor._priority = TaskPriority::DONT_CARE_NO_IDLE;
            constexpr U32 loopCount = 64u;
            for ( U32 i = 0u; i < loopCount; ++i )
            {
                Parallel_For( pool, descriptor, [&visits]( const U32 start, const U32 end )
                {
                    visits.fetch_add( end - start );
                } );
            }
            CHECK( visits.load() == descriptor._iterCount * loopCount );

            // Leave one worker running, so most helpers are still queued when the pool stops
            pool.activeWorkerLimit( 1u );
            release.store( true );
            pool.shutdown();
        }
    }

    TEST_CASE( "Asset-loader worker configuration round trips", "[threading][configuration]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ( "divide-asset-workers-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        const ResourcePath path{ directory.string() };
        {
            std::ofstream missing{ directory / "missing.xml" };
            missing << "<config><runtime/></config>";
            REQUIRE( missing.good() );
        }

        Configuration config{};
        REQUIRE( XML::loadFromXML( config, path, "missing.xml" ) );
        CHECK( config.runtime.assetLoaderThreads == 0 );
        config.runtime.assetLoaderThreads = 4;
        REQUIRE( XML::saveToXML( config, path, "saved.xml" ) );
        Configuration restored{};
        REQUIRE( XML::loadFromXML( restored, path, "saved.xml" ) );
        CHECK( restored.runtime.assetLoaderThreads == 4 );

        const std::filesystem::path blocker = directory / "blocker";
        {
            std::ofstream output{ blocker };
            REQUIRE( output.good() );
        }
        CHECK_FALSE( XML::saveToXML( config, ResourcePath{ blocker.string() }, "saved.xml" ) );

        REQUIRE( createDirectory( ResourcePath{ directory / "saved.xml.bak" } ) == FileError::NONE );
        config.runtime.assetLoaderThreads = 5;
        REQUIRE( XML::saveToXML( config, path, "saved.xml" ) );
        REQUIRE( XML::loadFromXML( restored, path, "saved.xml" ) );
        CHECK( restored.runtime.assetLoaderThreads == 5 );

        REQUIRE( createDirectory( ResourcePath{ directory / "restore.xml" } ) == FileError::NONE );
        {
            std::ofstream backup{ directory / "restore.xml.bak" };
            backup << "<config><runtime/></config>";
            REQUIRE( backup.good() );
        }
        CHECK_FALSE( XML::loadFromXML( restored, path, "restore.xml" ) );
    }

    TEST_CASE( "Parallel loading waits process main-thread completion callbacks", "[threading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();

        const bool samePool = GENERATE( true, false );
        Application app;
        PlatformContext context{ app };
        std::atomic_bool workerStarted{ false };
        std::atomic_bool callbackExecuted{ false };
        std::atomic_bool callbackOnMain{ false };
        std::atomic_bool workerTimedOut{ false };
        std::atomic_bool mainTimedOut{ false };

        TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
        TaskPool& other = context.taskPool( TaskPoolType::HIGH_PRIORITY );
        REQUIRE( loader.init( 2u ) );
        SCOPE_EXIT
        {
            loader.shutdown();
        };
        REQUIRE( other.init( 1u ) );
        SCOPE_EXIT
        {
            other.shutdown();
        };
        InitConditionalWait( context );

        ParallelForDescriptor descriptor{};
        descriptor._iterCount = 2u;
        descriptor._partitionSize = 1u;
        descriptor._priority = TaskPriority::HIGH;
        Parallel_For( loader, descriptor, [&]( const U32, const U32 )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            if ( !Runtime::isMainThread() )
            {
                TaskPool& completionPool = samePool ? loader : other;
                completionPool.enqueue( *CreateTask( []( const Task& ) {} ), TaskPriority::HIGH, [&]
                {
                    callbackOnMain = Runtime::isMainThread();
                    callbackExecuted = true;
                } );
                workerStarted = true;
                while ( !callbackExecuted.load() && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
                workerTimedOut = !callbackExecuted.load();
            }
            else
            {
                while ( !workerStarted.load() && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
                mainTimedOut = !workerStarted.load();
            }
        } );

        CHECK_FALSE( mainTimedOut.load() );
        CHECK_FALSE( workerTimedOut.load() );
        CHECK( callbackExecuted.load() );
        CHECK( callbackOnMain.load() );
    }

    TEST_CASE( "Render task waits service main-thread completion callbacks", "[threading][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();

        const bool samePool = GENERATE( true, false );
        Application app;
        PlatformContext context{ app };
        TaskPool& renderPool = context.taskPool( TaskPoolType::RENDERER );
        TaskPool& otherPool = context.taskPool( TaskPoolType::ASSET_LOADER );
        REQUIRE( renderPool.init( 2u ) );
        SCOPE_EXIT
        {
            renderPool.shutdown();
        };
        REQUIRE( otherPool.init( 1u ) );
        SCOPE_EXIT
        {
            otherPool.shutdown();
        };
        InitConditionalWait( context );

        std::atomic_bool callbackExecuted{ false };
        std::atomic_bool callbackOnMain{ false };
        std::atomic_bool workerOnMain{ false };
        std::atomic_bool workerTimedOut{ false };
        std::atomic_bool childFinished{ false };
        Task* parent = CreateTask( TASK_NOP );
        Task* child = CreateTask( parent, [&]( Task& )
        {
            workerOnMain = Runtime::isMainThread();
            TaskPool& completionPool = samePool ? renderPool : otherPool;
            completionPool.enqueue( *CreateTask( []( Task& ) {} ), TaskPriority::HIGH, [&]
            {
                callbackOnMain = Runtime::isMainThread();
                callbackExecuted = true;
            } );

            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            while ( !callbackExecuted.load() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            workerTimedOut = !callbackExecuted.load();
            childFinished = true;
        } );
        renderPool.enqueue( *child, TaskPriority::DONT_CARE_NO_IDLE );
        renderPool.enqueue( *parent );
        renderPool.wait( *parent );

        CHECK( Finished( *parent ) );
        CHECK( childFinished.load() );
        CHECK_FALSE( workerOnMain.load() );
        CHECK_FALSE( workerTimedOut.load() );
        CHECK( callbackExecuted.load() );
        CHECK( callbackOnMain.load() );
    }

    TEST_CASE( "Render stages enqueue only after all distinct dependencies finish", "[threading][render_stage]" )
    {
        constexpr U8 shadow = to_base( RenderStage::SHADOW );
        constexpr U8 reflection = to_base( RenderStage::REFLECTION );
        constexpr U8 refraction = to_base( RenderStage::REFRACTION );
        constexpr U8 display = to_base( RenderStage::DISPLAY );
        constexpr U8 preview = to_base( RenderStage::NODE_PREVIEW );
        RenderStageSchedule schedule{};

        REQUIRE( schedule.addDependency( reflection, shadow ) );
        REQUIRE( schedule.addDependency( reflection, shadow ) );
        REQUIRE( schedule.addDependency( refraction, shadow ) );
        REQUIRE( schedule.addDependency( display, reflection ) );
        REQUIRE( schedule.addDependency( display, refraction ) );
        REQUIRE( schedule.addDependency( preview, reflection ) );
        REQUIRE( schedule.addDependency( preview, refraction ) );
        REQUIRE( schedule.isAcyclic() );
        schedule.prepare();

        std::array<U32, RenderStageSchedule::STAGE_COUNT> enqueued{};
        const auto enqueue = [&]( const U8 stage )
        {
            ++enqueued[stage];
        };
        schedule.enqueueRoots( enqueue );
        CHECK( enqueued[shadow] == 1u );
        CHECK( enqueued[reflection] == 0u );
        CHECK( enqueued[refraction] == 0u );
        CHECK( enqueued[display] == 0u );
        CHECK( enqueued[preview] == 0u );

        schedule.complete( shadow, enqueue );
        CHECK( enqueued[reflection] == 1u );
        CHECK( enqueued[refraction] == 1u );
        CHECK( enqueued[display] == 0u );
        CHECK( enqueued[preview] == 0u );
        schedule.complete( reflection, enqueue );
        CHECK( enqueued[display] == 0u );
        CHECK( enqueued[preview] == 0u );
        schedule.complete( refraction, enqueue );
        CHECK( enqueued[display] == 1u );
        CHECK( enqueued[preview] == 1u );
    }

    TEST_CASE( "Render-stage roots do not enqueue stages released concurrently", "[threading][render_stage]" )
    {
        RenderStageSchedule schedule{};
        REQUIRE( schedule.addDependency( 1u, 0u ) );
        REQUIRE( schedule.isAcyclic() );
        schedule.prepare();

        std::array<U32, RenderStageSchedule::STAGE_COUNT> enqueued{};
        schedule.enqueueRoots( [&]( const U8 stage )
        {
            ++enqueued[stage];
            if ( stage == 0u )
            {
                schedule.complete( stage, [&]( const U8 ready )
                {
                    ++enqueued[ready];
                } );
            }
        } );
        for ( const U32 count : enqueued )
        {
            CHECK( count == 1u );
        }
    }

    TEST_CASE( "A render stage that released its dependents early does not release them again when it ends", "[threading][render_stage]" )
    {
        constexpr U8 reflection = to_base( RenderStage::REFLECTION );
        constexpr U8 refraction = to_base( RenderStage::REFRACTION );
        constexpr U8 display = to_base( RenderStage::DISPLAY );

        RenderStageSchedule schedule{};
        REQUIRE( schedule.addDependency( display, reflection ) );
        REQUIRE( schedule.addDependency( display, refraction ) );

        // The second frame checks that nothing is left over from the first.
        for ( U8 frame = 0u; frame < 2u; ++frame )
        {
            schedule.prepare();
            U32 displayEnqueued = 0u;
            const auto enqueue = [&displayEnqueued]( const U8 stage )
            {
                CHECK( stage == display );
                ++displayEnqueued;
            };

            schedule.complete( reflection, enqueue );
            // Without the guard this would count for the refraction stage, and the display stage would start too soon.
            schedule.complete( reflection, enqueue );
            CHECK( displayEnqueued == 0u );

            schedule.complete( refraction, enqueue );
            CHECK( displayEnqueued == 1u );
            schedule.complete( refraction, enqueue );
            CHECK( displayEnqueued == 1u );
        }
    }

    TEST_CASE( "Render-stage submission order respects dependencies regardless of stage index", "[threading][render_stage]" )
    {
        constexpr U8 shadow = to_base( RenderStage::SHADOW );
        constexpr U8 reflection = to_base( RenderStage::REFLECTION );
        constexpr U8 refraction = to_base( RenderStage::REFRACTION );
        constexpr U8 display = to_base( RenderStage::DISPLAY );
        constexpr U8 preview = to_base( RenderStage::NODE_PREVIEW );

        RenderStageSchedule schedule{};
        // Invert the natural index order so the result cannot simply be 0..N-1.
        REQUIRE( schedule.addDependency( shadow, display ) );
        REQUIRE( schedule.addDependency( display, reflection ) );
        REQUIRE( schedule.addDependency( display, refraction ) );
        REQUIRE( schedule.addDependency( reflection, preview ) );

        std::array<U8, RenderStageSchedule::STAGE_COUNT> order{};
        REQUIRE( schedule.topologicalOrder( order ) );

        std::array<size_t, RenderStageSchedule::STAGE_COUNT> position{};
        std::array<bool, RenderStageSchedule::STAGE_COUNT> seen{};
        for ( size_t i = 0u; i < order.size(); ++i )
        {
            REQUIRE( order[i] < RenderStageSchedule::STAGE_COUNT );
            CHECK_FALSE( seen[order[i]] );
            seen[order[i]] = true;
            position[order[i]] = i;
        }

        CHECK( position[preview] < position[reflection] );
        CHECK( position[reflection] < position[display] );
        CHECK( position[refraction] < position[display] );
        CHECK( position[display] < position[shadow] );

        schedule.reset();
        REQUIRE( schedule.addDependency( 0u, 1u ) );
        REQUIRE( schedule.addDependency( 1u, 0u ) );
        CHECK_FALSE( schedule.topologicalOrder( order ) );
    }

    TEST_CASE( "Render-stage dependencies reject invalid indices and cycles", "[threading][render_stage]" )
    {
        RenderStageSchedule schedule{};
        constexpr U8 invalid = to_base( RenderStage::COUNT );
        CHECK_FALSE( schedule.addDependency( invalid, 0u ) );
        CHECK_FALSE( schedule.addDependency( 0u, invalid ) );
        REQUIRE( schedule.addDependency( 0u, 1u ) );
        REQUIRE( schedule.addDependency( 1u, 0u ) );
        CHECK_FALSE( schedule.isAcyclic() );
        schedule.reset();
        REQUIRE( schedule.addDependency( 0u, 0u ) );
        CHECK_FALSE( schedule.isAcyclic() );
        schedule.reset();
        CHECK( schedule.isAcyclic() );
    }

    TEST_CASE( "Render-stage dependency completions publish and enqueue exactly once", "[threading][render_stage]" )
    {
        constexpr U8 shadow = to_base( RenderStage::SHADOW );
        constexpr U8 reflection = to_base( RenderStage::REFLECTION );
        constexpr U8 refraction = to_base( RenderStage::REFRACTION );
        constexpr U8 display = to_base( RenderStage::DISPLAY );
        constexpr U8 preview = to_base( RenderStage::NODE_PREVIEW );

        for ( U32 iteration = 0u; iteration < 64u; ++iteration )
        {
            RenderStageSchedule schedule{};
            REQUIRE( schedule.addDependency( reflection, shadow ) );
            REQUIRE( schedule.addDependency( refraction, shadow ) );
            REQUIRE( schedule.addDependency( display, reflection ) );
            REQUIRE( schedule.addDependency( display, refraction ) );
            REQUIRE( schedule.addDependency( preview, reflection ) );
            REQUIRE( schedule.addDependency( preview, refraction ) );
            schedule.prepare();

            std::array<std::atomic_uint, RenderStageSchedule::STAGE_COUNT> enqueued{};
            const auto enqueue = [&]( const U8 stage )
            {
                enqueued[stage].fetch_add( 1u );
            };
            schedule.enqueueRoots( enqueue );
            schedule.complete( shadow, enqueue );

            std::thread first( [&] { schedule.complete( reflection, enqueue ); } );
            std::thread second( [&] { schedule.complete( refraction, enqueue ); } );
            first.join();
            second.join();
            for ( const auto& count : enqueued )
            {
                CHECK( count.load() == 1u );
            }
        }
    }

    TEST_CASE( "Ready render-stage tasks retain worker and main-thread callback progress", "[threading][render_stage][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( TaskPoolType::RENDERER );
        REQUIRE( pool.init( 4u ) );
        InitConditionalWait( context );

        constexpr U8 shadow = to_base( RenderStage::SHADOW );
        constexpr U8 reflection = to_base( RenderStage::REFLECTION );
        constexpr U8 refraction = to_base( RenderStage::REFRACTION );
        constexpr U8 display = to_base( RenderStage::DISPLAY );
        constexpr U8 preview = to_base( RenderStage::NODE_PREVIEW );
        RenderStageSchedule schedule{};
        const bool valid = schedule.addDependency( reflection, shadow ) &&
                           schedule.addDependency( refraction, shadow ) &&
                           schedule.addDependency( display, reflection ) &&
                           schedule.addDependency( display, refraction ) &&
                           schedule.addDependency( preview, reflection ) &&
                           schedule.addDependency( preview, refraction ) &&
                           schedule.isAcyclic();

        std::array<Task*, RenderStageSchedule::STAGE_COUNT> tasks{};
        std::array<std::atomic_uint, RenderStageSchedule::STAGE_COUNT> visits{};
        std::atomic_uint completedMask{ 0u };
        std::atomic_uint completedCount{ 0u };
        std::atomic_uint violations{ 0u };
        std::atomic_bool callbackExecuted{ false };
        std::atomic_bool callbackOnMain{ false };
        std::atomic_bool callbackTimedOut{ false };
        const auto enqueue = [&]( const U8 stage )
        {
            pool.enqueue( *tasks[stage], TaskPriority::DONT_CARE_NO_IDLE );
        };

        if ( valid )
        {
            schedule.prepare();
            for ( U8 stage = 0u; stage < to_base( RenderStage::COUNT ); ++stage )
            {
                tasks[stage] = CreateTask( [&, stage]( const Task& )
                {
                    const U32 required = stage == shadow ? 0u :
                                         (stage == reflection || stage == refraction) ? 1u << shadow :
                                         (1u << reflection) | (1u << refraction);
                    if ( Runtime::isMainThread() || (completedMask.load() & required) != required )
                    {
                        violations.fetch_add( 1u );
                    }
                    if ( stage == shadow )
                    {
                        pool.enqueue( *CreateTask( []( const Task& ) {} ), TaskPriority::HIGH, [&]
                        {
                            callbackOnMain = Runtime::isMainThread();
                            callbackExecuted = true;
                        } );
                        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
                        while ( !callbackExecuted.load() && std::chrono::steady_clock::now() < deadline )
                        {
                            std::this_thread::yield();
                        }
                        callbackTimedOut = !callbackExecuted.load();
                    }
                    visits[stage].fetch_add( 1u );
                    completedMask.fetch_or( 1u << stage );
                    schedule.complete( stage, enqueue );
                    completedCount.fetch_add( 1u );
                } );
            }
            schedule.enqueueRoots( enqueue );
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
        while ( completedCount.load() < RenderStageSchedule::STAGE_COUNT && std::chrono::steady_clock::now() < deadline )
        {
            context.idle();
            std::this_thread::yield();
        }
        pool.shutdown();

        REQUIRE( valid );
        CHECK( completedCount.load() == RenderStageSchedule::STAGE_COUNT );
        CHECK( violations.load() == 0u );
        CHECK( callbackExecuted.load() );
        CHECK( callbackOnMain.load() );
        CHECK_FALSE( callbackTimedOut.load() );
        for ( const auto& count : visits )
        {
            CHECK( count.load() == 1u );
        }
    }

    TEST_CASE( "Parallel terrain chunk jobs visit every distinct chunk once", "[threading][terrain][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "TERRAIN_CHUNK_TEST" };
        REQUIRE( pool.init( 3u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        constexpr U32 chunkCount = 64u;
        std::array<std::atomic_uint, chunkCount> visits{};
        std::array<U32, chunkCount> chunkIDs{};
        for ( U32 i = 0u; i < chunkCount; ++i )
        {
            chunkIDs[i] = i;
        }

        ParallelForDescriptor descriptor{};
        descriptor._iterCount = chunkCount;
        descriptor._partitionSize = 1u;
        Parallel_For( pool, descriptor, [&]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                visits[chunkIDs[i]].fetch_add( 1u );
            }
        } );

        for ( const auto& count : visits )
        {
            CHECK( count.load() == 1u );
        }
    }

    namespace
    {
        struct ParallelForBlockers
        {
            explicit ParallelForBlockers( TaskPool& pool, const U32 count )
            {
                for ( U32 i = 0u; i < count; ++i )
                {
                    pool.enqueue( *CreateTask( [this]( Task& )
                    {
                        _ready.fetch_add( 1u, std::memory_order_acq_rel );
                        while ( !_release.load( std::memory_order_acquire ) )
                        {
                            std::this_thread::yield();
                        }
                    } ), TaskPriority::DONT_CARE_NO_IDLE );
                }
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
                while ( _ready.load( std::memory_order_acquire ) < count && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
            }

            void release() noexcept { _release.store( true, std::memory_order_release ); }

            std::atomic_uint _ready{ 0u };
            std::atomic_bool _release{ false };
        };

        bool WaitForFreeParallelForStates( const TaskPool& pool, const U32 expected )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            while ( pool.freeParallelForStateCount() != expected && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            return pool.freeParallelForStateCount() == expected;
        }

        ParallelForDescriptor UnstartedHelperDescriptor() noexcept
        {
            ParallelForDescriptor descriptor{};
            descriptor._iterCount = 16u;
            descriptor._partitionSize = 4u;
            descriptor._priority = TaskPriority::DONT_CARE_NO_IDLE;
            return descriptor;
        }
    } // namespace

    TEST_CASE( "Parallel_For state of unstarted helpers survives return and is recycled", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "PF_STATE_LIFETIME" };
        REQUIRE( pool.init( 2u ) );
        ParallelForBlockers blockers{ pool, 2u };
        SCOPE_EXIT
        {
            blockers.release();
            pool.shutdown();
        };
        REQUIRE( blockers._ready.load() == 2u );
        const U32 totalStates = pool.freeParallelForStateCount();
        CHECK( totalStates == Config::MAX_PARALLEL_FOR_STATES );

        std::array<std::atomic_uint, 16u> visits{};
        const DELEGATE<void, U32, U32> work = [&visits]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                visits[i].fetch_add( 1u );
            }
        };
        Parallel_For( pool, UnstartedHelperDescriptor(), work );

        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 1u );
        }
        CHECK( pool.freeParallelForStateCount() == totalStates - 1u );

        blockers.release();
        CHECK( WaitForFreeParallelForStates( pool, totalStates ) );
        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 1u );
        }

        Parallel_For( pool, UnstartedHelperDescriptor(), work );
        CHECK( WaitForFreeParallelForStates( pool, totalStates ) );
        for ( const auto& visit : visits )
        {
            CHECK( visit.load() == 2u );
        }
    }

    TEST_CASE( "Parallel_For falls back inline when every state slot is held and recovers", "[threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "PF_STATE_EXHAUSTION" };
        REQUIRE( pool.init( 2u ) );
        ParallelForBlockers blockers{ pool, 2u };
        SCOPE_EXIT
        {
            blockers.release();
            pool.shutdown();
        };
        REQUIRE( blockers._ready.load() == 2u );

        std::atomic_uint calls{ 0u };
        const DELEGATE<void, U32, U32> countCalls = [&calls]( const U32, const U32 )
        {
            calls.fetch_add( 1u );
        };
        for ( U32 i = 0u; i < Config::MAX_PARALLEL_FOR_STATES; ++i )
        {
            Parallel_For( pool, UnstartedHelperDescriptor(), countCalls );
        }
        CHECK( pool.freeParallelForStateCount() == 0u );
        CHECK( calls.load() == Config::MAX_PARALLEL_FOR_STATES * 4u );

        const auto caller = std::this_thread::get_id();
        std::atomic_uint callerPartitions{ 0u };
        std::atomic_uint otherPartitions{ 0u };
        Parallel_For( pool, UnstartedHelperDescriptor(), [&]( const U32, const U32 )
        {
            ( std::this_thread::get_id() == caller ? callerPartitions : otherPartitions ).fetch_add( 1u );
        } );
        CHECK( callerPartitions.load() == 4u );
        CHECK( otherPartitions.load() == 0u );
        CHECK( pool.freeParallelForStateCount() == 0u );

        blockers.release();
        CHECK( WaitForFreeParallelForStates( pool, Config::MAX_PARALLEL_FOR_STATES ) );

        std::atomic_bool workerVisited{ false };
        ParallelForDescriptor descriptor{};
        descriptor._iterCount = 32u;
        descriptor._partitionSize = 1u;
        descriptor._priority = TaskPriority::HIGH;
        Parallel_For( pool, descriptor, [&]( const U32, const U32 )
        {
            if ( std::this_thread::get_id() == caller )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
                while ( !workerVisited.load() && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
            }
            else
            {
                workerVisited = true;
            }
        } );
        CHECK( workerVisited.load() );
        CHECK( WaitForFreeParallelForStates( pool, Config::MAX_PARALLEL_FOR_STATES ) );
    }

    namespace
    {
        struct SortTestItem
        {
            U32 _key{ 0u };
            U32 _order{ 0u };
        };

        [[nodiscard]] bool SortTestItemLess( const SortTestItem& lhs, const SortTestItem& rhs ) noexcept
        {
            return lhs._key < rhs._key;
        }

        [[nodiscard]] vector<SortTestItem> MakeSortTestInput( const size_t count, const U32 keyRange, U32 seed )
        {
            vector<SortTestItem> items( count );
            for ( size_t i = 0u; i < count; ++i )
            {
                seed ^= seed << 13u;
                seed ^= seed >> 17u;
                seed ^= seed << 5u;
                items[i] = { seed % keyRange, to_U32( i ) };
            }
            return items;
        }
    } // namespace

    TEST_CASE( "ParallelStableSort matches a serial stable sort for any partitioning", "[threading][parallel_sort]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "SORT_MATCH" };
        REQUIRE( pool.init( 3u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        constexpr std::array<size_t, 9u> sizes{ 0u, 1u, 2u, 17u, 255u, 256u, 1000u, 4099u, 8192u };
        constexpr std::array<U32, 3u> minPartitions{ 2u, 64u, 1024u };
        U32 seed = 1u;
        for ( const size_t size : sizes )
        {
            for ( const U32 minPartition : minPartitions )
            {
                // Few distinct keys, so equal keys are common and stability is visible.
                const vector<SortTestItem> input = MakeSortTestInput( size, 16u, seed++ );
                vector<SortTestItem> expected = input;
                std::stable_sort( expected.begin(), expected.end(), SortTestItemLess );

                for ( const U32 threshold : { 0u, U32_MAX } )
                {
                    vector<SortTestItem> data = input;
                    vector<SortTestItem> scratch( input.size() );
                    const ParallelSortDescriptor descriptor
                    {
                        ._parallelThreshold = threshold,
                        ._minPartitionSize = minPartition,
                        ._priority = TaskPriority::HIGH
                    };
                    ParallelStableSort( pool, data.data(), data.size(), scratch.data(), descriptor, SortTestItemLess );

                    INFO( "size " << size << " minPartition " << minPartition << " threshold " << threshold );
                    REQUIRE( data.size() == expected.size() );
                    bool identical = true;
                    for ( size_t i = 0u; i < data.size(); ++i )
                    {
                        identical = identical && data[i]._key == expected[i]._key && data[i]._order == expected[i]._order;
                    }
                    CHECK( identical );
                }
            }
        }
    }

#if DVD_ALLOCATION_TRACKING

    struct TaskUTWrapper
    {
        static size_t flushCallbackQueue( TaskPool& pool )
        {
            return Attorney::MainThreadTaskPool::flushCallbackQueue( pool );
        }
    };

    namespace
    {
        Memory::FrameAllocationSnapshot FinishTaskPoolTestEpoch() noexcept
        {
            Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
            {
                Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
            }
            return Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );
        }
    } // namespace

    TEST_CASE( "TaskPool tickets attribute frame-owned workers and isolate detached work", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "ALLOC_TICKET_TEST" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        // Enqueue a detached asset-style task with a deferred completion OUTSIDE the epoch.
        std::atomic_bool detachedGate{ false };
        std::atomic_bool detachedDone{ false };
        std::atomic_bool completionRan{ false };
        Task* detached = CreateTask( [&]( Task& )
        {
            while ( !detachedGate.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 1024u );
            detachedDone.store( true, std::memory_order_release );
        } );
        pool.enqueue( *detached, TaskPriority::HIGH, [&]()
        {
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 2048u );
            completionRan.store( true, std::memory_order_release );
        } );

        std::atomic_bool workerExecuted{ false };
        const auto mainId = std::this_thread::get_id();
        Attorney::AllocationTrackerTest::ScopedAllowReasonRangeForTest allowRange( 2u );
        constexpr auto allowReason = static_cast<Memory::AllowReason>( 1u );

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        {
            Memory::ScopedAllowHeapAllocation callerAllow( allowReason );
            Memory::ScopedAllocationTag callerTag( 33u );

            // Release the detached task while the epoch is open.
            detachedGate.store( true, std::memory_order_release );

            Task* parent = CreateTask( TASK_NOP );
            Task* child = CreateTask( parent, [&]( Task& )
            {
                if ( std::this_thread::get_id() != mainId )
                {
                    workerExecuted.store( true, std::memory_order_release );
                }
                // Ticket hides caller allowance; must count as disallowed with tag 33.
                Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 128u );
            } );
            pool.enqueueJoined( *child, TaskPriority::DONT_CARE_NO_IDLE );
            pool.enqueueJoined( *parent );
            pool.wait( *parent );

            while ( !detachedDone.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }
            while ( !completionRan.load( std::memory_order_acquire ) )
            {
                Divide::TaskUTWrapper::flushCallbackQueue( pool );
                std::this_thread::yield();
            }

            // Caller's allowance must still be active after waits and callback flushing.
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 64u );
        }

        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();
        CHECK( workerExecuted.load() );
        CHECK( detachedDone.load() );
        CHECK( completionRan.load() );
        CHECK( snap._valid );
        CHECK( snap._unticketedWaits == 0u );
        // Worker ticket hides caller allowance: only the ticketed child (128 B) is disallowed.
        // Detached body (1024 B) + deferred completion (2048 B) must be completely excluded.
        CHECK( snap._disallowed._count == 1u );
        CHECK( snap._disallowed._bytes == 128u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] == 2u );
        CHECK( snap._allowed[1u]._count >= 1u );
        CHECK( snap._allowed[1u]._bytes >= 64u );

        U64 tag33Bytes = 0u;
        for ( const Memory::AllocationTagBucket& b : snap._tagBuckets )
        {
            if ( b._tagId == 33u && b._count > 0u )
            {
                tag33Bytes = b._bytes;
            }
        }
        CHECK( tag33Bytes >= 192u );
    }

    TEST_CASE( "TaskPool does not ticket a plain child of a detached parent", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "ALLOC_DETACHED_PARENT_TEST" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        std::atomic_bool childStarted{ false };
        std::atomic_bool releaseChild{ false };
        std::atomic_bool childDone{ false };
        SCOPE_EXIT
        {
            releaseChild.store( true, std::memory_order_release );
        };

        Task* parent = CreateTask( TASK_NOP );
        Task* child = CreateTask( parent, [&]( Task& )
        {
            childStarted.store( true, std::memory_order_release );
            while ( !releaseChild.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 256u );
            childDone.store( true, std::memory_order_release );
        } );

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        pool.enqueue( *child, TaskPriority::DONT_CARE_NO_IDLE );
        while ( !childStarted.load( std::memory_order_acquire ) )
        {
            std::this_thread::yield();
        }
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

        releaseChild.store( true, std::memory_order_release );
        pool.enqueue( *parent );
        pool.wait( *parent );

        CHECK( snap._valid );
        CHECK( childDone.load( std::memory_order_acquire ) );
        CHECK( snap._unticketedWaits == 0u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] == 0u );
    }

    TEST_CASE( "TaskPool REALTIME inherits caller context and ignores helped unticketed tasks", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "ALLOC_REALTIME_TEST" };
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        // Block the single worker so an unticketed HIGH task sits ready for main thread helping.
        std::atomic_bool blockerEntered{ false };
        std::atomic_bool releaseBlocker{ false };
        Task* blocker = CreateTask( [&]( Task& )
        {
            blockerEntered.store( true, std::memory_order_release );
            while ( !releaseBlocker.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }
        } );
        pool.enqueue( *blocker, TaskPriority::DONT_CARE_NO_IDLE );
        while ( !blockerEntered.load( std::memory_order_acquire ) )
        {
            std::this_thread::yield();
        }

        // Queue an unticketed task before opening the epoch.
        std::atomic_bool unticketedHelped{ false };
        Task* unticketed = CreateTask( [&]( Task& )
        {
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 4096u );
            unticketedHelped.store( true, std::memory_order_release );
        } );
        pool.enqueue( *unticketed, TaskPriority::HIGH );

        Attorney::AllocationTrackerTest::ScopedAllowReasonRangeForTest allowRange( 2u );
        constexpr auto allowReason = static_cast<Memory::AllowReason>( 1u );

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        {
            Memory::ScopedAllowHeapAllocation callerAllow( allowReason );
            Memory::ScopedAllocationTag callerTag( 55u );

            // Help the unticketed task via threadWaiting() while epoch + allowance are active.
            while ( !unticketedHelped.load( std::memory_order_acquire ) )
            {
                pool.threadWaiting();
            }

            Task* rtTask = CreateTask( [&]( Task& )
            {
                Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 100u );
            } );
            pool.enqueue( *rtTask, TaskPriority::REALTIME, [&]()
            {
                Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 200u );
            } );
            // Waiting on the already-finished REALTIME task in the same epoch must not flag unticketedWaits.
            pool.wait( *rtTask );
        }

        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();
        releaseBlocker.store( true, std::memory_order_release );
        pool.waitForAllTasks( true );

        CHECK( unticketedHelped.load() );
        CHECK( snap._valid );
        CHECK( snap._unticketedWaits == 0u );
        CHECK( snap._disallowed._count == 0u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] == 2u );
        CHECK( snap._allowed[1u]._count >= 2u );
        CHECK( snap._allowed[1u]._bytes >= 300u );
    }

    TEST_CASE( "TaskPool fast-completion wait ordering and DONT_CARE_NO_IDLE requeue preserve tickets", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "ALLOC_FAST_WAIT_TEST" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        Attorney::AllocationTrackerTest::ScopedAllowReasonRangeForTest allowRange( 2u );
        constexpr auto enqueueAllow = static_cast<Memory::AllowReason>( 1u );

        SECTION( "Fast-completing enqueueJoined root retired before wait has unticketedWaits == 0" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Task* root = nullptr;
            {
                Memory::ScopedAllowHeapAllocation allowSubmit( enqueueAllow );
                root = CreateTask( [&]( Task& )
                {
                    Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 77u );
                } );
                pool.enqueueJoined( *root );
            }
            // Spin until the worker has already retired AND Finished(*root) is true.
            while ( !Finished( *root ) )
            {
                std::this_thread::yield();
            }
            pool.wait( *root );
            const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

            CHECK( snap._valid );
            CHECK( snap._unticketedWaits == 0u );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes == 77u );
        }

        SECTION( "Requeued DONT_CARE_NO_IDLE task retains its ticket for worker execution" )
        {
            // Block both workers briefly so main's threadWaiting() dequeues and requeues the DONT_CARE_NO_IDLE task.
            std::atomic_uint blockersReady{ 0u };
            std::atomic_bool releaseBlockers{ false };
            for ( U32 i = 0u; i < 2u; ++i )
            {
                pool.enqueue( *CreateTask( [&]( Task& )
                {
                    blockersReady.fetch_add( 1u, std::memory_order_acq_rel );
                    while ( !releaseBlockers.load( std::memory_order_acquire ) )
                    {
                        std::this_thread::yield();
                    }
                } ), TaskPriority::DONT_CARE_NO_IDLE );
            }
            while ( blockersReady.load( std::memory_order_acquire ) < 2u )
            {
                std::this_thread::yield();
            }

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Task* noIdle = nullptr;
            {
                Memory::ScopedAllowHeapAllocation allowSubmit( enqueueAllow );
                noIdle = CreateTask( [&]( Task& )
                {
                    Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 88u );
                } );
                pool.enqueueJoined( *noIdle, TaskPriority::DONT_CARE_NO_IDLE );
            }
            // Main calls threadWaiting(): dequeues noIdle, sees DONT_CARE_NO_IDLE + isIdleCall, requeues it.
            CHECK_FALSE( pool.threadWaiting() );
            releaseBlockers.store( true, std::memory_order_release );
            pool.wait( *noIdle );
            const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

            pool.waitForAllTasks( true );
            CHECK( snap._valid );
            CHECK( snap._unticketedWaits == 0u );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes == 88u );
        }
    }

    TEST_CASE( "Parallel_For helper tickets retire cleanly across normal, saturated, and untracked helping paths", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        SECTION( "Helper ticket retires before Parallel_For returns and carries caller tag" )
        {
            TaskPool pool{ "PF_TICKET_NORMAL" };
            REQUIRE( pool.init( 2u ) );
            SCOPE_EXIT
            {
                pool.shutdown();
            };

            const auto callerId = std::this_thread::get_id();
            std::atomic_bool helperVisited{ false };
            std::atomic_bool releaseHelper{ false };

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            {
                Memory::ScopedAllocationTag tag( 71u );
                ParallelForDescriptor desc{};
                desc._iterCount = 32u;
                desc._partitionSize = 1u;
                desc._priority = TaskPriority::HIGH;
                Parallel_For( pool, desc, [&]( const U32 start, const U32 end )
                {
                    (void)start;
                    (void)end;
                    if ( std::this_thread::get_id() == callerId )
                    {
                        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
                        while ( !helperVisited.load( std::memory_order_acquire ) && std::chrono::steady_clock::now() < deadline )
                        {
                            std::this_thread::yield();
                        }
                        releaseHelper.store( true, std::memory_order_release );
                    }
                    else
                    {
                        helperVisited.store( true, std::memory_order_release );
                        while ( !releaseHelper.load( std::memory_order_acquire ) )
                        {
                            std::this_thread::yield();
                        }
                        Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 16u );
                    }
                } );
            }
            const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

            CHECK( helperVisited.load() );
            CHECK( snap._valid );
            CHECK( ( snap._failureFlags & Memory::COVERAGE_OUTSTANDING_AT_SUSPEND ) == 0u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] >= 1u );
            U64 tag71Bytes = 0u;
            for ( const Memory::AllocationTagBucket& b : snap._tagBuckets )
            {
                if ( b._tagId == 71u && b._count > 0u )
                {
                    tag71Bytes = b._bytes;
                }
            }
            CHECK( tag71Bytes >= 16u );
        }

        SECTION( "Saturated pool leaves unstarted helpers queued past Suspend without leaking outstanding or lateAdmissions" )
        {
            TaskPool pool{ "PF_TICKET_SATURATED" };
            REQUIRE( pool.init( 2u ) );
            SCOPE_EXIT
            {
                pool.shutdown();
            };

            std::atomic_uint blockersReady{ 0u };
            std::atomic_bool releaseBlockers{ false };
            for ( U32 i = 0u; i < 2u; ++i )
            {
                pool.enqueue( *CreateTask( [&]( Task& )
                {
                    blockersReady.fetch_add( 1u, std::memory_order_acq_rel );
                    while ( !releaseBlockers.load( std::memory_order_acquire ) )
                    {
                        std::this_thread::yield();
                    }
                } ), TaskPriority::DONT_CARE_NO_IDLE );
            }
            while ( blockersReady.load( std::memory_order_acquire ) < 2u )
            {
                std::this_thread::yield();
            }

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            ParallelForDescriptor desc{};
            desc._iterCount = 16u;
            desc._partitionSize = 4u;
            desc._priority = TaskPriority::DONT_CARE_NO_IDLE;
            Parallel_For( pool, desc, []( const U32, const U32 ) {} );

            const Memory::FrameAllocationSnapshot snap1 = FinishTaskPoolTestEpoch();
            CHECK( snap1._valid );
            CHECK( ( snap1._failureFlags & Memory::COVERAGE_OUTSTANDING_AT_SUSPEND ) == 0u );

            // Now open a second epoch while releasing the saturated workers so unstarted helpers drain past closed.
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            releaseBlockers.store( true, std::memory_order_release );
            pool.waitForAllTasks( true );
            const Memory::FrameAllocationSnapshot snap2 = FinishTaskPoolTestEpoch();

            CHECK( snap2._valid );
            CHECK( snap2._lateAdmissions == 0u );
        }

        SECTION( "Main helping an untracked Parallel_For helper during an open epoch does not leak main TLS" )
        {
            TaskPool pool{ "PF_UNTRACKED_HELP" };
            REQUIRE( pool.init( 1u ) );
            SCOPE_EXIT
            {
                pool.shutdown();
            };

            // Occupy the single worker so a background thread's Parallel_For helper stays queued for main to help.
            std::atomic_bool blockerReady{ false };
            std::atomic_bool releaseBlocker{ false };
            pool.enqueue( *CreateTask( [&]( Task& )
            {
                blockerReady.store( true, std::memory_order_release );
                while ( !releaseBlocker.load( std::memory_order_acquire ) )
                {
                    std::this_thread::yield();
                }
            } ), TaskPriority::DONT_CARE_NO_IDLE );
            while ( !blockerReady.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }

            std::atomic_bool bgStarted{ false };
            std::atomic_bool releaseBg{ false };
            std::atomic_bool mainHelped{ false };
            const auto mainId = std::this_thread::get_id();

            std::thread bgThread( [&]()
            {
                ParallelForDescriptor desc{};
                desc._iterCount = 64u;
                desc._partitionSize = 1u;
                desc._priority = TaskPriority::HIGH;
                Parallel_For( pool, desc, [&]( const U32, const U32 )
                {
                    if ( std::this_thread::get_id() != mainId )
                    {
                        bgStarted.store( true, std::memory_order_release );
                        while ( !releaseBg.load( std::memory_order_acquire ) )
                        {
                            std::this_thread::yield();
                        }
                    }
                    else
                    {
                        mainHelped.store( true, std::memory_order_release );
                        Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 512u );
                        releaseBg.store( true, std::memory_order_release );
                    }
                } );
            } );

            while ( !bgStarted.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            while ( !mainHelped.load( std::memory_order_acquire ) )
            {
                pool.threadWaiting();
                std::this_thread::yield();
            }
            const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

            bgThread.join();
            releaseBlocker.store( true, std::memory_order_release );
            pool.waitForAllTasks( true );

            CHECK( mainHelped.load() );
            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 0u );
            CHECK( snap._disallowed._bytes == 0u );
        }
    }

    TEST_CASE( "TaskPool coverage failures: unticketed waits, outstanding at suspend, late admission, slot reuse", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "ALLOC_COVERAGE_TEST" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        SECTION( "TaskPool::wait on an unticketed task flags COVERAGE_UNTICKETED_JOIN" )
        {
            Task* detached = CreateTask( []( Task& ) {} );
            pool.enqueue( *detached );

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            pool.wait( *detached );
            const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

            CHECK_FALSE( snap._valid );
            CHECK( snap._unticketedWaits == 1u );
            CHECK( ( snap._failureFlags & Memory::COVERAGE_UNTICKETED_JOIN ) != 0u );
        }

        SECTION( "Admission after close is rejected and increments lateAdmissions" )
        {
            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
            CHECK_FALSE( Attorney::AllocationTrackerTest::AcquireTicket( epoch ) );
            {
                Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
            }
            const Memory::FrameAllocationSnapshot snap = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );

            CHECK_FALSE( snap._valid );
            CHECK( snap._lateAdmissions == 1u );
            CHECK( ( snap._failureFlags & Memory::COVERAGE_LATE_ADMISSION ) != 0u );
        }

        SECTION( "Suspend with outstanding ticket poisons session without waiting and next session is clean" )
        {
            std::atomic_bool workerRunning{ false };
            std::atomic_bool releaseWorker{ false };

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Task* straggler = CreateTask( [&]( Task& )
            {
                workerRunning.store( true, std::memory_order_release );
                while ( !releaseWorker.load( std::memory_order_acquire ) )
                {
                    std::this_thread::yield();
                }
                Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 999u );
            } );
            pool.enqueueJoined( *straggler, TaskPriority::DONT_CARE_NO_IDLE );
            while ( !workerRunning.load( std::memory_order_acquire ) )
            {
                std::this_thread::yield();
            }

            // Suspend while straggler holds a ticket: must return immediately and poison session.
            Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
            {
                Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
            }
            const Memory::FrameAllocationSnapshot badSnap = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );

            CHECK_FALSE( badSnap._valid );
            CHECK( ( badSnap._failureFlags & Memory::COVERAGE_OUTSTANDING_AT_SUSPEND ) != 0u );
            CHECK( Attorney::AllocationTrackerTest::IsSessionPoisoned() );
            CHECK( Attorney::AllocationTrackerTest::BeginMidFrameTracking() == 0u );

            // Release straggler cleanly and verify a freshly reset session is uncontaminated.
            releaseWorker.store( true, std::memory_order_release );
            pool.wait( *straggler );

            Attorney::AllocationTrackerTest::ResetSession();
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            const Memory::FrameAllocationSnapshot cleanSnap = FinishTaskPoolTestEpoch();
            CHECK( cleanSnap._valid );
            CHECK( cleanSnap._disallowed._count == 0u );
            CHECK( cleanSnap._disallowed._bytes == 0u );
        }

        SECTION( "Pooled Task slot reuse clears previous ticket fields" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Task* first = CreateTask( []( Task& ) {} );
            pool.enqueueJoined( *first );
            pool.wait( *first );
            CHECK( first->_allocEpoch != 0u );
            const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();
            CHECK( snap._valid );

            // Cycle through the ring buffer to force slot reuse and verify fields are zeroed.
            bool reusedCleanly = false;
            for ( U32 i = 0u; i < Config::MAX_POOLED_TASKS; ++i )
            {
                Task* t = CreateTask( []( Task& ) {} );
                const bool match = ( t == first );
                const bool clean = ( t->_allocEpoch == 0u && t->_allocTicketActive == 0u );
                pool.enqueue( *t, TaskPriority::REALTIME );
                if ( match )
                {
                    reusedCleanly = clean;
                    break;
                }
            }
            CHECK( reusedCleanly );
        }
    }

    TEST_CASE( "Task body capture uses no heap allocation inside the task slot", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "TASK_BODY_NO_ALLOC" };
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        Task* warmup = CreateTask( TASK_NOP );
        pool.enqueueJoined( *warmup, TaskPriority::HIGH );
        pool.wait( *warmup );

        std::atomic_uint result{ 0u };
        const auto work = [values = std::array<U32, 14u>{ 42u }, &result]( Task& )
        {
            result.store( values[0], std::memory_order_relaxed );
        };
        static_assert( sizeof( work ) == 64u );

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        Task* task = CreateTask( work );
        pool.enqueueJoined( *task, TaskPriority::HIGH );
        pool.wait( *task );
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

        CHECK( result.load() == 42u );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
    }

    TEST_CASE( "Joined task dispatch performs no tracked allocations after warmup", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "TASK_DISPATCH_NO_ALLOC" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        Task* warmup = CreateTask( TASK_NOP );
        pool.enqueueJoined( *warmup, TaskPriority::HIGH );
        pool.wait( *warmup );

        std::atomic_uint executions{ 0u };
        std::array<Task*, 16u> tasks{};
        for ( Task*& task : tasks )
        {
            task = CreateTask( [&executions]( Task& )
            {
                executions.fetch_add( 1u, std::memory_order_relaxed );
            } );
        }

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        for ( Task* task : tasks )
        {
            pool.enqueueJoined( *task, TaskPriority::HIGH );
            pool.wait( *task );
        }
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

        CHECK( executions.load() == tasks.size() );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
        CHECK( snap._disallowed._bytes == 0u );
    }

    TEST_CASE( "Task completion owns a move-only capture without allocating on submission", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "TASK_COMPLETION_NO_ALLOC" };
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        Task* warmup = CreateTask( TASK_NOP );
        pool.enqueue( *warmup, TaskPriority::DONT_CARE_NO_IDLE, [] {} );
        pool.wait( *warmup );
        REQUIRE( TaskUTWrapper::flushCallbackQueue( pool ) == 1u );

        auto value = std::make_unique<U32>( 42u );
        U32 result = 0u;
        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        Task* task = CreateTask( TASK_NOP );
        pool.enqueue( *task, TaskPriority::DONT_CARE_NO_IDLE, [value = MOV( value ), &result]
        {
            result = *value;
        } );
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();
        pool.wait( *task );
        const U32 beforeFlush = result;
        const size_t completions = TaskUTWrapper::flushCallbackQueue( pool );

        CHECK( beforeFlush == 0u );
        CHECK( completions == 1u );
        CHECK( result == 42u );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
    }

    TEST_CASE( "Worker-assisted Parallel_For performs no tracked global-new allocations after warmup", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "PF_NO_ALLOC" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        const auto caller = std::this_thread::get_id();
        std::atomic_bool workerVisited{ false };
        std::atomic_uint partitions{ 0u };
        const DELEGATE<void, U32, U32> work = [&]( const U32, const U32 )
        {
            if ( std::this_thread::get_id() != caller )
            {
                workerVisited.store( true );
            }
            partitions.fetch_add( 1u, std::memory_order_relaxed );
        };
        ParallelForDescriptor desc{};
        desc._iterCount = 64u;
        desc._partitionSize = 1u;
        desc._priority = TaskPriority::HIGH;

        for ( U32 i = 0u; i < 64u; ++i )
        {
            Parallel_For( pool, desc, work );
        }
        REQUIRE( WaitForFreeParallelForStates( pool, Config::MAX_PARALLEL_FOR_STATES ) );
        partitions.store( 0u );
        workerVisited.store( false );
        const DELEGATE<void, U32, U32> rendezvous = [&]( const U32 start, const U32 end )
        {
            work( start, end );
            if ( std::this_thread::get_id() == caller && !workerVisited.load() )
            {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
                while ( !workerVisited.load() && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::yield();
                }
            }
        };

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        constexpr U32 calls = 16u;
        Parallel_For( pool, desc, rendezvous );
        for ( U32 i = 1u; i < calls; ++i )
        {
            Parallel_For( pool, desc, work );
        }
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

        CHECK( workerVisited.load() );
        CHECK( partitions.load() == calls * desc._iterCount );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
        CHECK( snap._disallowed._bytes == 0u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
    }

    TEST_CASE( "Parallel_For keeps an oversized callable off the heap", "[threading][mid_frame_alloc]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "PF_NO_HEAP" };
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        // Larger than the MSVC std::function small-object buffer, so the old DELEGATE parameter allocated.
        std::array<const void*, 12u> captures{};
        std::atomic_uint hits{ 0u };

        const auto work = [&hits, captures]( const U32 start, const U32 end )
        {
            hits.fetch_add( end - start, std::memory_order_relaxed );
            if ( captures[0] != nullptr )
            {
                hits.fetch_add( 1u, std::memory_order_relaxed );
            }
        };
        const DELEGATE<void, U32, U32> delegate = work;
        const auto constMutable = [&hits]( const U32 start, const U32 end ) mutable
        {
            hits.fetch_add( end - start, std::memory_order_relaxed );
        };

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        ParallelForDescriptor desc{};
        desc._iterCount = 32u;
        desc._partitionSize = 8u;
        desc._priority = TaskPriority::HIGH;
        Parallel_For( pool, desc, decltype(work){ work } );
        Parallel_For( pool, desc, delegate );
        Parallel_For( pool, desc, constMutable );
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

        CHECK( hits.load() == 96u );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
        CHECK( snap._disallowed._bytes == 0u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
    }

    TEST_CASE( "ParallelStableSort allocates nothing after its scratch buffer is sized", "[threading][mid_frame_alloc][parallel_sort]" )
    {
        platformInitRunListener::PlatformInit();
        Attorney::AllocationTrackerTest::ResetSession();
        SCOPE_EXIT
        {
            Attorney::AllocationTrackerTest::ResetSession();
        };

        TaskPool pool{ "SORT_NO_HEAP" };
        REQUIRE( pool.init( 3u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        const vector<SortTestItem> input = MakeSortTestInput( 4096u, 64u, 0xC0FFEEu );
        vector<SortTestItem> data = input;
        vector<SortTestItem> scratch( input.size() );
        const ParallelSortDescriptor descriptor
        {
            ._parallelThreshold = 256u,
            ._minPartitionSize = 128u,
            ._priority = TaskPriority::HIGH
        };
        ParallelStableSort( pool, data.data(), data.size(), scratch.data(), descriptor, SortTestItemLess );

        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        bool sorted = true;
        for ( U32 frame = 0u; frame < 8u; ++frame )
        {
            eastl::copy( input.begin(), input.end(), data.begin() );
            ParallelStableSort( pool, data.data(), data.size(), scratch.data(), descriptor, SortTestItemLess );
            sorted = sorted && eastl::is_sorted( data.begin(), data.end(), SortTestItemLess );
        }
        const Memory::FrameAllocationSnapshot snap = FinishTaskPoolTestEpoch();

        CHECK( sorted );
        CHECK( snap._valid );
        CHECK( snap._disallowed._count == 0u );
        CHECK( snap._disallowed._bytes == 0u );
        CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
    }
#endif
}
