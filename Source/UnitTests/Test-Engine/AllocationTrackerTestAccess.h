// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_ALLOCATION_TRACKER_TEST_ACCESS_H_
#define DVD_TEST_ALLOCATION_TRACKER_TEST_ACCESS_H_

#include "Core/Memory/Headers/AllocationTracker.h"

namespace Divide::Attorney
{
    class AllocationTrackerTest
    {
    public:
        static void ResetSession() noexcept
        {
#if DVD_ALLOCATION_TRACKING
            Memory::SetRuntimeAllocationTrackingEnabled( true );
            Memory::Detail::ResetSessionForTest();
#endif
        }

        static U32 BeginMidFrameTracking() noexcept
        {
            return AllocationTrackerKernel::BeginMidFrameTracking();
        }

        static void SuspendMidFrameTracking() noexcept
        {
            AllocationTrackerKernel::SuspendMidFrameTracking();
        }

        static void MarkMinimizedWhileArmed() noexcept
        {
            AllocationTrackerKernel::MarkMinimizedWhileArmed();
        }

        static Memory::FrameAllocationSnapshot EndMidFrameTracking( const bool frameEndOk = true, const U8 fixedSteps = 1u ) noexcept
        {
            return AllocationTrackerKernel::EndMidFrameTracking( frameEndOk, fixedSteps );
        }

        static bool IsSessionPoisoned() noexcept
        {
            return AllocationTrackerKernel::IsSessionPoisoned();
        }

        static void SetDisallowedBytes( const U64 bytes ) noexcept
        {
#if DVD_ALLOCATION_TRACKING
            Memory::Detail::SetDisallowedBytesForTest( bytes );
#else
            (void)bytes;
#endif
        }

        class ScopedAllowReasonRangeForTest final
        {
        public:
            explicit ScopedAllowReasonRangeForTest( const U8 count ) noexcept
            {
#if DVD_ALLOCATION_TRACKING
                _previous = Memory::Detail::ValidAllowReasonCount();
                Memory::Detail::SetValidAllowReasonCountForTest( count );
#else
                (void)count;
#endif
            }

            ~ScopedAllowReasonRangeForTest() noexcept
            {
#if DVD_ALLOCATION_TRACKING
                Memory::Detail::SetValidAllowReasonCountForTest( _previous );
#endif
            }

            ScopedAllowReasonRangeForTest( const ScopedAllowReasonRangeForTest& ) = delete;
            ScopedAllowReasonRangeForTest& operator=( const ScopedAllowReasonRangeForTest& ) = delete;

        private:
#if DVD_ALLOCATION_TRACKING
            U8 _previous{ to_base( Memory::AllowReason::COUNT ) };
#endif
        };

        static U32 CurrentThreadEpoch() noexcept
        {
            return AllocationTrackerTaskPool::CurrentThreadEpoch();
        }

        static U16 CurrentThreadTag() noexcept
        {
            return AllocationTrackerTaskPool::CurrentThreadTag();
        }

        static bool AcquireTicket( const U32 expectedEpoch ) noexcept
        {
            return AllocationTrackerTaskPool::AcquireTicket( expectedEpoch );
        }

        static void RetireTicket() noexcept
        {
            AllocationTrackerTaskPool::RetireTicket();
        }

        using ScopedPresentationResume = AllocationTrackerGFX::ScopedPresentationResume;
        using ScopedTaskExecution = AllocationTrackerTaskPool::ScopedTaskExecution;
        using ScopedParallelForHelperTicket = AllocationTrackerTaskPool::ScopedParallelForHelperTicket;
        using ScopedUntracked = AllocationTrackerSmoke::ScopedUntracked;
    };
} // namespace Divide::Attorney

#endif //DVD_TEST_ALLOCATION_TRACKER_TEST_ACCESS_H_
