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

#if defined(MI_OVERRIDE) || defined(MIMALLOC_NEW_DELETE_H)
#error "GlobalAllocationObserver.cpp conflicts with mimalloc new/delete replacement."
#endif

#if DVD_ALLOCATION_GLOBAL_OBSERVER

#include <algorithm>
#include <cstdlib>
#include <new>

#if defined(_MSC_VER)
#include <malloc.h>
#endif

namespace
{
    [[nodiscard]] void* AllocateUnaligned( const std::size_t size )
    {
        Divide::Memory::ScopedHeapSeam seam( Divide::Memory::AllocationOrigin::GLOBAL_NEW, size );
        const std::size_t allocSize = ( size == 0u ) ? 1u : size;

        while ( true )
        {
            if ( void* ptr = std::malloc( allocSize ) )
            {
                return ptr;
            }

            if ( std::new_handler handler = std::get_new_handler() )
            {
                handler();
            }
            else
            {
                throw std::bad_alloc();
            }
        }
    }

    [[nodiscard]] void* AllocateAligned( const std::size_t size, const std::align_val_t align )
    {
        Divide::Memory::ScopedHeapSeam seam( Divide::Memory::AllocationOrigin::GLOBAL_NEW, size );
        const std::size_t allocSize = ( size == 0u ) ? 1u : size;
        const std::size_t requestedAlign = static_cast<std::size_t>( align );

        while ( true )
        {
            void* ptr = nullptr;
#if defined(_MSC_VER)
            const std::size_t alignment = ( requestedAlign == 0u ) ? sizeof( void* ) : requestedAlign;
            ptr = _aligned_malloc( allocSize, alignment );
#else
            const std::size_t alignment = std::max( requestedAlign, sizeof( void* ) );
            if ( posix_memalign( &ptr, alignment, allocSize ) != 0 )
            {
                ptr = nullptr;
            }
#endif
            if ( ptr != nullptr )
            {
                return ptr;
            }

            if ( std::new_handler handler = std::get_new_handler() )
            {
                handler();
            }
            else
            {
                throw std::bad_alloc();
            }
        }
    }

    void DeallocateUnaligned( void* ptr ) noexcept
    {
        std::free( ptr );
    }

    void DeallocateAligned( void* ptr ) noexcept
    {
#if defined(_MSC_VER)
        _aligned_free( ptr );
#else
        std::free( ptr );
#endif
    }
} // namespace

void* operator new( const std::size_t size )
{
    return AllocateUnaligned( size );
}

void* operator new[]( const std::size_t size )
{
    return AllocateUnaligned( size );
}

void* operator new( const std::size_t size, const std::nothrow_t& ) noexcept
{
    try
    {
        return ::operator new( size );
    }
    catch ( ... )
    {
        return nullptr;
    }
}

void* operator new[]( const std::size_t size, const std::nothrow_t& ) noexcept
{
    try
    {
        return ::operator new[]( size );
    }
    catch ( ... )
    {
        return nullptr;
    }
}

void* operator new( const std::size_t size, const std::align_val_t align )
{
    return AllocateAligned( size, align );
}

void* operator new[]( const std::size_t size, const std::align_val_t align )
{
    return AllocateAligned( size, align );
}

void* operator new( const std::size_t size, const std::align_val_t align, const std::nothrow_t& ) noexcept
{
    try
    {
        return ::operator new( size, align );
    }
    catch ( ... )
    {
        return nullptr;
    }
}

void* operator new[]( const std::size_t size, const std::align_val_t align, const std::nothrow_t& ) noexcept
{
    try
    {
        return ::operator new[]( size, align );
    }
    catch ( ... )
    {
        return nullptr;
    }
}

void operator delete( void* ptr ) noexcept
{
    DeallocateUnaligned( ptr );
}

void operator delete[]( void* ptr ) noexcept
{
    DeallocateUnaligned( ptr );
}

void operator delete( void* ptr, const std::size_t ) noexcept
{
    DeallocateUnaligned( ptr );
}

void operator delete[]( void* ptr, const std::size_t ) noexcept
{
    DeallocateUnaligned( ptr );
}

void operator delete( void* ptr, const std::nothrow_t& ) noexcept
{
    DeallocateUnaligned( ptr );
}

void operator delete[]( void* ptr, const std::nothrow_t& ) noexcept
{
    DeallocateUnaligned( ptr );
}

void operator delete( void* ptr, const std::align_val_t ) noexcept
{
    DeallocateAligned( ptr );
}

void operator delete[]( void* ptr, const std::align_val_t ) noexcept
{
    DeallocateAligned( ptr );
}

void operator delete( void* ptr, const std::size_t, const std::align_val_t ) noexcept
{
    DeallocateAligned( ptr );
}

void operator delete[]( void* ptr, const std::size_t, const std::align_val_t ) noexcept
{
    DeallocateAligned( ptr );
}

void operator delete( void* ptr, const std::align_val_t, const std::nothrow_t& ) noexcept
{
    DeallocateAligned( ptr );
}

void operator delete[]( void* ptr, const std::align_val_t, const std::nothrow_t& ) noexcept
{
    DeallocateAligned( ptr );
}

#endif // DVD_ALLOCATION_GLOBAL_OBSERVER
