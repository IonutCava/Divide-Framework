// Copyright (c) 2026 DIVIDE-Studio

#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Headers/SDLEventManager.h"

#include <bit>
#include <iostream>

namespace Divide
{
    namespace
    {
        std::atomic_uint g_taskIDCounter = 0u;

        // Lazily allocates a single contiguous flat array per thread that uses AllocateTask,
        // keeping cache locality without reserving 8 MiB of static TLS (.tbss) on every OS thread.
        thread_local std::unique_ptr<Task[]> g_taskAllocator;
        thread_local U32 g_allocatedTasks = 0u;
        thread_local U32 g_parallelForHelperBlocks = 0u;

        template<typename Predicate>
        void WaitForSignal( Mutex& mutex,
                            std::condition_variable& finished,
                            std::atomic_uint& waiterCount,
                            const std::chrono::milliseconds timeout,
                            Predicate&& predicate )
        {
            waiterCount.fetch_add( 1u, std::memory_order_seq_cst );
            SCOPE_EXIT
            {
                waiterCount.fetch_sub( 1u, std::memory_order_seq_cst );
            };

            if ( predicate() )
            {
                return;
            }

            UniqueLock<Mutex> lock( mutex );
            if ( timeout.count() > 0 )
            {
                finished.wait_for( lock, timeout, FWD( predicate ) );
            }
            else
            {
                finished.wait( lock, FWD( predicate ) );
            }
        }

        void WaitForChildren( Mutex& mutex,
                              std::condition_variable& finished,
                              std::atomic_uint& waiterCount,
                              const Task& task )
        {
            const U32 pendingJobs = task._unfinishedJobs.load();
            if ( pendingJobs <= 1u )
            {
                return;
            }

            WaitForSignal( mutex, finished, waiterCount, std::chrono::milliseconds( 2 ), [&task, pendingJobs]() noexcept
            {
                return task._unfinishedJobs.load() != pendingJobs;
            } );
        }
    }

    TaskPool::TaskPool( const std::string_view workerName )
        : _threadNamePrefix( workerName )
    {
        _isRunning.store(false);
    }

    TaskPool::~TaskPool()
    {
        DIVIDE_ASSERT( _activeThreads.load() == 0u, "Task pool is still active! Threads should be joined before destroying the pool. Call TaskPool::shutdown() first");
    }

    bool TaskPool::init( const size_t threadCount, DELEGATE<void, size_t, const std::thread::id&>&& onThreadCreateCbk )
    {
        shutdown();
        if (threadCount == 0u)
        {
            return false;
        }

        _workerLimit.store( U32_MAX, std::memory_order_release );
        _isRunning.store(true);
        _threads.reserve( threadCount );

        for (size_t idx = 0u; idx < threadCount; ++idx )
        {
            _threads.emplace_back
            (
                [&, idx]
                {
                    const auto threadName = Util::StringFormat( "{}_{}", _threadNamePrefix, idx );
                    Profiler::OnThreadStart( threadName );


                    SetThreadName( threadName );

                    if (onThreadCreateCbk)
                    {
                        onThreadCreateCbk( idx, std::this_thread::get_id() );
                    }

                    _activeThreads.fetch_add( 1u ) ;
                    while ( _isRunning.load() )
                    {
                        const U32 limit = _workerLimit.load( std::memory_order_acquire );
                        if ( idx >= limit )
                        {
                            _workerLimit.wait( limit, std::memory_order_acquire );
                            continue;
                        }

                        if ( !_queuedTasks.wait( Time::MillisecondsToMicroseconds<I64>( Config::TASK_WORKER_IDLE_WAIT_MS ) ) )
                        {
                            Memory::OnThreadIdle();
                            continue;
                        }

                        // The limit may have dropped while this worker slept. Leave the task to a worker below it.
                        if ( idx >= _workerLimit.load( std::memory_order_acquire ) )
                        {
                            _queuedTasks.signal();
                            continue;
                        }

                        if ( !executeOneTask( false ) )
                        {
                            std::this_thread::yield();
                        }
                    }

                    Profiler::OnThreadStop();
                    _activeThreads.fetch_sub( 1u );
                }
            );
        }

        WAIT_FOR_CONDITION(_activeThreads.load() == threadCount, false);
        
        return true;
    }

