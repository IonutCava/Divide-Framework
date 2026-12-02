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

#pragma once
#ifndef DVD_LINEAR_ARENA_H_
#define DVD_LINEAR_ARENA_H_

#include "EngineConfig.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <thread>
#include <type_traits>

#if defined(__SANITIZE_ADDRESS__)
#define DVD_FRAME_ARENA_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define DVD_FRAME_ARENA_ASAN 1
#endif
#endif

#if !defined(DVD_FRAME_ARENA_ASAN)
#define DVD_FRAME_ARENA_ASAN 0
#endif

namespace Divide
{
    namespace Attorney
    {
        class LinearArenaFrameSystem;
        class LinearArenaFrameFormat;
        class LinearArenaTestAccess;
    }

    namespace Memory
    {
        namespace detail
        {
            struct FrameArenaInternal;
        }

        constexpr bool ASAN_ACTIVE = DVD_FRAME_ARENA_ASAN != 0;

        constexpr U32 SLAB_FLAG_OVERSIZE = 1u;

        struct alignas( 64 ) ArenaSlab
        {
            ArenaSlab* _next{ nullptr };
            size_t     _capacity{ 0u };       // payload bytes (excludes header)
            size_t     _baseOffset{ 0u };     // logical offset of payload start; valid for head.._current
            Byte*      _usedEnd{ nullptr };   // top when this slab was last left (bounds poisoning)
            U64        _lastUsedReset{ 0u };  // reset index when last entered (shrink policy)
            std::atomic<size_t> _ringTop{ 0u }; // used only by ConcurrentLinearArena
            U32        _flags{ 0u };
        };

        static_assert( sizeof( ArenaSlab ) == 64u );
        static_assert( alignof( ArenaSlab ) == Config::FrameArena::SLAB_ALIGNMENT );

        [[nodiscard]] inline Byte* Payload( ArenaSlab* slab ) noexcept
        {
            return reinterpret_cast<Byte*>( slab + 1 );
        }

        struct ArenaPosition
        {
            ArenaSlab* _slab{ nullptr };
            Byte*      _top{ nullptr };
        };

        struct ArenaMarker
        {
            ArenaSlab* _slab{ nullptr };
            Byte*      _top{ nullptr };
            U64        _generation{ 0u };
        };

        struct SlabSourceCounters
        {
            U64 _allocations{ 0u };
            U64 _releases{ 0u };
            U64 _liveBytes{ 0u };
        };

        enum class AdmissionResult : U8
        {
            ADMITTED = 0u,
            CLOSED,
            SATURATED,
            STALE_SERIAL
        };

        namespace detail
        {
            [[nodiscard]] SlabSourceCounters GetSlabSourceCounters() noexcept;

            [[noreturn]] void RejectAllocationSize( size_t bytes ) noexcept;
            [[noreturn]] void RejectArrayCount( size_t count, size_t elementSize ) noexcept;

            void UnpoisonRange( const void* begin, size_t bytes ) noexcept;
            /// Fills with 0xDD (when enabled) and poisons for ASan. Safe on already-poisoned ranges.
            void PoisonRange( Byte* begin, const Byte* end ) noexcept;
            void CheckOwnerThread( const std::thread::id& owner ) noexcept;
            [[noreturn]] void RejectAlignment( size_t alignment ) noexcept;

            [[nodiscard]] constexpr bool IsPowerOfTwo( const size_t value ) noexcept
            {
                return value != 0u && ( value & ( value - 1u ) ) == 0u;
            }

            /// The bump formulas mask with ( alignment - 1 ), so non-power-of-two alignment corrupts pointers in every build
            inline void RequireValidAlignment( const size_t alignment ) noexcept
            {
                if ( !IsPowerOfTwo( alignment ) ) [[unlikely]]
                {
                    RejectAlignment( alignment );
                }
            }

            [[nodiscard]] constexpr bool IsValidArrayCount( const size_t count, const size_t elementSize ) noexcept
            {
                if ( count == 0u )
                {
                    return true;
                }
                constexpr size_t byteLimit = Config::FrameArena::MAX_SINGLE_ALLOCATION_BYTES;
                constexpr size_t diffLimit = static_cast<size_t>( std::numeric_limits<std::ptrdiff_t>::max() );
                return elementSize != 0u && count <= byteLimit / elementSize && count <= diffLimit / elementSize;
            }

            template<typename T>
            [[nodiscard]] inline size_t CheckedArrayBytes( const size_t count ) noexcept
            {
                if ( !IsValidArrayCount( count, sizeof( T ) ) ) [[unlikely]]
                {
                    RejectArrayCount( count, sizeof( T ) );
                }
                return count * sizeof( T );
            }
        } // namespace detail

        class LinearArena final : private NonCopyable, private NonMovable
        {
            friend class Attorney::LinearArenaFrameSystem;
            friend class Attorney::LinearArenaFrameFormat;
            friend class Attorney::LinearArenaTestAccess;
            friend struct ScopedArenaMarker;

