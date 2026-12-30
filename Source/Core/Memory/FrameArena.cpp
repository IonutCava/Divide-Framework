// Copyright (c) 2026 DIVIDE-Studio

#include "Core/Memory/Headers/AllocationTracker.h"
#include "Core/Memory/Headers/FrameArena.h"
#include "Core/Memory/Headers/FrameFormat.h"
#include "Core/Headers/Console.h"
#include "Platform/Headers/PlatformRuntime.h"

#include <array>
#include <utility>
#include <vector>
#include "Utility/Headers/Localization.h"

namespace Divide::Memory
{
    namespace FA = Config::FrameArena;

    namespace
    {
#if DVD_ALLOCATION_TRACKING
        constexpr U64 WARMUP_GROWTH_EVENTS = 16u;
        constexpr U8  WARN_GROWTH = 1u << 0u;
        constexpr U8  WARN_OVERSIZE = 1u << 1u;
        constexpr U8  WARN_SOFT_LIMIT = 1u << 2u;
        constexpr U8  WARN_STALE = 1u << 3u;
#endif
        constexpr size_t OVERFLOW_SLOT = FA::MAX_TELEMETRY_SLOTS;

        enum class ResetPolicy : U8
        {
            EXPLICIT = 0u,
            WORK_UNIT
        };

        struct TelemetrySlot
        {
            std::atomic<bool>   _claimed{ false };
            std::atomic<bool>   _isMain{ false };
            std::atomic<size_t> _capacity{ 0u };
            std::atomic<size_t> _usedLastReset{ 0u };
            std::atomic<size_t> _peak{ 0u };
            std::atomic<U64>    _growth{ 0u };
            std::atomic<U64>    _oversize{ 0u };
            std::atomic<U64>    _pinClamps{ 0u };
            std::atomic<U64>    _lastResetEpoch{ 0u };
#if DVD_ALLOCATION_TRACKING
            std::atomic<U8>     _loggedBits{ 0u };
#endif
        };

        constinit std::array<TelemetrySlot, FA::MAX_TELEMETRY_SLOTS> g_slots{};
        constinit std::atomic<U32> g_threadCount{ 0u };
        constinit std::atomic<U64> g_retiredGrowth{ 0u };
        constinit std::atomic<U64> g_retiredOversize{ 0u };
        constinit std::atomic<U64> g_retiredPinClamps{ 0u };
        constinit std::atomic<U64> g_frameEpoch{ 1u };

        struct ThreadArenaState
        {
            explicit ThreadArenaState( const ResetPolicy policy, const size_t initialBytes ) noexcept
                : _arena( initialBytes )
                , _policy( policy )
            {
            }

            LinearArena _arena;
            ResetPolicy _policy;
            U32         _unitDepth{ 0u };
            U64         _highestEntryEpoch{ 0u };
            U64         _unitEpoch{ 0u };
            size_t      _slot{ 0u };
            size_t      _peakSeen{ 0u };
            size_t      _publishedCapacity{ 0u };
            U64         _publishedGrowth{ 0u };
            U64         _publishedOversize{ 0u };
            U64         _publishedPinClamps{ 0u };

            /// Threads that did not get a fixed slot publish here; linked into g_overflowHead under g_overflowMutex
            TelemetrySlot    _overflowTelemetry;
            TelemetrySlot*   _telemetry{ nullptr };
            ThreadArenaState* _overflowPrev{ nullptr };
            ThreadArenaState* _overflowNext{ nullptr };
        };

        constinit Mutex g_overflowMutex;
        constinit ThreadArenaState* g_overflowHead = nullptr;
        constinit std::atomic<U32> g_overflowCount{ 0u };

        constinit thread_local ThreadArenaState* t_state = nullptr;
        constinit thread_local bool t_destroyed = false;
    } // namespace

