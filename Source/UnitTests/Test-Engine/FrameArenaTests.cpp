// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Memory/Headers/FrameArena.h"
#include "Core/Memory/Headers/FrameContainers.h"
#include "Core/Memory/Headers/FrameFormat.h"
#include "Core/Headers/TaskPool.h"
#include "Platform/Headers/PlatformRuntime.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace Divide
{
    struct FrameArenaReentrantFormat
    {
    };
}

template<>
struct fmt::formatter<Divide::FrameArenaReentrantFormat> : fmt::formatter<std::string_view>
{
    template<typename FormatContext>
    auto format( const Divide::FrameArenaReentrantFormat&, FormatContext& ctx ) const
    {
        return fmt::formatter<std::string_view>::format( Divide::Util::FrameFormat( "inner-{}", 42 ), ctx );
    }
};

namespace Divide
{
    namespace Attorney
    {
        class LinearArenaTestAccess
        {
        public:
            static U64 ResetCount( const Memory::LinearArena& arena ) noexcept { return arena._resetCount; }
            static U64 PinClamps( const Memory::LinearArena& arena ) noexcept { return arena._pinClamps; }
            static U32 ScopedDepth( const Memory::LinearArena& arena ) noexcept { return arena._scopedDepth; }
            static U64 GrowthEvents( const Memory::LinearArena& arena ) noexcept { return arena._growthEvents; }
            static size_t SlabCount( const Memory::LinearArena& arena ) noexcept
            {
                size_t count = 0u;
                for ( const Memory::ArenaSlab* slab = arena._head; slab != nullptr; slab = slab->_next )
                {
                    ++count;
                }
                return count;
            }

            static size_t SlabCount( const Memory::ConcurrentLinearArena& arena ) noexcept
            {
                size_t count = 0u;
                for ( const Memory::ArenaSlab* slab = arena._head; slab != nullptr; slab = slab->_next )
                {
                    ++count;
                }
                return count;
            }

            static U64 Serial( const Memory::ConcurrentLinearArena& arena ) noexcept { return arena._resetSerial.load(); }
            static U32 ActiveWriters( const Memory::ConcurrentLinearArena& arena ) noexcept
            {
                return arena._allocationState.load() & Memory::ConcurrentLinearArena::ACTIVE_MASK;
            }
            static Memory::AdmissionResult TryAdmit( Memory::ConcurrentLinearArena& arena, const U64 serial ) noexcept
            {
                return arena.tryAdmit( serial );
            }
            static void ReleaseAdmission( Memory::ConcurrentLinearArena& arena ) noexcept { arena.releaseAdmission(); }
        };
    }

    namespace
    {
        constexpr size_t TEST_SHRINK_WINDOWS = 2u * Config::FrameArena::SHRINK_INTERVAL_RESETS;
        constexpr size_t OVERSIZE_REQUEST = 20u * 1024u * 1024u;

        std::atomic<int> g_stampReports{ 0 };

        void CountStampReport( const U64, const U64 ) noexcept
        {
            g_stampReports.fetch_add( 1, std::memory_order_relaxed );
        }

        struct StampHookScope
        {
            StampHookScope()
            {
                g_stampReports = 0;
                Memory::detail::g_stampMismatchHandler.store( &CountStampReport );
            }
            ~StampHookScope()
            {
                Memory::detail::g_stampMismatchHandler.store( nullptr );
            }
        };

        struct alignas( 64 ) AlignedPayload
        {
            U8 _data[64]{};
        };

        void WaitFor( const std::atomic<int>& value, int target );

        std::atomic<bool> g_blockConstructor{ false };
        std::atomic<int>  g_constructorsEntered{ 0 };

        struct BlockingConstructed
        {
            BlockingConstructed() noexcept
            {
                if ( g_blockConstructor.load( std::memory_order_acquire ) )
                {
                    g_constructorsEntered.fetch_add( 1, std::memory_order_release );
                    while ( g_blockConstructor.load( std::memory_order_acquire ) )
                    {
                        std::this_thread::yield();
                    }
                }
            }

            U32 _value{ 7u };
        };

        struct ThrowingConstructed
        {
            ThrowingConstructed()
            {
                if ( UnitTests::ThrowingDoublesEnabled() )
                {
                    throw std::runtime_error( "constructor failure" );
                }
            }

            U32 _value{ 0u };
        };

        /// Keeps more worker threads alive inside work units than there are fixed telemetry slots,
        /// so threads created afterwards publish through the overflow registry
        class TelemetrySlotFiller
        {
        public:
            TelemetrySlotFiller()
            {
                const int count = to_I32( Config::FrameArena::MAX_TELEMETRY_SLOTS + 2u );
                for ( int i = 0; i < count; ++i )
                {
                    _threads.emplace_back( [this]
                    {
                        Memory::ScopedFrameArenaWorkUnit unit;
                        (void)Memory::ThreadFrameArena().allocate( 16u );
                        _ready.fetch_add( 1, std::memory_order_release );
                        while ( !_release.load( std::memory_order_acquire ) )
                        {
                            std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
                        }
                    } );
                }
                WaitFor( _ready, count );
            }

            ~TelemetrySlotFiller()
            {
                _release.store( true, std::memory_order_release );
                for ( std::thread& thread : _threads )
                {
                    thread.join();
                }
            }

        private:
            std::atomic<int>         _ready{ 0 };
            std::atomic<bool>        _release{ false };
            std::vector<std::thread> _threads;
        };

        void WaitFor( const std::atomic<int>& value, const int target )
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
            while ( value.load( std::memory_order_acquire ) < target && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            REQUIRE( value.load( std::memory_order_acquire ) >= target );
        }

        [[nodiscard]] bool NoOverlap( std::vector<std::pair<uintptr_t, size_t>>& blocks )
        {
            std::sort( blocks.begin(), blocks.end() );
            for ( size_t i = 1u; i < blocks.size(); ++i )
            {
                if ( blocks[i - 1u].first + blocks[i - 1u].second > blocks[i].first )
                {
                    return false;
                }
            }
            return true;
        }
    } // namespace