        public:
            explicit LinearArena( size_t initialBytes ) noexcept; // allocates nothing
            ~LinearArena();

            [[nodiscard]] void* allocate( size_t bytes, size_t alignment = alignof( std::max_align_t ) ) noexcept;
            template<typename T, typename... Args>
            [[nodiscard]] T* emplace( Args&&... args );
            template<typename T>
            [[nodiscard]] std::span<T> allocateArray( size_t count );

            [[nodiscard]] ArenaMarker mark() const noexcept;
            void rewind( const ArenaMarker& marker ) noexcept;
            void reset( U64 newFrameGeneration ) noexcept;
            [[nodiscard]] U64 frameGeneration() const noexcept { return _generation; }

            [[nodiscard]] bool owns( const void* ptr ) const noexcept;
            [[nodiscard]] bool isLive( const void* ptr ) const noexcept;
            [[nodiscard]] bool isValid( const ArenaMarker& marker ) const noexcept;
            [[nodiscard]] size_t capacityBytes() const noexcept { return _totalCapacity; }
            [[nodiscard]] size_t usedBytes() const noexcept;
            [[nodiscard]] size_t peakBytes() const noexcept { return _windowPeak; }
            void releaseMemory() noexcept;

        private:
            struct TailReservation
            {
                Byte*      _begin{ nullptr };
                Byte*      _end{ nullptr };
                ArenaSlab* _slab{ nullptr };
            };

            [[nodiscard]] void* tryAllocate( size_t bytes, size_t alignment ) noexcept;
            [[nodiscard]] void* allocateSlow( size_t bytes, size_t alignment ) noexcept;
            void ensureCapacity( size_t need ) noexcept;
            void enterSlab( ArenaSlab* slab ) noexcept;
            void resetInternal( U64 newFrameGeneration ) noexcept;
            void shrink() noexcept;
            void updatePeak() noexcept;
            void pinIfAdvanced( size_t entryPosition ) noexcept;
            void poisonLive() noexcept;
            [[nodiscard]] static size_t PositionOf( const ArenaSlab* slab, const Byte* top ) noexcept;
            [[nodiscard]] size_t position() const noexcept { return PositionOf( _current, _top ); }

            [[nodiscard]] U32 beginScope() noexcept;
            [[nodiscard]] bool isInnermostScope( U32 depthIndex ) const noexcept { return _scopedDepth == depthIndex + 1u; }
            void endScope( U32 depthIndex, const ArenaMarker& marker ) noexcept;

            [[nodiscard]] TailReservation reserveTail( size_t minBytes, size_t windowBytes ) noexcept;
            void commitTail( const TailReservation& reservation, size_t usedBytes ) noexcept;

        private:
            Byte*      _top{ nullptr };
            Byte*      _end{ nullptr };
            ArenaSlab* _current{ nullptr };
            ArenaSlab* _head{ nullptr };
            U64        _generation{ 0u };
            U64        _resetCount{ 0u };
            ArenaPosition _pin{};
            size_t     _initialBytes{ 0u };
            size_t     _lastSlabCapacity{ 0u };
            size_t     _windowPeak{ 0u };
            size_t     _totalCapacity{ 0u };
            U64        _growthEvents{ 0u };
            U64        _oversizeEvents{ 0u };
            U64        _pinClamps{ 0u };
            U32        _scopedDepth{ 0u };
            U32        _pendingWarnings{ 0u };
            bool       _managedByFrameSystem{ false };
            std::thread::id _owner{};
        };

        using FrameArena = LinearArena;

        struct ScopedArenaMarker final : private NonCopyable, private NonMovable
        {
            explicit ScopedArenaMarker( LinearArena& arena ) noexcept;
            ScopedArenaMarker() noexcept; // current thread's frame arena
            ~ScopedArenaMarker() noexcept;

        private:
            LinearArena& _arena;
            ArenaMarker  _marker;
            U32          _depthIndex;
        };

        class ConcurrentLinearArena final : private NonCopyable, private NonMovable
        {
            friend class Attorney::LinearArenaTestAccess;

        public:
            explicit constexpr ConcurrentLinearArena( const size_t initialBytes ) noexcept
                : _initialBytes( initialBytes )
            {
            }
            ~ConcurrentLinearArena();

            /// Any thread. Fatal if the admission gate is closed.
            [[nodiscard]] void* allocate( size_t bytes, size_t alignment = alignof( std::max_align_t ) ) noexcept;
            template<typename T, typename... Args>
            [[nodiscard]] T* emplace( Args&&... args );
            template<typename T>
            [[nodiscard]] std::span<T> allocateArray( size_t count );

            /// Requires a closed and drained gate. Leaves the gate closed.
            void reset( U64 newGeneration ) noexcept;
            [[nodiscard]] U64 frameGeneration() const noexcept { return _generation.load( std::memory_order_relaxed ); }
            void releaseMemory() noexcept;

