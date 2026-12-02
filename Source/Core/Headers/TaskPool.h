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

using PoolTask = DELEGATE_STD<bool, bool/*threadWaitingCall*/>;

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

namespace TaskPoolDetail
{
    [[nodiscard]] static constexpr bool DequeueMayBlock( const bool isIdleCall, const TaskPriority priority ) noexcept
    {
        return !isIdleCall && priority != TaskPriority::HIGH;
    }
}

class TaskPool final : public GUIDWrapper {
  public:
     constexpr static bool IsBlocking = true;
     using QueueType = std::conditional_t<IsBlocking, moodycamel::BlockingConcurrentQueue<PoolTask>, moodycamel::ConcurrentQueue<PoolTask>>;
 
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
    static Task* AllocateTask(Task* parentTask, DELEGATE<void, Task&>&& func ) noexcept;

    /// REALTIME tasks and their completion callbacks run on the caller; other callbacks run on the main thread.
    void enqueue(Task& task, TaskPriority priority = TaskPriority::DONT_CARE, DELEGATE<void>&& onCompletionFunction = {});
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

    /// <summary>
    /// Wait for all jobs to finish and optionally flush the callback queue.
    /// </summary>
    /// <param name="flushCallbacks">Optional parameter.  If flushCallbacks is true, this function MUST BE CALLED FROM THE MAIN THREAD as it will call flushCallbackQueue() internally</param>
    void waitForAllTasks(bool flushCallbacks = false);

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
    friend void Parallel_For(TaskPool& pool, const ParallelForDescriptor& descriptor,
                             const DELEGATE<void, U32, U32>& cbk);

    void enqueueInternal(Task& task, TaskPriority priority, DELEGATE<void>&& onCompletionFunction, bool joinedRoot);
    void runTask(Task& task, DELEGATE<void>&& onCompletionFunction = {}, bool inlineRealtime = false);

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
    bool deque( bool isIdleCall, PoolTask& taskOut, TaskPriority& priorityOut );
    bool dequeInternal( const TaskPriority& priorityIn, bool isIdleCall, PoolTask& taskOut );
    /// Returns false if there were no available tasks to run
    bool executeOneTask( bool isIdleCall );

    QueueType& getQueue(TaskPriority priority) noexcept;

  private:
     const string _threadNamePrefix;

     moodycamel::ConcurrentQueue<DELEGATE<void>> _threadedCallbackBuffer{};

     QueueType _normalQueue;
     QueueType _highPriorityqueue;

     Mutex _taskFinishedMutex;
     std::condition_variable _taskFinishedCV;

     std::atomic_size_t _activeThreads{ 0u };
     std::atomic_uint _runningTaskCount{ 0u };
     std::atomic_uint _waiterCount{ 0u };

     std::atomic_bool _isRunning{ false };
};

template<class Predicate>
Task* CreateTask(Predicate&& threadedFunction);

template<class Predicate>
Task* CreateTask(Task* parentTask, Predicate&& threadedFunction);

void Parallel_For(TaskPool& pool, const ParallelForDescriptor& descriptor, const DELEGATE<void, U32/*start*/, U32/*end*/>& cbk);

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
