// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/BufferLocks.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/RenderBackend/OpenGL/Buffers/Headers/glBufferImpl.h"
#include "Platform/Video/RenderBackend/OpenGL/Buffers/Headers/glGenericVertexData.h"
#include "Platform/Video/RenderBackend/OpenGL/Buffers/Headers/glMemoryManager.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/GLWrapper.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glLockManager.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glStateTracker.h"

#include <SDL3/SDL.h>
#include <glbinding/Binding.h>

namespace Divide
{
    namespace Attorney
    {
        class GLAPITestAccess
        {
        public:
            [[nodiscard]] static bool Draw( const GenericDrawCommand& cmd )
            {
                return GL_API::Draw( cmd );
            }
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

    // Every request matches the caller's own state, so none may reach the driver.
    // Without a context such a call crashes.
    TEST_CASE( "Every thread tracks the pixel store state of its own OpenGL context", "[gl_state_tracker]" )
    {
        platformInitRunListener::PlatformInit();
        const PixelAlignment mainAlignment{ ._alignment = 1u, ._rowLength = 512u, ._skipPixels = 3u, ._skipRows = 5u };

        GLStateTracker tracker{};
        tracker.unpackAlignment() = mainAlignment;
        tracker.packAlignment()   = mainAlignment;

        bool workerStartsWithDefaults = false;
        bool workerKeepsItsOwnState   = false;
        std::thread worker( [&tracker, &workerStartsWithDefaults, &workerKeepsItsOwnState]
        {
            workerStartsWithDefaults = tracker.unpackAlignment()._rowLength == 0u && tracker.packAlignment()._rowLength == 0u &&
                                       !tracker.setPixelUnpackAlignment( {} ) && !tracker.setPixelPackAlignment( {} );

            const PixelAlignment workerAlignment{ ._alignment = 1u, ._rowLength = 64u };
            tracker.unpackAlignment() = workerAlignment;
            tracker.packAlignment()   = workerAlignment;
            workerKeepsItsOwnState    = !tracker.setPixelUnpackAlignment( workerAlignment ) && !tracker.setPixelPackAlignment( workerAlignment );
        } );
        worker.join();

        CHECK( workerStartsWithDefaults );
        CHECK( workerKeepsItsOwnState );
        CHECK_FALSE( tracker.setPixelUnpackAlignment( mainAlignment ) );
        CHECK_FALSE( tracker.setPixelPackAlignment( mainAlignment ) );
    }

    namespace
    {
        constexpr size_t COPY_BYTES = 16u * 1024u * 1024u;

        void InitGLBinding()
        {
            glbinding::Binding::initialize( []( const char* proc ) noexcept
            {
                return (glbinding::ProcAddress)SDL_GL_GetProcAddress( proc );
            } );
        }

        // A hidden window with one context for the test and a shared one for a worker thread.
        class GLTestContext
        {
        public:
            GLTestContext()
            {
                if ( !SDL_InitSubSystem( SDL_INIT_VIDEO ) )
                {
                    _error = std::string{ "SDL video: " } + SDL_GetError();
                    return;
                }
                _videoReady = true;

                SDL_GL_ResetAttributes();
                SDL_GL_SetAttribute( SDL_GL_CONTEXT_MAJOR_VERSION, 4 );
                SDL_GL_SetAttribute( SDL_GL_CONTEXT_MINOR_VERSION, 6 );
                SDL_GL_SetAttribute( SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE );
                SDL_GL_SetAttribute( SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1 );
                _window = SDL_CreateWindow( "OpenGL fence test", 64, 64, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN );
                _context = _window == nullptr ? nullptr : SDL_GL_CreateContext( _window );
                _workerContext = _context == nullptr ? nullptr : SDL_GL_CreateContext( _window );
                if ( _workerContext == nullptr || !SDL_GL_MakeCurrent( _window, _context ) )
                {
                    _error = std::string{ "OpenGL 4.6 context: " } + SDL_GetError();
                    return;
                }

                InitGLBinding();
                // Earlier tests may have left sync objects of another backend in the pool.
                LockManager::Clear();
            }

