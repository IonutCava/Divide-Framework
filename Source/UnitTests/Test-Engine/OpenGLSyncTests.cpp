// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glLockManager.h"

#include <glbinding/Binding.h>

#include <cstring>
#include <type_traits>

namespace Divide
{
    static_assert( !std::is_copy_constructible_v<glSyncObject> );
    static_assert( !std::is_copy_assignable_v<glSyncObject> );

    namespace
    {
        gl46core::GLsync g_testFence = nullptr;
        U32 g_fenceDeleteCount = 0u;
        gl46core::GLsync g_deletedFence = nullptr;

        gl46core::GLsync WINAPI CreateTestFence( gl46core::GLenum, gl46core::GLbitfield )
        {
            return g_testFence;
        }

        void WINAPI DeleteTestFence( gl46core::GLsync fence )
        {
            ++g_fenceDeleteCount;
            g_deletedFence = fence;
        }

        glbinding::ProcAddress ResolveTestGLFunction( const char* name )
        {
            if ( std::strcmp( name, "glFenceSync" ) == 0 )
            {
                return reinterpret_cast<glbinding::ProcAddress>( &CreateTestFence );
            }
            if ( std::strcmp( name, "glDeleteSync" ) == 0 )
            {
                return reinterpret_cast<glbinding::ProcAddress>( &DeleteTestFence );
            }
            return nullptr;
        }

        class TestGLBindingContext final
        {
        public:
            TestGLBindingContext()
            {
                glbinding::Binding::initialize( kContextHandle, ResolveTestGLFunction, true, false );
            }

            ~TestGLBindingContext()
            {
                glbinding::Binding::releaseContext( kContextHandle );
            }

        private:
            static constexpr glbinding::ContextHandle kContextHandle = -1;
        };
    }

    TEST_CASE( "OpenGL sync objects safely reset an absent fence", "[gl_lock_manager]" )
    {
        glSyncObject sync{ LockManager::DEFAULT_SYNC_FLAG_BUFFER, 1u };
        CHECK( sync._syncObject == nullptr );
        sync.reset();
        CHECK( sync._frameNumber == SyncObject::INVALID_FRAME_NUMBER );
        CHECK( sync._syncObject == nullptr );
    }

    TEST_CASE( "OpenGL sync object pool cleanup deletes live fences exactly once", "[gl_lock_manager]" )
    {
        TestGLBindingContext bindingContext;
        static U8 testFenceStorage = 0u;
        g_testFence = reinterpret_cast<gl46core::GLsync>( &testFenceStorage );
        g_fenceDeleteCount = 0u;
        g_deletedFence = nullptr;

        SECTION( "clearing a pool entry deletes its live fence" )
        {
            LockManager::BufferLockPool pool;
            pool.emplace_back();
            REQUIRE( glLockManager::InitLockPoolEntry( pool.back(), LockManager::DEFAULT_SYNC_FLAG_BUFFER, 1u ) );
            REQUIRE( static_cast<glSyncObject*>( pool.back()._ptr.get() )->_syncObject == g_testFence );

            pool.clear();

            CHECK( g_fenceDeleteCount == 1u );
            CHECK( g_deletedFence == g_testFence );
        }

        SECTION( "resetting before clearing does not delete twice" )
        {
            LockManager::BufferLockPool pool;
            pool.emplace_back();
            REQUIRE( glLockManager::InitLockPoolEntry( pool.back(), LockManager::DEFAULT_SYNC_FLAG_BUFFER, 1u ) );

            static_cast<glSyncObject*>( pool.back()._ptr.get() )->reset();
            CHECK( g_fenceDeleteCount == 1u );

            pool.clear();

            CHECK( g_fenceDeleteCount == 1u );
            CHECK( g_deletedFence == g_testFence );
        }
    }
}
