// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_COUNT_ALLOCATIONS_H_
#define DVD_TEST_COUNT_ALLOCATIONS_H_

#include "AllocationTrackerTestAccess.h"

namespace Divide
{
#if DVD_ALLOCATION_TRACKING
    /// Memory requests this thread makes while the body runs. The body must not check anything itself, because Catch2 allocates.
    template<typename Body>
    [[nodiscard]] U64 CountAllocations( const Body& body )
    {
        Attorney::AllocationTrackerTest::ResetSession();
        const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();
        body();
        Attorney::AllocationTrackerTest::SuspendMidFrameTracking();
        {
            Attorney::AllocationTrackerTest::ScopedPresentationResume present{};
        }
        const Memory::FrameAllocationSnapshot snapshot = Attorney::AllocationTrackerTest::EndMidFrameTracking( true, 1u );
        Attorney::AllocationTrackerTest::ResetSession();
        REQUIRE( epoch != 0u );
        REQUIRE( snapshot._valid );
        return snapshot._disallowed._count;
    }
#endif
} // namespace Divide

#endif // DVD_TEST_COUNT_ALLOCATIONS_H_
