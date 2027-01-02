// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalScatter.h"

#include "Headers/DecalStore.h"

#include <numeric>

namespace Divide::Decals
{
    namespace
    {
        constexpr F32 CELL_SIZE = Config::Decals::SCATTER_CELL_SIZE;

        [[nodiscard]] F32 RangeOf( const ScatterDefinition& definition ) noexcept
        {
            constexpr F32 MAX_RANGE = Config::Decals::MAX_SCATTER_RANGE;
            return definition._range > 0.f ? std::min( definition._range, MAX_RANGE ) : MAX_RANGE;
        }
    }

    Placement ScatterPlacement( const ScatteredDecal& decal, const U16 definition ) noexcept
    {
        const float3 reference = std::abs( decal._normal.x ) < 0.9f ? WORLD_X_AXIS : WORLD_Z_AXIS;
        const float3 axisY     = Normalized( Cross( decal._normal, reference ) );
        const float3 axisX     = Cross( axisY, decal._normal );
        const F32 cosSpin      = std::cos( decal._spin.value );
        const F32 sinSpin      = std::sin( decal._spin.value );

        Placement placement{};
        placement._position   = decal._position;
        placement._axisX      = axisX * cosSpin + axisY * sinSpin;
        placement._axisY      = axisY * cosSpin - axisX * sinSpin;
        placement._axisZ      = decal._normal;
        placement._size       = decal._size;
        placement._tint       = FColour3{ decal._brightness };
        placement._definition = definition;
        return placement;
    }

    void DecalScatter::add( const std::span<const Str<64>> definitionNames, const std::span<const ScatteredDecal> decals )
    {
        DIVIDE_ASSERT( !_built, "DecalScatter: every decal is added before the set is built" );

        vector<U16> indices;
        indices.reserve( definitionNames.size() );
        for ( const Str<64>& name : definitionNames )
        {
            const auto it = std::ranges::find( _names, name );
            indices.push_back( to_U16( it - _names.begin() ) );
            if ( it == _names.end() )
            {
                _names.push_back( name );
            }
        }

        _decals.reserve( _decals.size() + decals.size() );
        for ( const ScatteredDecal& decal : decals )
        {
            DIVIDE_ASSERT( decal._definition < indices.size(), "DecalScatter: a decal names no definition" );
            _decals.push_back( decal );
            _decals.back()._definition = indices[decal._definition];
        }
    }

    void DecalScatter::build( const std::span<const ScatterDefinition> definitions )
    {
        DIVIDE_ASSERT( !_built && definitions.size() == _names.size(),
                       "DecalScatter: build once, with one definition for each name" );
        _built = true;
        _definitions.assign( definitions.data(), definitions.data() + definitions.size() );
        dvd_erase_if( _decals, [this]( const ScatteredDecal& decal )
        {
            return _definitions[decal._definition]._index == INVALID_DEFINITION;
        } );
        if ( _decals.empty() )
        {
            return;
        }

        float2 furthest = _decals.front()._position.xz();
        _origin = furthest;
        for ( const ScatteredDecal& decal : _decals )
        {
            _origin.set( std::min( _origin.x, decal._position.x ), std::min( _origin.y, decal._position.z ) );
            furthest.set( std::max( furthest.x, decal._position.x ), std::max( furthest.y, decal._position.z ) );
            _longestRange = std::max( _longestRange,
                                      RangeOf( _definitions[decal._definition] ) + BoundingRadius( decal._size ) );
        }
        _columns = to_U32( (furthest.x - _origin.x) / CELL_SIZE ) + 1u;
        _rows    = to_U32( (furthest.y - _origin.y) / CELL_SIZE ) + 1u;

        const auto cellOf = [this]( const ScatteredDecal& decal ) noexcept
        {
            return rowOf( decal._position.z ) * _columns + columnOf( decal._position.x );
        };
        // Loading adds decals in any order. Their positions put them in the same one on every run.
        std::ranges::sort( _decals, [&cellOf]( const ScatteredDecal& lhs, const ScatteredDecal& rhs ) noexcept
        {
            return std::tuple{ cellOf( lhs ), lhs._position.x, lhs._position.z, lhs._definition } <
                   std::tuple{ cellOf( rhs ), rhs._position.x, rhs._position.z, rhs._definition };
        } );

        _cellStarts.assign( to_size( _columns ) * _rows + 1u, 0u );
        for ( const ScatteredDecal& decal : _decals )
        {
            ++_cellStarts[cellOf( decal ) + 1u];
        }
        std::partial_sum( _cellStarts.begin(), _cellStarts.end(), _cellStarts.begin() );

        _slots.assign( _decals.size(), INVALID_SLOT );
        _visits.assign( _decals.size(), 0u );
        _active.reserve( Config::Decals::MAX_SCATTERED_DECALS );
        _candidates.reserve( _decals.size() );
    }

