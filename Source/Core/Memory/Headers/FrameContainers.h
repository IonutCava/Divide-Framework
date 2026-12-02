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
#ifndef DVD_FRAME_CONTAINERS_H_
#define DVD_FRAME_CONTAINERS_H_

#include "FrameArena.h"

#include <EASTL/string.h>
#include <EASTL/unordered_map.h>
#include <EASTL/vector.h>

namespace Divide::Memory
{
    namespace detail
    {
        /// Test hook: when set, a stamp mismatch is reported here instead of asserting
        using StampMismatchHandler = void ( * )( U64 stamp, U64 current ) noexcept;
        inline std::atomic<StampMismatchHandler> g_stampMismatchHandler{ nullptr };

        struct NoStamp
        {
        };

        template<bool Enabled>
        struct FrameAllocatorStamp;

        template<>
        struct FrameAllocatorStamp<true>
        {
            [[nodiscard]] static U64 get( const U64 stamp ) noexcept
            {
                return stamp;
            }

            static void check( U64& stamp ) noexcept
            {
                const U64 current = CurrentUnitEpoch();
                if ( stamp == 0u )
                {
                    stamp = current;
                }
                else if ( stamp != current )
                {
                    if ( const auto handler = g_stampMismatchHandler.load( std::memory_order_acquire ) )
                    {
                        handler( stamp, current );
                    }
                    else
                    {
                        DIVIDE_UNEXPECTED_CALL_MSG( "EASTLFrameAllocator used across frame epochs (container outlived its frame)" );
                    }
                }
            }
        };

        template<>
        struct FrameAllocatorStamp<false>
        {
            [[nodiscard]] static U64 get( const NoStamp& ) noexcept
            {
                return 0u;
            }

            static void check( NoStamp& ) noexcept
            {
            }
        };

        [[nodiscard]] constexpr bool IsPowerOfTwoAlignment( const size_t a ) noexcept
        {
            return a != 0u && ( a & ( a - 1u ) ) == 0u;
        }

        /// Shared EASTL offset-aware allocation: result - offset is aligned to `alignment`
        template<typename AllocateFn>
        [[nodiscard]] inline void* AllocateOffset( AllocateFn&& allocateBytes, const size_t n, const size_t alignment, const size_t offset ) noexcept
        {
            if ( !IsPowerOfTwoAlignment( alignment ) ) [[unlikely]]
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Frame allocator: alignment must be a non-zero power of two" );
            }
            if ( offset == 0u )
            {
                return allocateBytes( n, std::max( alignment, size_t{ 16u } ) );
            }
            if ( n > std::numeric_limits<size_t>::max() - alignment ) [[unlikely]]
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Frame allocator: size overflow" );
            }