            ~GLTestContext()
            {
                if ( _error.empty() )
                {
                    // A failed check may have left one behind.
                    GL_API::PlacePendingWriteFence();
                    LockManager::Clear();
                }
                if ( _window != nullptr )
                {
                    SDL_GL_MakeCurrent( _window, nullptr );
                }
                if ( _workerContext != nullptr )
                {
                    SDL_GL_DestroyContext( _workerContext );
                }
                if ( _context != nullptr )
                {
                    SDL_GL_DestroyContext( _context );
                }
                if ( _window != nullptr )
                {
                    SDL_DestroyWindow( _window );
                }
                if ( _videoReady )
                {
                    SDL_GL_ResetAttributes();
                    SDL_QuitSubSystem( SDL_INIT_VIDEO );
                }
            }

            GLTestContext( const GLTestContext& ) = delete;
            GLTestContext& operator=( const GLTestContext& ) = delete;

            [[nodiscard]] const std::string& error() const noexcept { return _error; }

            [[nodiscard]] bool bindWorker() const
            {
                if ( !SDL_GL_MakeCurrent( _window, _workerContext ) )
                {
                    return false;
                }
                InitGLBinding();
                return true;
            }

            void releaseWorker() const
            {
                SDL_GL_MakeCurrent( _window, nullptr );
            }

        private:
            std::string _error;
            SDL_Window* _window{ nullptr };
            SDL_GLContext _context{ nullptr };
            SDL_GLContext _workerContext{ nullptr };
            bool _videoReady{ false };
        };

        struct MappedBuffer
        {
            MappedBuffer()
            {
                constexpr auto storage = gl46core::GL_MAP_PERSISTENT_BIT | gl46core::GL_MAP_COHERENT_BIT | gl46core::GL_MAP_WRITE_BIT | gl46core::GL_MAP_READ_BIT;
                constexpr gl46core::MapBufferAccessMask access = gl46core::GL_MAP_PERSISTENT_BIT | gl46core::GL_MAP_COHERENT_BIT | gl46core::GL_MAP_WRITE_BIT | gl46core::GL_MAP_READ_BIT;
                gl46core::glCreateBuffers( 1, &_handle );
                gl46core::glNamedBufferStorage( _handle, COPY_BYTES, nullptr, storage );
                _ptr = static_cast<Byte*>( gl46core::glMapNamedBufferRange( _handle, 0, COPY_BYTES, access ) );
            }

            ~MappedBuffer()
            {
                gl46core::glDeleteBuffers( 1, &_handle );
            }

            MappedBuffer( const MappedBuffer& ) = delete;
            MappedBuffer& operator=( const MappedBuffer& ) = delete;

            void fill( const U8 value ) const
            {
                std::memset( _ptr, value, COPY_BYTES );
            }

            [[nodiscard]] bool holds( const U8 value ) const
            {
                return std::all_of( _ptr, _ptr + COPY_BYTES, [value]( const Byte byte ) { return byte == Byte{ value }; } );
            }

            Byte* _ptr{ nullptr };
            gl46core::GLuint _handle{ 0u };
        };

        struct GLLockedBuffer final : LockableBuffer
        {
            GLLockedBuffer()
            {
                _lockManager = std::make_unique<glLockManager>();
            }
        };

        class SyncPoolAccess final : public LockManager
        {
        public:
            [[nodiscard]] static BufferLockPoolEntry State( const SyncObjectHandle& handle )
            {
                LockGuard<Mutex> r_lock( s_bufferLockLock );
                const BufferLockPoolEntry& entry = s_bufferLockPool[handle._id];
                BufferLockPoolEntry state{};
                state._generation = entry._generation;
                state._waiters = entry._waiters;
                state._reserved = entry._reserved;
                state._waitFailed = entry._waitFailed;
                return state;
            }

            [[nodiscard]] static gl46core::GLsync Fence( const SyncObjectHandle& handle )
            {
                LockGuard<Mutex> r_lock( s_bufferLockLock );
                return static_cast<const glSyncObject*>( s_bufferLockPool[handle._id]._ptr.get() )->_syncObject;
            }
        };

        // Bounded, so a missing flush or notification fails the test instead of stopping the run.
        template<typename Predicate>
        [[nodiscard]] bool WaitUntil( const Predicate& predicate )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
            while ( !predicate() )
            {
                if ( std::chrono::steady_clock::now() > deadline )
                {
                    return false;
                }
                std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
            }
            return true;
        }

