/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_TASK_POOL_H_
#define DVD_TASK_POOL_H_

#include "Platform/Threading/Headers/Task.h"

#include <concurrentqueue/moodycamel/concurrentqueue.h>
#include <concurrentqueue/moodycamel/lightweightsemaphore.h>

#include <variant>

namespace Divide {

namespace Attorney {
    class MainThreadTaskPool;
}

class Kernel;
class PlatformContext;

struct TaskUTWrapper;

struct ParallelForDescriptor
{
    /// For loop iteration count
    U32 _iterCount = 0u;
    /// How many elements should we process per async task
    U32 _partitionSize = 0u;
    /// Each async task will start with the same priority specified here
    TaskPriority _priority = TaskPriority::DONT_CARE;
};

class TaskGroup final : private NonCopyable
{
  public:
    explicit TaskGroup(TaskPool& pool) noexcept;
    ~TaskGroup();

    template<typename Predicate>
    void enqueue(Predicate&& function);
    void wait();
    [[nodiscard]] bool empty() const noexcept { return _parent == nullptr; }

  private:
    TaskPool& _pool;
    Task* _parent = nullptr;
};

// Invoked through a function pointer so Parallel_For can keep the callable on the caller's stack.
// ParallelForState is one 64-byte slot and cannot store a std::function, and std::function
// heap-allocates once the lambda exceeds the MSVC small-object buffer.
struct ParallelForCallback
{
    using InvokeFn = void ( * )( ParallelForCallback&, U32, U32 );
    InvokeFn _invoke{ nullptr };

    void operator()( const U32 start, const U32 end )
    {
        _invoke( *this, start, end );
    }
};

class TaskPool final : public GUIDWrapper {
  public:
     using Completion = TaskDetail::TaskCallback<Config::TASK_COMPLETION_INLINE_BYTES>;
 
  public:
    explicit TaskPool(std::string_view workerName);
    ~TaskPool();

  public:
    /// <summary>
    /// Allocates a new Task and assigns it a delegate function to execute. A parent task can be optionally specified, which will be used to track dependencies between tasks.
    /// </summary>
    /// <param name="parentTask">A pointer to the parent Task, or nullptr if there is no parent.</param>
    /// <param name="func">A delegate representing the function to be executed by the new Task. The delegate takes a reference to the Task as its parameter.</param>
    /// <returns>A pointer to the newly allocated Task.</returns>
    static Task* AllocateTask(Task* parentTask, Task::Body&& func ) noexcept;

    enum class QueueFailure : U8
    {
        REPORT,
        RUN_INLINE
    };

    /// RUN_INLINE allows a standalone task without a completion callback to run on the caller if submission fails.
    /// REALTIME tasks and their completion callbacks run on the caller; other callbacks run on the main thread.
    void enqueue( Task& task,
                  TaskPriority priority = TaskPriority::DONT_CARE,
                  Completion&& onCompletionFunction = {},
                  QueueFailure onFailure = QueueFailure::REPORT );
    /// Enqueue a task that the caller will join via wait() within the current frame (a root, or a child of a joined graph).
    /// Only joined enqueues and children of a parent holding an active frame ticket are tracked; plain enqueue() of a task with a detached parent is not.
    void enqueueJoined(Task& task, TaskPriority priority = TaskPriority::DONT_CARE);
    void wait(const Task& task);

    /// <summary>
    /// Initializes the thread pool with a specified number of threads (must be >0) and an optional callback for thread creation.
    /// If the pool is already initialized, this function will shutdown existing threads cleanly (finishing off any pending tasks) and recreate them.
    /// </summary>
    /// <param name="threadCount">The number of threads to create and initialize.</param>
    /// <param name="onThreadCreate">An optional delegate that is called when a thread is created. Receives the thread index and the thread's ID as arguments.</param>
    /// <returns>True if initialization succeeds; otherwise, false.</returns>
    bool init(size_t threadCount, DELEGATE<void, size_t, const std::thread::id&>&& onThreadCreate = {});

    /// <summary>
    /// Shuts down the thread pool, waiting for all tasks to finish and cleaning up resources.
    /// </summary>
    void shutdown();

    /// <summary>
    /// Called by a task that isn't doing anything (e.g. waiting on child tasks).
    /// Poll for another eligible task without blocking, then return to the previous execution point.
    /// </summary>
    /// <returns>Returns true if a task was executed, false otherwise.</returns>
    bool threadWaiting();