    TaskPool::ParallelForStateRef TaskPool::acquireParallelForState() noexcept
    {
        static_assert( std::has_single_bit( Config::MAX_PARALLEL_FOR_STATES ) );
        constexpr U32 mask = Config::MAX_PARALLEL_FOR_STATES - 1u;

        const U32 first = _parallelForCursor.fetch_add( 1u, std::memory_order_relaxed );
        for ( U32 i = 0u; i < Config::MAX_PARALLEL_FOR_STATES; ++i )
        {
            ParallelForState& slot = _parallelForStates[( first + i ) & mask];
            U32 expected = 0u;
            if ( slot._refs.load( std::memory_order_relaxed ) == 0u &&
                 slot._refs.compare_exchange_strong( expected, 1u, std::memory_order_acquire, std::memory_order_relaxed ) )
            {
                return ParallelForStateRef{ &slot };
            }
        }
        return {};
    }

    U32 TaskPool::freeParallelForStateCount() const noexcept
    {
        U32 free = 0u;
        for ( const ParallelForState& slot : _parallelForStates )
        {
            free += slot._refs.load( std::memory_order_acquire ) == 0u ? 1u : 0u;
        }
        return free;
    }

    void TaskPool::activeWorkerLimit( const U32 limit ) noexcept
    {
        _workerLimit.store( std::max( limit, 1u ), std::memory_order_release );
        _workerLimit.notify_all();
    }

    U32 TaskPool::activeWorkerCount() const noexcept
    {
        return std::min( to_U32( _threads.size() ), _workerLimit.load( std::memory_order_acquire ) );
    }

    void TaskPool::shutdown()
    {
        join();
        _threads.clear();

        // join() signals sleeping workers without queueing work. A restarted pool needs one count per task left behind.
        while ( _queuedTasks.tryWait() )
        {
            NOP();
        }
        _queuedTasks.signal( to_I64( _normalQueue.size_approx() + _highPriorityqueue.size_approx() ) );

        Completion discarded;
        while ( _threadedCallbackBuffer.try_dequeue( discarded ) )
        {
            discarded = {};
        }
    }