        // Enough work that the last copy is still running when a fence placed before it has passed.
        void CopyRepeatedly( const gl46core::GLuint source, const gl46core::GLintptr sourceOffset, const size_t bytes, const MappedBuffer& scratch, const MappedBuffer& destination )
        {
            for ( U32 i = 0u; i < 16u; ++i )
            {
                gl46core::glCopyNamedBufferSubData( source, scratch._handle, sourceOffset, 0, bytes );
            }
            gl46core::glCopyNamedBufferSubData( scratch._handle, destination._handle, 0, 0, bytes );
        }
    }

    // Hidden: it uses the GPU, so only a run that asks for the window tests may start it.
    TEST_CASE( "OpenGL write fences follow the command buffer they protect", "[.window_context][gl_lock_manager]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const GLTestContext context;
        if ( !context.error().empty() )
        {
            SKIP( "No OpenGL context on this machine. " << context.error() );
        }

        const MappedBuffer source;
        const MappedBuffer scratch;
        const MappedBuffer destination;
        REQUIRE( source._ptr != nullptr );
        REQUIRE( scratch._ptr != nullptr );
        REQUIRE( destination._ptr != nullptr );
        source.fill( 1u );
        destination.fill( 0u );

        const BufferRange<> range{ 0u, COPY_BYTES };

        SECTION( "The fence covers commands that follow the lock" )
        {
            const GLLockedBuffer buffer;
            SyncObjectHandle fence = GL_API::PendingWriteFence();
            REQUIRE( buffer.lockRange( range, fence ) );
            CopyRepeatedly( source._handle, 0, COPY_BYTES, scratch, destination );

            // The main thread writes to the range again. The commands issued so far are done, but the fence is not placed yet.
            REQUIRE( buffer.waitForLockedRange( range ) );
            CHECK( destination.holds( 1u ) );
            CHECK( SyncPoolAccess::State( fence )._reserved );
            CHECK( SyncPoolAccess::Fence( fence ) == nullptr );
            CHECK( GL_API::PendingWriteFence() == fence );
            source.fill( 2u );
            REQUIRE( buffer.lockRange( range, fence ) );
            CopyRepeatedly( source._handle, 0, COPY_BYTES, scratch, destination );

            GL_API::PlacePendingWriteFence();
            CHECK_FALSE( SyncPoolAccess::State( fence )._reserved );
            const gl46core::GLsync sync = SyncPoolAccess::Fence( fence );
            CHECK( gl46core::glIsSync( sync ) == gl46core::GL_TRUE );

            REQUIRE( buffer.waitForLockedRange( range ) );
            CHECK( destination.holds( 2u ) );
            CHECK( gl46core::glIsSync( sync ) == gl46core::GL_FALSE );
        }

        SECTION( "A waiting thread continues once the fence is placed" )
        {
            // This does not prove the flush: a driver that submits the commands by itself passes without it.
            const GLLockedBuffer buffer;
            SyncObjectHandle fence = GL_API::PendingWriteFence();
            REQUIRE( buffer.lockRange( range, fence ) );

            std::atomic_bool finished{ false };
            std::atomic_bool completed{ false };
            std::atomic_bool copied{ false };
            std::thread worker( [&]
            {
                if ( context.bindWorker() )
                {
                    completed = buffer.waitForLockedRange( range );
                    copied = destination.holds( 1u );
                    context.releaseWorker();
                }
                finished = true;
            } );

            const bool waiting = WaitUntil( [&] { return finished || SyncPoolAccess::State( fence )._waiters == 1u; } ) && !finished;
            CopyRepeatedly( source._handle, 0, COPY_BYTES, scratch, destination );
            GL_API::PlacePendingWriteFence();
            const bool finishedAfterPlacing = WaitUntil( [&] { return finished.load(); } );
            gl46core::glFlush();
            worker.join();

            CHECK( waiting );
            CHECK( finishedAfterPlacing );
            CHECK( completed );
            CHECK( copied );
        }

        SECTION( "A worker can destroy a buffer while the main thread waits for the worker" )
        {
            Application app;
            Kernel kernel{ EngineCommandLine{}, app };
            PlatformContext& platformContext = kernel.platformContext();
            SCOPE_EXIT
            {
                Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
                platformContext.terminate();
            };
            BufferImplParams params{};
            params._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            params._target = gl46core::GL_SHADER_STORAGE_BUFFER;
            params._elementCount = 1u;
            params._elementSize = COPY_BYTES;
            params._dataSize = COPY_BYTES;
            GLUtil::GLMemory::DeviceAllocator& allocator = GL_API::GetMemoryAllocator( GL_API::GetMemoryTypeForUsage( params._target ) );
            allocator.init( COPY_BYTES );
            auto buffer = std::make_unique<glBufferImpl>( platformContext.gfx(), params, std::pair<const bufferPtr, size_t>{ nullptr, 0u }, "OpenGL fence test" );
            REQUIRE( buffer->hasPersistentMapping() );

            // Only the main thread can place the fence, and it does not do that before the worker is done.
            SyncObjectHandle fence = GL_API::PendingWriteFence();
            REQUIRE( buffer->lockRange( range, fence ) );
            std::atomic_bool finished{ false };
            std::thread worker( [&]
            {
                if ( context.bindWorker() )
                {
                    buffer.reset();
                    context.releaseWorker();
                }
                finished = true;
            } );
            const bool finishedWithoutFence = WaitUntil( [&] { return finished.load(); } );
            GL_API::PlacePendingWriteFence();
            gl46core::glFlush();
            worker.join();

            CHECK( finishedWithoutFence );
            CHECK( buffer == nullptr );
            allocator.deallocate();
        }

        SECTION( "A buffer can go away before its fence is placed" )
        {
            constexpr size_t BLOCK_BYTES = COPY_BYTES / 4u;
            constexpr auto storage = gl46core::GL_MAP_PERSISTENT_BIT | gl46core::GL_MAP_COHERENT_BIT | gl46core::GL_MAP_WRITE_BIT;
            constexpr gl46core::MapBufferAccessMask access = gl46core::GL_MAP_PERSISTENT_BIT | gl46core::GL_MAP_COHERENT_BIT | gl46core::GL_MAP_WRITE_BIT;

            GLUtil::GLMemory::DeviceAllocator allocator{ GLUtil::GLMemory::GLMemoryType::OTHER };
            allocator.init( COPY_BYTES );
            GLUtil::GLMemory::Block block = allocator.allocate( true, BLOCK_BYTES, storage, access, 0u, { nullptr, 0u }, false );
            REQUIRE( block._ptr != nullptr );
            const GLUtil::GLMemory::Block usedBlock = block;
            std::memset( block._ptr, 3, BLOCK_BYTES );

            auto buffer = std::make_unique<GLLockedBuffer>();
            SyncObjectHandle fence = GL_API::PendingWriteFence();
            REQUIRE( buffer->lockRange( { 0u, BLOCK_BYTES }, fence ) );
            CopyRepeatedly( usedBlock._bufferHandle, static_cast<gl46core::GLintptr>( usedBlock._offset ), BLOCK_BYTES, scratch, destination );
            buffer.reset();
            allocator.deallocate( block );

            // The memory is not handed out again while the copies may still read it.
            const GLUtil::GLMemory::Block next = allocator.allocate( true, BLOCK_BYTES, storage, access, 0u, { nullptr, 0u }, false );
            REQUIRE( next._ptr != nullptr );
            CHECK_FALSE( ( next._bufferHandle == usedBlock._bufferHandle && next._offset == usedBlock._offset ) );
            std::memset( next._ptr, 4, BLOCK_BYTES );

            GL_API::PlacePendingWriteFence();
            const gl46core::GLsync sync = SyncPoolAccess::Fence( fence );
            CHECK( gl46core::glIsSync( sync ) == gl46core::GL_TRUE );
            gl46core::glFinish();
            CHECK( std::all_of( destination._ptr, destination._ptr + BLOCK_BYTES, []( const Byte byte ) { return byte == Byte{ 3u }; } ) );

            // No lock refers to the fence any more, so the frame cleanup deletes it.
            LockManager::CleanExpiredSyncObjects( RenderAPI::OpenGL, GFXDevice::FrameCount() + 1u );
            CHECK( SyncPoolAccess::Fence( fence ) == nullptr );
            CHECK( gl46core::glIsSync( sync ) == gl46core::GL_FALSE );
            allocator.deallocate();
        }

        CHECK( gl46core::glGetError() == gl46core::GL_NO_ERROR );
    }

