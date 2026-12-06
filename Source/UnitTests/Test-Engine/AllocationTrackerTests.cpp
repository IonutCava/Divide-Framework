// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "Core/Headers/RenderSmokeTest.h"

#include <array>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>

namespace Divide
{
#if DVD_ALLOCATION_TRACKING

    namespace
    {
        struct ScopedTrackerReset
        {
            ScopedTrackerReset() noexcept
            {
                Attorney::AllocationTrackerTest::ResetSession();
            }
            ~ScopedTrackerReset() noexcept
            {
                Attorney::AllocationTrackerTest::ResetSession();
            }
        };

        Memory::FrameAllocationSnapshot FinishCleanEpoch( const U8 fixedSteps = 1u ) noexcept
        {
            Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
            {
                Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
            }
            return Attorney::AllocationTrackerTest::EndMidFrameTracking( true, fixedSteps );
        }

        struct alignas( 64 ) OverAlignedPayload
        {
            std::array<U8, 64u> _bytes{};
        };

        struct LargeCapturePayload
        {
            std::array<U64, 16u> _words{};
        };

        struct TestUnwindException
        {
        };
    } // namespace

    TEST_CASE( "Allocation tracking stays unarmed until the runtime switch enables it", "[mid_frame_alloc]" )
    {
        ScopedTrackerReset reset{};

        Memory::SetRuntimeAllocationTrackingEnabled( false );
        CHECK_FALSE( Memory::RuntimeAllocationTrackingEnabled() );
        CHECK( Attorney::AllocationTrackerTest::BeginMidFrameTracking() == 0u );
        {
            vector<U64> values;
            values.reserve( 64u );
        }
        const Memory::FrameAllocationSnapshot unarmed = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );
        CHECK( unarmed._epoch == 0u );
        CHECK( unarmed._disallowed._count == 0u );