    namespace detail
    {
        /// Single friend point to the arena attorneys
        struct FrameArenaInternal
        {
            static void SetManaged( LinearArena& arena ) noexcept { Attorney::LinearArenaFrameSystem::SetManaged( arena ); }
            static void Reset( LinearArena& arena, const U64 generation ) noexcept { Attorney::LinearArenaFrameSystem::Reset( arena, generation ); }
            [[nodiscard]] static size_t Position( const LinearArena& arena ) noexcept { return Attorney::LinearArenaFrameSystem::Position( arena ); }
            static void PinIfAdvanced( LinearArena& arena, const size_t pos ) noexcept { Attorney::LinearArenaFrameSystem::PinIfAdvanced( arena, pos ); }
            [[nodiscard]] static U64 Growth( const LinearArena& arena ) noexcept { return Attorney::LinearArenaFrameSystem::GrowthEvents( arena ); }
            [[nodiscard]] static U64 Oversize( const LinearArena& arena ) noexcept { return Attorney::LinearArenaFrameSystem::OversizeEvents( arena ); }
            [[nodiscard]] static U64 PinClamps( const LinearArena& arena ) noexcept { return Attorney::LinearArenaFrameSystem::PinClamps( arena ); }
            [[nodiscard]] static U32 ScopedDepth( const LinearArena& arena ) noexcept { return Attorney::LinearArenaFrameSystem::ScopedDepth( arena ); }

            using TailReservation = Attorney::LinearArenaFrameFormat::TailReservation;
            [[nodiscard]] static TailReservation ReserveTail( LinearArena& arena, const size_t minBytes, const size_t windowBytes ) noexcept
            {
                return Attorney::LinearArenaFrameFormat::ReserveTail( arena, minBytes, windowBytes );
            }
            static void CommitTail( LinearArena& arena, const TailReservation& res, const size_t usedBytes ) noexcept
            {
                Attorney::LinearArenaFrameFormat::CommitTail( arena, res, usedBytes );
            }
        };
    } // namespace detail

    using Internal = detail::FrameArenaInternal;

    namespace
    {
        [[nodiscard]] size_t ClaimSlot() noexcept
        {
            for ( size_t i = 0u; i < FA::MAX_TELEMETRY_SLOTS; ++i )
            {
                bool expected = false;
                if ( g_slots[i]._claimed.compare_exchange_strong( expected, true, std::memory_order_acq_rel ) )
                {
                    return i;
                }
            }
            return OVERFLOW_SLOT;
        }

        void Publish( ThreadArenaState& state, const U64 epoch ) noexcept
        {
            TelemetrySlot& slot = *state._telemetry;
            const size_t capacity = state._arena.capacityBytes();
            const U64 growth = Internal::Growth( state._arena );
            const U64 oversize = Internal::Oversize( state._arena );
            const U64 pins = Internal::PinClamps( state._arena );

            slot._capacity.fetch_add( capacity - state._publishedCapacity, std::memory_order_relaxed );
            slot._growth.fetch_add( growth - state._publishedGrowth, std::memory_order_relaxed );
            slot._oversize.fetch_add( oversize - state._publishedOversize, std::memory_order_relaxed );
            slot._pinClamps.fetch_add( pins - state._publishedPinClamps, std::memory_order_relaxed );
            state._publishedCapacity = capacity;
            state._publishedGrowth = growth;
            state._publishedOversize = oversize;
            state._publishedPinClamps = pins;

            slot._peak.store( state._peakSeen, std::memory_order_relaxed );
            slot._lastResetEpoch.store( epoch, std::memory_order_relaxed );
        }

        void ResetThread( ThreadArenaState& state, const U64 epoch ) noexcept
        {
            const size_t used = Internal::Position( state._arena );
            // Rewinds and shrink-boundary resets can leave the cursor below what was reached this window
            state._peakSeen = std::max( { state._peakSeen, used, state._arena.peakBytes() } );
            Internal::Reset( state._arena, epoch );
            state._telemetry->_usedLastReset.store( used, std::memory_order_relaxed );
            Publish( state, epoch );
        }