    /// While a thread holds a block, its threadWaiting() calls leave Parallel_For helpers queued.
    /// A thread that owns an exclusive resource must not pick up unrelated fan-out work that may ask for the same resource.
    /// Skipping helpers never stalls a Parallel_For: its caller runs every partition no helper claimed.
    static void PushParallelForHelperBlock() noexcept;
    static void PopParallelForHelperBlock() noexcept;

    /// <summary>
    /// Wait for all jobs to finish and optionally flush the callback queue.
    /// </summary>
    /// <param name="flushCallbacks">Optional parameter.  If flushCallbacks is true, this function MUST BE CALLED FROM THE MAIN THREAD as it will call flushCallbackQueue() internally</param>
    void waitForAllTasks(bool flushCallbacks = false);

    /// Number of Parallel_For state slots not referenced by a caller or queued helper.
    [[nodiscard]] U32 freeParallelForStateCount() const noexcept;

    /// Workers whose index is at or above the limit park between tasks until it rises. The pool keeps every thread it
    /// was created with, so a raised limit takes effect without creating threads. Limits below 1 are raised to 1.
    void activeWorkerLimit( U32 limit ) noexcept;
    /// Workers allowed to run tasks: the thread count, or the active worker limit when it is lower.
    [[nodiscard]] U32 activeWorkerCount() const noexcept;

    PROPERTY_R( vector<std::thread>, threads );

  protected:
    friend class Attorney::MainThreadTaskPool;
    /// <summary>
    /// Flushes the callback queue, executing all pending callbacks. Must be called from the main thread.
    /// </summary>
    /// <returns>Returns the number of callbacks processed</returns>
    size_t flushCallbackQueue();

  private:
    //ToDo: replace all friend class declarations with attorneys -Ionut;
    friend struct Task;
    friend void RunParallelFor(TaskPool& pool, const ParallelForDescriptor& descriptor, ParallelForCallback& callback);

    struct alignas( 64 ) ParallelForState
    {
        static constexpr U32 CLOSED = 1u << 31u;

        void runPartitions();
        bool runHelper( bool isIdleCall );

        ParallelForCallback* _callback{ nullptr };
        TaskPool* _pool{ nullptr };
        U32 _count{ 0u };
        U32 _partitionSize{ 0u };
        U32 _partitionCount{ 0u };
#if DVD_ALLOCATION_TRACKING
        U32 _allocEpoch{ 0u };
        U16 _allocTag{ Memory::UNTAGGED_ALLOCATION_TAG };
#endif
        TaskPriority _priority{ TaskPriority::DONT_CARE };
        std::atomic_uint _next{ 0u };
        std::atomic_uint _active{ 0u };
        std::atomic_uint _refs{ 0u };
    };

    static_assert( sizeof( ParallelForState ) == 64u );

    /// Intrusive reference to a pool-owned ParallelForState. A slot is reusable once every reference is released.
    class ParallelForStateRef
    {
      public:
        ParallelForStateRef() noexcept = default;
        explicit ParallelForStateRef( ParallelForState* state ) noexcept : _state( state ) {}
        ParallelForStateRef( const ParallelForStateRef& other ) noexcept : _state( other._state )
        {
            if ( _state != nullptr )
            {
                _state->_refs.fetch_add( 1u, std::memory_order_relaxed );
            }
        }
        ParallelForStateRef( ParallelForStateRef&& other ) noexcept : _state( other._state ) { other._state = nullptr; }
        ParallelForStateRef& operator=( ParallelForStateRef other ) noexcept
        {
            std::swap( _state, other._state );
            return *this;
        }
        ~ParallelForStateRef()
        {
            if ( _state != nullptr )
            {
                _state->_refs.fetch_sub( 1u, std::memory_order_acq_rel );
            }
        }

        [[nodiscard]] explicit operator bool() const noexcept { return _state != nullptr; }
        [[nodiscard]] ParallelForState* operator->() const noexcept { return _state; }
        [[nodiscard]] ParallelForState& operator*() const noexcept { return *_state; }

      private:
        ParallelForState* _state{ nullptr };
    };

    struct QueuedTask
    {
        Task* _task{ nullptr };
        TaskPriority _priority{ TaskPriority::DONT_CARE };
        Completion _onCompletion;
    };

    using PoolTask = std::variant<QueuedTask, ParallelForStateRef>;
    using QueueType = moodycamel::ConcurrentQueue<PoolTask>;

    /// Returns an empty reference when every slot is held; never blocks.
    [[nodiscard]] ParallelForStateRef acquireParallelForState() noexcept;

