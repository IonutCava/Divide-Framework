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
#ifndef DVD_LINEAR_ARENA_INL_
#define DVD_LINEAR_ARENA_INL_

namespace Divide::Memory
{
    inline void* LinearArena::tryAllocate( const size_t bytes, const size_t alignment ) noexcept
    {
        if ( _current == nullptr )
        {
            return nullptr;
        }
        const size_t available = to_size( _end - _top );
        const size_t padding = ( alignment - ( reinterpret_cast<uintptr_t>( _top ) & ( alignment - 1u ) ) ) & ( alignment - 1u );
        if ( padding <= available && bytes <= available - padding ) [[likely]]
        {
            Byte* const result = _top + padding;
            _top = result + bytes;
            if constexpr ( ASAN_ACTIVE )
            {
                detail::UnpoisonRange( result, bytes );
            }
            if constexpr ( Config::FrameArena::FILL_ON_ALLOCATE )
            {
                std::memset( result, 0xCD, bytes );
            }
            return result;
        }
        return nullptr;
    }

    inline void* LinearArena::allocate( size_t bytes, const size_t alignment ) noexcept
    {
        if constexpr ( Config::FrameArena::CHECK_OWNER_THREAD )
        {
            detail::CheckOwnerThread( _owner );
        }
        detail::RequireValidAlignment( alignment );
        if ( bytes == 0u ) [[unlikely]]
        {
            bytes = 1u;
        }
        if ( bytes > Config::FrameArena::MAX_SINGLE_ALLOCATION_BYTES ) [[unlikely]]
        {
            detail::RejectAllocationSize( bytes );
        }
        if ( void* result = tryAllocate( bytes, alignment ) ) [[likely]]
        {
            return result;
        }
        return allocateSlow( bytes, alignment );
    }

    inline ArenaMarker LinearArena::mark() const noexcept
    {
        return ArenaMarker{ _current, _top, _generation };
    }

    template<typename T, typename... Args>
    inline T* LinearArena::emplace( Args&&... args )
    {
        static_assert( std::is_trivially_destructible_v<T>, "LinearArena::emplace requires trivially destructible types" );
        void* mem = allocate( sizeof( T ), alignof( T ) );
        return std::construct_at( static_cast<T*>( mem ), std::forward<Args>( args )... );
    }

    template<typename T>
    inline std::span<T> LinearArena::allocateArray( const size_t count )
    {
        static_assert( std::is_trivially_destructible_v<T>, "LinearArena::allocateArray requires trivially destructible types" );
        if ( count == 0u )
        {
            return {};
        }
        const size_t bytes = detail::CheckedArrayBytes<T>( count );
        T* data = static_cast<T*>( allocate( bytes, alignof( T ) ) );
        std::uninitialized_default_construct_n( data, count );
        return std::span<T>( data, count );
    }

    template<typename T, typename... Args>
    inline T* ConcurrentLinearArena::emplace( Args&&... args )
    {
        static_assert( std::is_trivially_destructible_v<T>, "ConcurrentLinearArena::emplace requires trivially destructible types" );
        size_t bytes = sizeof( T );
        ValidateRequest( bytes, alignof( T ) );
        const AdmissionGuard guard( *this );
        void* mem = allocateAdmitted( bytes, alignof( T ) );
        return std::construct_at( static_cast<T*>( mem ), std::forward<Args>( args )... );
    }

    template<typename T>
    inline std::span<T> ConcurrentLinearArena::allocateArray( const size_t count )
    {
        static_assert( std::is_trivially_destructible_v<T>, "ConcurrentLinearArena::allocateArray requires trivially destructible types" );
        if ( count == 0u )
        {
            return {};
        }
        size_t bytes = detail::CheckedArrayBytes<T>( count );
        ValidateRequest( bytes, alignof( T ) );
        const AdmissionGuard guard( *this );
        T* data = static_cast<T*>( allocateAdmitted( bytes, alignof( T ) ) );
        std::uninitialized_default_construct_n( data, count );
        return std::span<T>( data, count );
    }

    inline ScopedArenaMarker::ScopedArenaMarker( LinearArena& arena ) noexcept
        : _arena( arena )
        , _marker( arena.mark() )
        , _depthIndex( arena.beginScope() )
    {
    }

    inline ScopedArenaMarker::~ScopedArenaMarker() noexcept
    {
        _arena.endScope( _depthIndex, _marker );
    }
} // namespace Divide::Memory

#endif //DVD_LINEAR_ARENA_INL_
