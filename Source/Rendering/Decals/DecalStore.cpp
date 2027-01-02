// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalStore.h"

#include "Rendering/Camera/Headers/CameraSnapshot.h"

namespace Divide::Decals
{
    namespace
    {
        constexpr U32 SLOT_BITS = 12u;
        constexpr U32 SEQUENCE_BITS = 32u;
        static_assert(Config::Decals::MAX_ACTIVE_DECALS <= 1u << SLOT_BITS, "Cull sort keys hold the slot in SLOT_BITS bits");

        [[nodiscard]] U32 QuantizeUnit( const F32 value ) noexcept
        {
            const F32 clamped = CLAMPED( value, 0.f, 1.f );
            return to_U32( clamped * 255.f + 0.5f );
        }

        [[nodiscard]] U64 SortKey( const U8 priority, const U32 sequence, const U32 slot ) noexcept
        {
            return ( to_U64( priority ) << ( SEQUENCE_BITS + SLOT_BITS ) ) | ( to_U64( sequence ) << SLOT_BITS ) | to_U64( slot );
        }

        [[nodiscard]] bool SphereInFrustum( const CameraSnapshot& camera, const float3& centre, const F32 radius ) noexcept
        {
            for ( const Plane<F32>& plane : camera._frustumPlanes )
            {
                if ( plane.signedDistanceToPoint( centre ) < -radius )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool ValidPlacementSize( const float3& size ) noexcept
        {
            for ( U8 i = 0u; i < 3u; ++i )
            {
                if ( !std::isfinite( size[i] ) || size[i] <= 0.f )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] bool ValidBlendModes( const Definition& definition ) noexcept
        {
            for ( const BlendMode mode : definition._blendModes )
            {
                if ( mode >= BlendMode::COUNT )
                {
                    return false;
                }
            }
            // The normal is a direction, not a value to scale or offset, so the shader only blends it by weight
            return definition._blendModes[to_base( Channel::NORMAL )] == BlendMode::ALPHA;
        }
    }

    RecordGPU PackRecord( const Placement& placement, const U8 projectsOntoMask ) noexcept
    {
        RecordGPU record{};
        const std::array<float3, 3> axes{ placement._axisX, placement._axisY, placement._axisZ };
        for ( U8 i = 0u; i < 3u; ++i )
        {
            const float3 row = axes[i] / placement._size[i];
            record._worldToDecal[i].set( row, -Dot( row, placement._position ) );
        }
        record._uvScaleOffset = placement._uvScaleOffset;
        record._tintOpacity.set( placement._tint, placement._opacity );
        record._packed.set( placement._spawnTimeMS,
                            std::bit_cast<U32>( placement._lifetimeMS ),
                            to_U32( placement._definition ) | ( to_U32( placement._flags ) << 16u ) | ( to_U32( projectsOntoMask ) << 24u ),
                            std::bit_cast<U32>( placement._fadeOutMS ) );
        return record;
    }

    DefinitionGPU PackDefinition( const Definition& definition ) noexcept
    {
        DefinitionGPU entry{};
        entry._fades.set( std::cos( Angle::to_RADIANS( definition._angleFadeStart ).value ),
                          std::cos( Angle::to_RADIANS( definition._angleFadeEnd ).value ),
                          definition._fadeStartDistance,
                          definition._fadeEndDistance );
        entry._parallax.set( definition._parallaxScale,
                             definition._parallaxDistance,
                             to_F32( definition._parallaxMinSteps ),
                             to_F32( definition._parallaxMaxSteps ) );

        const auto strength = [&definition]( const Channel channel ) noexcept
        {
            return QuantizeUnit( definition._strengths[to_base( channel )] );
        };
        entry._strengths.set( strength( Channel::ALBEDO ) |
                              ( strength( Channel::NORMAL ) << 8u ) |
                              ( strength( Channel::ROUGHNESS ) << 16u ) |
                              ( strength( Channel::METALNESS ) << 24u ),
                              strength( Channel::OCCLUSION ) |
                              ( strength( Channel::EMISSIVE ) << 8u ) );

        for ( U8 i = 0u; i < to_base( Channel::COUNT ); ++i )
        {
            entry._blendModes |= ( to_U32( to_base( definition._blendModes[i] ) ) & 0xFu ) << ( 4u * i );
        }
        entry._layers = to_U32( definition._colourLayer ) |
                        ( to_U32( definition._normalLayer ) << 8u ) |
                        ( to_U32( definition._surfaceLayer ) << 16u ) |
                        ( to_U32( definition._flags ) << 24u );
        return entry;
    }

    F32 BoundingRadius( const float3& size ) noexcept
    {
        return 0.5f * size.length();
    }

    DecalStore::DecalStore() noexcept
    {
        for ( U32 i = 0u; i < AUTHORED_SLOT_COUNT; ++i )
        {
            _freeAuthored[i] = AUTHORED_SLOT_COUNT - 1u - i;
        }
        _freeAuthoredCount = AUTHORED_SLOT_COUNT;
        constexpr U32 CAPACITY = Config::Decals::MAX_TRANSIENT_DECALS;
        static_assert( CAPACITY > 0u );
        for ( U32 i = 0u; i < CAPACITY; ++i )
        {
            _ring[i] = { ( i + 1u ) % CAPACITY, ( i + CAPACITY - 1u ) % CAPACITY };
        }
        _livePosition.fill( INVALID_SLOT );
        _recordDirtyRingSlots.fill( ALL_RING_SLOTS_DIRTY );
        _definitionDirtyRingSlots.fill( ALL_RING_SLOTS_DIRTY );
        for ( RecordGPU& record : _gpu._records )
        {
            record._tintOpacity.a = 0.f;
        }
    }

    U16 DecalStore::addDefinition( const Definition& definition ) noexcept
    {
        if ( _definitionCount >= Config::Decals::MAX_DECAL_DEFINITIONS || !ValidBlendModes( definition ) )
        {
            return INVALID_DEFINITION;
        }
        const U16 index = to_U16( _definitionCount++ );
        _definitions[index] = definition;
        _gpu._definitions[index] = PackDefinition( definition );
        markDefinitionDirty( index );
        return index;
    }

    bool DecalStore::updateDefinition( const U16 index, const Definition& definition ) noexcept
    {
        if ( index >= _definitionCount || !ValidBlendModes( definition ) )
        {
            return false;
        }
        const bool maskChanged = _definitions[index]._projectsOntoMask != definition._projectsOntoMask;
        _definitions[index] = definition;
        _gpu._definitions[index] = PackDefinition( definition );
        markDefinitionDirty( index );
        if ( maskChanged )
        {
            for ( U32 i = 0u; i < _liveCount; ++i )
            {
                const U32 slot = _live[i];
                if ( _placements[slot]._definition == index )
                {
                    writeSlot( slot, _placements[slot] );
                }
            }
        }
        return true;
    }

    U32 DecalStore::addAuthored( const Placement& placement ) noexcept
    {
        if ( _freeAuthoredCount == 0u || placement._definition >= _definitionCount || !ValidPlacementSize( placement._size ) )
        {
            return INVALID_SLOT;
        }
        const U32 slot = _freeAuthored[--_freeAuthoredCount];
        activate( slot, placement );
        return slot;
    }

    void DecalStore::activate( const U32 slot, const Placement& placement ) noexcept
    {
        _livePosition[slot] = _liveCount;
        _live[_liveCount++] = slot;
        _sequence[slot] = _nextSequence++;
        writeSlot( slot, placement );
    }

    U32 DecalStore::addTransient( Placement placement, const U32 gameTimeMS ) noexcept
    {
        if ( placement._definition >= _definitionCount || !ValidPlacementSize( placement._size ) ||
             !std::isfinite( placement._lifetimeMS ) || placement._lifetimeMS < 0.f || placement._lifetimeMS >= to_F32( U32_MAX ) ||
             !std::isfinite( placement._fadeOutMS ) || placement._fadeOutMS < 0.f )
        {
            return INVALID_SLOT;
        }

        const U32 slot = AUTHORED_SLOT_COUNT + _head;
        _head                  = _ring[_head]._next;
        placement._spawnTimeMS = gameTimeMS;
        if ( _transientCount == _ring.size() )
        {
            ++_evictedCount;
            _sequence[slot] = _nextSequence++;
            writeSlot( slot, placement );
        }
        else
        {
            ++_transientCount;
            activate( slot, placement );
        }
        ++_spawnedCount;
        return slot;
    }

    void DecalStore::releaseTransient( const U32 index ) noexcept
    {
        --_transientCount;
        if ( index != _head )
        {
            // Move the released slot to the front without changing the order of survivors.
            const RingLinks links = _ring[index];
            _ring[links._previous]._next = links._next;
            _ring[links._next]._previous = links._previous;
            const U32 tail = _ring[_head]._previous;
            _ring[index] = { _head, tail };
            _ring[tail]._next = index;
            _ring[_head]._previous = index;
            _head = index;
        }
    }

    void DecalStore::expireTransients( const U32 gameTimeMS ) noexcept
    {
        U32 index = _ring[_head]._previous;
        for ( U32 remaining = _transientCount; remaining > 0u; --remaining )
        {
            const U32 slot = AUTHORED_SLOT_COUNT + index;
            index = _ring[index]._previous;
            const Placement& placement = _placements[slot];
            if ( placement._lifetimeMS > 0.f && to_F32( gameTimeMS - placement._spawnTimeMS ) >= placement._lifetimeMS )
            {
                const auto removed = remove( slot );
                DIVIDE_UNUSED( removed );
            }
        }
    }

    void DecalStore::clearTransients() noexcept
    {
        while ( _transientCount > 0u )
        {
            const auto removed = remove( AUTHORED_SLOT_COUNT + _ring[_head]._previous );
            DIVIDE_UNUSED( removed );
        }
        _spawnedCount = 0u;
        _evictedCount = 0u;
    }

    bool DecalStore::update( const U32 slot, const Placement& placement ) noexcept
    {
        if ( !isLive( slot ) || placement._definition >= _definitionCount || !ValidPlacementSize( placement._size ) )
        {
            return false;
        }
        if ( slot >= AUTHORED_SLOT_COUNT )
        {
            Placement updated = placement;
            updated._spawnTimeMS = _placements[slot]._spawnTimeMS;
            updated._lifetimeMS  = _placements[slot]._lifetimeMS;
            updated._fadeOutMS   = _placements[slot]._fadeOutMS;
            writeSlot( slot, updated );
        }
        else
        {
            writeSlot( slot, placement );
        }
        return true;
    }

    bool DecalStore::remove( const U32 slot ) noexcept
    {
        if ( !isLive( slot ) )
        {
            return false;
        }
        const U32 position = _livePosition[slot];
        const U32 last = _live[--_liveCount];
        _live[position] = last;
        _livePosition[last] = position;
        _livePosition[slot] = INVALID_SLOT;
        if ( slot < AUTHORED_SLOT_COUNT )
        {
            _freeAuthored[_freeAuthoredCount++] = slot;
        }
        else
        {
            releaseTransient( slot - AUTHORED_SLOT_COUNT );
        }
        _gpu._records[slot] = {};
        _gpu._records[slot]._tintOpacity.a = 0.f;
        markRecordDirty( slot );
        return true;
    }

    bool DecalStore::isLive( const U32 slot ) const noexcept
    {
        return slot < Config::Decals::MAX_ACTIVE_DECALS && _livePosition[slot] != INVALID_SLOT;
    }

    void DecalStore::writeSlot( const U32 slot, const Placement& placement ) noexcept
    {
        _placements[slot] = placement;
        _gpu._records[slot] = PackRecord( placement, _definitions[placement._definition]._projectsOntoMask );
        _radius[slot] = BoundingRadius( placement._size );
        markRecordDirty( slot );
    }

    void DecalStore::markRecordDirty( const U32 slot ) noexcept
    {
        _recordDirtyRingSlots[slot] = ALL_RING_SLOTS_DIRTY;
    }

    void DecalStore::markDefinitionDirty( const U16 index ) noexcept
    {
        _definitionDirtyRingSlots[index] = ALL_RING_SLOTS_DIRTY;
    }

    void DecalStore::acknowledgeUploadRange( const U32 ringSlot, const UploadRange& range ) noexcept
    {
        if ( ringSlot >= MAX_RING_SLOTS || range._size == 0u )
        {
            return;
        }

        const U8 clearMask = to_U8( ~( 1u << ringSlot ) & 0xFFu );
        const size_t end = range._offset + range._size;

        const auto acknowledge = [&]( auto& dirty, const size_t baseOffset, const size_t elementSize ) noexcept
        {
            const size_t from = std::max( range._offset, baseOffset );
            const size_t to = std::min( end, baseOffset + dirty.size() * elementSize );
            if ( from >= to )
            {
                return;
            }
            // Only elements the range covers completely have their new value in the ring copy
            const size_t first = ( from - baseOffset + elementSize - 1u ) / elementSize;
            const size_t last = ( to - baseOffset ) / elementSize;
            for ( size_t i = first; i < last; ++i )
            {
                dirty[i] &= clearMask;
            }
        };
        acknowledge( _recordDirtyRingSlots, 0u, sizeof( RecordGPU ) );
        acknowledge( _definitionDirtyRingSlots, RECORDS_BYTES, sizeof( DefinitionGPU ) );
    }

    U32 DecalStore::collectUploadRanges( const U32 ringSlot, const size_t offsetAlignment, const std::span<UploadRange> rangesOut ) const noexcept
    {
        if ( ringSlot >= MAX_RING_SLOTS || rangesOut.empty() )
        {
            return 0u;
        }

        const U8 slotBit = to_U8( 1u << ringSlot );
        U32 rangeCount = 0u;
        bool overflow = false;
        const auto collect = [&]( const auto& dirtyRingSlots, const size_t baseOffset, const size_t elementSize ) noexcept
        {
            size_t runStart = SIZE_MAX;
            for ( size_t i = 0u; i <= dirtyRingSlots.size(); ++i )
            {
                const bool dirty = i < dirtyRingSlots.size() && ( dirtyRingSlots[i] & slotBit ) != 0u;
                if ( dirty && runStart == SIZE_MAX )
                {
                    runStart = i;
                }
                else if ( !dirty && runStart != SIZE_MAX )
                {
                    if ( rangeCount == rangesOut.size() )
                    {
                        overflow = true;
                        return;
                    }
                    rangesOut[rangeCount++] = { baseOffset + runStart * elementSize, ( i - runStart ) * elementSize };
                    runStart = SIZE_MAX;
                }
            }
        };
        collect( _recordDirtyRingSlots, 0u, sizeof( RecordGPU ) );
        if ( !overflow )
        {
            collect( _definitionDirtyRingSlots, RECORDS_BYTES, sizeof( DefinitionGPU ) );
        }
        if ( overflow )
        {
            rangesOut[0] = { 0u, BUFFER_BYTES };
            return 1u;
        }

        // Buffer writes must start on the buffer's offset alignment, so widen each range to it and merge any overlap
        const size_t alignment = offsetAlignment > 1u ? offsetAlignment : 1u;
        U32 mergedCount = 0u;
        for ( U32 i = 0u; i < rangeCount; ++i )
        {
            const size_t start = rangesOut[i]._offset / alignment * alignment;
            const size_t end = std::min( ( rangesOut[i]._offset + rangesOut[i]._size + alignment - 1u ) / alignment * alignment, BUFFER_BYTES );
            if ( mergedCount > 0u && start <= rangesOut[mergedCount - 1u]._offset + rangesOut[mergedCount - 1u]._size )
            {
                UploadRange& previous = rangesOut[mergedCount - 1u];
                previous._size = std::max( previous._offset + previous._size, end ) - previous._offset;
            }
            else
            {
                rangesOut[mergedCount++] = { start, end - start };
            }
        }
        return mergedCount;
    }

    ViewCullResult DecalStore::cullView( const CameraSnapshot& camera, const U32 visibleCap, const std::span<U64> scratch, const std::span<U32> visibleOut ) const noexcept
    {
        DIVIDE_ASSERT( scratch.size() >= _liveCount, "DecalStore::cullView: scratch must hold every live decal" );

        U32 passed = 0u;
        for ( U32 i = 0u; i < _liveCount && passed < scratch.size(); ++i )
        {
            const U32 slot = _live[i];
            const Placement& placement = _placements[slot];
            if ( placement._opacity <= 0.f )
            {
                continue;
            }
            const F32 radius = _radius[slot];
            if ( !SphereInFrustum( camera, placement._position, radius ) )
            {
                continue;
            }
            const Definition& definition = _definitions[placement._definition];
            if ( definition._fadeEndDistance > 0.f && placement._position.distance( camera._eye ) - radius > definition._fadeEndDistance )
            {
                continue;
            }
            scratch[passed++] = SortKey( definition._sortPriority, _sequence[slot], slot );
        }

        std::sort( scratch.begin(), scratch.begin() + passed );

        const U32 kept = std::min( { passed, visibleCap, to_U32( visibleOut.size() ) } );
        const U32 first = passed - kept;
        for ( U32 i = 0u; i < kept; ++i )
        {
            visibleOut[i] = to_U32( scratch[first + i] & ( ( 1u << SLOT_BITS ) - 1u ) );
        }
        return { kept, passed - kept };
    }

} // namespace Divide::Decals