    TEST_CASE( "A worker upload leaves the pixel store state of the main OpenGL context alone", "[.window_context][gl_state_tracker]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const GLTestContext context;
        if ( !context.error().empty() )
        {
            SKIP( "No OpenGL context on this machine. " << context.error() );
        }

        const auto unpackRowLength = []
        {
            gl46core::GLint rowLength = -1;
            gl46core::glGetIntegerv( gl46core::GL_UNPACK_ROW_LENGTH, &rowLength );
            return rowLength;
        };

        GLStateTracker tracker{};
        CHECK( tracker.setPixelUnpackAlignment( { ._alignment = 1u, ._rowLength = 512u } ) );

        // A loader thread uploads a texture before the main thread resets its own state.
        gl46core::GLint workerRowLength = -1;
        std::thread worker( [&context, &tracker, &unpackRowLength, &workerRowLength]
        {
            if ( context.bindWorker() )
            {
                tracker.setPixelUnpackAlignment( { ._alignment = 1u, ._rowLength = 64u } );
                workerRowLength = unpackRowLength();
                tracker.setPixelUnpackAlignment( {} );
                context.releaseWorker();
            }
        } );
        worker.join();

        CHECK( workerRowLength == 64 );
        CHECK( unpackRowLength() == 512 );
        tracker.setPixelUnpackAlignment( {} );
        CHECK( unpackRowLength() == 0 );
        CHECK( gl46core::glGetError() == gl46core::GL_NO_ERROR );
    }