        Memory::SetRuntimeAllocationTrackingEnabled( true );
        CHECK( Memory::RuntimeAllocationTrackingEnabled() );
        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        const Memory::FrameAllocationSnapshot armed = FinishCleanEpoch();
        CHECK( armed._valid );
    }

    TEST_CASE( "AllocationTracker owned seams count once per logical request", "[mid_frame_alloc]" )
    {
        ScopedTrackerReset reset{};

        SECTION( "eastl::vector growth" )
        {
            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            {
                vector<U64> values;
                values.reserve( 64u );
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes >= 64u * sizeof( U64 ) );
            CHECK( snap._disallowed._peakRequest == snap._disallowed._bytes );
#if defined(ENABLE_MIMALLOC)
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::EASTL_ALLOCATOR )] == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
#else
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::EASTL_EXTENDED )] == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
#endif
        }

        SECTION( "Divide::string growth beyond SSO" )
        {
            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            {
                string text;
                text.reserve( 256u );
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            // Debug STL on MSVC may allocate a 1-node container proxy in addition to the character buffer;
            // both must attribute cleanly to DVD_ALLOCATOR with zero GLOBAL_NEW double counts.
            CHECK( snap._disallowed._count >= 1u );
            CHECK( snap._disallowed._bytes >= 256u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::DVD_ALLOCATOR )] == snap._disallowed._count );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
        }

        SECTION( "Util::StringFormat routes through dvd_allocator" )
        {
            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            {
                const string formatted = Util::StringFormat( "mid_frame_alloc_test_payload_{}_{}_{}_{}_{}_{}_{}_{}",
                                                             1, 2, 3, 4, 5, 6, 7, "0123456789abcdefghijklmnopqrstuvwxyz0123456789" );
                (void)formatted.size();
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count >= 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::DVD_ALLOCATOR )] >= 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
        }

        SECTION( "dvd_allocator rebind and allocate_shared" )
        {
            using Rebound = std::allocator_traits<dvd_allocator<char>>::rebind_alloc<U64>;
            STATIC_REQUIRE( std::is_same_v<Rebound, dvd_allocator<U64>> );

            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            {
                auto shared = std::allocate_shared<U64>( dvd_allocator<U64>{}, 42u );
                (void)*shared;
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::DVD_ALLOCATOR )] == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
        }

        SECTION( "dvd_allocator overflow throws bad_array_new_length and flags overflow" )
        {
            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            bool threw = false;
            try
            {
                dvd_allocator<U64> alloc{};
                U64* ptr = alloc.allocate( ( std::numeric_limits<size_t>::max() / sizeof( U64 ) ) + 1u );
                (void)ptr;
            }
            catch ( const std::bad_array_new_length& )
            {
                threw = true;
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( threw );
            CHECK_FALSE( snap._valid );
            CHECK( ( snap._failureFlags & Memory::COVERAGE_COUNTER_OVERFLOW ) != 0u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::DVD_ALLOCATOR )] == 1u );
        }
    }

    TEST_CASE( "AllocationTracker external channel is isolated from engine budgets and seamDepth", "[mid_frame_alloc]" )
    {
        ScopedTrackerReset reset{};

        const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
        REQUIRE( epoch != 0u );
        Memory::RecordExternalRequest( Memory::ExternalAllocationOrigin::IMGUI, 128u );
        Memory::RecordExternalRequest( Memory::ExternalAllocationOrigin::IMGUI, 256u );
        const Memory::FrameAllocationSnapshot snapExtOnly = FinishCleanEpoch();

        CHECK( snapExtOnly._valid );
        CHECK( snapExtOnly._disallowed._count == 0u );
        CHECK( snapExtOnly._disallowed._bytes == 0u );
        CHECK( snapExtOnly.totalAllowed()._count == 0u );
        CHECK( snapExtOnly._external[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._count == 2u );
        CHECK( snapExtOnly._external[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._bytes == 384u );
        CHECK( snapExtOnly._external[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._peakRequest == 256u );

        // External call must not suppress a subsequent engine RecordHeapRequest.
        REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
        Memory::RecordExternalRequest( Memory::ExternalAllocationOrigin::VMA, 512u );
        Memory::RecordHeapRequest( Memory::AllocationOrigin::FRAME_ARENA_SLAB, 64u );
        const Memory::FrameAllocationSnapshot snapBoth = FinishCleanEpoch();

        CHECK( snapBoth._valid );
        CHECK( snapBoth._external[to_base( Memory::ExternalAllocationOrigin::VMA )]._count == 1u );
        CHECK( snapBoth._external[to_base( Memory::ExternalAllocationOrigin::VMA )]._bytes == 512u );
        CHECK( snapBoth._disallowed._count == 1u );
        CHECK( snapBoth._disallowed._bytes == 64u );
        CHECK( snapBoth._originCounts[to_base( Memory::AllocationOrigin::FRAME_ARENA_SLAB )] == 1u );
    }

#if DVD_ALLOCATION_GLOBAL_OBSERVER
    TEST_CASE( "AllocationTracker global operator new observer captures STL and aligned traffic", "[mid_frame_alloc]" )
    {
        ScopedTrackerReset reset{};
        STATIC_REQUIRE( Memory::HasGlobalNewObserver() );

        SECTION( "std::function large capture" )
        {
            LargeCapturePayload payload{};
            payload._words[0] = 7u;

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            {
                std::function<U64()> fn = [payload]() noexcept { return payload._words[0]; };
                (void)fn();
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes >= sizeof( LargeCapturePayload ) );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 1u );
        }

        SECTION( "std::make_shared" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            {
                auto ptr = std::make_shared<LargeCapturePayload>();
                (void)ptr->_words[0];
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 1u );
        }

        SECTION( "over-aligned new" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            OverAlignedPayload* ptr = new OverAlignedPayload{};
            const uintptr_t addr = reinterpret_cast<uintptr_t>( ptr );
            delete ptr;
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( ( addr % alignof( OverAlignedPayload ) ) == 0u );
            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes == sizeof( OverAlignedPayload ) );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 1u );
        }

        SECTION( "nothrow scalar, array, and over-aligned forms count once each" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            int* scalar = new ( std::nothrow ) int( 5 );
            int* arr = new ( std::nothrow ) int[8];
            OverAlignedPayload* aligned = new ( std::nothrow ) OverAlignedPayload{};
            delete scalar;
            delete[] arr;
            delete aligned;
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( scalar != nullptr );
            CHECK( arr != nullptr );
            CHECK( aligned != nullptr );
            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 3u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 3u );
        }

        SECTION( "new-handler allocations are recorded and the handler is restored" )
        {
            static std::atomic_uint handlerCalls{ 0u };
            static bool handlerThrows = false;
            handlerCalls.store( 0u );

            const std::new_handler previous = std::get_new_handler();
            SCOPE_EXIT
            {
                std::set_new_handler( previous );
            };

            for ( const bool throwFromHandler : { false, true } )
            {
                handlerThrows = throwFromHandler;
                handlerCalls.store( 0u );
                std::set_new_handler( []()
                {
                    handlerCalls.fetch_add( 1u );
                    ::operator delete( ::operator new( 4u ) );
                    if ( handlerThrows )
                    {
                        throw std::bad_alloc();
                    }
                    std::set_new_handler( nullptr );
                } );

                REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
                bool threw = false;
                try
                {
                    void* ptr = ::operator new( std::numeric_limits<std::size_t>::max() / 2u );
                    ::operator delete( ptr );
                }
                catch ( const std::bad_alloc& )
                {
                    threw = true;
                }
                const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

                CHECK( threw );
                CHECK( handlerCalls.load() == 1u );
                // Original request + the allocation made inside the new-handler.
                CHECK( snap._disallowed._count == 2u );
                CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 2u );
            }

            std::set_new_handler( previous );
            CHECK( std::get_new_handler() == previous );
        }
    }