    TEST_CASE( "LinearArena alignment, typed counts and emplace", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::LinearArena arena( 64u * 1024u );

        std::vector<std::pair<uintptr_t, size_t>> blocks;
        for ( size_t align = 1u; align <= 4096u; align <<= 1u )
        {
            for ( size_t bytes = 1u; bytes <= 64u; bytes += 7u )
            {
                void* ptr = arena.allocate( bytes, align );
                REQUIRE( ptr != nullptr );
                CHECK( reinterpret_cast<uintptr_t>( ptr ) % align == 0u );
                CHECK( arena.owns( ptr ) );
                blocks.emplace_back( reinterpret_cast<uintptr_t>( ptr ), bytes );
            }
        }
        CHECK( NoOverlap( blocks ) );

        AlignedPayload* simd = arena.emplace<AlignedPayload>();
        CHECK( reinterpret_cast<uintptr_t>( simd ) % 64u == 0u );
        CHECK( reinterpret_cast<uintptr_t>( arena.allocate( 8u ) ) % alignof( std::max_align_t ) == 0u );

        constexpr size_t byteLimit = Config::FrameArena::MAX_SINGLE_ALLOCATION_BYTES;
        CHECK_FALSE( Memory::detail::IsValidArrayCount( size_t{ 1u } << 61u, sizeof( U64 ) ) );
        CHECK_FALSE( Memory::detail::IsValidArrayCount( ( size_t{ 1u } << 61u ) + 1u, sizeof( U64 ) ) );
        CHECK_FALSE( Memory::detail::IsValidArrayCount( byteLimit / sizeof( U64 ) + 1u, sizeof( U64 ) ) );
        CHECK( Memory::detail::IsValidArrayCount( byteLimit / sizeof( U64 ), sizeof( U64 ) ) );
        CHECK( arena.allocateArray<U64>( 0u ).empty() );

        const auto span = arena.allocateArray<U32>( 16u );
        REQUIRE( span.size() == 16u );
        CHECK( arena.owns( span.data() ) );

        Memory::ConcurrentLinearArena ring( 64u * 1024u );
        CHECK( ring.allocateArray<U64>( 0u ).empty() );
    }

    TEST_CASE( "LinearArena growth, oversize and steady state reuse", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        {
            Memory::LinearArena freshArena( 64u * 1024u );
            CHECK( freshArena.usedBytes() == 0u );
            void* firstAllocation = freshArena.allocate( OVERSIZE_REQUEST );
            REQUIRE( freshArena.owns( firstAllocation ) );
            CHECK( freshArena.usedBytes() >= OVERSIZE_REQUEST );
            freshArena.reset( 1u );
            CHECK( freshArena.peakBytes() >= OVERSIZE_REQUEST );
        }

        Memory::LinearArena arena( 64u * 1024u );

        (void)arena.allocate( 1000u );
        const size_t headCapacity = arena.capacityBytes();
        (void)arena.allocate( headCapacity );
        CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 2u );
        CHECK( arena.capacityBytes() > headCapacity );