    TEST_CASE( "OpenGL reads back buffers that the CPU never writes to", "[.window_context][gl_buffer]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const GLTestContext context;
        if ( !context.error().empty() )
        {
            SKIP( "No OpenGL context on this machine. " << context.error() );
        }

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& platformContext = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            platformContext.terminate();
        };

        constexpr size_t BUFFER_BYTES = 4096u;
        vector<Byte> written( BUFFER_BYTES );
        for ( size_t i = 0u; i < written.size(); ++i )
        {
            written[i] = static_cast<Byte>( i % 251u );
        }

        BufferImplParams params{};
        params._updateFrequency = BufferUpdateFrequency::ONCE;
        params._hostVisible = true;
        params._target = gl46core::GL_SHADER_STORAGE_BUFFER;
        params._elementCount = 1u;
        params._elementSize = BUFFER_BYTES;
        params._dataSize = BUFFER_BYTES;
        GLUtil::GLMemory::DeviceAllocator& allocator = GL_API::GetMemoryAllocator( GL_API::GetMemoryTypeForUsage( params._target ) );
        allocator.init( COPY_BYTES );
        SCOPE_EXIT
        {
            allocator.deallocate();
        };
        {
            // Takes the start of the shared memory, so the tested buffer has an offset in it
            const glBufferImpl first{ platformContext.gfx(), params, { nullptr, 0u }, "OpenGL read-back test, first" };
            glBufferImpl buffer{ platformContext.gfx(), params, { written.data(), written.size() }, "OpenGL read-back test" };
            REQUIRE( buffer.hasPersistentMapping() );
            REQUIRE( buffer.getBufferHandle() == first.getBufferHandle() );
            REQUIRE( buffer.getDataOffset() > first.getDataOffset() );

            // The second read needs a larger copy buffer than the first
            for ( const BufferRange<>& range : { BufferRange<>{ 256u, 64u }, BufferRange<>{ 0u, BUFFER_BYTES }, BufferRange<>{ 1024u, 512u } } )
            {
                CAPTURE( range._startOffset, range._length );
                vector<Byte> read( range._length );
                buffer.readBytes( range._startOffset, range._length, { read.data(), read.size() } );
                CHECK( std::equal( read.cbegin(), read.cend(), written.cbegin() + range._startOffset ) );
                CHECK( gl46core::glGetError() == gl46core::GL_NO_ERROR );
            }
        }
    }

    TEST_CASE( "OpenGL geometry that is written once can be rebuilt with new data", "[.window_context][gl_buffer]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const GLTestContext context;
        if ( !context.error().empty() )
        {
            SKIP( "No OpenGL context on this machine. " << context.error() );
        }

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& platformContext = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            platformContext.terminate();
        };

