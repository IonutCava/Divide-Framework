// Copyright (c) 2026 DIVIDE-Studio

#include "Core/Memory/Headers/LinearArena.h"
#include "Core/Memory/Headers/FrameArena.h"

#if DVD_FRAME_ARENA_ASAN
#include <sanitizer/asan_interface.h>
#endif

namespace Divide::Memory
{
    namespace FA = Config::FrameArena;

    namespace
    {
        [[nodiscard]] constexpr size_t AlignUp( const size_t value, const size_t alignment ) noexcept
        {
            return ( value + alignment - 1u ) & ~( alignment - 1u );
        }

        std::atomic<U64> g_slabAllocations{ 0u };

        void PoisonPayload( [[maybe_unused]] ArenaSlab* slab ) noexcept
        {
#if DVD_FRAME_ARENA_ASAN
            ASAN_POISON_MEMORY_REGION( Payload( slab ), slab->_capacity );
#endif
        }

        void UnpoisonPayload( [[maybe_unused]] ArenaSlab* slab ) noexcept
        {
#if DVD_FRAME_ARENA_ASAN
            ASAN_UNPOISON_MEMORY_REGION( Payload( slab ), slab->_capacity );
#endif
        }
        std::atomic<U64> g_slabReleases{ 0u };
        std::atomic<U64> g_slabLiveBytes{ 0u };

        /// The only place the arenas touch the heap
        class SlabSource
        {
        public:
            [[nodiscard]] static ArenaSlab* Allocate( const size_t payloadBytes, const bool oversize ) noexcept
            {
                const size_t rounded = AlignUp( payloadBytes, FA::SLAB_ALIGNMENT );
                const size_t totalBytes = sizeof( ArenaSlab ) + rounded;

                void* mem = nullptr;
                {
                    Memory::ScopedHeapSeam seam( AllocationOrigin::FRAME_ARENA_SLAB, totalBytes );
                    mem = ::operator new( totalBytes, std::align_val_t{ FA::SLAB_ALIGNMENT }, std::nothrow );
                }

                if ( mem == nullptr ) [[unlikely]]
                {
                    DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: out of memory" );
                }

                ArenaSlab* slab = ::new ( mem ) ArenaSlab{};
                slab->_capacity = rounded;
                slab->_flags = oversize ? SLAB_FLAG_OVERSIZE : 0u;
                slab->_usedEnd = Payload( slab );

                if constexpr ( ASAN_ACTIVE )
                {
                    PoisonPayload( slab );
                }

                g_slabAllocations.fetch_add( 1u, std::memory_order_relaxed );
                g_slabLiveBytes.fetch_add( totalBytes, std::memory_order_relaxed );
                return slab;
            }

            static void Release( ArenaSlab* slab ) noexcept
            {
                if ( slab == nullptr )
                {
                    return;
                }
                const size_t totalBytes = sizeof( ArenaSlab ) + slab->_capacity;
                if constexpr ( ASAN_ACTIVE )
                {
                    UnpoisonPayload( slab );
                }
                g_slabReleases.fetch_add( 1u, std::memory_order_relaxed );
                g_slabLiveBytes.fetch_sub( totalBytes, std::memory_order_relaxed );
                ::operator delete( slab, std::align_val_t{ FA::SLAB_ALIGNMENT } );
            }
        };

        [[nodiscard]] bool IsTouched( const ArenaSlab* slab, const U64 resetCount ) noexcept
        {
            return slab->_lastUsedReset <= resetCount && resetCount - slab->_lastUsedReset <= FA::SHRINK_INTERVAL_RESETS;
        }