    void TaskPool::waitForAllTasks(const bool flushCallbacks)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Threading);

        if (!_isRunning.load())
        {
            return;
        }

        if (flushCallbacks)
        {
            DIVIDE_ASSERT(Runtime::isMainThread());
            using namespace std::chrono_literals;
            do
            {
                while ( _outstandingTaskCount.load() > 0u )
                {
                    PlatformContextIdleCall();
                    flushCallbackQueue();

                    WaitForSignal( _taskFinishedMutex, _taskFinishedCV, _waiterCount, 2ms, [this]() noexcept
                    {
                        return _outstandingTaskCount.load() == 0u;
                    } );
                }
                // A completion may submit more work, including work with its own completion.
            } while ( flushCallbackQueue() != 0u );
        }
        else if (_outstandingTaskCount.load() > 0u)
        {
            WaitForSignal(_taskFinishedMutex, _taskFinishedCV, _waiterCount, std::chrono::milliseconds(0), [this]() noexcept
            {
                return _outstandingTaskCount.load() == 0u;
            });
        }
    }

    void TaskPool::join()
    {
        waitForAllTasks( true );

        _isRunning.store(false);
        _workerLimit.store( U32_MAX, std::memory_order_release );
        _workerLimit.notify_all();
        _queuedTasks.signal( to_I64( _threads.size() ) );

        WAIT_FOR_CONDITION(_activeThreads.load() == 0u, false);

        for (std::thread& thread : _threads)
        {
            if (thread.joinable())
            {
                thread.join();
            }

        }

        WAIT_FOR_CONDITION(_activeThreads.load() == 0u, false);
    }

    void TaskPool::enqueue( Task& task,
                            const TaskPriority priority,
                            Completion&& onCompletionFunction,
                            const QueueFailure onFailure )
    {
        enqueueInternal( task, priority, MOV( onCompletionFunction ), false, onFailure );
    }

    void TaskPool::enqueueJoined( Task& task, const TaskPriority priority )
    {
        enqueueInternal( task, priority, {}, true );
    }

    void TaskPool::enqueueInternal( Task& task,
                                    const TaskPriority priority,
                                    Completion&& onCompletionFunction,
                                    const bool joinedRoot,
                                    const QueueFailure onFailure )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

        const bool allowInline = onFailure == QueueFailure::RUN_INLINE;
        DIVIDE_ASSERT( !allowInline || ( !joinedRoot && task._parent == nullptr && !onCompletionFunction && task._unfinishedJobs.load() == 1u ) );
        DIVIDE_ASSERT( allowInline || _isRunning.load(), "TaskPool::enqueue error: Task pool is not running!" );

        const bool realtime = priority == TaskPriority::REALTIME;
        if (realtime) [[unlikely]]
        {
            while (task._unfinishedJobs.load() > 1u)
            {
                if (Runtime::isMainThread())
                {
                    PlatformContextIdleCall();
                    if (flushCallbackQueue() == 0u && !threadWaiting())
                    {
                        WaitForChildren( _taskFinishedMutex, _taskFinishedCV, _waiterCount, task );
                    }
                }
                else if (!threadWaiting())
                {
                    WaitForChildren( _taskFinishedMutex, _taskFinishedCV, _waiterCount, task );
                }
            }

#if DVD_ALLOCATION_TRACKING
            task._allocEpoch = Attorney::AllocationTrackerTaskPool::CurrentThreadEpoch();
            task._allocTicketActive = 0u;
#endif
            _outstandingTaskCount.fetch_add( 1u );
            runTask( task, {}, true );
            if (onCompletionFunction)
            {
                onCompletionFunction();
            }
            return;
        }

#if DVD_ALLOCATION_TRACKING
        const U32 submitEpoch = Attorney::AllocationTrackerTaskPool::CurrentThreadEpoch();
        const bool inheritsParentTicket = task._parent != nullptr &&
                                          task._parent->_allocTicketActive.load( std::memory_order_acquire ) != 0u &&
                                          task._parent->_allocEpoch == submitEpoch;
        if ( submitEpoch != 0u && ( joinedRoot || inheritsParentTicket ) )
        {
            if ( Attorney::AllocationTrackerTaskPool::AcquireTicket( submitEpoch ) )
            {
                task._allocEpoch = submitEpoch;
                task._allocTag = Attorney::AllocationTrackerTaskPool::CurrentThreadTag();
                task._allocTicketActive = 1u;
            }
        }
#else
        DIVIDE_UNUSED( joinedRoot );
#endif

        PoolTask poolTask{ QueuedTask{ &task, priority, MOV( onCompletionFunction ) } };

        // Count before publication so a drain cannot miss queued or just-dequeued work.
        _outstandingTaskCount.fetch_add( 1u );
        if ( ( allowInline && !_isRunning.load() ) || !pushTask( MOV( poolTask ), priority ) ) [[unlikely]]
        {
            if ( allowInline )
            {
                runTask( task, {}, true );
                return;
            }
            finishTask();
#if DVD_ALLOCATION_TRACKING
            if ( task._allocTicketActive != 0u )
            {
                task._allocTicketActive = 0u;
                Attorney::AllocationTrackerTaskPool::RetireTicket();
            }
            task._allocEpoch = 0u;
            DIVIDE_UNEXPECTED_CALL_MSG( "TaskPool::enqueue failed to enqueue task!" );
#else
            DIVIDE_ASSERT( false, "TaskPool::enqueue failed to enqueue task!" );
#endif
        }
    }

    bool TaskPool::runQueuedTask( QueuedTask& work, const bool isIdleCall )
    {
        Task& task = *work._task;
        while ( task._unfinishedJobs.load() > 1u )
        {
            if ( isIdleCall )
            {
                return false;
            }
            if ( !threadWaiting() )
            {
                WaitForChildren( _taskFinishedMutex, _taskFinishedCV, _waiterCount, task );
            }
        }

        if ( work._priority == TaskPriority::DONT_CARE_NO_IDLE && isIdleCall )
        {
            return false;
        }

        runTask( task, MOV( work._onCompletion ), false );
        return true;
    }

    void TaskPool::runTask( Task& task, Completion&& onCompletionFunction, const bool inlineRealtime )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

