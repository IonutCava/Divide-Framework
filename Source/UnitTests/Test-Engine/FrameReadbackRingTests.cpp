// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/FrameReadbackRing.h"

namespace Divide
{
    namespace
    {
        constexpr U32 RING_SIZE = Config::MAX_FRAMES_IN_FLIGHT;

        struct FakeSlot
        {
            U32 _pixels{ 0u };
        };

        /// Stands in for the GPU: copies up to and including _finishedPresent have signalled their fence
        struct FakeGPU
        {
            bool operator()( FakeSlot& slot, const FrameCaptureInfo& info, const bool wait )
            {
                if ( info._present > _finishedPresent )
                {
                    if ( !wait )
                    {
                        return false;
                    }
                    ++_waits;
                    _finishedPresent = info._present;
                }
                _completed.push_back( info._present );
                _matchesPixels = _matchesPixels && slot._pixels == info._present;
                return true;
            }

            std::vector<U32> _completed{};
            U32              _finishedPresent{ 0u };
            U32              _waits{ 0u };
            bool             _matchesPixels{ true };
        };

        void Capture( FrameReadbackRing<FakeSlot>& ring, FakeGPU& gpu, const U32 present )
        {
            ring.acquire( gpu )._pixels = present;
            FrameCaptureInfo info{};
            info._present = present;
            ring.submit( info, present );
        }
    }

    TEST_CASE( "Frame readbacks are handed over only once the GPU finished them", "[render_smoke][frame_capture]" )
    {
        FrameReadbackRing<FakeSlot> ring{};
        FakeGPU gpu{};

        Capture( ring, gpu, 1u );
        Capture( ring, gpu, 2u );
        ring.poll( 2u, gpu );
        CHECK( gpu._completed.empty() );

        gpu._finishedPresent = 1u;
        ring.poll( 2u, gpu );
        CHECK( gpu._completed == std::vector<U32>{ 1u } );

        gpu._finishedPresent = 2u;
        ring.poll( 2u, gpu );
        ring.poll( 2u, gpu );
        CHECK( gpu._completed == std::vector<U32>{ 1u, 2u } );
        CHECK( gpu._waits == 0u );
    }

    TEST_CASE( "A full readback ring waits for its oldest frame before reusing the slot", "[render_smoke][frame_capture]" )
    {
        FrameReadbackRing<FakeSlot> ring{};
        FakeGPU gpu{};

        for ( U32 present = 1u; present <= RING_SIZE; ++present )
        {
            Capture( ring, gpu, present );
        }
        CHECK( gpu._waits == 0u );

        Capture( ring, gpu, RING_SIZE + 1u );
        CHECK( gpu._waits == 1u );
        CHECK( gpu._completed == std::vector<U32>{ 1u } );

        ring.drain( gpu );
        REQUIRE( gpu._completed.size() == RING_SIZE + 1u );
        CHECK( std::ranges::is_sorted( gpu._completed ) );
        CHECK( gpu._matchesPixels );
    }

    TEST_CASE( "A frame readback never outlives the frames that keep its image alive", "[render_smoke][frame_capture]" )
    {
        FrameReadbackRing<FakeSlot> ring{};
        FakeGPU gpu{};

        Capture( ring, gpu, 5u );
        ring.poll( 5u + RING_SIZE - 1u, gpu );
        CHECK( gpu._completed.empty() );
        ring.poll( 5u + RING_SIZE, gpu );
        CHECK( gpu._completed == std::vector<U32>{ 5u } );
        CHECK( gpu._waits == 1u );
    }
}