        void Unpublish( ThreadArenaState& state ) noexcept
        {
            // Retire the arena's final counters (not just the last published ones) so late events are counted once
            const U64 growth = Internal::Growth( state._arena );
            const U64 oversize = Internal::Oversize( state._arena );
            const U64 pins = Internal::PinClamps( state._arena );
            TelemetrySlot& slot = *state._telemetry;

            if ( state._slot == OVERFLOW_SLOT )
            {
                LockGuard<Mutex> lock( g_overflowMutex );
                if ( state._overflowPrev != nullptr )
                {
                    state._overflowPrev->_overflowNext = state._overflowNext;
                }
                else
                {
                    g_overflowHead = state._overflowNext;
                }
                if ( state._overflowNext != nullptr )
                {
                    state._overflowNext->_overflowPrev = state._overflowPrev;
                }
                state._overflowPrev = nullptr;
                state._overflowNext = nullptr;
                g_overflowCount.fetch_sub( 1u, std::memory_order_relaxed );
                g_retiredGrowth.fetch_add( growth, std::memory_order_relaxed );
                g_retiredOversize.fetch_add( oversize, std::memory_order_relaxed );
                g_retiredPinClamps.fetch_add( pins, std::memory_order_relaxed );
            }
            else
            {
                slot._capacity.fetch_sub( state._publishedCapacity, std::memory_order_relaxed );
                g_retiredGrowth.fetch_add( growth, std::memory_order_relaxed );
                g_retiredOversize.fetch_add( oversize, std::memory_order_relaxed );
                g_retiredPinClamps.fetch_add( pins, std::memory_order_relaxed );
                slot._growth.store( 0u, std::memory_order_relaxed );
                slot._oversize.store( 0u, std::memory_order_relaxed );
                slot._pinClamps.store( 0u, std::memory_order_relaxed );
                slot._usedLastReset.store( 0u, std::memory_order_relaxed );
                slot._peak.store( 0u, std::memory_order_relaxed );
                slot._lastResetEpoch.store( 0u, std::memory_order_relaxed );
#if DVD_ALLOCATION_TRACKING
                slot._loggedBits.store( 0u, std::memory_order_relaxed );
#endif
                slot._isMain.store( false, std::memory_order_relaxed );
                slot._claimed.store( false, std::memory_order_release );
            }
            state._publishedCapacity = 0u;
            g_threadCount.fetch_sub( 1u, std::memory_order_relaxed );
        }

        struct ThreadArenaHolder
        {
            ThreadArenaHolder( const ResetPolicy policy, const size_t initialBytes ) noexcept
                : _state( policy, initialBytes )
            {
            }

            ~ThreadArenaHolder()
            {
                _state._arena.releaseMemory();
                Unpublish( _state );
                t_state = nullptr;
                t_destroyed = true;
            }

            ThreadArenaState _state;
        };

        [[nodiscard]] ThreadArenaState* CreateState() noexcept
        {
            if ( Runtime::mainThreadID() == std::thread::id{} ) [[unlikely]]
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "FrameArena: used before the main thread was registered" );
            }

            const bool isMain = Runtime::isMainThread();
            thread_local ThreadArenaHolder holder( isMain ? ResetPolicy::EXPLICIT : ResetPolicy::WORK_UNIT,
                                                   isMain ? FA::MAIN_THREAD_INITIAL_BYTES : FA::WORKER_INITIAL_BYTES );
            ThreadArenaState& state = holder._state;

            const U64 epoch = g_frameEpoch.load( std::memory_order_acquire );
            state._slot = ClaimSlot();
            if ( state._slot == OVERFLOW_SLOT )
            {
                state._telemetry = &state._overflowTelemetry;
            }
            else
            {
                state._telemetry = &g_slots[state._slot];
            }
            state._telemetry->_isMain.store( isMain, std::memory_order_relaxed );
            g_threadCount.fetch_add( 1u, std::memory_order_relaxed );
            Internal::SetManaged( state._arena );
            state._highestEntryEpoch = epoch;
            state._unitEpoch = epoch;
            Internal::Reset( state._arena, epoch );
            Publish( state, epoch );
            if ( state._slot == OVERFLOW_SLOT )
            {
                LockGuard<Mutex> lock( g_overflowMutex );
                state._overflowPrev = nullptr;
                state._overflowNext = g_overflowHead;
                if ( g_overflowHead != nullptr )
                {
                    g_overflowHead->_overflowPrev = &state;
                }
                g_overflowHead = &state;
                g_overflowCount.fetch_add( 1u, std::memory_order_relaxed );
            }
            t_state = &state;
            return t_state;
        }

        [[nodiscard]] ThreadArenaState* GetOrCreateState() noexcept
        {
            if ( t_state != nullptr ) [[likely]]
            {
                return t_state;
            }
            if ( t_destroyed )
            {
                return nullptr;
            }
            return CreateState();
        }