#if DVD_ALLOCATION_TRACKING
        Attorney::AllocationTrackerTaskPool::ScopedTaskExecution execGuard(
            task._allocEpoch, task._allocTag, task._allocTicketActive != 0u, !inlineRealtime );

        {
            SCOPE_EXIT
            {
                if ( !inlineRealtime )
                {
                    if ( task._allocTicketActive != 0u )
                    {
                        task._allocTicketActive = 0u;
                        Attorney::AllocationTrackerTaskPool::RetireTicket();
                    }
                    execGuard.clearToUntracked();
                }
            };

            if ( task._callback ) [[likely]]
            {
                Memory::ScopedFrameArenaWorkUnit arenaUnit{};
                task._callback( task );
                task._callback = {}; //< Needed to cleanup any stale resources (e.g. captured by lambdas)
            }
        }
#else
        DIVIDE_UNUSED( inlineRealtime );
        if (task._callback ) [[likely]]
        {
            Memory::ScopedFrameArenaWorkUnit arenaUnit{};
            task._callback( task );
            task._callback = {}; //< Needed to cleanup any stale resources (e.g. captured by lambdas)
        }
#endif

        if (task._parent != nullptr)
        {
            task._parent->_unfinishedJobs.fetch_sub(1);
        }

        if (onCompletionFunction)
        {
            DIVIDE_EXPECTED_CALL( _threadedCallbackBuffer.enqueue( MOV(onCompletionFunction) ) );
            // A minimised main loop sleeps on window events; wake it so the completion runs promptly
            SDLEventManager::wakeWaitingThread();
        }

        task._unfinishedJobs.fetch_sub(1);
        finishTask();
    }

    void TaskPool::finishTask()
    {
        _outstandingTaskCount.fetch_sub( 1u );

        if ( _waiterCount.load( std::memory_order_seq_cst ) > 0u )
        {
            LockGuard<Mutex> lock(_taskFinishedMutex);
            _taskFinishedCV.notify_all();
        }
    }

    void TaskPool::wait( const Task& task )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

#if DVD_ALLOCATION_TRACKING
        const U32 waitEpoch = Attorney::AllocationTrackerTaskPool::CurrentThreadEpoch();
        if ( waitEpoch != 0u && task._allocEpoch != waitEpoch )
        {
            Attorney::AllocationTrackerTaskPool::RecordUnticketedWait();
        }
#endif

        using namespace std::chrono_literals;
        while ( !Finished( task ) )
        {
            PlatformContextIdleCall();
            if ( threadWaiting() )
            {
                continue;
            }

            WaitForSignal( _taskFinishedMutex, _taskFinishedCV, _waiterCount, 2ms, [&task]() noexcept
            {
                return Finished( task );
            } );
        }
    }

    size_t TaskPool::flushCallbackQueue()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

        DIVIDE_ASSERT( Runtime::isMainThread() );

        constexpr size_t maxDequeueItems = 16u;
        std::array<Completion, maxDequeueItems> completedCallbacks{};

        size_t ret = 0u;
        while ( true )
        {
            const size_t count = _threadedCallbackBuffer.try_dequeue_bulk( completedCallbacks.data(), maxDequeueItems );
            if ( count == 0u )
            {
                break;
            }

            for ( size_t i = 0u; i < count; ++i )
            {
                if ( completedCallbacks[i] )
                {
#if DVD_ALLOCATION_TRACKING
                    Attorney::AllocationTrackerTaskPool::ScopedTaskExecution untrackedCompletion(
                        0u, Memory::UNTAGGED_ALLOCATION_TAG, false );
#endif
                    completedCallbacks[i]();
                    completedCallbacks[i] = {};
                }
            }

            ret += count;
        }

        return ret;
    }

    Task* TaskPool::AllocateTask( Task* parentTask, Task::Body&& func ) noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

        if ( parentTask != nullptr )
        {
            parentTask->_unfinishedJobs.fetch_add( 1u );
        }

        if ( g_taskAllocator == nullptr )
        {
            g_taskAllocator = std::make_unique<Task[]>( Config::MAX_POOLED_TASKS );
        }

        U32 idx = 0u;
        Task* task = nullptr;
        do
        {
            idx = g_allocatedTasks++ & (Config::MAX_POOLED_TASKS - 1u);
            Task& crtTask = g_taskAllocator[idx];

            U32 expected = 0u;
            if ( crtTask._unfinishedJobs.compare_exchange_strong( expected, 1u ) )
            {
                task = &crtTask;
            }
        }
        while ( task == nullptr );