        /// Unlink-before-release shrink shared by both arena types. Returns the number of bytes of payload released.
        size_t ShrinkChain( ArenaSlab*& head, const U64 resetCount, const size_t windowPeak, const size_t initialBytes ) noexcept
        {
            if ( head == nullptr )
            {
                return 0u;
            }

            Memory::ScopedAllowHeapAllocation allowRelease( AllowReason::FRAME_ARENA_SHRINK );

            size_t kept = 0u;
            for ( const ArenaSlab* slab = head; slab != nullptr; slab = slab->_next )
            {
                if ( slab == head || IsTouched( slab, resetCount ) )
                {
                    kept += slab->_capacity;
                }
            }

            const size_t target = std::max( initialBytes, to_size( ( static_cast<U64>( windowPeak ) * FA::SHRINK_HEADROOM_PERCENT ) / 100u ) );

            const ArenaSlab* const originalHead = head;
            size_t released = 0u;
            ArenaSlab** link = &head;
            while ( *link != nullptr )
            {
                ArenaSlab* slab = *link;
                ArenaSlab* next = slab->_next;

                bool retain = slab == originalHead || IsTouched( slab, resetCount );
                if ( !retain && kept <= target && slab->_capacity <= target - kept )
                {
                    retain = true;
                    kept += slab->_capacity;
                }

                if ( retain )
                {
                    link = &slab->_next;
                }
                else
                {
                    *link = next;
                    slab->_next = nullptr;
                    released += slab->_capacity;
                    SlabSource::Release( slab );
                }
            }
            return released;
        }

        /// Picks the smallest eligible retained slab after `current` and relinks it directly after `current`.
        [[nodiscard]] ArenaSlab* ReuseRetainedSlab( ArenaSlab* current, const size_t need, const bool oversizeRequest ) noexcept
        {
            ArenaSlab* best = nullptr;
            ArenaSlab* bestPrev = nullptr;
            for ( ArenaSlab* prev = current; prev->_next != nullptr; prev = prev->_next )
            {
                ArenaSlab* candidate = prev->_next;
                const bool candidateOversize = ( candidate->_flags & SLAB_FLAG_OVERSIZE ) != 0u;
                if ( candidateOversize == oversizeRequest && candidate->_capacity >= need &&
                     ( best == nullptr || candidate->_capacity < best->_capacity ) )
                {
                    best = candidate;
                    bestPrev = prev;
                }
            }

            if ( best != nullptr && bestPrev != current )
            {
                bestPrev->_next = best->_next;
                best->_next = current->_next;
                current->_next = best;
            }
            return best;
        }

        [[nodiscard]] ArenaSlab* SpliceNewSlab( ArenaSlab* current, const size_t need, const bool oversizeRequest, size_t& lastOrdinaryCapacity ) noexcept
        {
            ArenaSlab* slab = nullptr;
            if ( oversizeRequest )
            {
                slab = SlabSource::Allocate( AlignUp( need, FA::OVERSIZE_ROUNDING_BYTES ), true );
            }
            else
            {
                const size_t doubled = std::clamp( lastOrdinaryCapacity * 2u, FA::SLAB_MIN_BYTES, FA::SLAB_MAX_GROWTH_BYTES );
                slab = SlabSource::Allocate( std::max( need, doubled ), false );
                lastOrdinaryCapacity = slab->_capacity;
            }
            slab->_next = current->_next;
            current->_next = slab;
            return slab;
        }

        [[nodiscard]] size_t ChainCapacity( const ArenaSlab* head ) noexcept
        {
            size_t total = 0u;
            for ( ; head != nullptr; head = head->_next )
            {
                total += head->_capacity;
            }
            return total;
        }
    } // namespace

    namespace detail
    {
        SlabSourceCounters GetSlabSourceCounters() noexcept
        {
            return SlabSourceCounters{ g_slabAllocations.load( std::memory_order_relaxed ),
                                       g_slabReleases.load( std::memory_order_relaxed ),
                                       g_slabLiveBytes.load( std::memory_order_relaxed ) };
        }

        void RejectAllocationSize( [[maybe_unused]] const size_t bytes ) noexcept
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: allocation exceeds MAX_SINGLE_ALLOCATION_BYTES" );
        }