            Byte* raw = static_cast<Byte*>( allocateBytes( n + alignment, size_t{ 16u } ) );
            const auto address = reinterpret_cast<uintptr_t>( raw );
            const size_t padding = ( alignment - ( ( address - offset ) & ( alignment - 1u ) ) ) & ( alignment - 1u );
            return raw + padding;
        }
    } // namespace detail

    /// Stateless: routes to the calling thread's ThreadFrameArena(). All instances compare equal; deallocate is a no-op.
    class EASTLFrameAllocator
    {
    public:
        EASTLFrameAllocator( const char* = nullptr ) noexcept {}
        EASTLFrameAllocator( const EASTLFrameAllocator& ) noexcept = default;
        EASTLFrameAllocator( const EASTLFrameAllocator&, const char* ) noexcept {}
        EASTLFrameAllocator& operator=( const EASTLFrameAllocator& ) noexcept = default;

        [[nodiscard]] void* allocate( const size_t n, int /*flags*/ = 0 ) noexcept
        {
            checkStamp();
            return ThreadFrameArena().allocate( n, 16u );
        }

        [[nodiscard]] void* allocate( const size_t n, const size_t alignment, const size_t offset, int /*flags*/ = 0 ) noexcept
        {
            checkStamp();
            return detail::AllocateOffset( []( const size_t bytes, const size_t align ) noexcept
                                           {
                                               return ThreadFrameArena().allocate( bytes, align );
                                           },
                                           n, alignment, offset );
        }

        void deallocate( void*, size_t ) noexcept {}

        [[nodiscard]] const char* get_name() const noexcept { return "FrameAllocator"; }
        void set_name( const char* ) noexcept {}

        [[nodiscard]] U64 stamp() const noexcept
        {
            return detail::FrameAllocatorStamp<Config::FrameArena::DEBUG_CHECKS>::get( _stamp );
        }

    private:
        void checkStamp() noexcept
        {
            detail::FrameAllocatorStamp<Config::FrameArena::DEBUG_CHECKS>::check( _stamp );
        }

    private:
        [[no_unique_address]] std::conditional_t<Config::FrameArena::DEBUG_CHECKS, U64, detail::NoStamp> _stamp{};
    };

    [[nodiscard]] inline bool operator==( const EASTLFrameAllocator&, const EASTLFrameAllocator& ) noexcept { return true; }
    [[nodiscard]] inline bool operator!=( const EASTLFrameAllocator&, const EASTLFrameAllocator& ) noexcept { return false; }

    /// Stateful, bound to one arena. Moves copy the pointer (never null the source).
    template<typename ArenaT>
    class EASTLArenaAllocator
    {
        static_assert( std::is_same_v<ArenaT, LinearArena> || std::is_same_v<ArenaT, ConcurrentLinearArena> );

    public:
        EASTLArenaAllocator( const char* = nullptr ) noexcept {}
        explicit EASTLArenaAllocator( ArenaT& arena ) noexcept : _arena( &arena ) {}
        EASTLArenaAllocator( const EASTLArenaAllocator& ) noexcept = default;
        EASTLArenaAllocator( const EASTLArenaAllocator& other, const char* ) noexcept : _arena( other._arena ) {}
        EASTLArenaAllocator& operator=( const EASTLArenaAllocator& ) noexcept = default;

        [[nodiscard]] void* allocate( const size_t n, int /*flags*/ = 0 ) noexcept
        {
            return arena().allocate( n, 16u );
        }

        [[nodiscard]] void* allocate( const size_t n, const size_t alignment, const size_t offset, int /*flags*/ = 0 ) noexcept
        {
            ArenaT& a = arena();
            return detail::AllocateOffset( [&a]( const size_t bytes, const size_t align ) noexcept
                                           {
                                               return a.allocate( bytes, align );
                                           },
                                           n, alignment, offset );
        }

        void deallocate( void*, size_t ) noexcept {}

        [[nodiscard]] const char* get_name() const noexcept { return "ArenaAllocator"; }
        void set_name( const char* ) noexcept {}

        [[nodiscard]] ArenaT* arenaPtr() const noexcept { return _arena; }

    private:
        [[nodiscard]] ArenaT& arena() noexcept
        {
            if ( _arena == nullptr ) [[unlikely]]
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "EASTLArenaAllocator used while unbound" );
            }
            return *_arena;
        }

    private:
        ArenaT* _arena{ nullptr };
    };

    template<typename ArenaT>
    [[nodiscard]] inline bool operator==( const EASTLArenaAllocator<ArenaT>& lhs, const EASTLArenaAllocator<ArenaT>& rhs ) noexcept
    {
        return lhs.arenaPtr() == rhs.arenaPtr();
    }

    template<typename ArenaT>
    [[nodiscard]] inline bool operator!=( const EASTLArenaAllocator<ArenaT>& lhs, const EASTLArenaAllocator<ArenaT>& rhs ) noexcept
    {
        return !( lhs == rhs );
    }

    namespace detail
    {
        template<typename A>
        inline constexpr bool IsFrameAllocator = std::is_same_v<A, EASTLFrameAllocator>;
        template<typename A>
        inline constexpr bool IsFrameAllocator<EASTLArenaAllocator<A>> = true;

        template<typename T, typename = void>
        struct HasAllocatorType : std::false_type
        {
        };
        template<typename T>
        struct HasAllocatorType<T, std::void_t<typename T::allocator_type>> : std::bool_constant<IsFrameAllocator<typename T::allocator_type>>
        {
        };
    } // namespace detail

    template<typename T>
    inline constexpr bool IsFrameAllocated = detail::HasAllocatorType<std::remove_cv_t<T>>::value;
} // namespace Divide::Memory

namespace Divide
{
    template<typename T>
    using frame_vector = eastl::vector<T, Memory::EASTLFrameAllocator>;

    template<typename K, typename V, typename Hash = HashType<K>, typename Pred = eastl::equal_to<K>>
    using frame_hash_map = eastl::unordered_map<K, V, Hash, Pred, Memory::EASTLFrameAllocator>;

    using frame_string = eastl::basic_string<char, Memory::EASTLFrameAllocator>;

    static_assert( !std::is_constructible_v<eastl::vector<int>, const frame_vector<int>&> );
    static_assert( !std::is_constructible_v<frame_vector<int>, const eastl::vector<int>&> );
    static_assert( Memory::IsFrameAllocated<frame_vector<int>> );
    static_assert( !Memory::IsFrameAllocated<eastl::vector<int>> );
} // namespace Divide

#endif //DVD_FRAME_CONTAINERS_H_