        constexpr size_t RING_LENGTH = 2u;
        constexpr size_t COPY_SIZE   = 4096u;
        GLUtil::GLMemory::DeviceAllocator& allocator = GL_API::GetMemoryAllocator( GL_API::GetMemoryTypeForUsage( gl46core::GL_ARRAY_BUFFER ) );
        allocator.init( RING_LENGTH * COPY_SIZE ); // One build fills a chunk, so the next one gets offset 0 of another
        SCOPE_EXIT
        {
            allocator.deallocate();
        };
        {
            const auto contents = []( glBufferImpl& source )
            {
                vector<Byte> ret( RING_LENGTH * COPY_SIZE );
                source.readBytes( 0u, ret.size(), { ret.data(), ret.size() } );
                return ret;
            };
            const auto filled = []( const U8 value )
            {
                return vector<Byte>( RING_LENGTH * COPY_SIZE, Byte{ value } );
            };

            glGPUBuffer geometry{ platformContext.gfx(), to_U16( RING_LENGTH ), "OpenGL rebuild test" };
            const auto build = [&geometry]( const U8 value )
            {
                vector<Byte> data( COPY_SIZE, Byte{ value } );
                GPUBuffer::SetBufferParams params{};
                params._usageType       = BufferUsageType::VERTEX_BUFFER;
                params._updateFrequency = BufferUpdateFrequency::ONCE;
                params._hostVisible     = true;
                params._elementCount    = 1u;
                params._elementSize     = COPY_SIZE;
                params._elementStride   = sizeof( U32 );
                params._initialData     = { data.data(), data.size() };
                const BufferLock lock = geometry.setBuffer( params );
                return static_cast<glBufferImpl*>( lock._buffer );
            };

            gl46core::GLuint vertexArray = 0u;
            gl46core::glCreateVertexArrays( 1, &vertexArray );
            gl46core::glBindVertexArray( vertexArray );
            GL_API::GetStateTracker().setDefaultState();
            GL_API::GetStateTracker().setPrimitiveTopology( PrimitiveTopology::POINTS );
            SCOPE_EXIT
            {
                GL_API::GetStateTracker().setDefaultState();
                gl46core::glDeleteVertexArrays( 1, &vertexArray );
            };
            const auto drawnBuffer = [&geometry]()
            {
                GenericDrawCommand cmd{};
                cmd._sourceBuffers      = &geometry._handle;
                cmd._sourceBuffersCount = 1u;
                CHECK( Attorney::GLAPITestAccess::Draw( cmd ) );

                gl46core::GLint bound = 0;
                gl46core::glGetIntegeri_v( gl46core::GL_VERTEX_BINDING_BUFFER, 0u, &bound );
                return to_U32( bound );
            };

            glBufferImpl* original = build( 1u );
            REQUIRE( original != nullptr );
            CHECK( contents( *original ) == filled( 1u ) );
            CHECK( drawnBuffer() == original->getBufferHandle() );
            const gl46core::GLuint originalHandle = original->getBufferHandle();
            const size_t originalOffset = original->getDataOffset();

            // Stands for a draw that was issued before the rebuild
            const MappedBuffer drawn;
            const MappedBuffer scratch;
            CopyRepeatedly( original->getBufferHandle(), original->getDataOffset(), RING_LENGTH * COPY_SIZE, scratch, drawn );

            // Geometry is rebuilt on worker threads, and nothing flushes their contexts before the main one draws
            glBufferImpl* rebuilt = nullptr;
            std::thread worker( [&context, &build, &rebuilt]
            {
                if ( context.bindWorker() )
                {
                    rebuilt = build( 2u );
                    context.releaseWorker();
                }
            } );
            worker.join();
            REQUIRE( rebuilt != nullptr );
            CHECK( contents( *rebuilt ) == filled( 2u ) );
            REQUIRE( rebuilt->getBufferHandle() != originalHandle );
            REQUIRE( rebuilt->getDataOffset() == originalOffset );
            CHECK( drawnBuffer() == rebuilt->getBufferHandle() );

            gl46core::glFinish();
            CHECK( std::all_of( drawn._ptr, drawn._ptr + RING_LENGTH * COPY_SIZE, []( const Byte byte ) { return byte == Byte{ 1u }; } ) );
            CHECK( gl46core::glGetError() == gl46core::GL_NO_ERROR );
        }
    }
}
