/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#include "Core/Memory/Headers/AllocationTracker.h"

namespace Divide::Memory::Detail
{
#if DVD_ALLOCATION_TRACKING

    static_assert( std::atomic<U64>::is_always_lock_free, "AllocationTracker requires lock-free 64-bit atomics" );
    static_assert( std::atomic<U32>::is_always_lock_free, "AllocationTracker requires lock-free 32-bit atomics" );

    constinit thread_local ThreadAllocationContext g_threadAllocContext{};

    namespace
    {
        constexpr U64 CLOSED_BIT = 1ull << 63u;
        constexpr U32 EPOCH_MASK = 0x7FFFFFFFu;
        constexpr U64 OUTSTANDING_MASK = 0xFFFFFFFFull;
        constexpr U32 TAG_EMPTY_KEY = 0xFFFFFFFFu;

        enum class SlotPhase : U8
        {
            IDLE = 0u,
            HOT,
            SUSPENDED,
            PRESENTING,
            POISONED
        };

        struct AtomicBucket
        {
            std::atomic<U64> _count{ 0u };
            std::atomic<U64> _bytes{ 0u };
            std::atomic<U64> _peakRequest{ 0u };

            void reset() noexcept
            {
                _count.store( 0u, std::memory_order_relaxed );
                _bytes.store( 0u, std::memory_order_relaxed );
                _peakRequest.store( 0u, std::memory_order_relaxed );
            }

            [[nodiscard]] AllocationBucket loadRelaxed() const noexcept
            {
                return AllocationBucket{
                    ._count = _count.load( std::memory_order_relaxed ),
                    ._bytes = _bytes.load( std::memory_order_relaxed ),
                    ._peakRequest = _peakRequest.load( std::memory_order_relaxed )
                };
            }
        };

        struct AtomicTagBucket
        {
            std::atomic<U32> _tagKey{ TAG_EMPTY_KEY };
            std::atomic<U64> _count{ 0u };
            std::atomic<U64> _bytes{ 0u };

            void reset() noexcept
            {
                _tagKey.store( TAG_EMPTY_KEY, std::memory_order_relaxed );
                _count.store( 0u, std::memory_order_relaxed );
                _bytes.store( 0u, std::memory_order_relaxed );
            }
        };

        struct AllocationSlot
        {
            std::atomic<U64> _admission{ CLOSED_BIT };
            AtomicBucket _disallowed{};
            std::array<AtomicBucket, Config::AllocationTracking::MAX_ALLOW_REASONS> _allowed{};
            std::array<std::atomic<U64>, to_base( AllocationOrigin::COUNT )> _originCounts{};
            std::array<AtomicBucket, to_base( ExternalAllocationOrigin::COUNT )> _external{};
            std::atomic<bool> _externalOverflow{ false };
            std::array<AtomicTagBucket, Config::AllocationTracking::TAG_TABLE_SIZE> _tagTable{};
            AtomicBucket _tagOverflow{};
            std::atomic<U32> _failureFlags{ COVERAGE_OK };
            std::atomic<U64> _unticketedWaits{ 0u };
            std::atomic<U64> _lateAdmissions{ 0u };
            U32 _activeEpoch{ 0u };
            U32 _nextEpoch{ 0u };
            U32 _presentSegments{ 0u };
            SlotPhase _phase{ SlotPhase::IDLE };
            bool _sessionPoisoned{ false };
        };

        static_assert( sizeof( AllocationSlot ) <= 8192u, "AllocationSlot exceeds 8 KiB static memory budget" );
        static_assert( std::is_trivially_destructible_v<AllocationSlot>, "AllocationSlot must be trivially destructible" );

        constinit AllocationSlot g_slot{};
        constinit FrameAllocationSnapshot g_lastSnapshot{};
        constinit std::atomic<U8> g_validAllowReasonCount{ to_base( AllowReason::COUNT ) };

        [[nodiscard]] constexpr U64 PackAdmission( const bool closed, const U32 epoch, const U32 outstanding ) noexcept
        {
            return ( closed ? CLOSED_BIT : 0ull ) |
                   ( static_cast<U64>( epoch & EPOCH_MASK ) << 32u ) |
                   static_cast<U64>( outstanding );
        }