    void DecalScatter::update( DecalStore& store, const std::span<const float3> viewers )
    {
        if ( _cellStarts.empty() || viewers.size() > _viewers.size() || !viewersMoved( viewers ) )
        {
            return;
        }
        std::ranges::copy( viewers, _viewers.begin() );
        _viewerCount = to_U32( viewers.size() );

        // One visit marks what is in range and the next what keeps or gets a slot
        _visit += 2u;
        gather( viewers );
        const size_t limit = std::min( to_size( Config::Decals::MAX_SCATTERED_DECALS ),
                                       _active.size() + store.freeAuthoredCount() );
        if ( _candidates.size() > limit )
        {
            std::ranges::nth_element( _candidates, _candidates.begin() + limit, {}, &Candidate::_distance );
            _candidates.resize( limit );
        }
        for ( const Candidate& candidate : _candidates )
        {
            _visits[candidate._decal] = _visit + 1u;
        }

        dvd_erase_if( _active, [this, &store]( const U32 decal )
        {
            if ( _visits[decal] == _visit + 1u )
            {
                return false;
            }
            const bool removed = store.remove( _slots[decal] );
            DIVIDE_UNUSED( removed );
            _slots[decal] = INVALID_SLOT;
            return true;
        } );

        for ( const Candidate& candidate : _candidates )
        {
            U32& slot = _slots[candidate._decal];
            if ( slot != INVALID_SLOT )
            {
                continue;
            }
            const ScatteredDecal& decal = _decals[candidate._decal];
            slot = store.addAuthored( ScatterPlacement( decal, _definitions[decal._definition]._index ) );
            if ( slot != INVALID_SLOT )
            {
                _active.push_back( candidate._decal );
            }
        }
    }

    U32 DecalScatter::columnOf( const F32 x ) const noexcept
    {
        return to_U32( std::clamp( (x - _origin.x) / CELL_SIZE, 0.f, to_F32( _columns - 1u ) ) );
    }

    U32 DecalScatter::rowOf( const F32 z ) const noexcept
    {
        return to_U32( std::clamp( (z - _origin.y) / CELL_SIZE, 0.f, to_F32( _rows - 1u ) ) );
    }

    bool DecalScatter::viewersMoved( const std::span<const float3> viewers ) const noexcept
    {
        if ( viewers.size() != _viewerCount )
        {
            return true;
        }
        for ( size_t i = 0u; i < viewers.size(); ++i )
        {
            if ( viewers[i].distance( _viewers[i] ) > Config::Decals::SCATTER_UPDATE_DISTANCE )
            {
                return true;
            }
        }
        return false;
    }

    void DecalScatter::gather( const std::span<const float3> viewers )
    {
        _candidates.clear();
        // A decal must have its slot before it starts to show, however far a viewer moves until the next update
        const F32 reach = _longestRange + Config::Decals::SCATTER_UPDATE_DISTANCE;
        for ( const float3& viewer : viewers )
        {
            const U32 lastRow    = rowOf( viewer.z + reach );
            const U32 lastColumn = columnOf( viewer.x + reach );
            for ( U32 row = rowOf( viewer.z - reach ); row <= lastRow; ++row )
            {
                const U32 firstCell = row * _columns + columnOf( viewer.x - reach );
                const U32 lastCell  = row * _columns + lastColumn;
                for ( U32 i = _cellStarts[firstCell]; i < _cellStarts[lastCell + 1u]; ++i )
                {
                    if ( _visits[i] == _visit )
                    {
                        continue;
                    }
                    const ScatteredDecal& decal = _decals[i];
                    const F32 decalReach = RangeOf( _definitions[decal._definition] ) + BoundingRadius( decal._size ) +
                                           Config::Decals::SCATTER_UPDATE_DISTANCE;
                    F32 distance = F32_MAX;
                    for ( const float3& eye : viewers )
                    {
                        distance = std::min( distance, eye.distance( decal._position ) );
                    }
                    if ( distance <= decalReach )
                    {
                        _visits[i] = _visit;
                        _candidates.push_back( Candidate{ ._distance = distance, ._decal = i } );
                    }
                }
            }
        }
    }

} // namespace Divide::Decals