        void RejectArrayCount( [[maybe_unused]] const size_t count, [[maybe_unused]] const size_t elementSize ) noexcept
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: typed array allocation count is out of range" );
        }

        void UnpoisonRange( [[maybe_unused]] const void* begin, [[maybe_unused]] const size_t bytes ) noexcept
        {
#if DVD_FRAME_ARENA_ASAN
            ASAN_UNPOISON_MEMORY_REGION( begin, bytes );
#endif
        }

        void PoisonRange( Byte* begin, const Byte* end ) noexcept
        {
            if ( begin == nullptr || begin >= end )
            {
                return;
            }

            if constexpr ( FA::POISON_ON_RESET || ASAN_ACTIVE )
            {
                const size_t bytes = to_size( end - begin );
                UnpoisonRange( begin, bytes );
                if constexpr ( FA::POISON_ON_RESET )
                {
                    std::memset( begin, 0xDD, bytes );
                }
#if DVD_FRAME_ARENA_ASAN
                ASAN_POISON_MEMORY_REGION( begin, bytes );
#endif
            }
        }

        void CheckOwnerThread( const std::thread::id& owner ) noexcept
        {
            if constexpr ( FA::CHECK_OWNER_THREAD )
            {
                DIVIDE_ASSERT( owner == std::this_thread::get_id(), "LinearArena used from a thread other than its owner" );
            }
            else
            {
                DIVIDE_UNUSED( owner );
            }
        }

        void CheckAlignment( const size_t alignment ) noexcept
        {
            if constexpr ( FA::DEBUG_CHECKS )
            {
                DIVIDE_ASSERT( IsPowerOfTwo( alignment ), "FrameArena: alignment must be a non-zero power of two" );
            }
            else
            {
                DIVIDE_UNUSED( alignment );
            }
        }
    } // namespace detail

    // ---------------------------------------------------------------------------------------------
    // LinearArena
    // ---------------------------------------------------------------------------------------------

    LinearArena::LinearArena( const size_t initialBytes ) noexcept
        : _owner( std::this_thread::get_id() )
    {
        if ( initialBytes > FA::SLAB_MAX_GROWTH_BYTES )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: initial size exceeds SLAB_MAX_GROWTH_BYTES" );
        }
        _initialBytes = AlignUp( std::max( initialBytes, FA::SLAB_MIN_BYTES ), FA::SLAB_ALIGNMENT );
    }

    LinearArena::~LinearArena()
    {
        releaseMemory();
    }

    size_t LinearArena::PositionOf( const ArenaSlab* slab, const Byte* top ) noexcept
    {
        if ( slab == nullptr )
        {
            return 0u;
        }
        return slab->_baseOffset + to_size( top - reinterpret_cast<const Byte*>( slab + 1 ) );
    }

    size_t LinearArena::usedBytes() const noexcept
    {
        return position();
    }

    bool LinearArena::owns( const void* ptr ) const noexcept
    {
        const auto address = reinterpret_cast<uintptr_t>( ptr );
        for ( ArenaSlab* slab = _head; slab != nullptr; slab = slab->_next )
        {
            const auto begin = reinterpret_cast<uintptr_t>( Payload( slab ) );
            if ( address >= begin && address < begin + slab->_capacity )
            {
                return true;
            }
        }
        return false;
    }

    bool LinearArena::isLive( const void* ptr ) const noexcept
    {
        const auto address = reinterpret_cast<uintptr_t>( ptr );
        for ( ArenaSlab* slab = _head; slab != nullptr; slab = slab->_next )
        {
            const auto begin = reinterpret_cast<uintptr_t>( Payload( slab ) );
            const auto end = reinterpret_cast<uintptr_t>( slab == _current ? _top : slab->_usedEnd );
            if ( address >= begin && address < end )
            {
                return true;
            }
            if ( slab == _current )
            {
                break;
            }
        }
        return false;
    }

    bool LinearArena::isValid( const ArenaMarker& marker ) const noexcept
    {
        if ( marker._generation != _generation )
        {
            return false;
        }
        if ( marker._slab == nullptr )
        {
            return marker._top == nullptr;
        }
        for ( ArenaSlab* slab = _head; slab != nullptr; slab = slab->_next )
        {
            if ( slab == marker._slab )
            {
                const auto low = reinterpret_cast<uintptr_t>( Payload( slab ) );
                const auto high = reinterpret_cast<uintptr_t>( slab == _current ? _top : slab->_usedEnd );
                const auto top = reinterpret_cast<uintptr_t>( marker._top );
                return top >= low && top <= high;
            }
            if ( slab == _current )
            {
                break;
            }
        }
        return false;
    }

    void LinearArena::updatePeak() noexcept
    {
        _windowPeak = std::max( _windowPeak, position() );
    }

    void LinearArena::enterSlab( ArenaSlab* slab ) noexcept
    {
        _current = slab;
        _top = Payload( slab );
        _end = _top + slab->_capacity;
    }

    void LinearArena::ensureCapacity( const size_t need ) noexcept
    {
        if ( _current == nullptr )
        {
            ArenaSlab* head = SlabSource::Allocate( _initialBytes, false );
            head->_baseOffset = 0u;
            head->_lastUsedReset = _resetCount;
            _head = head;
            _lastSlabCapacity = head->_capacity;
            _totalCapacity += head->_capacity;
            ++_growthEvents;
            enterSlab( head );
            if ( need <= head->_capacity )
            {
                return;
            }
        }

        _current->_usedEnd = _top;
        updatePeak();

        const bool oversizeRequest = need > FA::SLAB_MAX_GROWTH_BYTES;
        ArenaSlab* next = ReuseRetainedSlab( _current, need, oversizeRequest );
        if ( next == nullptr )
        {
            next = SpliceNewSlab( _current, need, oversizeRequest, _lastSlabCapacity );
            _totalCapacity += next->_capacity;
            if ( oversizeRequest )
            {
                ++_oversizeEvents;
            }
            else
            {
                ++_growthEvents;
            }
        }

        next->_baseOffset = _current->_baseOffset + _current->_capacity;
        next->_lastUsedReset = _resetCount;
        next->_usedEnd = Payload( next );
        enterSlab( next );
    }

    void* LinearArena::allocateSlow( const size_t bytes, const size_t alignment ) noexcept
    {
        if ( alignment > FA::MAX_SINGLE_ALLOCATION_BYTES ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: alignment exceeds MAX_SINGLE_ALLOCATION_BYTES" );
        }

        const size_t need = alignment <= FA::SLAB_ALIGNMENT ? bytes : bytes + alignment - FA::SLAB_ALIGNMENT;
        ensureCapacity( need );

        void* result = tryAllocate( bytes, alignment );
        if ( result == nullptr ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: slab entry failed to satisfy request" );
        }
        return result;
    }

    void LinearArena::poisonLive() noexcept
    {
        if ( _current == nullptr )
        {
            return;
        }
        for ( ArenaSlab* slab = _head; slab != _current; slab = slab->_next )
        {
            detail::PoisonRange( Payload( slab ), slab->_usedEnd );
        }
        detail::PoisonRange( Payload( _current ), _top );
    }

    void LinearArena::rewind( const ArenaMarker& marker ) noexcept
    {
        if constexpr ( FA::CHECK_OWNER_THREAD )
        {
            detail::CheckOwnerThread( _owner );
        }
        if constexpr ( FA::DEBUG_CHECKS )
        {
            DIVIDE_ASSERT( marker._generation == _generation, "LinearArena::rewind: marker is from a previous generation" );
            DIVIDE_ASSERT( isValid( marker ), "LinearArena::rewind: invalid or non-LIFO marker" );
        }

        ArenaPosition target{ marker._slab, marker._top };
        if ( PositionOf( _pin._slab, _pin._top ) > PositionOf( target._slab, target._top ) )
        {
            target = _pin;
            ++_pinClamps;
        }

        if ( _current == nullptr )
        {
            return;
        }

        updatePeak();
        ArenaSlab* const oldCurrent = _current;
        Byte* const oldTop = _top;

        if ( target._slab == nullptr )
        {
            poisonLive();
            enterSlab( _head );
        }
        else if ( target._slab == oldCurrent )
        {
            detail::PoisonRange( target._top, oldTop );
            _top = target._top;
        }
        else
        {
            detail::PoisonRange( target._top, target._slab->_usedEnd );
            for ( ArenaSlab* slab = target._slab->_next; slab != oldCurrent; slab = slab->_next )
            {
                detail::PoisonRange( Payload( slab ), slab->_usedEnd );
            }
            detail::PoisonRange( Payload( oldCurrent ), oldTop );
            _current = target._slab;
            _top = target._top;
            _end = Payload( _current ) + _current->_capacity;
        }
    }

    void LinearArena::pinIfAdvanced( const size_t entryPosition ) noexcept
    {
        const size_t now = position();
        if ( now > entryPosition && now > PositionOf( _pin._slab, _pin._top ) )
        {
            _pin = ArenaPosition{ _current, _top };
        }
    }

    void LinearArena::reset( const U64 newFrameGeneration ) noexcept
    {
        if constexpr ( FA::DEBUG_CHECKS )
        {
            DIVIDE_ASSERT( !_managedByFrameSystem, "Thread frame arenas are reset by the frame system only" );
        }
        resetInternal( newFrameGeneration );
    }

    void LinearArena::resetInternal( const U64 newFrameGeneration ) noexcept
    {
        if constexpr ( FA::CHECK_OWNER_THREAD )
        {
            detail::CheckOwnerThread( _owner );
        }
        if constexpr ( FA::DEBUG_CHECKS )
        {
            DIVIDE_ASSERT( _scopedDepth == 0u, "LinearArena::reset with live ScopedArenaMarker" );
        }

        if ( _current != nullptr )
        {
            if constexpr ( FA::POISON_ON_RESET )
            {
                poisonLive();
            }
            else if constexpr ( ASAN_ACTIVE )
            {
                poisonLive();
            }
            updatePeak();
        }

        ++_resetCount;
        if ( _resetCount % FA::SHRINK_INTERVAL_RESETS == 0u )
        {
            shrink();
        }

        if ( _head != nullptr )
        {
            enterSlab( _head );
        }
        else
        {
            _current = nullptr;
            _top = nullptr;
            _end = nullptr;
        }
        _generation = newFrameGeneration;
        _pin = ArenaPosition{};
    }

    void LinearArena::shrink() noexcept
    {
        const size_t released = ShrinkChain( _head, _resetCount, _windowPeak, _initialBytes );
        if ( released != 0u )
        {
            _totalCapacity -= released;
            _lastSlabCapacity = _head != nullptr ? _head->_capacity : 0u;
        }
        _windowPeak = 0u;
    }

    void LinearArena::releaseMemory() noexcept
    {
        ArenaSlab* slab = _head;
        while ( slab != nullptr )
        {
            ArenaSlab* next = slab->_next;
            slab->_next = nullptr;
            SlabSource::Release( slab );
            slab = next;
        }
        _head = nullptr;
        _current = nullptr;
        _top = nullptr;
        _end = nullptr;
        _totalCapacity = 0u;
        _lastSlabCapacity = 0u;
        _windowPeak = 0u;
        _pin = ArenaPosition{};
    }

    U32 LinearArena::beginScope() noexcept
    {
        if constexpr ( FA::CHECK_OWNER_THREAD )
        {
            detail::CheckOwnerThread( _owner );
        }
        return _scopedDepth++;
    }

    void LinearArena::endScope( const U32 depthIndex, const ArenaMarker& marker ) noexcept
    {
        if constexpr ( FA::DEBUG_CHECKS )
        {
            detail::CheckOwnerThread( _owner );
            DIVIDE_ASSERT( isInnermostScope( depthIndex ), "ScopedArenaMarker destroyed out of LIFO order" );
        }
        DIVIDE_UNUSED( depthIndex );
        rewind( marker );
        --_scopedDepth;
    }

    LinearArena::TailReservation LinearArena::reserveTail( const size_t minBytes, const size_t windowBytes ) noexcept
    {
        if constexpr ( FA::CHECK_OWNER_THREAD )
        {
            detail::CheckOwnerThread( _owner );
        }
        if ( to_size( _end - _top ) < minBytes )
        {
            ensureCapacity( minBytes );
        }
        const size_t take = std::min( to_size( _end - _top ), windowBytes );
        TailReservation reservation{ _top, _top + take, _current };
        _top = reservation._end;
        if constexpr ( ASAN_ACTIVE )
        {
            detail::UnpoisonRange( reservation._begin, take );
        }
        return reservation;
    }

    void LinearArena::commitTail( const TailReservation& reservation, const size_t usedBytes ) noexcept
    {
        Byte* const newTop = reservation._begin + usedBytes;
        detail::PoisonRange( newTop, reservation._end );
        if ( _current == reservation._slab && _top == reservation._end &&
             PositionOf( _current, newTop ) >= PositionOf( _pin._slab, _pin._top ) )
        {
            _top = newTop;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // ConcurrentLinearArena
    // ---------------------------------------------------------------------------------------------

    ConcurrentLinearArena::~ConcurrentLinearArena()
    {
        releaseMemory();
    }

    AdmissionResult ConcurrentLinearArena::tryAdmit( const U64 requestSerial ) noexcept
    {
        U32 state = _allocationState.load( std::memory_order_relaxed );
        do
        {
            if ( ( state & CLOSED_BIT ) != 0u )
            {
                return AdmissionResult::CLOSED;
            }
            if ( ( state & ACTIVE_MASK ) == ACTIVE_MASK )
            {
                return AdmissionResult::SATURATED;
            }
        }
        while ( !_allocationState.compare_exchange_weak( state, state + 1u, std::memory_order_acquire, std::memory_order_relaxed ) );

        if ( _resetSerial.load( std::memory_order_acquire ) != requestSerial )
        {
            releaseAdmission();
            return AdmissionResult::STALE_SERIAL;
        }
        return AdmissionResult::ADMITTED;
    }

    void ConcurrentLinearArena::releaseAdmission() noexcept
    {
        _allocationState.fetch_sub( 1u, std::memory_order_release );
    }

    void ConcurrentLinearArena::closeAndDrain() noexcept
    {
        _allocationState.fetch_or( CLOSED_BIT, std::memory_order_acq_rel );
        while ( ( _allocationState.load( std::memory_order_acquire ) & ACTIVE_MASK ) != 0u )
        {
            std::this_thread::yield();
        }
    }

    void ConcurrentLinearArena::openAdmission() noexcept
    {
        _allocationState.store( 0u, std::memory_order_release );
    }

    bool ConcurrentLinearArena::isOpen() const noexcept
    {
        return ( _allocationState.load( std::memory_order_acquire ) & CLOSED_BIT ) == 0u;
    }

    bool ConcurrentLinearArena::owns( const void* ptr ) const noexcept
    {
        const auto address = reinterpret_cast<uintptr_t>( ptr );
        LockGuard<Mutex> lock( const_cast<Mutex&>( _growthMutex ) );
        for ( ArenaSlab* slab = _head; slab != nullptr; slab = slab->_next )
        {
            const auto begin = reinterpret_cast<uintptr_t>( Payload( slab ) );
            if ( address >= begin && address < begin + slab->_capacity )
            {
                return true;
            }
        }
        return false;
    }

    void* ConcurrentLinearArena::allocate( size_t bytes, const size_t alignment ) noexcept
    {
        if ( bytes == 0u )
        {
            bytes = 1u;
        }
        if ( bytes > FA::MAX_SINGLE_ALLOCATION_BYTES ) [[unlikely]]
        {
            detail::RejectAllocationSize( bytes );
        }
        if ( alignment > FA::MAX_SINGLE_ALLOCATION_BYTES ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameRingArena: alignment exceeds MAX_SINGLE_ALLOCATION_BYTES" );
        }
        if constexpr ( FA::DEBUG_CHECKS )
        {
            detail::CheckAlignment( alignment );
        }

        const U64 requestSerial = _resetSerial.load( std::memory_order_acquire );
        if ( tryAdmit( requestSerial ) != AdmissionResult::ADMITTED ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameRingArena: allocation attempted while the slot is closed or was reset" );
        }

        void* result = allocateAdmitted( bytes, alignment );
        releaseAdmission();
        return result;
    }

    void* ConcurrentLinearArena::allocateAdmitted( const size_t bytes, const size_t alignment ) noexcept
    {
        for ( ;; )
        {
            ArenaSlab* slab = _current.load( std::memory_order_acquire );
            if ( slab != nullptr )
            {
                if ( void* result = tryFast( slab, bytes, alignment ) )
                {
                    return result;
                }
            }
            if ( void* result = allocateSlow( slab, bytes, alignment ) )
            {
                return result;
            }
        }
    }

    void* ConcurrentLinearArena::tryFast( ArenaSlab* slab, const size_t bytes, const size_t alignment ) noexcept
    {
        const size_t effectiveAlign = ASAN_ACTIVE ? std::max( alignment, size_t{ 8u } ) : alignment;
        Byte* const base = Payload( slab );
        const auto baseAddress = reinterpret_cast<uintptr_t>( base );

        size_t old = slab->_ringTop.load( std::memory_order_relaxed );
        for ( ;; )
        {
            const size_t padding = ( effectiveAlign - ( ( baseAddress + old ) & ( effectiveAlign - 1u ) ) ) & ( effectiveAlign - 1u );
            const size_t start = old + padding;
            size_t end = start + bytes;
            if constexpr ( ASAN_ACTIVE )
            {
                end = AlignUp( end, 8u );
            }
            if ( end > slab->_capacity )
            {
                return nullptr;
            }
            if ( slab->_ringTop.compare_exchange_weak( old, end, std::memory_order_relaxed, std::memory_order_relaxed ) )
            {
                Byte* const result = base + start;
                if constexpr ( ASAN_ACTIVE )
                {
                    detail::UnpoisonRange( result, end - start );
                }
                if constexpr ( FA::FILL_ON_ALLOCATE )
                {
                    std::memset( result, 0xCD, bytes );
                }
                return result;
            }
        }
    }

    void* ConcurrentLinearArena::allocateSlow( ArenaSlab* observed, const size_t bytes, const size_t alignment ) noexcept
    {
        const size_t effectiveAlign = ASAN_ACTIVE ? std::max( alignment, size_t{ 8u } ) : alignment;
        const size_t alignedBytes = ASAN_ACTIVE ? AlignUp( bytes, 8u ) : bytes;
        const size_t need = alignedBytes + ( effectiveAlign > FA::SLAB_ALIGNMENT ? effectiveAlign - FA::SLAB_ALIGNMENT : 0u );

        LockGuard<Mutex> lock( _growthMutex );
        if ( _current.load( std::memory_order_relaxed ) != observed )
        {
            return nullptr;
        }

        // Stamp and reserve before publishing so a racing small allocation cannot take the new slab's bytes
        const auto publish = [&]( ArenaSlab* slab ) -> void*
        {
            Byte* const base = Payload( slab );
            const auto baseAddress = reinterpret_cast<uintptr_t>( base );
            const size_t start = ( effectiveAlign - ( baseAddress & ( effectiveAlign - 1u ) ) ) & ( effectiveAlign - 1u );
            const size_t end = start + alignedBytes;
            slab->_lastUsedReset = _resetCount;
            slab->_ringTop.store( end, std::memory_order_relaxed );
            _current.store( slab, std::memory_order_release );

            Byte* const result = base + start;
            if constexpr ( ASAN_ACTIVE )
            {
                detail::UnpoisonRange( result, end - start );
            }
            if constexpr ( FA::FILL_ON_ALLOCATE )
            {
                std::memset( result, 0xCD, bytes );
            }
            return result;
        };

        ArenaSlab* current = observed;
        if ( current == nullptr )
        {
            ArenaSlab* head = SlabSource::Allocate( std::max( _initialBytes, FA::SLAB_MIN_BYTES ), false );
            head->_lastUsedReset = _resetCount;
            _head = head;
            _lastSlabCapacity = head->_capacity;
            _totalCapacity.fetch_add( head->_capacity, std::memory_order_relaxed );
            _growthEvents.fetch_add( 1u, std::memory_order_relaxed );
            if ( need <= head->_capacity )
            {
                return publish( head );
            }
            current = head;
        }

        const bool oversizeRequest = need > FA::SLAB_MAX_GROWTH_BYTES;
        ArenaSlab* next = ReuseRetainedSlab( current, need, oversizeRequest );
        if ( next == nullptr )
        {
            next = SpliceNewSlab( current, need, oversizeRequest, _lastSlabCapacity );
            _totalCapacity.fetch_add( next->_capacity, std::memory_order_relaxed );
            ( oversizeRequest ? _oversizeEvents : _growthEvents ).fetch_add( 1u, std::memory_order_relaxed );
        }
        return publish( next );
    }

    void ConcurrentLinearArena::reset( const U64 newGeneration ) noexcept
    {
        if constexpr ( FA::DEBUG_CHECKS )
        {
            const U32 state = _allocationState.load( std::memory_order_acquire );
            DIVIDE_ASSERT( ( state & CLOSED_BIT ) != 0u && ( state & ACTIVE_MASK ) == 0u, "ConcurrentLinearArena::reset requires a closed and drained gate" );
        }

        LockGuard<Mutex> lock( _growthMutex );

        size_t totalUsed = 0u;
        for ( ArenaSlab* slab = _head; slab != nullptr; slab = slab->_next )
        {
            const size_t used = slab->_ringTop.load( std::memory_order_relaxed );
            totalUsed += used;
            if constexpr ( FA::POISON_ON_RESET || ASAN_ACTIVE )
            {
                Byte* const begin = Payload( slab );
                detail::PoisonRange( begin, begin + used );
            }
            slab->_ringTop.store( 0u, std::memory_order_relaxed );
        }

        _windowPeak = std::max( _windowPeak, totalUsed );
        _usedAtLastReset.store( totalUsed, std::memory_order_relaxed );
        ++_resetCount;
        if ( _resetCount % FA::SHRINK_INTERVAL_RESETS == 0u )
        {
            shrink();
        }

        _current.store( _head, std::memory_order_relaxed );
        _generation.store( newGeneration, std::memory_order_relaxed );

        const U64 serial = _resetSerial.load( std::memory_order_relaxed );
        if ( serial == U64_MAX ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameRingArena: reset serial exhausted" );
        }
        _resetSerial.store( serial + 1u, std::memory_order_release );
    }

    void ConcurrentLinearArena::shrink() noexcept
    {
        const size_t released = ShrinkChain( _head, _resetCount, _windowPeak, std::max( _initialBytes, FA::SLAB_MIN_BYTES ) );
        if ( released != 0u )
        {
            _totalCapacity.store( ChainCapacity( _head ), std::memory_order_relaxed );
            _lastSlabCapacity = _head != nullptr ? _head->_capacity : 0u;
        }
        _windowPeak = 0u;
    }

    void ConcurrentLinearArena::releaseMemory() noexcept
    {
        LockGuard<Mutex> lock( _growthMutex );
        ArenaSlab* slab = _head;
        while ( slab != nullptr )
        {
            ArenaSlab* next = slab->_next;
            slab->_next = nullptr;
            SlabSource::Release( slab );
            slab = next;
        }
        _head = nullptr;
        _current.store( nullptr, std::memory_order_relaxed );
        _totalCapacity.store( 0u, std::memory_order_relaxed );
        _lastSlabCapacity = 0u;
        _windowPeak = 0u;
    }

    ScopedArenaMarker::ScopedArenaMarker() noexcept
        : ScopedArenaMarker( ThreadFrameArena() )
    {
    }
} // namespace Divide::Memory