#if DVD_ALLOCATION_TRACKING
        struct WarningRecord
        {
            size_t _label{ 0u };
            U8     _fresh{ 0u };
            size_t _capacity{ 0u };
            U64    _growth{ 0u };
            U64    _staleFrames{ 0u };
        };

        void CollectWarnings( TelemetrySlot& slot, const size_t label, const U64 epoch, std::vector<WarningRecord>& out )
        {
            const size_t capacity = slot._capacity.load( std::memory_order_relaxed );
            const U64 growth = slot._growth.load( std::memory_order_relaxed );
            U8 bits = 0u;
            if ( growth > WARMUP_GROWTH_EVENTS )
            {
                bits |= WARN_GROWTH;
            }
            if ( slot._oversize.load( std::memory_order_relaxed ) > 0u )
            {
                bits |= WARN_OVERSIZE;
            }
            if ( capacity > FA::SOFT_LIMIT_BYTES )
            {
                bits |= WARN_SOFT_LIMIT;
            }
            const U64 lastReset = slot._lastResetEpoch.load( std::memory_order_relaxed );
            if ( capacity > FA::LONG_LIVED_WARNING_BYTES && epoch > lastReset && epoch - lastReset > FA::LONG_LIVED_WARNING_FRAMES )
            {
                bits |= WARN_STALE;
            }

            const U8 fresh = static_cast<U8>( bits & static_cast<U8>( ~slot._loggedBits.load( std::memory_order_relaxed ) ) );
            if ( fresh == 0u )
            {
                return;
            }
            slot._loggedBits.fetch_or( fresh, std::memory_order_relaxed );
            out.push_back( WarningRecord{ label, fresh, capacity, growth, epoch > lastReset ? epoch - lastReset : 0u } );
        }

        void LogWarnings( const U64 epoch ) noexcept
        {
            if ( !RuntimeAllocationTrackingEnabled() )
            {
                return;
            }

            std::vector<WarningRecord> records;
            for ( size_t i = 0u; i < FA::MAX_TELEMETRY_SLOTS; ++i )
            {
                if ( g_slots[i]._claimed.load( std::memory_order_relaxed ) )
                {
                    CollectWarnings( g_slots[i], i, epoch, records );
                }
            }
            if ( g_overflowCount.load( std::memory_order_relaxed ) > 0u )
            {
                LockGuard<Mutex> lock( g_overflowMutex );
                for ( ThreadArenaState* state = g_overflowHead; state != nullptr; state = state->_overflowNext )
                {
                    CollectWarnings( state->_overflowTelemetry, OVERFLOW_SLOT, epoch, records );
                }
            }

            for ( const WarningRecord& record : records )
            {
                const size_t i = record._label;
                if ( ( record._fresh & WARN_GROWTH ) != 0u )
                {
                    Console::warnfn( LOCALE_STR( "WARN_FRAME_ARENA_FRAMEARENA_SLOT_STILL_GROWING_AFTER_WARM" ), i, record._growth );
                }
                if ( ( record._fresh & WARN_OVERSIZE ) != 0u )
                {
                    Console::warnfn( LOCALE_STR( "WARN_FRAME_ARENA_FRAMEARENA_SLOT_OVERSIZE_SLAB_ALLOCATED" ), i );
                }
                if ( ( record._fresh & WARN_SOFT_LIMIT ) != 0u )
                {
                    Console::warnfn( LOCALE_STR( "WARN_FRAME_ARENA_FRAMEARENA_SLOT_CAPACITY_BYTES_EXCEEDS_SOFT" ), i, record._capacity );
                }
                if ( ( record._fresh & WARN_STALE ) != 0u )
                {
                    Console::warnfn( LOCALE_STR( "WARN_FRAME_ARENA_FRAMEARENA_SLOT_HOLDS_BYTES_BUT_NOT" ), i, record._capacity, record._staleFrames );
                }
            }
        }