#if DVD_ALLOCATION_TRACKING
        task->_allocEpoch = 0u;
        task->_allocTag = Memory::UNTAGGED_ALLOCATION_TAG;
        task->_allocTicketActive = 0u;
#endif
        task->_parent = parentTask;

        if (task->_globalId == Task::INVALID_TASK_ID)
        {
            task->_globalId = g_taskIDCounter.fetch_add(1u);
        }
        task->_callback = MOV( func );
        return task;
    }

    bool TaskPool::threadWaiting()
    {
        return _queuedTasks.tryWait() && executeOneTask( true );
    }

    void TaskPool::PushParallelForHelperBlock() noexcept
    {
        ++g_parallelForHelperBlocks;
    }

    void TaskPool::PopParallelForHelperBlock() noexcept
    {
        DIVIDE_ASSERT( g_parallelForHelperBlocks > 0u );
        --g_parallelForHelperBlocks;
    }

    bool TaskPool::executeOneTask( const bool isIdleCall )
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Threading);

        PoolTask task{ std::in_place_type<QueuedTask> };
        TaskPriority priorityOut = TaskPriority::DONT_CARE;

        if ( !deque( task, priorityOut ) )
        {
            return false;
        }

        auto* helper = std::get_if<ParallelForStateRef>( &task );
        const bool executed = helper != nullptr
                            ? ( *helper )->runHelper( isIdleCall )
                            : runQueuedTask( std::get<QueuedTask>( task ), isIdleCall );
        if ( !executed )
        {
#if DVD_ALLOCATION_TRACKING
            if ( !pushTask( MOV( task ), priorityOut ) )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "TaskPool::executeOneTask failed to requeue task!" );
            }
#else
            DIVIDE_EXPECTED_CALL( pushTask( MOV( task ), priorityOut ) );
