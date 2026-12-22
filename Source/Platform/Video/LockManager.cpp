// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LockManager.h"

#include "Headers/GFXDevice.h"
#include "RenderBackend/OpenGL/Headers/glLockManager.h"

#include "Platform/Headers/PlatformRuntime.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    Mutex LockManager::s_bufferLockLock;
    LockManager::BufferLockPool LockManager::s_bufferLockPool;
    std::condition_variable LockManager::s_syncObjectChanged;

    SyncObject::SyncObject( const U8 flag, const U64 frameIdx )
        : _frameNumber(frameIdx)
        , _flag(flag)
    {
    }

    SyncObject::~SyncObject()
    {
        reset();
    }

    void SyncObject::reset()
    {
        _frameNumber = INVALID_FRAME_NUMBER;
    }

    void LockManager::CleanExpiredSyncObjects( const RenderAPI api, const U64 frameNumber )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        LockGuard<Mutex> r_lock( s_bufferLockLock );
        for ( BufferLockPoolEntry& syncObject : s_bufferLockPool )
        {
            if ( syncObject._ptr->_frameNumber == SyncObject::INVALID_FRAME_NUMBER || syncObject._waiters > 0u || syncObject._reserved )
            {
                continue;
            }

            bool reset = false;
            switch (api)
            {
                case RenderAPI::None:
                case RenderAPI::Vulkan:
                case RenderAPI::NRI_Vulkan:
                case RenderAPI::NRI_D3D12:
                case RenderAPI::NRI_D3D11:
                case RenderAPI::NRI_None:
                {
                    reset = frameNumber - syncObject._ptr->_frameNumber >= Config::MAX_FRAMES_IN_FLIGHT;
                } break;
                case RenderAPI::OpenGL:
                {
                    reset = syncObject._ptr->_frameNumber < frameNumber;
                } break;

                default:
                    DIVIDE_UNEXPECTED_CALL();
            }

            if (reset)
            {
                syncObject.reset();
            }
        }
    }

    void LockManager::Clear()
    {
        UniqueLock<Mutex> lock( s_bufferLockLock );
        for ( BufferLockPoolEntry& entry : s_bufferLockPool )
        {
            entry._reserved = false;
        }
        s_syncObjectChanged.notify_all();
        s_syncObjectChanged.wait( lock, []
        {
            return std::ranges::none_of( s_bufferLockPool, []( const BufferLockPoolEntry& entry ) { return entry._waiters > 0u; } );
        } );
        s_bufferLockPool.clear();
    }

    bool LockManager::InitLockPoolEntry( const RenderAPI api, BufferLockPoolEntry& entry, const U8 flag, const U64 frameIdx )
    {
        switch ( api )
        {
            case RenderAPI::OpenGL: return glLockManager::InitLockPoolEntry( entry, flag, frameIdx );
            case RenderAPI::Vulkan:
            case RenderAPI::None: 
            case RenderAPI::NRI_Vulkan:
            case RenderAPI::NRI_D3D12:
            case RenderAPI::NRI_D3D11:
            case RenderAPI::NRI_None:
            {
                PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

                if ( entry._ptr == nullptr )
                {
                    entry._ptr = std::make_unique<SyncObject>( flag, frameIdx );
                    return true;
                }

                if ( entry._ptr->_frameNumber == SyncObject::INVALID_FRAME_NUMBER )
                {
                    entry._ptr->_frameNumber = frameIdx;
                    entry._ptr->_flag = flag;
                    return true;
                }

                return false;
            }

            default:
            case RenderAPI::COUNT:
                DIVIDE_UNEXPECTED_CALL();
        }
    }

    void LockManager::BufferLockPoolEntry::reset()
    {
        DIVIDE_GPU_ASSERT( _waiters == 0u && !_reserved );
        _ptr->reset();
        _waitFailed = false;
    }

    bool LockManager::waitForLockedRange( const size_t lockBeginBytes, const size_t lockLength )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const BufferRange<> testRange{ lockBeginBytes, lockLength };
        const bool isMainThread = Runtime::isMainThread();

        while ( true )
        {
            SyncObjectHandle handle{};
            SyncObject* sync = nullptr;
            bool failedBefore = false;
            bool reserved = false;
            bool reservedByThisThread = false;
            {
                LockGuard<Mutex> w_lock( _bufferLockslock );
                if ( _bufferLocks.empty() )
                {
                    return true;
                }

                LockGuard<Mutex> r_lock( s_bufferLockLock );
                erase_if( _bufferLocks, []( const BufferLockInstance& lock )
                {
                    DIVIDE_GPU_ASSERT( lock._syncObjHandle._id != SyncObjectHandle::INVALID_SYNC_ID );
                    if ( lock._syncObjHandle._id >= s_bufferLockPool.size() )
                    {
                        // The pool was cleared
                        return true;
                    }
                    const BufferLockPoolEntry& entry = s_bufferLockPool[lock._syncObjHandle._id];
                    DIVIDE_GPU_ASSERT( entry._generation >= lock._syncObjHandle._generation );
                    // A free entry keeps its generation until it is handed out again.
                    return entry._generation != lock._syncObjHandle._generation ||
                           entry._ptr->_frameNumber == SyncObject::INVALID_FRAME_NUMBER;
                } );

                for ( const BufferLockInstance& lock : _bufferLocks )
                {
                    if ( Overlaps( testRange, lock._range ) )
                    {
                        BufferLockPoolEntry& entry = s_bufferLockPool[lock._syncObjHandle._id];
                        if ( entry._reserved && isMainThread )
                        {
                            // Placing the fence now would leave the rest of the command buffer without protection.
                            reservedByThisThread = true;
                            continue;
                        }

                        handle = lock._syncObjHandle;
                        ++entry._waiters;
                        failedBefore = entry._waitFailed;
                        reserved = entry._reserved;
                        sync = entry._ptr.get();
                        break;
                    }
                }
            }

            if ( sync == nullptr )
            {
                return !reservedByThisThread || waitForIssuedCommands( testRange );
            }

            // An earlier failure of a reserved object was about the reservation, not about the fence.
            const bool fenceExists = !reserved || waitForReservation( handle, failedBefore );
            const bool completed = fenceExists && waitForSyncObject( *sync, testRange, failedBefore && !reserved );

            LockGuard<Mutex> w_lock( _bufferLockslock );
            LockGuard<Mutex> r_lock( s_bufferLockLock );
            BufferLockPoolEntry& entry = s_bufferLockPool[handle._id];
            DIVIDE_GPU_ASSERT( entry._generation == handle._generation && entry._waiters > 0u );
            if ( --entry._waiters == 0u )
            {
                s_syncObjectChanged.notify_all();
            }
            if ( !completed )
            {
                // The fence may have been placed since the wait for it gave up. It has not failed then.
                if ( fenceExists || entry._reserved )
                {
                    entry._waitFailed = true;
                }
                return false;
            }

            erase_if( _bufferLocks, [&handle]( const BufferLockInstance& lock ) { return lock._syncObjHandle == handle; } );
            if ( entry._waiters == 0u )
            {
                entry.reset();
            }
        }
    }

    bool LockManager::waitForSyncObject( [[maybe_unused]] SyncObject& sync, [[maybe_unused]] const BufferRange<>& testRange, [[maybe_unused]] const bool failedBefore )
    {
        return true;
    }

    bool LockManager::waitForIssuedCommands( [[maybe_unused]] const BufferRange<>& testRange )
    {
        return true;
    }

    std::chrono::milliseconds LockManager::reservationWaitLimit() const noexcept
    {
        return std::chrono::seconds( g_MaxLockWaitRetries );
    }

    bool LockManager::lockRange( size_t lockBeginBytes, size_t lockLength, SyncObjectHandle syncObj )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        DIVIDE_GPU_ASSERT( syncObj._id != SyncObjectHandle::INVALID_SYNC_ID && lockLength > 0u, "LockManager::lockRange error: Invalid lock range!" );

        const BufferRange<> testRange{ lockBeginBytes, lockLength };

        LockGuard<Mutex> w_lock( _bufferLockslock );
        // See if we can reuse an old lock. Ignore the old fence since the new one will guard the same mem region. (Right?)
        for ( BufferLockInstance& lock : _bufferLocks )
        {
            if ( Overlaps( testRange, lock._range ) )
            {
                Merge( lock._range, testRange );
                lock._syncObjHandle = syncObj;
                return true;
            }
        }

        // No luck with our reuse search. Add a new lock.
        _bufferLocks.emplace_back( testRange, syncObj );

        return true;
    }

    SyncObjectHandle LockManager::CreateSyncObject( const RenderAPI api, const U8 flag )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const SyncObjectHandle handle = AcquireSyncObject( api, flag );
        PlaceFence( api, handle );
        return handle;
    }

    SyncObjectHandle LockManager::ReserveSyncObject( const RenderAPI api, const U8 flag )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
        DIVIDE_ASSERT( Runtime::isMainThread() );

        return AcquireSyncObject( api, flag );
    }

    void LockManager::PlaceReservedSyncObject( const RenderAPI api, const SyncObjectHandle& handle )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
        DIVIDE_ASSERT( Runtime::isMainThread() );

        PlaceFence( api, handle );
        s_syncObjectChanged.notify_all();
    }

    bool LockManager::waitForReservation( const SyncObjectHandle& handle, const bool failedBefore )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );
        DIVIDE_ASSERT( !Runtime::isMainThread(), "The main thread places the reserved fence, so it cannot wait for it" );

        const auto isPlaced = [&handle] { return !s_bufferLockPool[handle._id]._reserved; };

        if ( failedBefore )
        {
            // Reported by the wait that reached the limit
            LockGuard<Mutex> r_lock( s_bufferLockLock );
            return isPlaced();
        }

        const std::chrono::milliseconds limit = reservationWaitLimit();
        const std::chrono::milliseconds warnAfter = std::min<std::chrono::milliseconds>( limit, std::chrono::seconds( g_LockWaitWarnRetries ) );
        {
            UniqueLock<Mutex> lock( s_bufferLockLock );
            if ( s_syncObjectChanged.wait_for( lock, warnAfter, isPlaced ) )
            {
                return true;
            }
        }

        Console::warnfn( LOCALE_STR( "WARN_LOCK_RESERVATION_WAIT_SLOW" ), warnAfter.count() );
        {
            UniqueLock<Mutex> lock( s_bufferLockLock );
            if ( s_syncObjectChanged.wait_for( lock, limit - warnAfter, isPlaced ) )
            {
                return true;
            }
        }

        Console::errorfn( LOCALE_STR( "ERROR_LOCK_RESERVATION_TIMEOUT" ), limit.count() );
        return false;
    }

    void LockManager::PlaceFence( const RenderAPI api, const SyncObjectHandle& handle )
    {
        SyncObject* sync = nullptr;
        {
            LockGuard<Mutex> r_lock( s_bufferLockLock );
            const BufferLockPoolEntry& entry = s_bufferLockPool[handle._id];
            DIVIDE_GPU_ASSERT( entry._reserved && entry._generation == handle._generation );
            sync = entry._ptr.get();
        }

        if ( api == RenderAPI::OpenGL )
        {
            // The driver call does not need the pool lock: no other thread uses a reserved object.
            glLockManager::PlaceFence( *sync );
        }

        LockGuard<Mutex> w_lock( s_bufferLockLock );
        BufferLockPoolEntry& entry = s_bufferLockPool[handle._id];
        entry._reserved = false;
        // A wait that gave up on the reservation says nothing about the fence.
        entry._waitFailed = false;
    }

    SyncObjectHandle LockManager::AcquireSyncObject( const RenderAPI api, const U8 flag )
    {
        LockGuard<Mutex> w_lock( s_bufferLockLock );

        for ( size_t i = 0u; i < s_bufferLockPool.size(); ++i )
        {
            BufferLockPoolEntry& syncObject = s_bufferLockPool[i];

            if ( InitLockPoolEntry( api, syncObject, flag, GFXDevice::FrameCount() ) )
            {
                syncObject._reserved = true;
                return SyncObjectHandle{ i, ++syncObject._generation };
            }
        }

        // We failed once, so create a new object
        BufferLockPoolEntry newEntry{};
        DIVIDE_EXPECTED_CALL( InitLockPoolEntry( api, newEntry, flag, GFXDevice::FrameCount() ) );
        newEntry._reserved = true;

        s_bufferLockPool.emplace_back( MOV( newEntry ) );
        return SyncObjectHandle{ s_bufferLockPool.size() - 1u, s_bufferLockPool.back()._generation };
    }


}; //namespace Divide