    void enqueueInternal( Task& task,
                          TaskPriority priority,
                          Completion&& onCompletionFunction,
                          bool joinedRoot,
                          QueueFailure onFailure = QueueFailure::REPORT );
    void runTask(Task& task, Completion&& onCompletionFunction = {}, bool inlineRealtime = false);
    void finishTask();
    bool runQueuedTask(QueuedTask& work, bool isIdleCall);

#if DVD_ALLOCATION_TRACKING
    using ParallelForHelperTicket = Attorney::AllocationTrackerTaskPool::ScopedParallelForHelperTicket;

    [[nodiscard]] static U32 CurrentAllocEpoch() noexcept
    {
        return Attorney::AllocationTrackerTaskPool::CurrentThreadEpoch();
    }

    [[nodiscard]] static U16 CurrentAllocTag() noexcept
    {
        return Attorney::AllocationTrackerTaskPool::CurrentThreadTag();
    }
#endif

    /// Join all of the threads and block until all running tasks have completed.
    void join();
    /// Publishes a task and wakes one sleeping worker. Returns false if the queue could not store the task.
    [[nodiscard]] bool pushTask( PoolTask&& task, TaskPriority priority );
    /// Finds the task behind a count taken from _queuedTasks, high priority first. Returns false if the pool stopped and there is none.
    [[nodiscard]] bool deque( PoolTask& taskOut, TaskPriority& priorityOut );
    /// Needs a count taken from _queuedTasks. Returns false if no task ran.
    bool executeOneTask( bool isIdleCall );

    QueueType& getQueue(TaskPriority priority) noexcept;

  private:
     const string _threadNamePrefix;

     /// Declared before the queues so queued helpers release their references into live slots during destruction.
     std::array<ParallelForState, Config::MAX_PARALLEL_FOR_STATES> _parallelForStates{};
     std::atomic_uint _parallelForCursor{ 0u };

     moodycamel::ConcurrentQueue<Completion> _threadedCallbackBuffer{};

     QueueType _normalQueue;
     QueueType _highPriorityqueue;
     /// Holds one count per queued task across both queues, so sleeping workers wake for either
     moodycamel::LightweightSemaphore _queuedTasks{ 0, Config::TASK_WORKER_SPIN_COUNT };

     Mutex _taskFinishedMutex;
     std::condition_variable _taskFinishedCV;

     std::atomic_size_t _activeThreads{ 0u };
     std::atomic_uint _outstandingTaskCount{ 0u };
     std::atomic_uint _waiterCount{ 0u };
     std::atomic_uint _workerLimit{ U32_MAX };

     std::atomic_bool _isRunning{ false };
};

template<class Predicate>
Task* CreateTask(Predicate&& threadedFunction);

template<class Predicate>
Task* CreateTask(Task* parentTask, Predicate&& threadedFunction);

void RunParallelFor(TaskPool& pool, const ParallelForDescriptor& descriptor, ParallelForCallback& callback);

template<typename Fn>
struct ParallelForCallable final : ParallelForCallback
{
    Fn _fn;

    explicit ParallelForCallable( Fn fn )
        : ParallelForCallback{ &ParallelForCallable::Call }
        , _fn( std::forward<Fn>( fn ) )
    {
    }

    static void Call( ParallelForCallback& self, const U32 start, const U32 end )
    {
        static_cast<ParallelForCallable&>( self )._fn( start, end );
    }
};

template<typename Callback>
void Parallel_For( TaskPool& pool, const ParallelForDescriptor& descriptor, Callback&& callback )
{
    if constexpr ( std::is_same_v<std::remove_cvref_t<Callback>, DELEGATE<void, U32, U32>> )
    {
        ParallelForCallable<Callback&> callable{ callback };
        RunParallelFor( pool, descriptor, callable );
    }
    else
    {
        ParallelForCallable<std::decay_t<Callback>> callable{ std::forward<Callback>( callback ) };
        RunParallelFor( pool, descriptor, callable );
    }
}

namespace Attorney {
    class MainThreadTaskPool
    {
        static size_t flushCallbackQueue(TaskPool& pool)
        {
            return pool.flushCallbackQueue();
        }
        
        friend class Divide::Kernel;
        friend class Divide::TaskUTWrapper;
        friend class Divide::PlatformContext;
    };
} //namespace Attorney
} //namespace Divide

#endif //DVD_TASK_POOL_H_

#include "TaskPool.inl"
