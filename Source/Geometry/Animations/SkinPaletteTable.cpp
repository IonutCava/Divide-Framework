// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SkinPaletteTable.h"
#include "Headers/SceneAnimator.h"

namespace Divide::Animation
{
    namespace
    {
        constexpr size_t INITIAL_ENTRY_COUNT = 256u;

        static_assert( sizeof( mat4<F32> )      == 4u * sizeof( float4 ) );
        static_assert( sizeof( DualQuaternion ) == 2u * sizeof( float4 ) );

        [[nodiscard]] U32 PaletteValueCount( const SceneAnimator& animator ) noexcept
        {
            const size_t entryCount = animator.skeleton().empty() ? size_t{ animator.boneCount() } : animator.skeleton().paletteSize();
            // Draws read at least one entry, even from a model without bones
            return to_U32( std::max( entryCount, size_t{ 1u } ) ) * (animator.useDualQuaternion() ? 2u : 4u);
        }

        void WritePalette( const std::span<const mat4<F32>> palette, const bool useDualQuaternions, const std::span<float4> valuesOut )
        {
            const size_t valuesPerEntry = useDualQuaternions ? 2u : 4u;
            const size_t entryCount     = std::min( palette.size(), valuesOut.size() / valuesPerEntry );
            if ( !useDualQuaternions )
            {
                std::memcpy( valuesOut.data(), palette.data(), entryCount * sizeof( mat4<F32> ) );
                return;
            }

            for ( size_t i = 0u; i < entryCount; ++i )
            {
                DualQuaternion entry{};
                Util::ToDualQuaternion( palette[i], entry.a, entry.b );
                valuesOut[i * 2u]      = entry.a._elements;
                valuesOut[i * 2u + 1u] = entry.b._elements;
            }
        }
    } // namespace

    void SkinPaletteTable::beginFrame() noexcept
    {
        std::swap( _current, _previous );
        _current._count = 0u;
        _current._frame = ++_frame;
        _jobs.clear();
        _layers.clear();
        _values.clear();
        _valueCount = 0u;
    }

    U32 SkinPaletteTable::add( const PoseKey& pose, const SceneAnimator& animator, const std::span<const PoseLayer> layers )
    {
        DIVIDE_ASSERT( !layers.empty() && !animator.skeleton().empty() );

        Job& job        = addJob( pose, animator );
        job._firstLayer = to_U32( _layers.size() );
        job._layerCount = to_U32( layers.size() );
        _layers.insert( _layers.end(), layers.data(), layers.data() + layers.size() );
        return job._offset;
    }

    U32 SkinPaletteTable::add( const PoseKey& pose, const SceneAnimator& animator, const std::span<const mat4<F32>> palette )
    {
        const U32 ret  = addBindPose( pose, animator );
        const Job& job = _jobs.back();
        WritePalette( palette, animator.useDualQuaternion(), { _values.data() + job._firstValue, job._valueCount } );
        return ret;
    }

    U32 SkinPaletteTable::addBindPose( const PoseKey& pose, const SceneAnimator& animator )
    {
        Job& job        = addJob( pose, animator );
        job._firstValue = to_U32( _values.size() );
        _values.resize( _values.size() + job._valueCount );

        const std::span<float4> values{ _values.data() + job._firstValue, job._valueCount };
        const size_t valuesPerEntry = animator.useDualQuaternion() ? 2u : 4u;
        for ( size_t i = 0u; i < values.size(); i += valuesPerEntry )
        {
            WritePalette( { &MAT4_IDENTITY, 1u }, animator.useDualQuaternion(), values.subspan( i, valuesPerEntry ) );
        }
        return job._offset;
    }

    void SkinPaletteTable::build( const Job& job, const std::span<float4> paletteOut )
    {
        DIVIDE_ASSERT( paletteOut.size() == job._valueCount );

        if ( job._layerCount == 0u )
        {
            std::copy_n( _values.data() + job._firstValue, job._valueCount, paletteOut.data() );
            return;
        }

        _evaluator.evaluate( job._animator->skeleton(), layers().subspan( job._firstLayer, job._layerCount ) );
        WritePalette( _evaluator.palette(), job._animator->useDualQuaternion(), paletteOut );
    }

    std::span<const float4> SkinPaletteTable::buildAll()
    {
        _built.resize( _valueCount );
        for ( const Job& job : _jobs )
        {
            build( job, { _built.data() + job._offset, job._valueCount } );
        }
        return { _built.data(), _built.size() };
    }

    SkinPaletteTable::Job& SkinPaletteTable::addJob( const PoseKey& pose, const SceneAnimator& animator )
    {
        DIVIDE_ASSERT( pose.valid() && find( pose ) == INVALID_OFFSET, "SkinPaletteTable: a pose can be added only once per frame" );

        // Half full at most, which keeps searches short
        if ( (_current._count + 1u) * 2u > _current._entries.size() )
        {
            growLookup();
        }

        Job& ret = _jobs.emplace_back( Job{ ._animator = &animator, ._offset = _valueCount, ._valueCount = PaletteValueCount( animator ) } );
        _current._entries[SlotOf( _current, pose )] = { ._pose = pose, ._frame = _current._frame, ._offset = ret._offset };
        ++_current._count;
        _valueCount += ret._valueCount;
        DIVIDE_ASSERT( _valueCount <= MAX_VALUE_COUNT, "SkinPaletteTable: too many palettes in one frame" );
        return ret;
    }

    size_t SkinPaletteTable::SlotOf( const Lookup& lookup, const PoseKey& pose ) noexcept
    {
        // Fibonacci hashing: the multiplier spreads the few bits that differ, and the top half holds the best mixed ones
        constexpr U64 MULTIPLIER = 0x9E3779B97F4A7C15ull;

        const size_t mask = lookup._entries.size() - 1u;
        size_t index = to_size( ((pose._source * MULTIPLIER ^ pose._pose) * MULTIPLIER) >> 32u ) & mask;
        while ( lookup._entries[index]._frame == lookup._frame && !(lookup._entries[index]._pose == pose) )
        {
            index = (index + 1u) & mask;
        }
        return index;
    }

    U32 SkinPaletteTable::Find( const Lookup& lookup, const PoseKey& pose ) noexcept
    {
        if ( lookup._count == 0u )
        {
            return INVALID_OFFSET;
        }

        const Entry& entry = lookup._entries[SlotOf( lookup, pose )];
        return entry._frame == lookup._frame ? entry._offset : INVALID_OFFSET;
    }

    void SkinPaletteTable::growLookup()
    {
        const vector<Entry> previous = MOV( _current._entries );

        _current._entries = {};
        _current._entries.resize( std::max( INITIAL_ENTRY_COUNT, previous.size() * 2u ) );
        for ( const Entry& entry : previous )
        {
            if ( entry._frame == _current._frame )
            {
                _current._entries[SlotOf( _current, entry._pose )] = entry;
            }
        }
    }

} // namespace Divide::Animation