#endif // DVD_ALLOCATION_TRACKING
        // ---- ring --------------------------------------------------------------------------------
        template<size_t N>
        struct RingSet
        {
            constexpr RingSet() noexcept
                : RingSet( std::make_index_sequence<N>{} )
            {
            }

            template<size_t... I>
            explicit constexpr RingSet( std::index_sequence<I...> ) noexcept
                : _arenas{ ( static_cast<void>( I ), ConcurrentLinearArena{ FA::RING_SLOT_INITIAL_BYTES } )... }
            {
            }

            ConcurrentLinearArena _arenas[N];
        };

        constinit RingSet<Config::MAX_FRAMES_IN_FLIGHT> g_ring{};
        constinit std::atomic<U8> g_currentRingSlot{ INVALID_FRAME_RING_SLOT };
    } // namespace

    LinearArena& ThreadFrameArena() noexcept
    {
        ThreadArenaState* state = GetOrCreateState();
        if ( state == nullptr ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "ThreadFrameArena() used after thread-local destruction" );
        }
        if constexpr ( FA::DEBUG_CHECKS )
        {
            DIVIDE_ASSERT( state->_policy == ResetPolicy::EXPLICIT || state->_unitDepth > 0u, "ThreadFrameArena() outside ScopedFrameArenaWorkUnit" );
        }
        return state->_arena;
    }

    bool ThreadFrameArenaAvailable() noexcept
    {
        if ( t_destroyed )
        {
            return false;
        }
        if ( t_state == nullptr )
        {
            return Runtime::isMainThread();
        }
        return t_state->_policy == ResetPolicy::EXPLICIT || t_state->_unitDepth > 0u;
    }

    ScopedFrameArenaWorkUnit::ScopedFrameArenaWorkUnit() noexcept
    {
        ThreadArenaState* state = GetOrCreateState();
        if ( state == nullptr )
        {
            return;
        }

        _active = true;
        const U32 depth = state->_unitDepth++;
        const U64 epoch = g_frameEpoch.load( std::memory_order_acquire );

        if ( depth == 0u && state->_policy == ResetPolicy::WORK_UNIT && state->_highestEntryEpoch < epoch )
        {
            ResetThread( *state, epoch );
        }

        if ( depth == 0u )
        {
            state->_highestEntryEpoch = std::max( state->_highestEntryEpoch, epoch );
            state->_unitEpoch = epoch;
        }
        _nested = depth > 0u;
        _entryPosition = Internal::Position( state->_arena );
    }

    ScopedFrameArenaWorkUnit::~ScopedFrameArenaWorkUnit() noexcept
    {
        if ( !_active || t_state == nullptr )
        {
            return;
        }

        ThreadArenaState& state = *t_state;
        if ( _nested || state._policy == ResetPolicy::EXPLICIT )
        {
            Internal::PinIfAdvanced( state._arena, _entryPosition );
        }
        --state._unitDepth;
    }

    void OnThreadIdle() noexcept
    {
        ThreadArenaState* state = t_state;
        if ( state == nullptr || state->_policy != ResetPolicy::WORK_UNIT || state->_unitDepth != 0u )
        {
            return;
        }
        const U64 epoch = g_frameEpoch.load( std::memory_order_acquire );
        if ( state->_highestEntryEpoch < epoch )
        {
            ResetThread( *state, epoch );
            state->_highestEntryEpoch = epoch;
            state->_unitEpoch = epoch;
        }
    }

    void OnFrameEnd() noexcept
    {
        if constexpr ( FA::DEBUG_CHECKS )
        {
            DIVIDE_ASSERT( Runtime::isMainThread(), "FrameArena OnFrameEnd must run on the main thread" );
        }

        ThreadArenaState* state = GetOrCreateState();
        if ( state == nullptr )
        {
            return;
        }

        if constexpr ( FA::DEBUG_CHECKS )
        {
            DIVIDE_ASSERT( state->_unitDepth == 0u, "FrameArena OnFrameEnd inside a work unit" );
            DIVIDE_ASSERT( Internal::ScopedDepth( state->_arena ) == 0u, "FrameArena OnFrameEnd with a live ScopedArenaMarker" );
        }

        const U64 epoch = g_frameEpoch.fetch_add( 1u, std::memory_order_acq_rel ) + 1u;
        ResetThread( *state, epoch );
        state->_unitEpoch = epoch;
        state->_highestEntryEpoch = epoch;

#if DVD_ALLOCATION_TRACKING
        LogWarnings( epoch );
#endif
    }

    U64 CurrentFrameEpoch() noexcept
    {
        return g_frameEpoch.load( std::memory_order_acquire );
    }

    U64 CurrentUnitEpoch() noexcept
    {
        return t_state != nullptr ? t_state->_unitEpoch : CurrentFrameEpoch();
    }

    ConcurrentLinearArena& FrameRingArena( const U8 slot ) noexcept
    {
        if ( slot >= Config::MAX_FRAMES_IN_FLIGHT ) [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "FrameRingArena: invalid slot" );
        }
        return g_ring._arenas[slot];
    }

    U8 CurrentFrameRingSlot() noexcept
    {
        const U8 slot = g_currentRingSlot.load( std::memory_order_acquire );
        if ( slot >= Config::MAX_FRAMES_IN_FLIGHT || !g_ring._arenas[slot].isOpen() )
        {
            return INVALID_FRAME_RING_SLOT;
        }
        return slot;
    }

    void ResetFrameRingSlot( const U8 slot, const U64 frameNumber ) noexcept
    {
        ConcurrentLinearArena& arena = FrameRingArena( slot );

        const U8 previous = g_currentRingSlot.load( std::memory_order_acquire );
        if ( previous < Config::MAX_FRAMES_IN_FLIGHT && previous != slot )
        {
            g_ring._arenas[previous].closeAndDrain();
        }
        g_currentRingSlot.store( INVALID_FRAME_RING_SLOT, std::memory_order_release );

        arena.closeAndDrain();
        arena.reset( frameNumber );
        g_currentRingSlot.store( slot, std::memory_order_release );
        arena.openAdmission();
    }

    void EndFrameRingSlot( const U8 slot ) noexcept
    {
        if ( slot >= Config::MAX_FRAMES_IN_FLIGHT )
        {
            return;
        }
        g_ring._arenas[slot].closeAndDrain();
        U8 expected = slot;
        g_currentRingSlot.compare_exchange_strong( expected, INVALID_FRAME_RING_SLOT, std::memory_order_acq_rel );
    }

    void Shutdown() noexcept
    {
        for ( ConcurrentLinearArena& arena : g_ring._arenas )
        {
            arena.closeAndDrain();
            arena.releaseMemory();
        }
        g_currentRingSlot.store( INVALID_FRAME_RING_SLOT, std::memory_order_release );

        if ( t_state != nullptr )
        {
            t_state->_arena.releaseMemory();
            Publish( *t_state, g_frameEpoch.load( std::memory_order_acquire ) );
        }
    }

    FrameArenaStats GetFrameArenaStats() noexcept
    {
        FrameArenaStats stats{};
        const U64 epoch = g_frameEpoch.load( std::memory_order_acquire );
        stats._epoch = epoch;
        stats._threadCount = g_threadCount.load( std::memory_order_relaxed );
        stats._growthEvents = g_retiredGrowth.load( std::memory_order_relaxed );
        stats._oversizeEvents = g_retiredOversize.load( std::memory_order_relaxed );
        stats._pinClamps = g_retiredPinClamps.load( std::memory_order_relaxed );

        const auto accumulate = [&]( const TelemetrySlot& slot )
        {
            const size_t capacity = slot._capacity.load( std::memory_order_relaxed );
            stats._totalCapacityBytes += capacity;
            stats._growthEvents += slot._growth.load( std::memory_order_relaxed );
            stats._oversizeEvents += slot._oversize.load( std::memory_order_relaxed );
            stats._pinClamps += slot._pinClamps.load( std::memory_order_relaxed );

            if ( slot._isMain.load( std::memory_order_relaxed ) )
            {
                stats._mainUsedBytesLastFrame = slot._usedLastReset.load( std::memory_order_relaxed );
                stats._mainPeakBytes = slot._peak.load( std::memory_order_relaxed );
            }
            else
            {
                stats._maxWorkerPeakBytes = std::max( stats._maxWorkerPeakBytes, slot._peak.load( std::memory_order_relaxed ) );
            }

            const U64 lastReset = slot._lastResetEpoch.load( std::memory_order_relaxed );
            if ( capacity > FA::LONG_LIVED_WARNING_BYTES && epoch > lastReset && epoch - lastReset > FA::LONG_LIVED_WARNING_FRAMES )
            {
                ++stats._staleThreads;
            }
        };

        for ( size_t i = 0u; i < FA::MAX_TELEMETRY_SLOTS; ++i )
        {
            if ( g_slots[i]._claimed.load( std::memory_order_relaxed ) )
            {
                accumulate( g_slots[i] );
            }
        }

        if ( g_overflowCount.load( std::memory_order_relaxed ) > 0u )
        {
            LockGuard<Mutex> lock( g_overflowMutex );
            for ( const ThreadArenaState* state = g_overflowHead; state != nullptr; state = state->_overflowNext )
            {
                accumulate( state->_overflowTelemetry );
            }
        }

        for ( U8 i = 0u; i < Config::MAX_FRAMES_IN_FLIGHT; ++i )
        {
            stats._ringCapacityBytes += g_ring._arenas[i].capacityBytes();
            stats._ringUsedBytes[i] = g_ring._arenas[i].usedBytesAtLastReset();
        }
        return stats;
    }
} // namespace Divide::Memory

