// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "GUI/CEGUIAddons/Renderer/Headers/GeometryUploadState.h"

namespace Divide
{
    namespace
    {
        constexpr U32 EMPTY_SLOT = U32_MAX;

        /// A buffer with the ring of a GPUBuffer. Slots hold the version of the geometry last written to them
        struct RingBuffer
        {
            RingBuffer() noexcept { _slots.fill( EMPTY_SLOT ); }

            void incQueue() noexcept { _slot = ( _slot + 1u ) % _slots.size(); }

            // The length DVDGeometryBuffer gives its ring
            std::array<U32, Config::MAX_FRAMES_IN_FLIGHT + 1u> _slots;
            size_t _slot = 0u;
        };
        using RingBufferPtr = std::shared_ptr<RingBuffer>;

        /// Draws geometry the way DVDGeometryBuffer does, and remembers what the current frame recorded
        class GeometryDrawer
        {
          public:
            void change( const U32 vertexCount )
            {
                _vertexCount = vertexCount;
                ++_version;
                _state.markChanged();
            }

            /// Returns the buffer that the draw points at. The frame does not own it.
            [[nodiscard]] std::weak_ptr<RingBuffer> draw( const U64 frameNumber )
            {
                const GeometryUploadState::Upload upload = _state.next( _vertexCount, frameNumber );
                _buffers.prepare( upload, frameNumber, [this]()
                {
                    RingBufferPtr buffer = std::make_shared<RingBuffer>();
                    _created.push_back( buffer );
                    return buffer;
                } );
                RingBuffer& buffer = _buffers.current();
                if ( upload._isNeeded )
                {
                    buffer._slots[buffer._slot] = _version;
                }
                for ( const std::weak_ptr<RingBuffer>& created : _created )
                {
                    if ( created.lock().get() == &buffer )
                    {
                        return created;
                    }
                }
                return {};
            }

            [[nodiscard]] size_t liveBuffers() const
            {
                return to_size( std::ranges::count_if( _created, []( const std::weak_ptr<RingBuffer>& buffer ) { return !buffer.expired(); } ) );
            }

            [[nodiscard]] U32 version() const noexcept { return _version; }

          private:
            RingBufferPtr _first = std::make_shared<RingBuffer>();
            vector<std::weak_ptr<RingBuffer>> _created{ _first };
            GeometryBufferChain<RingBufferPtr> _buffers{ MOV( _first ) };
            GeometryUploadState _state{ 256u };
            U32 _vertexCount = 0u;
            U32 _version = 0u;
        };
    }

    TEST_CASE( "Geometry built from many pieces uploads once, at its first draw", "[gui][geometry-upload]" )
    {
        constexpr U32 verticesPerLetter = 6u;

        GeometryUploadState state{ 256u };
        CHECK_FALSE( state.next( 0u, 1u )._isNeeded );

        U32 vertexCount = 0u;
        for ( U32 letter = 0u; letter < 12u; ++letter )
        {
            vertexCount += verticesPerLetter;
            state.markChanged();
        }

        const GeometryUploadState::Upload upload = state.next( vertexCount, 1u );
        CHECK( upload._isNeeded );
        CHECK( upload._advancesRing );
        CHECK_FALSE( upload._needsNewBuffer );

        // Further views and frames draw the same geometry again
        CHECK_FALSE( state.next( vertexCount, 1u )._isNeeded );
        CHECK_FALSE( state.next( vertexCount, 2u )._isNeeded );

        // Emptied geometry has nothing to send, and its replacement must still go out
        state.markChanged();
        CHECK_FALSE( state.next( 0u, 3u )._isNeeded );
        CHECK( state.next( verticesPerLetter, 4u )._isNeeded );
    }

    TEST_CASE( "Geometry uploads grow the buffer with spare room", "[gui][geometry-upload]" )
    {
        GeometryUploadState state{ 256u };

        state.markChanged();
        CHECK_FALSE( state.next( 256u, 1u )._needsNewBuffer );

        U32 replacements = 0u;
        U64 frame = 2u;
        for ( U32 vertexCount = 257u; vertexCount <= 4096u; ++vertexCount, ++frame )
        {
            state.markChanged();
            const GeometryUploadState::Upload upload = state.next( vertexCount, frame );
            REQUIRE( upload._isNeeded );
            REQUIRE( state.capacity() >= vertexCount );
            if ( upload._needsNewBuffer )
            {
                CHECK( state.capacity() > vertexCount );
                ++replacements;
            }
        }
        CHECK( replacements < 10u );

        // Shrinking keeps the larger buffer
        const U32 capacity = state.capacity();
        state.markChanged();
        CHECK_FALSE( state.next( 6u, frame )._needsNewBuffer );
        CHECK( state.capacity() == capacity );
    }