#endif
            return false;
        }

        return true;
    }

    bool TaskPool::pushTask( PoolTask&& task, const TaskPriority priority )
    {
        if ( !getQueue( priority ).enqueue( MOV( task ) ) ) [[unlikely]]
        {
            return false;
        }

        // Signal after publishing: a worker that takes the count must be able to find the task
        _queuedTasks.signal();
        return true;
    }

    bool TaskPool::deque( PoolTask& taskOut, TaskPriority& priorityOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

        // The count reserves one queued task for this thread, but a queue can look empty for a moment while other threads use it
        do
        {
            if ( _highPriorityqueue.try_dequeue( taskOut ) )
            {
                priorityOut = TaskPriority::HIGH;
                return true;
            }
            if ( _normalQueue.try_dequeue( taskOut ) )
            {
                priorityOut = TaskPriority::DONT_CARE;
                return true;
            }
        }
        while ( _isRunning.load() );

        // Shutdown signals carry no task
        return false;
    }

    void TaskPool::ParallelForState::runPartitions()
    {
        for ( U32 part = _next.fetch_add( 1u ); part < _partitionCount; part = _next.fetch_add( 1u ) )
        {
            const U32 start = part * _partitionSize;
            const U32 end = start + std::min( _partitionSize, _count - start );
            ( *_callback )( start, end );
        }
    }

    bool TaskPool::ParallelForState::runHelper( const bool isIdleCall )
    {
        U32 active = _active.load( std::memory_order_acquire );
        while ( ( active & CLOSED ) == 0u )
        {
            if ( isIdleCall && ( _priority == TaskPriority::DONT_CARE_NO_IDLE || g_parallelForHelperBlocks > 0u ) )
            {
                return false;
            }
            if ( _active.compare_exchange_weak( active, active + 1u, std::memory_order_acq_rel ) )
            {
                SCOPE_EXIT
                {
                    const U32 remaining = _active.fetch_sub( 1u, std::memory_order_seq_cst ) - 1u;
                    if ( remaining == CLOSED && _pool->_waiterCount.load( std::memory_order_seq_cst ) > 0u )
                    {
                        LockGuard<Mutex> lock( _pool->_taskFinishedMutex );
                        _pool->_taskFinishedCV.notify_all();
                    }
                };
#if DVD_ALLOCATION_TRACKING
                ParallelForHelperTicket helperTicket( _allocEpoch, _allocTag );
#endif
                Memory::ScopedFrameArenaWorkUnit arenaUnit{};
                runPartitions();
                return true;
            }
        }
        return true;
    }

    void RunParallelFor( TaskPool& pool, const ParallelForDescriptor& descriptor, ParallelForCallback& callback )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Threading );

        if ( descriptor._iterCount == 0u ) [[unlikely]]
        {
            return;
        }

        const U32 crtPartitionSize = std::min( std::max( descriptor._partitionSize, 1u ), descriptor._iterCount );
        const U32 partitionCount = 1u + ( descriptor._iterCount - 1u ) / crtPartitionSize;
        if ( partitionCount == 1u )
        {
            callback( 0u, descriptor._iterCount );
            return;
        }

        constexpr U32 closed = TaskPool::ParallelForState::CLOSED;
        TaskPool::ParallelForStateRef state = descriptor._priority == TaskPriority::REALTIME || pool._threads.empty()
                                           ? TaskPool::ParallelForStateRef{} : pool.acquireParallelForState();
        if ( !state )
        {
            for ( U32 start = 0u; start < descriptor._iterCount; )
            {
                const U32 end = start + std::min( crtPartitionSize, descriptor._iterCount - start );
                callback( start, end );
                start = end;
            }
            return;
        }

        state->_callback = &callback;
        state->_pool = &pool;
        state->_count = descriptor._iterCount;
        state->_partitionSize = crtPartitionSize;
        state->_partitionCount = partitionCount;
        state->_priority = descriptor._priority;
#if DVD_ALLOCATION_TRACKING
        state->_allocEpoch = TaskPool::CurrentAllocEpoch();
        state->_allocTag = TaskPool::CurrentAllocTag();
#endif
        state->_next.store( 0u, std::memory_order_relaxed );
        state->_active.store( 0u, std::memory_order_relaxed );

        SCOPE_EXIT
        {
            state->_active.fetch_or( closed, std::memory_order_seq_cst );
            while ( ( state->_active.load( std::memory_order_seq_cst ) & ~closed ) != 0u )
            {
                if ( Runtime::isMainThread() )
                {
                    PlatformContextIdleCall();
                }
                if ( pool.threadWaiting() )
                {
                    continue;
                }

                WaitForSignal( pool._taskFinishedMutex, pool._taskFinishedCV, pool._waiterCount,
                               std::chrono::milliseconds( 2 ), [&state]() noexcept
                {
                    return ( state->_active.load( std::memory_order_seq_cst ) & ~TaskPool::ParallelForState::CLOSED ) == 0u;
                } );
            }
            state->_callback = nullptr;
        };

        const U32 helpers = std::min( partitionCount - 1u, pool.activeWorkerCount() );
        for ( U32 i = 0u; i < helpers; ++i )
        {
            DIVIDE_EXPECTED_CALL( pool.pushTask( TaskPool::PoolTask{ state }, descriptor._priority ) );
        }
        state->runPartitions();
    }
} //namespace Divide