namespace Divide::Util::detail
{
    namespace
    {
        namespace FA = Config::FrameArena;
        using Internal = Memory::detail::FrameArenaInternal;

        struct TailCommitGuard
        {
            TailCommitGuard( Memory::LinearArena& arena, const Internal::TailReservation& res ) noexcept
                : _arena( arena )
                , _res( res )
            {
            }

            ~TailCommitGuard()
            {
                if ( !_done )
                {
                    Internal::CommitTail( _arena, _res, 0u );
                }
            }

            void commit( const size_t usedBytes ) noexcept
            {
                _done = true;
                Internal::CommitTail( _arena, _res, usedBytes );
            }

            Memory::LinearArena& _arena;
            Internal::TailReservation _res;
            bool _done{ false };
        };
    } // namespace

    std::string_view FrameVFormat( const std::string_view format, const fmt::format_args args )
    {
        Memory::LinearArena& arena = Memory::ThreadFrameArena();
        const fmt::string_view fmtString( format.data(), format.size() );

        const auto copyUnformatted = [&arena, format]() -> std::string_view
        {
            char* const fallback = static_cast<char*>( arena.allocate( format.size() + 1u, 1u ) );
            if ( !format.empty() )
            {
                std::memcpy( fallback, format.data(), format.size() );
            }
            fallback[format.size()] = '\0';
            return std::string_view( fallback, format.size() );
        };

        const Internal::TailReservation res = Internal::ReserveTail( arena, FA::FORMAT_MIN_TAIL_BYTES, FA::FORMAT_TAIL_WINDOW_BYTES );
        const size_t capacity = to_size( res._end - res._begin );

        size_t wanted = 0u;
        try
        {
            TailCommitGuard guard( arena, res );
            char* const out = reinterpret_cast<char*>( res._begin );
            const auto result = fmt::vformat_to_n( out, capacity - 1u, fmtString, args );
            const size_t size = to_size( result.size );
            if ( size <= capacity - 1u )
            {
                out[size] = '\0';
                guard.commit( size + 1u );
                return std::string_view( out, size );
            }
            wanted = size;
            guard.commit( 0u );
        }
        catch ( const fmt::format_error& )
        {
            return copyUnformatted();
        }

        for ( U8 pass = 0u; pass < FA::FORMAT_MAX_PASSES; ++pass )
        {
            char* buffer = static_cast<char*>( arena.allocate( wanted + 1u, 1u ) );
            try
            {
                const auto result = fmt::vformat_to_n( buffer, wanted, fmtString, args );
                const size_t size = to_size( result.size );
                if ( size <= wanted )
                {
                    buffer[size] = '\0';
                    return std::string_view( buffer, size );
                }
                wanted = size;
            }
            catch ( const fmt::format_error& )
            {
                return copyUnformatted();
            }
        }

        DIVIDE_UNEXPECTED_CALL_MSG( "FrameFormat: unstable formatter output" );
    }
} // namespace Divide::Util::detail