    TEST_CASE( "Geometry uploads never write a slot that a frame in flight may read", "[gui][geometry-upload]" )
    {
        // The length DVDGeometryBuffer gives its ring
        constexpr size_t slotCount = Config::MAX_FRAMES_IN_FLIGHT + 1u;
        constexpr U64 notRead = U64_MAX;

        // How often the geometry changes, in draws, and how many views draw it per frame
        const U32 drawsPerChange = GENERATE( 1u, 2u, 3u, 7u );
        const U32 viewCount = GENERATE( 1u, 2u, 4u );
        CAPTURE( drawsPerChange, viewCount );

        GeometryUploadState state{ 256u };
        std::array<U64, slotCount> lastReadFrame{};
        lastReadFrame.fill( notRead );

        size_t slot = 0u;
        U32 draw = 0u;
        U32 uploads = 0u;
        for ( U64 frame = 0u; frame < 64u; ++frame )
        {
            for ( U32 view = 0u; view < viewCount; ++view, ++draw )
            {
                if ( draw % drawsPerChange == 0u )
                {
                    state.markChanged();
                }

                const GeometryUploadState::Upload upload = state.next( 60u, frame );
                if ( upload._isNeeded )
                {
                    ++uploads;
                    if ( upload._advancesRing )
                    {
                        slot = ( slot + 1u ) % slotCount;
                    }

                    const bool isFree = lastReadFrame[slot] == notRead ||
                                        lastReadFrame[slot] + Config::MAX_FRAMES_IN_FLIGHT <= frame;
                    REQUIRE( isFree );
                }
            }

            // Every draw of the frame reads the slot that is current when the frame is submitted
            lastReadFrame[slot] = frame;
        }
        CHECK( uploads == ( draw + drawsPerChange - 1u ) / drawsPerChange );
    }

    TEST_CASE( "A buffer that a frame already drew from survives its replacement in that frame", "[gui][geometry-upload]" )
    {
        GeometryDrawer geometry;
        geometry.change( 6u );
        const std::weak_ptr<RingBuffer> uploaded = geometry.draw( 1u );
        const U32 firstVersion = geometry.version();

        SECTION( "The frame drew it without an upload" )
        {
            const std::weak_ptr<RingBuffer> unchanged = geometry.draw( 2u );
            geometry.change( 300u );
            const std::weak_ptr<RingBuffer> grown = geometry.draw( 2u );

            // Draws look up their slot when the frame is submitted
            const RingBufferPtr first = unchanged.lock();
            const RingBufferPtr second = grown.lock();
            REQUIRE( first != nullptr );
            REQUIRE( second != nullptr );
            CHECK( first != second );
            CHECK( first->_slots[first->_slot] == firstVersion );
            CHECK( second->_slots[second->_slot] == geometry.version() );
        }

        SECTION( "The frame uploaded to it, then outgrew two buffers" )
        {
            geometry.change( 300u );
            const std::weak_ptr<RingBuffer> second = geometry.draw( 1u );
            geometry.change( 3000u );
            const std::weak_ptr<RingBuffer> third = geometry.draw( 1u );
            CHECK_FALSE( uploaded.expired() );
            CHECK_FALSE( second.expired() );
            CHECK_FALSE( third.expired() );
        }

        // Outgrown buffers do not outlive the next frame that draws, even if the geometry never changes again
        CHECK( geometry.liveBuffers() > 1u );
        DIVIDE_UNUSED( geometry.draw( 3u ) );
        CHECK( geometry.liveBuffers() == 1u );
    }

    TEST_CASE( "Every draw of a frame finds its buffer and a written slot at submission", "[gui][geometry-upload]" )
    {
        // The geometry changes and grows at different draws of a frame
        const U32 drawsPerChange = GENERATE( 1u, 2u, 3u, 5u, 7u );
        const U32 viewCount = GENERATE( 1u, 2u, 4u );
        CAPTURE( drawsPerChange, viewCount );

        GeometryDrawer geometry;
        U32 draw = 0u;
        U32 vertexCount = 200u;
        for ( U64 frame = 0u; frame < 64u; ++frame )
        {
            vector<std::weak_ptr<RingBuffer>> recorded;
            for ( U32 view = 0u; view < viewCount; ++view, ++draw )
            {
                if ( draw % drawsPerChange == 0u )
                {
                    vertexCount += 60u;
                    geometry.change( vertexCount );
                }
                recorded.push_back( geometry.draw( frame ) );
            }
            for ( const std::weak_ptr<RingBuffer>& drawn : recorded )
            {
                const RingBufferPtr buffer = drawn.lock();
                REQUIRE( buffer != nullptr );
                REQUIRE( buffer->_slots[buffer->_slot] != EMPTY_SLOT );
            }
        }
    }
} // namespace Divide