        [[nodiscard]] bool SaturatingFetchAdd( std::atomic<U64>& target, const U64 delta ) noexcept
        {
            U64 cur = target.load( std::memory_order_relaxed );
            while ( true )
            {
                if ( delta > U64_MAX - cur )
                {
                    if ( cur == U64_MAX ||
                         target.compare_exchange_weak( cur, U64_MAX, std::memory_order_relaxed, std::memory_order_relaxed ) )
                    {
                        return false;
                    }
                }
                else
                {
                    if ( target.compare_exchange_weak( cur, cur + delta, std::memory_order_relaxed, std::memory_order_relaxed ) )
                    {
                        return true;
                    }
                }
            }
        }

        void AtomicMaxRelaxed( std::atomic<U64>& target, const U64 value ) noexcept
        {
            U64 cur = target.load( std::memory_order_relaxed );
            while ( value > cur )
            {
                if ( target.compare_exchange_weak( cur, value, std::memory_order_relaxed, std::memory_order_relaxed ) )
                {
                    break;
                }
            }
        }

        [[nodiscard]] bool RecordBucket( AtomicBucket& bucket, const U64 bytes ) noexcept
        {
            const bool countOk = SaturatingFetchAdd( bucket._count, 1u );
            const bool bytesOk = SaturatingFetchAdd( bucket._bytes, bytes );
            AtomicMaxRelaxed( bucket._peakRequest, bytes );
            return countOk && bytesOk;
        }

        void RecordTag( const U16 tagId, const U64 bytes ) noexcept
        {
            const U32 targetKey = static_cast<U32>( tagId );
            const size_t tableSize = g_slot._tagTable.size();
            const size_t startIdx = static_cast<size_t>( tagId ) % tableSize;

            for ( size_t offset = 0u; offset < tableSize; ++offset )
            {
                AtomicTagBucket& entry = g_slot._tagTable[( startIdx + offset ) % tableSize];
                U32 key = entry._tagKey.load( std::memory_order_relaxed );
                if ( key == targetKey )
                {
                    if ( !SaturatingFetchAdd( entry._count, 1u ) || !SaturatingFetchAdd( entry._bytes, bytes ) )
                    {
                        g_slot._failureFlags.fetch_or( COVERAGE_COUNTER_OVERFLOW, std::memory_order_relaxed );
                    }
                    return;
                }
                if ( key == TAG_EMPTY_KEY )
                {
                    if ( entry._tagKey.compare_exchange_strong( key, targetKey, std::memory_order_relaxed, std::memory_order_relaxed ) ||
                         key == targetKey )
                    {
                        if ( !SaturatingFetchAdd( entry._count, 1u ) || !SaturatingFetchAdd( entry._bytes, bytes ) )
                        {
                            g_slot._failureFlags.fetch_or( COVERAGE_COUNTER_OVERFLOW, std::memory_order_relaxed );
                        }
                        return;
                    }
                }
            }

            if ( !RecordBucket( g_slot._tagOverflow, bytes ) )
            {
                g_slot._failureFlags.fetch_or( COVERAGE_COUNTER_OVERFLOW, std::memory_order_relaxed );
            }
        }

        void ResetCountersForEpoch() noexcept
        {
            g_slot._disallowed.reset();
            for ( AtomicBucket& bucket : g_slot._allowed )
            {
                bucket.reset();
            }
            for ( std::atomic<U64>& count : g_slot._originCounts )
            {
                count.store( 0u, std::memory_order_relaxed );
            }
            for ( AtomicBucket& bucket : g_slot._external )
            {
                bucket.reset();
            }
            g_slot._externalOverflow.store( false, std::memory_order_relaxed );
            for ( AtomicTagBucket& entry : g_slot._tagTable )
            {
                entry.reset();
            }
            g_slot._tagOverflow.reset();
            g_slot._failureFlags.store( COVERAGE_OK, std::memory_order_relaxed );
            g_slot._unticketedWaits.store( 0u, std::memory_order_relaxed );
            g_slot._lateAdmissions.store( 0u, std::memory_order_relaxed );
            g_slot._presentSegments = 0u;
        }
    } // namespace

