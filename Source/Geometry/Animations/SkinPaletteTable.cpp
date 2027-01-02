// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SkinPaletteTable.h"
#include "Headers/AnimationEvaluator.h"

namespace Divide::Animation
{
    namespace
    {
        constexpr size_t INITIAL_ENTRY_COUNT = 256u;

        static_assert( sizeof( mat4<F32> )      == 4u * sizeof( float4 ) );
        static_assert( sizeof( DualQuaternion ) == 2u * sizeof( float4 ) );
        // Offsets reach the shader as floats, which hold every whole number up to this one
        constexpr size_t MAX_OFFSET = size_t{ 1u } << 24u;
    } // namespace

    void SkinPaletteTable::beginFrame() noexcept
    {
        _data.clear();
        _entryCount = 0u;
        ++_frame;
    }

    U32 SkinPaletteTable::add( const std::span<const mat4<F32>> palette )
    {
        return add( palette.data(), palette.size_bytes() );
    }

    U32 SkinPaletteTable::add( const std::span<const DualQuaternion> palette )
    {
        return add( palette.data(), palette.size_bytes() );
    }

    U32 SkinPaletteTable::add( const void* const source, const size_t byteSize )
    {
        DIVIDE_ASSERT( source != nullptr && byteSize > 0u, "SkinPaletteTable: a palette needs at least one entry" );

        // Half full at most, which keeps searches short
        if ( (_entryCount + 1u) * 2u > _entries.size() )
        {
            growEntries();
        }

        Entry& entry = find( source );
        if ( entry._frame == _frame )
        {
            return entry._offset;
        }

        const size_t offset = _data.size();
        DIVIDE_ASSERT( offset < MAX_OFFSET, "SkinPaletteTable: too many palettes in one frame" );

        const float4* const values = static_cast<const float4*>( source );
        _data.insert( _data.end(), values, values + byteSize / sizeof( float4 ) );

        entry = { ._source = source, ._frame = _frame, ._offset = to_U32( offset ) };
        ++_entryCount;
        return entry._offset;
    }

    U32 SkinPaletteTable::addBindPose( const U32 entryCount, const bool useDualQuaternions )
    {
        const U32 offset = to_U32( _data.size() );
        for ( U32 i = 0u; i < entryCount; ++i )
        {
            if ( useDualQuaternions )
            {
                _data.emplace_back( 0.f, 0.f, 0.f, 1.f );
                _data.emplace_back( 0.f, 0.f, 0.f, 0.f );
            }
            else
            {
                for ( U8 row = 0u; row < 4u; ++row )
                {
                    _data.push_back( MAT4_IDENTITY.getRow( row ) );
                }
            }
        }
        return offset;
    }

    SkinPaletteTable::Entry& SkinPaletteTable::find( const void* const source ) noexcept
    {
        // Fibonacci hashing: the multiplier spreads the few varying address bits, and the top half holds the best mixed ones
        constexpr U64 MULTIPLIER = 0x9E3779B97F4A7C15ull;

        const size_t mask = _entries.size() - 1u;
        size_t index = to_size( (reinterpret_cast<uintptr_t>( source ) * MULTIPLIER) >> 32u ) & mask;
        while ( _entries[index]._frame == _frame && _entries[index]._source != source )
        {
            index = (index + 1u) & mask;
        }
        return _entries[index];
    }

    void SkinPaletteTable::growEntries()
    {
        const vector<Entry> previous = MOV( _entries );

        _entries = {};
        _entries.resize( std::max( INITIAL_ENTRY_COUNT, previous.size() * 2u ) );
        for ( const Entry& entry : previous )
        {
            if ( entry._frame == _frame )
            {
                find( entry._source ) = entry;
            }
        }
    }

} // namespace Divide::Animation