            void closeAndDrain() noexcept;
            void openAdmission() noexcept;
            [[nodiscard]] bool isOpen() const noexcept;
            [[nodiscard]] bool owns( const void* ptr ) const noexcept;

            [[nodiscard]] size_t capacityBytes() const noexcept { return _totalCapacity.load( std::memory_order_relaxed ); }
            [[nodiscard]] size_t usedBytesAtLastReset() const noexcept { return _usedAtLastReset.load( std::memory_order_relaxed ); }
            [[nodiscard]] size_t peakBytes() const noexcept { return _windowPeak; }

        private:
            static constexpr U32 CLOSED_BIT = U32{ 1u } << 31u;
            static constexpr U32 ACTIVE_MASK = ~CLOSED_BIT;

            [[nodiscard]] AdmissionResult tryAdmit( U64 requestSerial ) noexcept;
            void admitOrAbort() noexcept;
            void releaseAdmission() noexcept;
            static void ValidateRequest( size_t& bytes, size_t alignment ) noexcept;

            /// Holds admission so closeAndDrain() waits for the whole scope (e.g. placement construction)
            class AdmissionGuard final : private NonCopyable, private NonMovable
            {
            public:
                explicit AdmissionGuard( ConcurrentLinearArena& arena ) noexcept
                    : _arena( arena )
                {
                    _arena.admitOrAbort();
                }

                ~AdmissionGuard() noexcept
                {
                    _arena.releaseAdmission();
                }

            private:
                ConcurrentLinearArena& _arena;
            };
            [[nodiscard]] void* allocateAdmitted( size_t bytes, size_t alignment ) noexcept;
            [[nodiscard]] void* tryFast( ArenaSlab* slab, size_t bytes, size_t alignment ) noexcept;
            [[nodiscard]] void* allocateSlow( ArenaSlab* observed, size_t bytes, size_t alignment ) noexcept;
            void shrink() noexcept;

        private:
            std::atomic<ArenaSlab*> _current{ nullptr };
            ArenaSlab* _head{ nullptr };
            Mutex      _growthMutex;
            std::atomic<U32> _allocationState{ CLOSED_BIT };
            std::atomic<U64> _resetSerial{ 0u };
            std::atomic<U64> _generation{ 0u };
            std::atomic<size_t> _totalCapacity{ 0u };
            std::atomic<size_t> _usedAtLastReset{ 0u };
            std::atomic<U64> _growthEvents{ 0u };
            std::atomic<U64> _oversizeEvents{ 0u };
            size_t     _initialBytes;
            size_t     _lastSlabCapacity{ 0u };
            size_t     _windowPeak{ 0u };
            U64        _resetCount{ 0u };
        };
    } // namespace Memory

    namespace Attorney
    {
        /// Frame-system-only operations on thread-managed arenas
        class LinearArenaFrameSystem
        {
            static void SetManaged( Memory::LinearArena& arena ) noexcept { arena._managedByFrameSystem = true; }
            static void Reset( Memory::LinearArena& arena, const U64 generation ) noexcept { arena.resetInternal( generation ); }
            [[nodiscard]] static size_t Position( const Memory::LinearArena& arena ) noexcept { return arena.position(); }
            static void PinIfAdvanced( Memory::LinearArena& arena, const size_t entryPosition ) noexcept { arena.pinIfAdvanced( entryPosition ); }
            [[nodiscard]] static U64 GrowthEvents( const Memory::LinearArena& arena ) noexcept { return arena._growthEvents; }
            [[nodiscard]] static U64 OversizeEvents( const Memory::LinearArena& arena ) noexcept { return arena._oversizeEvents; }
            [[nodiscard]] static U64 PinClamps( const Memory::LinearArena& arena ) noexcept { return arena._pinClamps; }
            [[nodiscard]] static U32 ScopedDepth( const Memory::LinearArena& arena ) noexcept { return arena._scopedDepth; }

            friend struct ::Divide::Memory::detail::FrameArenaInternal;
        };

        /// Used by Util::FrameFormat only
        class LinearArenaFrameFormat
        {
            using TailReservation = Memory::LinearArena::TailReservation;

            [[nodiscard]] static TailReservation ReserveTail( Memory::LinearArena& arena, const size_t minBytes, const size_t windowBytes ) noexcept
            {
                return arena.reserveTail( minBytes, windowBytes );
            }
            static void CommitTail( Memory::LinearArena& arena, const TailReservation& reservation, const size_t usedBytes ) noexcept
            {
                arena.commitTail( reservation, usedBytes );
            }

            friend struct ::Divide::Memory::detail::FrameArenaInternal;
        };
    } // namespace Attorney
} // namespace Divide

#endif //DVD_LINEAR_ARENA_H_

#include "LinearArena.inl"