    void RecordHeapRequestSlow( const AllocationOrigin origin, const size_t bytes ) noexcept
    {
        const ThreadAllocationContext& tls = g_threadAllocContext;
        if ( tls._epoch == 0u || tls._seamDepth != 0u )
        {
            return;
        }

        const U64 byteCount = static_cast<U64>( bytes );
        bool ok = true;

        if ( tls._reason == AllowReason::NONE )
        {
            ok = RecordBucket( g_slot._disallowed, byteCount );
        }
        else
        {
            const size_t reasonIdx = to_base( tls._reason );
            const size_t validLimit = std::min<size_t>( g_validAllowReasonCount.load( std::memory_order_relaxed ),
                                                        g_slot._allowed.size() );
            if ( reasonIdx < validLimit )
            {
                ok = RecordBucket( g_slot._allowed[reasonIdx], byteCount );
            }
            else
            {
                g_slot._failureFlags.fetch_or( COVERAGE_INVALID_ALLOW_REASON, std::memory_order_relaxed );
                ok = RecordBucket( g_slot._disallowed, byteCount );
            }
        }

        const size_t originIdx = to_base( origin );
        if ( originIdx < g_slot._originCounts.size() )
        {
            if ( !SaturatingFetchAdd( g_slot._originCounts[originIdx], 1u ) )
            {
                ok = false;
            }
        }

        if ( !ok )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_COUNTER_OVERFLOW, std::memory_order_relaxed );
        }

        RecordTag( tls._tag, byteCount );
    }

    void RecordHeapRequestOverflowSlow( const AllocationOrigin origin ) noexcept
    {
        RecordHeapRequestSlow( origin, std::numeric_limits<size_t>::max() );
        g_slot._failureFlags.fetch_or( COVERAGE_COUNTER_OVERFLOW, std::memory_order_relaxed );
    }

    void RecordExternalRequestSlow( const ExternalAllocationOrigin origin, const size_t bytes, [[maybe_unused]] const U32 scope ) noexcept
    {
        if ( g_threadAllocContext._epoch == 0u )
        {
            return;
        }

        const size_t originIdx = to_base( origin );
        if ( originIdx >= g_slot._external.size() )
        {
            return;
        }

        if ( !RecordBucket( g_slot._external[originIdx], static_cast<U64>( bytes ) ) )
        {
            g_slot._externalOverflow.store( true, std::memory_order_relaxed );
        }
    }

    U32 BeginMidFrameTracking() noexcept
    {
        if ( !RuntimeAllocationTrackingEnabled() || g_slot._sessionPoisoned || g_slot._phase != SlotPhase::IDLE )
        {
            return 0u;
        }

        const U64 curAdmission = g_slot._admission.load( std::memory_order_acquire );
        if ( ( curAdmission & CLOSED_BIT ) == 0ull || ( curAdmission & OUTSTANDING_MASK ) != 0ull )
        {
            g_slot._sessionPoisoned = true;
            g_slot._phase = SlotPhase::POISONED;
            return 0u;
        }

        ResetCountersForEpoch();

        g_slot._nextEpoch = ( g_slot._nextEpoch >= EPOCH_MASK ) ? 1u : ( g_slot._nextEpoch + 1u );
        g_slot._activeEpoch = g_slot._nextEpoch;
        g_slot._phase = SlotPhase::HOT;

        g_slot._admission.store( PackAdmission( false, g_slot._activeEpoch, 0u ), std::memory_order_release );
        g_threadAllocContext = ThreadAllocationContext{ g_slot._activeEpoch, UNTAGGED_ALLOCATION_TAG, AllowReason::NONE, 0u };
        return g_slot._activeEpoch;
    }

    void SuspendMidFrameTracking() noexcept
    {
        if ( g_slot._phase != SlotPhase::HOT )
        {
            return;
        }

        g_threadAllocContext = ThreadAllocationContext{};

        const U64 prev = g_slot._admission.fetch_or( CLOSED_BIT, std::memory_order_acq_rel );
        const U32 outstanding = static_cast<U32>( prev & OUTSTANDING_MASK );
        if ( outstanding != 0u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_OUTSTANDING_AT_SUSPEND, std::memory_order_relaxed );
            g_slot._sessionPoisoned = true;
        }

        g_slot._phase = SlotPhase::SUSPENDED;
    }

    void MarkMinimizedWhileArmed() noexcept
    {
        if ( g_threadAllocContext._epoch != 0u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_MINIMIZED_WHILE_ARMED, std::memory_order_relaxed );
            g_threadAllocContext = ThreadAllocationContext{};
        }
    }

    bool BeginPresentationResume( ThreadAllocationContext& savedOut ) noexcept
    {
        if ( g_slot._phase == SlotPhase::IDLE || g_slot._phase == SlotPhase::POISONED )
        {
            return false;
        }

        ++g_slot._presentSegments;
        if ( g_slot._sessionPoisoned )
        {
            return false;
        }

        if ( g_slot._phase != SlotPhase::SUSPENDED || g_slot._presentSegments != 1u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_DUPLICATE_PRESENT, std::memory_order_relaxed );
            return false;
        }

        savedOut = g_threadAllocContext;
        g_slot._phase = SlotPhase::PRESENTING;
        g_threadAllocContext = ThreadAllocationContext{ g_slot._activeEpoch, UNTAGGED_ALLOCATION_TAG, AllowReason::NONE, 0u };
        return true;
    }

    void EndPresentationResume( const ThreadAllocationContext& saved ) noexcept
    {
        g_threadAllocContext = saved;
        if ( g_slot._phase == SlotPhase::PRESENTING )
        {
            g_slot._phase = SlotPhase::SUSPENDED;
        }
    }

    FrameAllocationSnapshot EndMidFrameTracking( const bool frameEndOk, const U8 fixedSteps ) noexcept
    {
        FrameAllocationSnapshot snapshot{};
        snapshot._epoch = g_slot._activeEpoch;
        snapshot._fixedSteps = fixedSteps;

        if ( g_slot._phase == SlotPhase::IDLE )
        {
            return snapshot;
        }

        if ( g_slot._phase == SlotPhase::POISONED )
        {
            snapshot._failureFlags = COVERAGE_SESSION_POISONED;
            snapshot._valid = false;
            return snapshot;
        }

        g_threadAllocContext = ThreadAllocationContext{};

        if ( g_slot._phase == SlotPhase::HOT )
        {
            const U64 prev = g_slot._admission.fetch_or( CLOSED_BIT, std::memory_order_acq_rel );
            if ( ( prev & OUTSTANDING_MASK ) != 0ull )
            {
                g_slot._failureFlags.fetch_or( COVERAGE_OUTSTANDING_AT_END, std::memory_order_relaxed );
                g_slot._sessionPoisoned = true;
            }
        }
        else
        {
            const U64 cur = g_slot._admission.load( std::memory_order_acquire );
            if ( ( cur & OUTSTANDING_MASK ) != 0ull )
            {
                g_slot._failureFlags.fetch_or( COVERAGE_OUTSTANDING_AT_END, std::memory_order_relaxed );
                g_slot._sessionPoisoned = true;
            }
        }

        if ( !frameEndOk )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_FRAME_END_ABORTED, std::memory_order_relaxed );
        }

        if ( g_slot._presentSegments == 0u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_MISSING_PRESENT, std::memory_order_relaxed );
        }
        else if ( g_slot._presentSegments > 1u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_DUPLICATE_PRESENT, std::memory_order_relaxed );
        }

        snapshot._presentSegments = g_slot._presentSegments;

        if ( g_slot._sessionPoisoned )
        {
            snapshot._failureFlags = g_slot._failureFlags.load( std::memory_order_relaxed );
            if ( snapshot._failureFlags == COVERAGE_OK )
            {
                snapshot._failureFlags = COVERAGE_SESSION_POISONED;
            }
            snapshot._valid = false;
            g_slot._activeEpoch = 0u;
            g_slot._phase = SlotPhase::POISONED;
            return snapshot;
        }

        snapshot._unticketedWaits = g_slot._unticketedWaits.load( std::memory_order_relaxed );
        snapshot._lateAdmissions = g_slot._lateAdmissions.load( std::memory_order_relaxed );
        if ( snapshot._unticketedWaits > 0u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_UNTICKETED_JOIN, std::memory_order_relaxed );
        }
        if ( snapshot._lateAdmissions > 0u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_LATE_ADMISSION, std::memory_order_relaxed );
        }

        snapshot._failureFlags = g_slot._failureFlags.load( std::memory_order_relaxed );
        snapshot._disallowed = g_slot._disallowed.loadRelaxed();
        for ( size_t i = 0u; i < snapshot._allowed.size(); ++i )
        {
            snapshot._allowed[i] = g_slot._allowed[i].loadRelaxed();
        }
        for ( size_t i = 0u; i < snapshot._originCounts.size(); ++i )
        {
            snapshot._originCounts[i] = g_slot._originCounts[i].load( std::memory_order_relaxed );
        }
        for ( size_t i = 0u; i < snapshot._external.size(); ++i )
        {
            snapshot._external[i] = g_slot._external[i].loadRelaxed();
        }
        snapshot._externalOverflow = g_slot._externalOverflow.load( std::memory_order_relaxed );

        size_t outTagIdx = 0u;
        for ( const AtomicTagBucket& entry : g_slot._tagTable )
        {
            const U32 key = entry._tagKey.load( std::memory_order_relaxed );
            if ( key != TAG_EMPTY_KEY )
            {
                snapshot._tagBuckets[outTagIdx++] = AllocationTagBucket{
                    ._tagId = static_cast<U16>( key ),
                    ._count = entry._count.load( std::memory_order_relaxed ),
                    ._bytes = entry._bytes.load( std::memory_order_relaxed )
                };
            }
        }
        snapshot._tagOverflow = g_slot._tagOverflow.loadRelaxed();
        snapshot._valid = ( snapshot._failureFlags == COVERAGE_OK );

        g_slot._activeEpoch = 0u;
        g_slot._phase = SlotPhase::IDLE;
        return snapshot;
    }

    void StoreLastSnapshot( const FrameAllocationSnapshot& snapshot ) noexcept
    {
        g_lastSnapshot = snapshot;
    }

    FrameAllocationSnapshot GetLastSnapshot() noexcept
    {
        return g_lastSnapshot;
    }

    bool IsSessionPoisoned() noexcept
    {
        return g_slot._sessionPoisoned;
    }

    bool AcquireTicket( const U32 expectedEpoch ) noexcept
    {
        if ( expectedEpoch == 0u )
        {
            return false;
        }

        U64 cur = g_slot._admission.load( std::memory_order_acquire );
        while ( true )
        {
            const bool closed = ( cur & CLOSED_BIT ) != 0ull;
            const U32 curEpoch = static_cast<U32>( ( cur >> 32u ) & EPOCH_MASK );
            const U32 outstanding = static_cast<U32>( cur & OUTSTANDING_MASK );

            if ( closed || curEpoch != expectedEpoch || outstanding == U32_MAX )
            {
                g_slot._lateAdmissions.fetch_add( 1u, std::memory_order_relaxed );
                g_slot._failureFlags.fetch_or( COVERAGE_LATE_ADMISSION, std::memory_order_relaxed );
                return false;
            }

            const U64 next = cur + 1ull;
            if ( g_slot._admission.compare_exchange_weak( cur, next, std::memory_order_acq_rel, std::memory_order_acquire ) )
            {
                return true;
            }
        }
    }

    void RetireTicket() noexcept
    {
        g_slot._admission.fetch_sub( 1ull, std::memory_order_release );
    }

    void RecordUnticketedWait() noexcept
    {
        g_slot._unticketedWaits.fetch_add( 1u, std::memory_order_relaxed );
        g_slot._failureFlags.fetch_or( COVERAGE_UNTICKETED_JOIN, std::memory_order_relaxed );
    }

    U8 ValidAllowReasonCount() noexcept
    {
        return g_validAllowReasonCount.load( std::memory_order_relaxed );
    }

    void RecordInvalidAllowReason() noexcept
    {
        if ( g_threadAllocContext._epoch != 0u )
        {
            g_slot._failureFlags.fetch_or( COVERAGE_INVALID_ALLOW_REASON, std::memory_order_relaxed );
        }
    }

    void ResetSessionForTest() noexcept
    {
        g_threadAllocContext = ThreadAllocationContext{};
        g_slot._admission.store( CLOSED_BIT, std::memory_order_seq_cst );
        g_slot._activeEpoch = 0u;
        g_slot._phase = SlotPhase::IDLE;
        g_slot._sessionPoisoned = false;
        g_validAllowReasonCount.store( to_base( AllowReason::COUNT ), std::memory_order_relaxed );
        ResetCountersForEpoch();
        g_lastSnapshot = FrameAllocationSnapshot{};
    }

    void SetDisallowedBytesForTest( const U64 bytes ) noexcept
    {
        g_slot._disallowed._bytes.store( bytes, std::memory_order_relaxed );
    }

    void SetValidAllowReasonCountForTest( const U8 count ) noexcept
    {
        const U8 clamped = std::min<U8>( count, static_cast<U8>( Config::AllocationTracking::MAX_ALLOW_REASONS ) );
        g_validAllowReasonCount.store( clamped, std::memory_order_relaxed );
    }

#endif // DVD_ALLOCATION_TRACKING
} // namespace Divide::Memory::Detail