        (void)arena.allocate( OVERSIZE_REQUEST );
        CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 3u );

        arena.reset( 1u );
        CHECK( arena.usedBytes() == 0u );
        const U64 allocationsBefore = Memory::detail::GetSlabSourceCounters()._allocations;
        (void)arena.allocate( 1000u );
        (void)arena.allocate( headCapacity );
        (void)arena.allocate( OVERSIZE_REQUEST );
        CHECK( Memory::detail::GetSlabSourceCounters()._allocations == allocationsBefore );
    }

    TEST_CASE( "LinearArena relink keeps live positions ordered", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::LinearArena arena( 64u * 1024u );

        (void)arena.allocate( 60000u );
        (void)arena.allocate( 100000u );
        (void)arena.allocate( 200000u );
        REQUIRE( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 3u );

        arena.reset( 1u );
        void* largeSlabAllocation = arena.allocate( 200000u );
        REQUIRE( arena.owns( largeSlabAllocation ) );
        CHECK( arena.usedBytes() >= 64u * 1024u + 200000u );
        const Memory::ArenaMarker marker = arena.mark();
        const size_t livePosition = arena.usedBytes();
        (void)arena.allocate( 64u );
        arena.rewind( marker );
        CHECK( arena.usedBytes() == livePosition );

        arena.reset( 2u );
        void* smallSlabAllocation = arena.allocate( 100000u );
        CHECK( arena.owns( smallSlabAllocation ) );
        CHECK( arena.usedBytes() >= 64u * 1024u + 100000u );
    }

    TEST_CASE( "LinearArena shrink relinks without touching released slabs", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        const U64 baselineLive = Memory::detail::GetSlabSourceCounters()._liveBytes;

        SECTION( "head to unused oversize" )
        {
            {
                Memory::LinearArena arena( 256u * 1024u );
                (void)arena.allocate( OVERSIZE_REQUEST );
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 2u );
                const size_t headOnly = Memory::detail::GetSlabSourceCounters()._liveBytes;
                CHECK( headOnly > baselineLive );
                for ( size_t i = 0u; i < TEST_SHRINK_WINDOWS; ++i )
                {
                    arena.reset( i + 1u );
                    (void)arena.allocate( 128u );
                }
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 1u );
                void* spill = arena.allocate( 300u * 1024u );
                CHECK( arena.owns( spill ) );
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 2u );
            }
            CHECK( Memory::detail::GetSlabSourceCounters()._liveBytes == baselineLive );
        }

        SECTION( "head to unused oversize to retained ordinary slab" )
        {
            {
                Memory::LinearArena arena( 256u * 1024u );
                (void)arena.allocate( 100u * 1024u );
                (void)arena.allocate( OVERSIZE_REQUEST );
                (void)arena.allocate( 200u * 1024u );
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 3u );

                void* last = nullptr;
                for ( size_t i = 0u; i < TEST_SHRINK_WINDOWS; ++i )
                {
                    arena.reset( i + 1u );
                    (void)arena.allocate( 100u * 1024u );
                    last = arena.allocate( 400u * 1024u );
                }
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( arena ) == 2u );
                CHECK( arena.owns( last ) );
                *static_cast<U8*>( last ) = 7u;
            }
            CHECK( Memory::detail::GetSlabSourceCounters()._liveBytes == baselineLive );
        }

        SECTION( "concurrent arena" )
        {
            {
                Memory::ConcurrentLinearArena ring( 256u * 1024u );
                ring.openAdmission();
                (void)ring.allocate( OVERSIZE_REQUEST );
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( ring ) == 2u );
                for ( size_t i = 0u; i < TEST_SHRINK_WINDOWS; ++i )
                {
                    ring.closeAndDrain();
                    ring.reset( i + 1u );
                    ring.openAdmission();
                    (void)ring.allocate( 128u );
                }
                CHECK( Attorney::LinearArenaTestAccess::SlabCount( ring ) == 1u );
                void* spill = ring.allocate( 300u * 1024u );
                CHECK( ring.owns( spill ) );
                ring.closeAndDrain();
            }
            CHECK( Memory::detail::GetSlabSourceCounters()._liveBytes == baselineLive );
        }
    }

    TEST_CASE( "Nested markers across three slabs", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::LinearArena arena( 64u * 1024u );
        CHECK( arena.usedBytes() == 0u );
        CHECK( arena.capacityBytes() == 0u );

        const Memory::ArenaMarker origin = arena.mark();
        (void)arena.allocate( 60000u );
        (void)arena.allocate( 100000u );
        const Memory::ArenaMarker m1 = arena.mark();
        const size_t used1 = arena.usedBytes();
        void* firstAfterM1 = arena.allocate( 100000u );
        const Memory::ArenaMarker m2 = arena.mark();
        const size_t used2 = arena.usedBytes();
        (void)arena.allocate( 10u );
        const size_t capacity = arena.capacityBytes();

        arena.rewind( m2 );
        CHECK( arena.usedBytes() == used2 );
        arena.rewind( m1 );
        CHECK( arena.usedBytes() == used1 );
        CHECK_FALSE( arena.isValid( m2 ) );
        CHECK( arena.allocate( 100000u ) == firstAfterM1 );
        CHECK( arena.capacityBytes() == capacity );

        arena.rewind( origin );
        CHECK( arena.usedBytes() == 0u );
        void* again = arena.allocate( 32u );
        REQUIRE( again != nullptr );
        CHECK( arena.owns( again ) );
        std::memset( again, 0x5A, 32u );

        Memory::LinearArena empty( 64u * 1024u );
        empty.reset( 5u );
        CHECK( empty.capacityBytes() == 0u );
        CHECK( empty.usedBytes() == 0u );
    }

    TEST_CASE( "ScopedArenaMarker, generation and stale markers", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::LinearArena arena( 64u * 1024u );
        (void)arena.allocate( 64u );
        const size_t before = arena.usedBytes();
        {
            Memory::ScopedArenaMarker outer( arena );
            CHECK( Attorney::LinearArenaTestAccess::ScopedDepth( arena ) == 1u );
            (void)arena.allocate( 1000u );
            {
                Memory::ScopedArenaMarker inner( arena );
                CHECK( Attorney::LinearArenaTestAccess::ScopedDepth( arena ) == 2u );
                (void)arena.allocate( 1000u );
            }
            CHECK( arena.usedBytes() > before );
        }
        CHECK( arena.usedBytes() == before );
        CHECK( Attorney::LinearArenaTestAccess::ScopedDepth( arena ) == 0u );

        const Memory::ArenaMarker m0 = arena.mark();
        (void)arena.allocate( 128u );
        const Memory::ArenaMarker m1 = arena.mark();
        arena.rewind( m0 );
        CHECK_FALSE( arena.isValid( m1 ) );
        const Memory::ArenaMarker m2 = arena.mark();
        arena.reset( 10u );
        CHECK_FALSE( arena.isValid( m2 ) );
        CHECK( arena.frameGeneration() == 10u );
    }

    TEST_CASE( "Nested work units pin their allocations", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();
        Memory::LinearArena& arena = Memory::ThreadFrameArena();
        const U64 clampsBefore = Attorney::LinearArenaTestAccess::PinClamps( arena );

        void* pinned = nullptr;
        {
            Memory::ScopedArenaMarker outer( arena );
            {
                Memory::ScopedFrameArenaWorkUnit unit;
                pinned = arena.allocate( 64u );
            }
        }
        CHECK( arena.isLive( pinned ) );
        CHECK( Attorney::LinearArenaTestAccess::PinClamps( arena ) == clampsBefore + 1u );

        Memory::OnFrameEnd();
        CHECK( arena.frameGeneration() == Memory::CurrentFrameEpoch() );
    }

    TEST_CASE( "LinearArena poison and fill", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        if constexpr ( Config::FrameArena::POISON_ON_RESET && !Memory::ASAN_ACTIVE )
        {
            Memory::LinearArena arena( 64u * 1024u );
            U8* first = static_cast<U8*>( arena.allocate( 64u ) );
            if constexpr ( Config::FrameArena::FILL_ON_ALLOCATE )
            {
                CHECK( first[0] == 0xCDu );
            }
            std::memset( first, 0x11, 64u );
            const Memory::ArenaMarker marker = arena.mark();
            U8* second = static_cast<U8*>( arena.allocate( 64u, 32u ) );
            std::memset( second, 0x22, 64u );
            arena.rewind( marker );
            for ( size_t i = 0u; i < 64u; ++i )
            {
                CHECK( first[i] == 0x11u );
                CHECK( second[i] == 0xDDu );
            }
        }
        else
        {
            SUCCEED( "Poisoning disabled in this configuration" );
        }
    }

    TEST_CASE( "EASTL frame containers use the thread arena", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();
        Memory::LinearArena& arena = Memory::ThreadFrameArena();

        frame_vector<int> vec;
        for ( int i = 0; i < 1000; ++i )
        {
            vec.push_back( i );
        }
        CHECK( arena.owns( vec.data() ) );
        CHECK( vec[999] == 999 );

        frame_hash_map<int, int> map;
        const size_t usedBefore = arena.usedBytes();
        for ( int i = 0; i < 64; ++i )
        {
            map[i] = i * 2;
        }
        CHECK( arena.usedBytes() > usedBefore );
        CHECK( map.find( 33 )->second == 66 );

        frame_string str;
        for ( int i = 0; i < 200; ++i )
        {
            str.push_back( 'x' );
        }
        CHECK( arena.owns( str.data() ) );

        CHECK( Memory::IsFrameAllocated<frame_vector<int>> );
        CHECK_FALSE( Memory::IsFrameAllocated<eastl::vector<int>> );

        Memory::EASTLFrameAllocator allocator;
        void* aligned = allocator.allocate( 100u, 64u, 8u );
        CHECK( ( reinterpret_cast<uintptr_t>( aligned ) - 8u ) % 64u == 0u );
        void* aligned0 = allocator.allocate( 100u, 64u, 0u );
        CHECK( reinterpret_cast<uintptr_t>( aligned0 ) % 64u == 0u );

        vec.reset_lose_memory();
        map.reset_lose_memory();
        Memory::OnFrameEnd();
    }

    TEST_CASE( "EASTL arena allocators keep buffers paired with their arena", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        using Alloc = Memory::EASTLArenaAllocator<Memory::LinearArena>;
        using Vec = eastl::vector<int, Alloc>;

        Memory::LinearArena arenaA( 64u * 1024u );
        Memory::LinearArena arenaB( 64u * 1024u );

        Vec a{ Alloc{ arenaA } };
        Vec b{ Alloc{ arenaB } };
        for ( int i = 0; i < 100; ++i )
        {
            a.push_back( i );
            b.push_back( i + 1000 );
        }
        CHECK( arenaA.owns( a.data() ) );
        CHECK( arenaB.owns( b.data() ) );

        a.swap( b );
        CHECK( arenaB.owns( a.data() ) );
        CHECK( arenaA.owns( b.data() ) );
        CHECK( a[0] == 1000 );

        Vec moved( eastl::move( a ) );
        CHECK( arenaB.owns( moved.data() ) );
        for ( int i = 0; i < 1000; ++i )
        {
            moved.push_back( i );
        }
        CHECK( arenaB.owns( moved.data() ) );
        CHECK( moved.get_allocator() == Alloc{ arenaB } );

        Vec target{ Alloc{ arenaA } };
        target = moved;
        CHECK( arenaA.owns( target.data() ) );
        CHECK( target.size() == moved.size() );

        Vec assigned{ Alloc{ arenaA } };
        assigned = eastl::move( moved );
        CHECK( assigned.size() == target.size() );
        CHECK( ( arenaA.owns( assigned.data() ) || arenaB.owns( assigned.data() ) ) );
    }

    TEST_CASE( "EASTLFrameAllocator epoch stamp detects cross-frame growth", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();
        StampHookScope hook;

        frame_vector<int> stale;
        stale.reserve( 4u );
        frame_vector<int> moved( eastl::move( stale ) );
        moved.reserve( 64u );
        CHECK( g_stampReports.load() == 0 );

        frame_vector<int> shared;
        shared.reserve( 4u );
        std::thread worker( [&]
        {
            Memory::ScopedFrameArenaWorkUnit unit;
            shared.reserve( 100u );
        } );
        worker.join();
        CHECK( g_stampReports.load() == 0 );
        shared.reset_lose_memory();

        Memory::OnFrameEnd();
        moved.reserve( 4096u );
        if constexpr ( Config::FrameArena::DEBUG_CHECKS )
        {
            CHECK( g_stampReports.load() == 1 );
        }
        else
        {
            CHECK( g_stampReports.load() == 0 );
        }
        moved.reset_lose_memory();
        stale.reset_lose_memory();
        Memory::OnFrameEnd();
    }

    TEST_CASE( "Frame arena epoch, work units and thread exit", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();

        SECTION( "long units survive epoch bumps and the next unit resets" )
        {
            std::atomic<int> phase{ 0 };
            bool liveAcrossBumps = false;
            U64 genBefore = 0u;
            U64 genAfter = 0u;
            U64 nextGeneration = 0u;
            U64 nextEpoch = 0u;
            std::thread worker( [&]
            {
                {
                    Memory::ScopedFrameArenaWorkUnit unit;
                    Memory::LinearArena& arena = Memory::ThreadFrameArena();
                    void* p = arena.allocate( 64u );
                    genBefore = arena.frameGeneration();
                    phase.store( 1, std::memory_order_release );
                    WaitFor( phase, 2 );
                    liveAcrossBumps = arena.isLive( p );
                    genAfter = arena.frameGeneration();
                }
                {
                    Memory::ScopedFrameArenaWorkUnit unit;
                    nextGeneration = Memory::ThreadFrameArena().frameGeneration();
                    nextEpoch = Memory::CurrentFrameEpoch();
                }
            } );
            WaitFor( phase, 1 );
            Memory::OnFrameEnd();
            Memory::OnFrameEnd();
            phase.store( 2, std::memory_order_release );
            worker.join();
            CHECK( liveAcrossBumps );
            CHECK( genBefore == genAfter );
            CHECK( nextGeneration == nextEpoch );
            CHECK( nextGeneration > genBefore );
        }

        SECTION( "nested units never reset and idle resets once" )
        {
            std::atomic<int> phase{ 0 };
            bool nestedLive = false;
            U64 resetsBefore = 0u;
            U64 resetsAfter = 0u;
            std::thread worker( [&]
            {
                {
                    Memory::ScopedFrameArenaWorkUnit outerUnit;
                    Memory::LinearArena& arena = Memory::ThreadFrameArena();
                    resetsBefore = Attorney::LinearArenaTestAccess::ResetCount( arena );
                    phase.store( 1, std::memory_order_release );
                    WaitFor( phase, 2 );
                    void* x = nullptr;
                    {
                        Memory::ScopedFrameArenaWorkUnit nested;
                        x = arena.allocate( 32u );
                    }
                    nestedLive = arena.isLive( x );
                }
                phase.store( 3, std::memory_order_release );
                WaitFor( phase, 4 );
                for ( int i = 0; i < 8; ++i )
                {
                    Memory::OnThreadIdle();
                }
                {
                    Memory::ScopedFrameArenaWorkUnit unit;
                    resetsAfter = Attorney::LinearArenaTestAccess::ResetCount( Memory::ThreadFrameArena() );
                }
            } );
            WaitFor( phase, 1 );
            Memory::OnFrameEnd();
            phase.store( 2, std::memory_order_release );
            WaitFor( phase, 3 );
            Memory::OnFrameEnd();
            phase.store( 4, std::memory_order_release );
            worker.join();
            CHECK( nestedLive );
            CHECK( resetsAfter == resetsBefore + 1u );
        }

        SECTION( "thread exit releases telemetry and slabs" )
        {
            const U32 threadsBefore = Memory::GetFrameArenaStats()._threadCount;
            const U64 liveBefore = Memory::detail::GetSlabSourceCounters()._liveBytes;
            std::atomic<int> phase{ 0 };
            std::thread worker( [&]
            {
                Memory::ScopedFrameArenaWorkUnit unit;
                (void)Memory::ThreadFrameArena().allocate( 128u );
                CHECK( Memory::ThreadFrameArenaAvailable() );
                phase.store( 1, std::memory_order_release );
                WaitFor( phase, 2 );
            } );
            WaitFor( phase, 1 );
            CHECK( Memory::GetFrameArenaStats()._threadCount == threadsBefore + 1u );
            CHECK( Memory::detail::GetSlabSourceCounters()._liveBytes > liveBefore );
            phase.store( 2, std::memory_order_release );
            worker.join();
            CHECK( Memory::GetFrameArenaStats()._threadCount == threadsBefore );
            CHECK( Memory::detail::GetSlabSourceCounters()._liveBytes == liveBefore );
        }

        SECTION( "raw threads are not participants" )
        {
            bool available = true;
            std::thread raw( [&] { available = Memory::ThreadFrameArenaAvailable(); } );
            raw.join();
            CHECK_FALSE( available );
        }
    }

    TEST_CASE( "TaskPool tasks and Parallel_For run inside frame arena work units", "[memory][frame-arena][threading]" )
    {
        platformInitRunListener::PlatformInit();
        TaskPool pool{ "FrameArena pool" };
        REQUIRE( pool.init( 2u ) );

        std::atomic<U32*> published{ nullptr };
        std::atomic_bool done{ false };
        Task* task = CreateTask( [&]( Task& )
        {
            const auto data = Memory::ThreadFrameArena().allocateArray<U32>( 16u );
            for ( U32 i = 0u; i < data.size(); ++i )
            {
                data[i] = i * 3u;
            }
            published.store( data.data(), std::memory_order_release );
            done.store( true, std::memory_order_release );
        } );
        pool.enqueue( *task );
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
        while ( !done.load( std::memory_order_acquire ) && std::chrono::steady_clock::now() < deadline )
        {
            std::this_thread::yield();
        }
        REQUIRE( done.load() );
        const U32* data = published.load();
        REQUIRE( data != nullptr );
        for ( U32 i = 0u; i < 16u; ++i )
        {
            CHECK( data[i] == i * 3u );
        }

        std::atomic<U64> total{ 0u };
        ParallelForDescriptor descriptor{};
        descriptor._iterCount = 256u;
        descriptor._partitionSize = 16u;
        descriptor._priority = TaskPriority::HIGH;
        Parallel_For( pool, descriptor, [&]( const U32 start, const U32 end )
        {
            const auto scratch = Memory::ThreadFrameArena().allocateArray<U32>( end - start );
            for ( U32 i = start; i < end; ++i )
            {
                scratch[i - start] = i;
            }
            U64 sum = 0u;
            for ( const U32 v : scratch )
            {
                sum += v;
            }
            total.fetch_add( sum );
        } );
        pool.shutdown();
        CHECK( total.load() == U64{ 255u } * 256u / 2u );
    }

    TEST_CASE( "FrameFormat produces NUL-terminated untruncated strings", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();
        Memory::ScopedArenaMarker marker;

        const auto expectTerminated = []( const std::string_view view )
        {
            REQUIRE( view.data() != nullptr );
            CHECK( view.data()[view.size()] == '\0' );
            CHECK( std::strlen( view.data() ) == view.size() );
        };

        const auto shortText = Util::FrameFormat( "{}-{}", 7, "x" );
        CHECK( shortText == "7-x" );
        expectTerminated( shortText );

        const auto empty = Util::FrameFormat( "" );
        CHECK( empty.empty() );
        expectTerminated( empty );

        const std::string fit( Config::FrameArena::FORMAT_TAIL_WINDOW_BYTES - 1u, 'f' );
        const auto exact = Util::FrameFormat( "{}", fit );
        CHECK( exact == fit );
        expectTerminated( exact );

        const std::string big( 5000u, 'b' );
        const auto overflow = Util::FrameFormat( "{}", big );
        CHECK( overflow == big );
        expectTerminated( overflow );

        const std::string huge( OVERSIZE_REQUEST, 'h' );
        const auto oversize = Util::FrameFormat( "{}", std::string_view{ huge } );
        CHECK( oversize.size() == huge.size() );
        CHECK( oversize == huge );
        expectTerminated( oversize );

        const auto reentrant = Util::FrameFormat( "A:{}:B", FrameArenaReentrantFormat{} );
        CHECK( reentrant == "A:inner-42:B" );
        expectTerminated( reentrant );
    }

    TEST_CASE( "FrameFormat steady state does not grow slabs", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();
        for ( I32 i = 0; i < 10000; ++i )
        {
            const auto text = Util::FrameFormat( "value-{}", i );
            REQUIRE( !text.empty() );
        }
        Memory::OnFrameEnd();
        const U64 allocationsBefore = Memory::detail::GetSlabSourceCounters()._allocations;
        for ( I32 i = 0; i < 10000; ++i )
        {
            const auto text = Util::FrameFormat( "value-{}", i );
            REQUIRE( !text.empty() );
        }
        Memory::OnFrameEnd();
        CHECK( Memory::detail::GetSlabSourceCounters()._allocations == allocationsBefore );
    }

    TEST_CASE( "Concurrent ring arena stress", "[memory][frame-arena][threading]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::ConcurrentLinearArena ring( 256u * 1024u );

        for ( U64 frame = 1u; frame <= 2u; ++frame )
        {
            ring.closeAndDrain();
            ring.reset( frame );
            ring.openAdmission();

            constexpr U32 THREADS = 8u;
            constexpr U32 ITERATIONS = 10000u;
            constexpr std::array<size_t, 8u> sizes{ 1u, 3u, 7u, 8u, 24u, 64u, 200u, 1000u };
            constexpr std::array<size_t, 6u> alignments{ 1u, 2u, 4u, 8u, 16u, 64u };

            std::vector<std::vector<std::pair<uintptr_t, size_t>>> results( THREADS );
            std::atomic_bool misaligned{ false };
            std::vector<std::thread> threads;
            for ( U32 t = 0u; t < THREADS; ++t )
            {
                threads.emplace_back( [&, t]
                {
                    auto& mine = results[t];
                    mine.reserve( ITERATIONS );
                    for ( U32 i = 0u; i < ITERATIONS; ++i )
                    {
                        const size_t bytes = sizes[( i + t ) % sizes.size()];
                        const size_t align = alignments[( i / 3u + t ) % alignments.size()];
                        U8* ptr = static_cast<U8*>( ring.allocate( bytes, align ) );
                        if ( reinterpret_cast<uintptr_t>( ptr ) % align != 0u )
                        {
                            misaligned = true;
                        }
                        std::memset( ptr, static_cast<int>( t + 1u ), bytes );
                        mine.emplace_back( reinterpret_cast<uintptr_t>( ptr ), bytes );
                    }
                } );
            }
            for ( std::thread& thread : threads )
            {
                thread.join();
            }
            CHECK_FALSE( misaligned.load() );

            std::vector<std::pair<uintptr_t, size_t>> all;
            for ( U32 t = 0u; t < THREADS; ++t )
            {
                for ( const auto& [address, bytes] : results[t] )
                {
                    const U8* ptr = reinterpret_cast<const U8*>( address );
                    bool intact = true;
                    for ( size_t i = 0u; i < bytes; ++i )
                    {
                        intact = intact && ptr[i] == static_cast<U8>( t + 1u );
                    }
                    REQUIRE( intact );
                    all.emplace_back( address, bytes );
                }
            }
            CHECK( NoOverlap( all ) );
        }
        ring.closeAndDrain();
    }

    TEST_CASE( "Ring slot lifecycle and admission serial", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();

        SECTION( "global frame ring slots" )
        {
            Memory::ResetFrameRingSlot( 0u, 100u );
            CHECK( Memory::CurrentFrameRingSlot() == 0u );
            void* p = Memory::FrameRingArena( 0u ).allocate( 32u );
            CHECK( Memory::FrameRingArena( 0u ).owns( p ) );
            CHECK( Memory::FrameRingArena( 0u ).frameGeneration() == 100u );

            Memory::EndFrameRingSlot( 0u );
            CHECK( Memory::CurrentFrameRingSlot() == Memory::INVALID_FRAME_RING_SLOT );
            CHECK_FALSE( Memory::FrameRingArena( 0u ).isOpen() );
            Memory::EndFrameRingSlot( 0u );

            Memory::ResetFrameRingSlot( 1u, 101u );
            Memory::ResetFrameRingSlot( 2u, 102u );
            CHECK_FALSE( Memory::FrameRingArena( 1u ).isOpen() );
            CHECK( Memory::CurrentFrameRingSlot() == 2u );

            Memory::Shutdown();
            CHECK( Memory::CurrentFrameRingSlot() == Memory::INVALID_FRAME_RING_SLOT );
            CHECK( Memory::FrameRingArena( 2u ).capacityBytes() == 0u );
        }

        SECTION( "stale admission is rejected before any slab access" )
        {
            Memory::ConcurrentLinearArena ring( 64u * 1024u );
            ring.openAdmission();
            const U64 oldSerial = Attorney::LinearArenaTestAccess::Serial( ring );
            CHECK( Attorney::LinearArenaTestAccess::TryAdmit( ring, oldSerial ) == Memory::AdmissionResult::ADMITTED );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 1u );
            Attorney::LinearArenaTestAccess::ReleaseAdmission( ring );

            ring.closeAndDrain();
            CHECK( Attorney::LinearArenaTestAccess::TryAdmit( ring, oldSerial ) == Memory::AdmissionResult::CLOSED );
            ring.reset( 5u );
            ring.openAdmission();
            CHECK( Attorney::LinearArenaTestAccess::TryAdmit( ring, oldSerial ) == Memory::AdmissionResult::STALE_SERIAL );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 0u );
            CHECK( Attorney::LinearArenaTestAccess::TryAdmit( ring, Attorney::LinearArenaTestAccess::Serial( ring ) ) == Memory::AdmissionResult::ADMITTED );
            Attorney::LinearArenaTestAccess::ReleaseAdmission( ring );
            ring.closeAndDrain();
        }
    }

    TEST_CASE( "Arena alignment validation accepts only non-zero powers of two", "[memory][frame-arena]" )
    {
        using Memory::detail::IsPowerOfTwo;
        constexpr size_t highBit = size_t{ 1u } << ( std::numeric_limits<size_t>::digits - 1 );

        static_assert( !IsPowerOfTwo( 0u ) );
        static_assert( IsPowerOfTwo( 1u ) );
        static_assert( IsPowerOfTwo( 2u ) );
        static_assert( !IsPowerOfTwo( 3u ) );
        static_assert( !IsPowerOfTwo( 6u ) );
        static_assert( !IsPowerOfTwo( 48u ) );
        static_assert( IsPowerOfTwo( 64u ) );
        static_assert( IsPowerOfTwo( highBit ) );
        static_assert( !IsPowerOfTwo( highBit + 1u ) );
        static_assert( !IsPowerOfTwo( std::numeric_limits<size_t>::max() ) );

        CHECK_FALSE( IsPowerOfTwo( 0u ) );
        for ( size_t align = 1u; align != 0u; align <<= 1u )
        {
            CHECK( IsPowerOfTwo( align ) );
            if ( align > 2u )
            {
                CHECK_FALSE( IsPowerOfTwo( align + 1u ) );
                CHECK_FALSE( IsPowerOfTwo( align - 1u ) );
            }
        }
    }

    TEST_CASE( "Frame arena peak statistics include rewound allocations", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();

        SECTION( "main thread" )
        {
            const size_t request = Memory::GetFrameArenaStats()._mainPeakBytes + 1024u * 1024u;
            Memory::LinearArena& arena = Memory::ThreadFrameArena();
            {
                Memory::ScopedArenaMarker marker( arena );
                (void)arena.allocate( request, 64u );
            }
            Memory::OnFrameEnd();

            const Memory::FrameArenaStats stats = Memory::GetFrameArenaStats();
            CHECK( stats._mainPeakBytes >= request );
            CHECK( stats._mainUsedBytesLastFrame < request );
        }

        SECTION( "worker thread" )
        {
            const size_t request = Memory::GetFrameArenaStats()._maxWorkerPeakBytes + 1024u * 1024u;
            std::atomic<int> phase{ 0 };
            std::thread worker( [&]
            {
                {
                    Memory::ScopedFrameArenaWorkUnit unit;
                    Memory::LinearArena& arena = Memory::ThreadFrameArena();
                    Memory::ScopedArenaMarker marker( arena );
                    (void)arena.allocate( request, 64u );
                }
                phase.store( 1, std::memory_order_release );
                WaitFor( phase, 2 );
                {
                    Memory::ScopedFrameArenaWorkUnit unit; // first unit of a newer epoch resets the arena
                    phase.store( 3, std::memory_order_release );
                    WaitFor( phase, 4 );
                }
            } );
            WaitFor( phase, 1 );
            Memory::OnFrameEnd();
            phase.store( 2, std::memory_order_release );
            WaitFor( phase, 3 );
            CHECK( Memory::GetFrameArenaStats()._maxWorkerPeakBytes >= request );
            phase.store( 4, std::memory_order_release );
            worker.join();
        }
    }

    TEST_CASE( "Nested work units inherit the enclosing unit epoch", "[memory][frame-arena]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();
        StampHookScope hook;

        std::atomic<int> phase{ 0 };
        U64 outerEpoch = 0u;
        U64 nestedEpoch = 0u;
        U64 afterNestedEpoch = 0u;
        U64 nextUnitGeneration = 0u;
        std::thread worker( [&]
        {
            {
                Memory::ScopedFrameArenaWorkUnit outer;
                outerEpoch = Memory::CurrentUnitEpoch();
                frame_vector<int> values;
                values.reserve( 4u );
                phase.store( 1, std::memory_order_release );
                WaitFor( phase, 2 );
                {
                    Memory::ScopedFrameArenaWorkUnit nested;
                    nestedEpoch = Memory::CurrentUnitEpoch();
                    values.reserve( 4096u );
                }
                afterNestedEpoch = Memory::CurrentUnitEpoch();
                values.reset_lose_memory();
            }
            {
                Memory::ScopedFrameArenaWorkUnit next;
                nextUnitGeneration = Memory::ThreadFrameArena().frameGeneration();
            }
        } );
        WaitFor( phase, 1 );
        Memory::OnFrameEnd();
        const U64 advancedEpoch = Memory::CurrentFrameEpoch();
        phase.store( 2, std::memory_order_release );
        worker.join();

        CHECK( advancedEpoch > outerEpoch );
        CHECK( nestedEpoch == outerEpoch );
        CHECK( afterNestedEpoch == outerEpoch );
        CHECK( nextUnitGeneration == advancedEpoch );
        CHECK( g_stampReports.load() == 0 );
    }

    TEST_CASE( "Overflow telemetry is owned per thread", "[memory][frame-arena][threading]" )
    {
        platformInitRunListener::PlatformInit();
        Memory::OnFrameEnd();

        SECTION( "a refreshed owner does not hide a stale one" )
        {
            TelemetrySlotFiller filler;
            const U32 staleBefore = Memory::GetFrameArenaStats()._staleThreads;

            std::atomic<int> phase{ 0 };
            std::atomic<bool> stop{ false };
            std::atomic<U64> freshEpoch{ 0u };
            std::thread stale( [&]
            {
                {
                    Memory::ScopedFrameArenaWorkUnit unit;
                    (void)Memory::ThreadFrameArena().allocate( OVERSIZE_REQUEST, 64u );
                    (void)Memory::ThreadFrameArena().allocate( OVERSIZE_REQUEST, 64u );
                }
                phase.store( 1, std::memory_order_release );
                WaitFor( phase, 2 );
                Memory::ScopedFrameArenaWorkUnit unit; // resets and publishes at the new epoch, then stays live
                phase.store( 3, std::memory_order_release );
                WaitFor( phase, 4 );
            } );
            std::thread fresh( [&]
            {
                while ( !stop.load( std::memory_order_acquire ) )
                {
                    {
                        Memory::ScopedFrameArenaWorkUnit unit;
                        freshEpoch.store( Memory::CurrentUnitEpoch(), std::memory_order_release );
                    }
                    Memory::OnThreadIdle();
                    std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
                }
            } );

            WaitFor( phase, 1 );
            Memory::OnFrameEnd();
            phase.store( 2, std::memory_order_release );
            WaitFor( phase, 3 );
            for ( U32 i = 0u; i <= Config::FrameArena::LONG_LIVED_WARNING_FRAMES; ++i )
            {
                Memory::OnFrameEnd();
            }

            const U64 finalEpoch = Memory::CurrentFrameEpoch();
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
            while ( freshEpoch.load( std::memory_order_acquire ) < finalEpoch && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            REQUIRE( freshEpoch.load( std::memory_order_acquire ) >= finalEpoch );

            CHECK( Memory::GetFrameArenaStats()._staleThreads == staleBefore + 1u );

            phase.store( 4, std::memory_order_release );
            stop.store( true, std::memory_order_release );
            stale.join();
            fresh.join();
            CHECK( Memory::GetFrameArenaStats()._staleThreads == staleBefore );
        }

        const auto verifyExitRetiresEventsOnce = []
        {
            const U64 growthBefore = Memory::GetFrameArenaStats()._growthEvents;
            std::atomic<int> phase{ 0 };
            U64 publishedPortion = 0u;
            U64 totalEvents = 0u;
            std::thread worker( [&]
            {
                {
                    Memory::ScopedFrameArenaWorkUnit unit;
                    Memory::LinearArena& arena = Memory::ThreadFrameArena();
                    for ( int i = 0; i < 4; ++i )
                    {
                        (void)arena.allocate( 1024u * 1024u, 64u );
                    }
                    publishedPortion = Attorney::LinearArenaTestAccess::GrowthEvents( arena );
                }
                phase.store( 1, std::memory_order_release );
                WaitFor( phase, 2 );
                {
                    Memory::ScopedFrameArenaWorkUnit unit; // publishes the first portion
                    Memory::LinearArena& arena = Memory::ThreadFrameArena();
                    for ( int i = 0; i < 8; ++i )
                    {
                        (void)arena.allocate( 3u * 1024u * 1024u, 64u );
                    }
                    totalEvents = Attorney::LinearArenaTestAccess::GrowthEvents( arena ); // not yet published
                }
            } );
            WaitFor( phase, 1 );
            Memory::OnFrameEnd();
            phase.store( 2, std::memory_order_release );
            worker.join();

            REQUIRE( totalEvents > publishedPortion );
            CHECK( Memory::GetFrameArenaStats()._growthEvents == growthBefore + totalEvents );
        };

        SECTION( "thread exit retires each fixed-slot event once" )
        {
            verifyExitRetiresEventsOnce();
        }

        SECTION( "thread exit retires each overflow-owner event once" )
        {
            TelemetrySlotFiller filler;
            verifyExitRetiresEventsOnce();
        }
    }

    TEST_CASE( "ConcurrentLinearArena typed construction holds admission", "[memory][frame-arena][threading]" )
    {
        platformInitRunListener::PlatformInit();

        const auto drainWaitsForConstruction = []( auto&& construct )
        {
            Memory::ConcurrentLinearArena ring( 64u * 1024u );
            ring.openAdmission();
            g_constructorsEntered.store( 0, std::memory_order_relaxed );
            g_blockConstructor.store( true, std::memory_order_release );

            std::atomic<bool> drained{ false };
            std::thread builder( [&] { construct( ring ); } );
            WaitFor( g_constructorsEntered, 1 );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 1u );

            std::thread closer( [&]
            {
                ring.closeAndDrain();
                drained.store( true, std::memory_order_release );
            } );
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 10 );
            while ( ring.isOpen() && std::chrono::steady_clock::now() < deadline )
            {
                std::this_thread::yield();
            }
            REQUIRE_FALSE( ring.isOpen() );
            std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
            CHECK_FALSE( drained.load( std::memory_order_acquire ) );

            g_blockConstructor.store( false, std::memory_order_release );
            builder.join();
            closer.join();
            CHECK( drained.load( std::memory_order_acquire ) );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 0u );
        };

        SECTION( "emplace" )
        {
            U32 value = 0u;
            drainWaitsForConstruction( [&]( Memory::ConcurrentLinearArena& ring )
            {
                value = ring.emplace<BlockingConstructed>()->_value;
            } );
            CHECK( value == 7u );
        }

        SECTION( "allocateArray" )
        {
            size_t size = 0u;
            drainWaitsForConstruction( [&]( Memory::ConcurrentLinearArena& ring )
            {
                size = ring.allocateArray<BlockingConstructed>( 3u ).size();
            } );
            CHECK( size == 3u );
        }

        SECTION( "throwing constructors release admission" )
        {
            Memory::ConcurrentLinearArena ring( 64u * 1024u );
            ring.openAdmission();
            CHECK_THROWS_AS( (void)ring.emplace<ThrowingConstructed>(), std::runtime_error );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 0u );
            CHECK_THROWS_AS( (void)ring.allocateArray<ThrowingConstructed>( 2u ), std::runtime_error );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 0u );

            ring.closeAndDrain();
            CHECK_FALSE( ring.isOpen() );
        }

        SECTION( "zero-count arrays never need admission" )
        {
            Memory::ConcurrentLinearArena ring( 64u * 1024u );
            CHECK_FALSE( ring.isOpen() );
            CHECK( ring.allocateArray<BlockingConstructed>( 0u ).empty() );
            CHECK( Attorney::LinearArenaTestAccess::ActiveWriters( ring ) == 0u );
        }
    }
} // namespace Divide
