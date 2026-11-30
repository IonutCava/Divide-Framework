// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/glLockManager.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"

#include "Utility/Headers/Localization.h"

namespace Divide
{
    constexpr gl46core::GLuint64 kOneSecondInNanoSeconds = 1000000000;

    glSyncObject::glSyncObject( const U8 flag, const U64 frameIdx )
        : SyncObject(flag, frameIdx)
    {
    }

    glSyncObject::~glSyncObject()
    {
        if ( _syncObject != nullptr )
        {
            GL_API::DestroyFenceSync( _syncObject );
        }
    }

    void glSyncObject::reset()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( _syncObject != nullptr )
        {
            GL_API::DestroyFenceSync( _syncObject );
        }
        SyncObject::reset();
    }

    glLockManager::~glLockManager()
    {
        waitForLockedRange( 0u, SIZE_MAX );
    }


    bool glLockManager::InitLockPoolEntry( BufferLockPoolEntry& entry, const U8 flag, const U64 frameIdx )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        bool ret = false;
        if ( entry._ptr == nullptr )
        {
            entry._ptr = std::make_unique<glSyncObject>(flag, frameIdx);
            ret = true;
        }
        else if ( entry._ptr->_frameNumber == SyncObject::INVALID_FRAME_NUMBER )
        {
            glSyncObject* glSync = static_cast<glSyncObject*>(entry._ptr.get());
            DIVIDE_GPU_ASSERT( glSync->_syncObject == nullptr );
            glSync->_frameNumber = frameIdx;
            glSync->_flag = flag;
            ret = true;
        }

        if ( ret )
        {
            static_cast<glSyncObject*>(entry._ptr.get())->_syncObject = GL_API::CreateFenceSync();
        }

        return ret;
    }

    static bool Wait( gl46core::GLsync sync, U8& retryCount )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( SDL_GL_GetCurrentContext() == nullptr )
        {
            Console::errorfn( "OpenGL: cannot wait for a buffer fence without a current context" );
            return false;
        }

        gl46core::GLuint64 waitTimeout = 0u;
        gl46core::SyncObjectMask waitFlags = gl46core::SyncObjectMask::GL_NONE_BIT;
        while ( true )
        {
            PROFILE_SCOPE( "Wait - OnLoop", Profiler::Category::Graphics );
            PROFILE_TAG( "RetryCount", retryCount );

            const gl46core::GLenum waitRet = gl46core::glClientWaitSync( sync, waitFlags, waitTimeout );
            if ( waitRet == gl46core::GL_ALREADY_SIGNALED || waitRet == gl46core::GL_CONDITION_SATISFIED )
            {
                return true;
            }
            if ( waitRet != gl46core::GL_TIMEOUT_EXPIRED )
            {
                Console::errorfn( "OpenGL: buffer fence wait failed (status {})", to_U32( waitRet ) );
                return false;
            }

            if ( retryCount == 1 )
            {
                //ToDo: Do I need this here? -Ionut
                GL_API::QueueFlush();
            }

            // After the first time, need to start flushing, and wait for a looong time.
            waitFlags = gl46core::SyncObjectMask::GL_SYNC_FLUSH_COMMANDS_BIT;
            waitTimeout = kOneSecondInNanoSeconds;

            if ( ++retryCount > g_MaxLockWaitRetries )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GL_LOCK_WAIT_TIMEOUT" ) );
                break;
            }
        }

        return false;
    }

    bool glLockManager::waitForLockedRangeLocked( const SyncObject_uptr& sync, const BufferRange<>& testRange, const BufferLockInstance& lock )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        glSyncObject* glSync = static_cast<glSyncObject*>(sync.get());

        if ( glSync->_syncObject == nullptr ||
             glSync->_frameNumber + Config::MAX_FRAMES_IN_FLIGHT < GL_API::GetStateTracker()._lastSyncedFrameNumber.load( std::memory_order_relaxed ) )
        {
            // Lock expired from underneath us
            return true;
        }

        U8 retryCount = 0u;
        if ( Wait( glSync->_syncObject, retryCount ) ) [[likely]]
        {
            if ( retryCount > g_MaxLockWaitRetries - 1 )
            {
                Console::errorfn(LOCALE_STR("ERROR_GL_LOCK_WAIT_RETRY"), testRange._startOffset, testRange._length, retryCount);
            }

            return LockManager::waitForLockedRangeLocked(sync, testRange, lock);
        }

        return false;
    }
};//namespace Divide
