// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LockManager.h"

#include "Headers/GFXDevice.h"
#include "RenderBackend/OpenGL/Headers/glLockManager.h"

namespace Divide
{
    Mutex LockManager::s_bufferLockLock;
    LockManager::BufferLockPool LockManager::s_bufferLockPool;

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
            if ( syncObject._ptr->_frameNumber == SyncObject::INVALID_FRAME_NUMBER || syncObject._waiters > 0u )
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
        LockGuard<Mutex> r_lock( s_bufferLockLock );
        for ( [[maybe_unused]] const BufferLockPoolEntry& entry : s_bufferLockPool )
        {
            DIVIDE_GPU_ASSERT( entry._waiters == 0u );
        }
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
        DIVIDE_GPU_ASSERT( _waiters == 0u );
        _ptr->reset();
        _waitFailed = false;
    }

    bool LockManager::waitForLockedRange( const size_t lockBeginBytes, const size_t lockLength )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const BufferRange<> testRange{ lockBeginBytes, lockLength };

        while ( true )
        {
            SyncObjectHandle handle{};
            SyncObject* sync = nullptr;
            bool failedBefore = false;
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
                        handle = lock._syncObjHandle;
                        BufferLockPoolEntry& entry = s_bufferLockPool[handle._id];
                        ++entry._waiters;
                        failedBefore = entry._waitFailed;
                        sync = entry._ptr.get();
                        break;
                    }
                }
            }

            if ( sync == nullptr )
            {
                return true;
            }

            const bool completed = waitForSyncObject( *sync, testRange, failedBefore );

            LockGuard<Mutex> w_lock( _bufferLockslock );
            LockGuard<Mutex> r_lock( s_bufferLockLock );
            BufferLockPoolEntry& entry = s_bufferLockPool[handle._id];
            DIVIDE_GPU_ASSERT( entry._generation == handle._generation && entry._waiters > 0u );
            --entry._waiters;
            if ( !completed )
            {
                entry._waitFailed = true;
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

        LockGuard<Mutex> w_lock( s_bufferLockLock );

        for ( size_t i = 0u; i < s_bufferLockPool.size(); ++i )
        {
            BufferLockPoolEntry& syncObject = s_bufferLockPool[i];

            if ( InitLockPoolEntry( api, syncObject, flag, GFXDevice::FrameCount() ) )
            {
                return SyncObjectHandle{ i, ++syncObject._generation };
            }
        }

        // We failed once, so create a new object
        BufferLockPoolEntry newEntry{};
        DIVIDE_EXPECTED_CALL( InitLockPoolEntry( api, newEntry, flag, GFXDevice::FrameCount() ) );

        s_bufferLockPool.emplace_back( MOV( newEntry ) );
        return SyncObjectHandle{ s_bufferLockPool.size() - 1u, newEntry._generation };
    }


}; //namespace Divide