#else
    TEST_CASE( "AllocationTracker disables global observer cleanly when unsupported", "[mid_frame_alloc]" )
    {
        STATIC_REQUIRE_FALSE( Memory::HasGlobalNewObserver() );

        RenderSmokeTest::Options options{};
        std::string error;
        const std::array gateArgs{ std::string_view{ "--vulkanSmokeTest" },
                                   std::string_view{ "--smokeOutput=C:\\smoke" },
                                   std::string_view{ "--smokeRun=asan-gate" },
                                   std::string_view{ "--smokeFrames=90" },
                                   std::string_view{ "--smokeMidFrameAllocs=gate" } };
        CHECK( RenderSmokeTest::ParseOptions( gateArgs, options, error ) == RenderSmokeTest::ParseResult::ERROR );
    }
#endif

    TEST_CASE( "AllocationTracker core invariants: epochs, zero-byte, peak, allowances, tags, overflow, failure", "[mid_frame_alloc]" )
    {
        ScopedTrackerReset reset{};

        SECTION( "Nothing is counted outside an open epoch" )
        {
            Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 128u );
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 0u );
            CHECK( snap._disallowed._bytes == 0u );
        }

        SECTION( "Zero-byte requests, frees, and distinct peak vs total" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 0u );
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 64u );
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 256u );
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 32u );
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 4u );
            CHECK( snap._disallowed._bytes == 352u );
            CHECK( snap._disallowed._peakRequest == 256u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] == 4u );
        }

        SECTION( "AllowReason::COUNT, AllowReason::NONE, and out-of-range values fail coverage and count as disallowed" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            {
                Memory::ScopedAllowHeapAllocation allowSentinel( Memory::AllowReason::COUNT );
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 64u );
            }
            {
                Memory::ScopedAllowHeapAllocation allowNone( Memory::AllowReason::NONE );
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 32u );
            }
            {
                Memory::ScopedAllowHeapAllocation allowOutOfRange( static_cast<Memory::AllowReason>( 5u ) );
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 16u );
            }

            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK_FALSE( snap._valid );
            CHECK( ( snap._failureFlags & Memory::COVERAGE_INVALID_ALLOW_REASON ) != 0u );
            CHECK( snap._disallowed._count == 3u );
            CHECK( snap._disallowed._bytes == 112u );
            CHECK( snap.totalAllowed()._count == 0u );
            CHECK( snap.totalAllowed()._bytes == 0u );
        }

        SECTION( "Nested ScopedAllowHeapAllocation restores LIFO on exit and exception unwind" )
        {
            Attorney::AllocationTrackerTest::ScopedAllowReasonRangeForTest allowRange( 3u );
            constexpr auto reasonA = static_cast<Memory::AllowReason>( 1u );
            constexpr auto reasonB = static_cast<Memory::AllowReason>( 2u );

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            {
                Memory::ScopedAllowHeapAllocation allowA( reasonA );
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 100u );

                try
                {
                    Memory::ScopedAllowHeapAllocation allowB( reasonB );
                    Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 200u );
                    throw TestUnwindException{};
                }
                catch ( const TestUnwindException& )
                {
                }

                // Back in reasonA after unwind
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 50u );
            }
            // Back to disallowed after allowA exits
            Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 25u );

            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes == 25u );
            CHECK( snap._allowed[1u]._count == 2u );
            CHECK( snap._allowed[1u]._bytes == 150u );
            CHECK( snap._allowed[1u]._peakRequest == 100u );
            CHECK( snap._allowed[2u]._count == 1u );
            CHECK( snap._allowed[2u]._bytes == 200u );
            CHECK( snap.totalAllowed()._count == 3u );
            CHECK( snap.totalAllowed()._bytes == 350u );
        }

        SECTION( "ScopedTaskExecution hides caller allowance and restores on exit" )
        {
            Attorney::AllocationTrackerTest::ScopedAllowReasonRangeForTest allowRange( 2u );
            constexpr auto reasonA = static_cast<Memory::AllowReason>( 1u );

            const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
            REQUIRE( epoch != 0u );
            {
                Memory::ScopedAllowHeapAllocation allowA( reasonA );
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 16u );
                {
                    Attorney::AllocationTrackerTest::ScopedTaskExecution taskCtx( epoch, 7u, true );
                    Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 32u );
                }
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 48u );
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 1u );
            CHECK( snap._disallowed._bytes == 32u );
            CHECK( snap._allowed[1u]._count == 2u );
            CHECK( snap._allowed[1u]._bytes == 64u );
        }

        SECTION( "Counter overflow saturates and invalidates the sample" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Attorney::AllocationTrackerTest::SetDisallowedBytes( U64_MAX - 8u );
            Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 32u );
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK_FALSE( snap._valid );
            CHECK( ( snap._failureFlags & Memory::COVERAGE_COUNTER_OVERFLOW ) != 0u );
            CHECK( snap._disallowed._bytes == U64_MAX );
        }

        SECTION( "Failing request inside ScopedHeapSeam is counted once and restores seamDepth" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            bool threw = false;
            try
            {
                Memory::ScopedHeapSeam seam( Memory::AllocationOrigin::TASK_QUEUE, 1024u );
                // Nested request inside the seam must be suppressed
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 1024u );
                throw std::bad_alloc();
            }
            catch ( const std::bad_alloc& )
            {
                threw = true;
            }
            // After unwind, seamDepth must be restored so new requests count again
            Memory::RecordHeapRequest( Memory::AllocationOrigin::COMMAND_MEMORY, 16u );
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( threw );
            CHECK( snap._valid );
            CHECK( snap._disallowed._count == 2u );
            CHECK( snap._disallowed._bytes == 1040u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::TASK_QUEUE )] == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::COMMAND_MEMORY )] == 1u );
            CHECK( snap._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] == 0u );
        }

        SECTION( "ScopedAllocationTag attributes requests and restores" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            {
                Memory::ScopedAllocationTag tag1( 42u );
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 100u );
                {
                    Memory::ScopedAllocationTag tag2( 99u );
                    Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 200u );
                }
                Memory::RecordHeapRequest( Memory::AllocationOrigin::GLOBAL_NEW, 50u );
            }
            const Memory::FrameAllocationSnapshot snap = FinishCleanEpoch();

            CHECK( snap._valid );
            U64 tag42Bytes = 0u;
            U64 tag99Bytes = 0u;
            for ( const Memory::AllocationTagBucket& bucket : snap._tagBuckets )
            {
                if ( bucket._tagId == 42u && bucket._count > 0u )
                {
                    tag42Bytes = bucket._bytes;
                }
                if ( bucket._tagId == 99u && bucket._count > 0u )
                {
                    tag99Bytes = bucket._bytes;
                }
            }
            CHECK( tag42Bytes == 150u );
            CHECK( tag99Bytes == 200u );
        }

        SECTION( "Missing or duplicate presentation segment invalidates snapshot" )
        {
            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
            const Memory::FrameAllocationSnapshot missingSnap = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );
            CHECK_FALSE( missingSnap._valid );
            CHECK( ( missingSnap._failureFlags & Memory::COVERAGE_MISSING_PRESENT ) != 0u );

            REQUIRE( Attorney::AllocationTrackerTest::BeginMidFrameTracking() != 0u );
            Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
            {
                Attorney::AllocationTrackerTest::ScopedPresentationResume p1{};
            }
            {
                Attorney::AllocationTrackerTest::ScopedPresentationResume p2{};
            }
            const Memory::FrameAllocationSnapshot dupSnap = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );
            CHECK_FALSE( dupSnap._valid );
            CHECK( ( dupSnap._failureFlags & Memory::COVERAGE_DUPLICATE_PRESENT ) != 0u );
        }
    }

#else // DVD_ALLOCATION_TRACKING

    TEST_CASE( "Release builds compile out the runtime allocation tracking switch", "[mid_frame_alloc][allocation]" )
    {
        STATIC_REQUIRE_FALSE( Memory::IsAllocationTrackingEnabled() );
        STATIC_REQUIRE_FALSE( Memory::RuntimeAllocationTrackingEnabled() );
    }

#endif // DVD_ALLOCATION_TRACKING
} // namespace Divide
