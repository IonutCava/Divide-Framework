/*Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_LOCK_MANAGER_H_
#define DVD_LOCK_MANAGER_H_

#include "Platform/Video/Buffers/Headers/BufferRange.h"


//ref: https://github.com/nvMcJohn/apitest

namespace Divide {

    enum class RenderAPI : U8;

    /// Fence waits last one second each. A driver that compiles shaders at their first draw can keep a frame busy for
    /// several seconds, so only a wait far beyond that counts as a failure.
    constexpr U8 g_MaxLockWaitRetries = 60u;
    /// A wait that reaches this many retries is logged once and goes on.
    constexpr U8 g_LockWaitWarnRetries = 5u;

    struct SyncObject
    {
        inline static constexpr U64 INVALID_FRAME_NUMBER = U64_MAX;

        explicit SyncObject( U8 flag, U64 frameIdx );
        virtual ~SyncObject();
        virtual void reset();

        U64 _frameNumber{ INVALID_FRAME_NUMBER };
        U8 _flag{0u};
    };

    FWD_DECLARE_MANAGED_STRUCT(SyncObject);

    struct SyncObjectHandle
    {
        static constexpr size_t INVALID_SYNC_ID = SIZE_MAX;

        size_t _id{ INVALID_SYNC_ID };
        size_t _generation{ 0u };

        bool operator==( const SyncObjectHandle& ) const = default;
    };

    struct BufferLockInstance
    {
        BufferLockInstance() = default;
        BufferLockInstance( const BufferRange<>& range, const SyncObjectHandle& syncObjHandle )
            : _range(range)
            , _syncObjHandle(syncObjHandle)
        {
        }

        BufferRange<> _range{};
        SyncObjectHandle _syncObjHandle{};
    };

    class LockManager : public GUIDWrapper
    {
    public:
        static constexpr U8 DEFAULT_SYNC_FLAG_INTERNAL = 254u;
        static constexpr U8 DEFAULT_SYNC_FLAG_BUFFER = 255u;
        static constexpr U8 DEFAULT_SYNC_FLAG_SSBO = 252u;
        static constexpr U8 DEFAULT_SYNC_FLAG_TEXTURE = 253u;

        struct BufferLockPoolEntry
        {
            SyncObject_uptr _ptr{ nullptr };
            size_t _generation{ 0u };
            /// Threads waiting on `_ptr` without holding the pool lock. The sync object is not reset while there are any.
            U32 _waiters{ 0u };
            /// A wait on `_ptr` ran into the time limit. Later waits only check it once.
            bool _waitFailed{ false };
            /// The fence does not exist yet. See `ReserveSyncObject`. Only the thread that acquired the entry changes it then.
            bool _reserved{ false };

            void reset();
        };

        using BufferLockPool = fixed_vector<BufferLockPoolEntry, 1024, true>;

        static void CleanExpiredSyncObjects( RenderAPI api, U64 frameNumber );
        /// Releases threads that wait for a reserved fence and lets every wait end before the sync objects go away.
        static void Clear();

    public:
        virtual ~LockManager() override = default;

        /// Holds no lock during the wait, so other threads can use this buffer and the sync object pool.
        /// Returns false if we encountered an error. The range then stays locked for a later attempt.
        bool waitForLockedRange(size_t lockBeginBytes, size_t lockLength);
        /// Returns false if we encountered an error
        bool lockRange(size_t lockBeginBytes, size_t lockLength, SyncObjectHandle syncObj);

        [[nodiscard]] static SyncObjectHandle CreateSyncObject(RenderAPI api, U8 flag = DEFAULT_SYNC_FLAG_INTERNAL);
        /// Ranges can be locked with the returned object right away. Its fence covers all commands issued before
        /// `PlaceReservedSyncObject`. Other threads that wait for such a range wait for that call first. The main thread cannot,
        /// so it waits for the commands issued so far and the range stays locked. Main thread only.
        [[nodiscard]] static SyncObjectHandle ReserveSyncObject( RenderAPI api, U8 flag = DEFAULT_SYNC_FLAG_INTERNAL );
        static void PlaceReservedSyncObject( RenderAPI api, const SyncObjectHandle& handle );

    protected:
        /// The returned object is reserved until `PlaceFence`.
        [[nodiscard]] static SyncObjectHandle AcquireSyncObject( RenderAPI api, U8 flag );
        /// Other threads see the fence only once it is flushed.
        static void PlaceFence( RenderAPI api, const SyncObjectHandle& handle );
        [[nodiscard]] static bool InitLockPoolEntry( RenderAPI api, BufferLockPoolEntry& entry, U8 flag, U64 frameIdx );

        /// Called without any lock. `failedBefore`: check the object once instead of waiting for it again.
        /// Returns false if the wait failed.
        virtual bool waitForSyncObject( SyncObject& sync, const BufferRange<>& testRange, bool failedBefore );
        /// Waits until the main thread has placed the fence. Called without any lock. `failedBefore`: check once instead of waiting
        /// again. Returns false if the fence was not placed in time.
        virtual bool waitForReservation( const SyncObjectHandle& handle, bool failedBefore );
        /// Main thread only. Waits until the GPU has finished every command issued so far. Called without any lock.
        virtual bool waitForIssuedCommands( const BufferRange<>& testRange );
        [[nodiscard]] virtual std::chrono::milliseconds reservationWaitLimit() const noexcept;

    protected:
        mutable Mutex _bufferLockslock;
        fixed_vector<BufferLockInstance, 64, true> _bufferLocks;

        static Mutex s_bufferLockLock;
        static BufferLockPool s_bufferLockPool;
        /// A fence was placed or a wait has ended.
        static std::condition_variable s_syncObjectChanged;
    };

    FWD_DECLARE_MANAGED_CLASS( LockManager );
}; //namespace Divide

#endif //DVD_LOCK_MANAGER_H_
