// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/glLockManager.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"

#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        constexpr gl46core::GLuint64 kOneSecondInNanoSeconds = 1000000000;

        [[nodiscard]] bool WaitForFence( const gl46core::GLsync fence, const BufferRange<>& testRange, const bool failedBefore )
        {
            if ( SDL_GL_GetCurrentContext() == nullptr )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GL_OPENGL_CANNOT_WAIT_BUFFER_FENCE_WITHOUT" ) );
                return false;
            }

            gl46core::GLuint64 waitTimeout = 0u;
            gl46core::SyncObjectMask waitFlags = gl46core::SyncObjectMask::GL_NONE_BIT;
            for ( U8 retryCount = 0u; ; ++retryCount )
            {
                PROFILE_SCOPE( "Wait - OnLoop", Profiler::Category::Graphics );
                PROFILE_TAG( "RetryCount", retryCount );

                const gl46core::GLenum waitRet = gl46core::glClientWaitSync( fence, waitFlags, waitTimeout );
                if ( waitRet == gl46core::GL_ALREADY_SIGNALED || waitRet == gl46core::GL_CONDITION_SATISFIED )
                {
                    return true;
                }
                if ( failedBefore )
                {
                    // Reported by the wait that reached the limit
                    return false;
                }
                if ( waitRet != gl46core::GL_TIMEOUT_EXPIRED )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_GL_OPENGL_BUFFER_FENCE_WAIT_FAILED_STATUS" ), to_U32( waitRet ) );
                    return false;
                }
                if ( retryCount == g_MaxLockWaitRetries )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_GL_LOCK_WAIT_TIMEOUT" ), testRange._startOffset, testRange._length );
                    return false;
                }
                if ( retryCount == g_LockWaitWarnRetries )
                {
                    Console::warnfn( LOCALE_STR( "WARN_GL_LOCK_WAIT_SLOW" ), g_LockWaitWarnRetries, testRange._startOffset, testRange._length );
                }

                // The flush only reaches this thread's context. The fences of other contexts were flushed by `PlaceFence`.
                waitFlags = gl46core::SyncObjectMask::GL_SYNC_FLUSH_COMMANDS_BIT;
                waitTimeout = kOneSecondInNanoSeconds;
            }
        }
    }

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

        return ret;
    }

    void glLockManager::PlaceFence( SyncObject& sync )
    {
        gl46core::GLsync& fence = static_cast<glSyncObject&>(sync)._syncObject;
        fence = GL_API::CreateFenceSync();
        if ( fence == nullptr )
        {
            static std::atomic_flag s_isReported = ATOMIC_FLAG_INIT;
            if ( !s_isReported.test_and_set( std::memory_order_relaxed ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_GL_FENCE_CREATION" ) );
            }
            // Waits treat a missing fence as signaled, so make that true
            gl46core::glFinish();
            return;
        }
        // Another thread that waits for the fence cannot flush this context, and it can start to wait at any time.
        gl46core::glFlush();
    }

    bool glLockManager::waitForSyncObject( SyncObject& sync, const BufferRange<>& testRange, const bool failedBefore )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const glSyncObject& glSync = static_cast<const glSyncObject&>(sync);

        if ( glSync._syncObject == nullptr ||
             glSync._frameNumber + Config::MAX_FRAMES_IN_FLIGHT < GL_API::GetStateTracker()._lastSyncedFrameNumber.load( std::memory_order_relaxed ) )
        {
            // Lock expired from underneath us
            return true;
        }

        return WaitForFence( glSync._syncObject, testRange, failedBefore );
    }

    bool glLockManager::waitForIssuedCommands( const BufferRange<>& testRange )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        gl46core::GLsync fence = GL_API::CreateFenceSync();
        const bool completed = WaitForFence( fence, testRange, false );
        GL_API::DestroyFenceSync( fence );
        return completed;
    }
};//namespace Divide
