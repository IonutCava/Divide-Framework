/*
   Copyright (c) 2018-2026 DIVIDE-Studio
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

#include "Headers/SimulationBaseline.h"

#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide
{

SimulationResetPolicy ResetPolicyFor( const ComponentType type ) noexcept
{
    switch ( type )
    {
        case ComponentType::TRANSFORM:
            return SimulationResetPolicy::AUTHORED;

        case ComponentType::ANIMATION:
        case ComponentType::RIGID_BODY:
        case ComponentType::CHARACTER_CONTROLLER:
            return SimulationResetPolicy::RUNTIME;

        case ComponentType::BOUNDS:
        case ComponentType::SELECTION:
        case ComponentType::ENVIRONMENT_PROBE:
        case ComponentType::INVERSE_KINEMATICS:
        case ComponentType::RAGDOLL:
        case ComponentType::NETWORKING:
            return SimulationResetPolicy::NONE;

        case ComponentType::RENDERING:
        case ComponentType::NAVIGATION:
        case ComponentType::UNIT:
        case ComponentType::SCRIPT:
        case ComponentType::DIRECTIONAL_LIGHT:
        case ComponentType::POINT_LIGHT:
        case ComponentType::SPOT_LIGHT:
        case ComponentType::DECAL:
        case ComponentType::HEAT_HAZE:
            return SimulationResetPolicy::UNSUPPORTED;

        case ComponentType::COUNT:
            break;
    }

    return SimulationResetPolicy::COUNT;
}

size_t SimulationBaseline::HashGUID( const I64 guid ) noexcept
{
    U64 x = static_cast<U64>( guid );
    x ^= x >> 30u;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27u;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31u;
    return static_cast<size_t>( x );
}

size_t SimulationBaseline::LookupTableSizeFor( const size_t expectedCount ) noexcept
{
    const size_t minSlots = std::max( size_t{ 16u }, expectedCount > (SIZE_MAX / 2u) ? SIZE_MAX : expectedCount * 2u );
    size_t size = 16u;
    while ( size < minSlots && size <= (SIZE_MAX / 2u) )
    {
        size <<= 1u;
    }
    return size;
}

void SimulationBaseline::rehashLookup( const size_t slotCount )
{
    _lookup.assign( slotCount, LookupSlot{} );
    for ( size_t i = 0u; i < _guids.size(); ++i )
    {
        insertLookupUnchecked( _guids[i], i );
    }
}

void SimulationBaseline::insertLookupUnchecked( const I64 guid, const size_t index ) noexcept
{
    const size_t mask = _lookup.size() - 1u;
    size_t slot = HashGUID( guid ) & mask;
    while ( _lookup[slot]._index != EMPTY_SLOT )
    {
        if ( _lookup[slot]._guid == guid )
        {
            _lookup[slot]._index = index;
            return;
        }
        slot = (slot + 1u) & mask;
    }
    _lookup[slot] = { guid, index };
}

void SimulationBaseline::insertLookup( const I64 guid, const size_t index )
{
    if ( _lookup.empty() || (_transforms.size() + 1u) * 2u > _lookup.size() )
    {
        const size_t nextSize = _lookup.empty() ? LookupTableSizeFor( _transforms.size() + 1u ) : _lookup.size() * 2u;
        rehashLookup( nextSize );
    }

    insertLookupUnchecked( guid, index );
}

size_t SimulationBaseline::findLookupSlot( const I64 guid ) const noexcept
{
    if ( _lookup.empty() )
    {
        return EMPTY_SLOT;
    }

    const size_t mask = _lookup.size() - 1u;
    size_t slot = HashGUID( guid ) & mask;
    while ( _lookup[slot]._index != EMPTY_SLOT )
    {
        if ( _lookup[slot]._guid == guid )
        {
            return slot;
        }
        slot = (slot + 1u) & mask;
    }
    return EMPTY_SLOT;
}

bool SimulationBaseline::active() const noexcept
{
    return _active;
}

void SimulationBaseline::reserve( const size_t expectedNodeCount )
{
    if ( expectedNodeCount > _transforms.capacity() )
    {
        _transforms.reserve( expectedNodeCount );
    }
    if ( expectedNodeCount > _guids.capacity() )
    {
        _guids.reserve( expectedNodeCount );
    }

    const size_t requiredSlots = LookupTableSizeFor( expectedNodeCount );
    if ( requiredSlots > _lookup.size() )
    {
        rehashLookup( requiredSlots );
    }
}

void SimulationBaseline::begin( const size_t expectedNodeCount )
{
    _transforms.clear();
    _guids.clear();
    _playerCameras.clear();
    _sceneDefaults = {};
    _stats = {};

    const size_t requiredSlots = LookupTableSizeFor( expectedNodeCount );
    if ( expectedNodeCount > _transforms.capacity() )
    {
        _transforms.reserve( expectedNodeCount );
    }
    if ( expectedNodeCount > _guids.capacity() )
    {
        _guids.reserve( expectedNodeCount );
    }
    if ( requiredSlots > _lookup.size() )
    {
        _lookup.assign( requiredSlots, LookupSlot{} );
    }
    else
    {
        std::fill( _lookup.begin(), _lookup.end(), LookupSlot{} );
    }
    _active = true;
}

void SimulationBaseline::end() noexcept
{
    _transforms.clear();
    _guids.clear();
    _playerCameras.clear();
    std::fill( _lookup.begin(), _lookup.end(), LookupSlot{} );
    _active = false;
}

void SimulationBaseline::releaseMemory() noexcept
{
    _lookup.set_capacity( 0u );
    _transforms.set_capacity( 0u );
    _guids.set_capacity( 0u );
    _playerCameras.clear();
    _active = false;
}

void SimulationBaseline::captureTransform( const I64 nodeGUID, const TransformValues& authored )
{
    if ( !_active )
    {
        return;
    }

    const size_t slot = findLookupSlot( nodeGUID );
    if ( slot != EMPTY_SLOT )
    {
        _transforms[_lookup[slot]._index] = authored;
        return;
    }

    const size_t index = _transforms.size();
    insertLookup( nodeGUID, index );
    _transforms.push_back( authored );
    _guids.push_back( nodeGUID );
}

void SimulationBaseline::rebaseTransform( const I64 nodeGUID, const U32 transformPartsMask, const TransformValues& live )
{
    if ( !_active )
    {
        return;
    }

    const size_t slot = findLookupSlot( nodeGUID );
    if ( slot == EMPTY_SLOT )
    {
        captureTransform( nodeGUID, live );
        return;
    }

    CopyTransformParts( _transforms[_lookup[slot]._index], live, transformPartsMask );
}

void SimulationBaseline::forgetTransform( const I64 nodeGUID ) noexcept
{
    if ( !_active )
    {
        return;
    }

    const size_t slot = findLookupSlot( nodeGUID );
    if ( slot == EMPTY_SLOT )
    {
        return;
    }

    const size_t index = _lookup[slot]._index;
    const size_t lastIndex = _transforms.size() - 1u;
    if ( index != lastIndex )
    {
        const I64 movedGUID = _guids[lastIndex];
        _transforms[index] = _transforms[lastIndex];
        _guids[index] = movedGUID;
        const size_t movedSlot = findLookupSlot( movedGUID );
        if ( movedSlot != EMPTY_SLOT )
        {
            _lookup[movedSlot]._index = index;
        }
    }

    _transforms.pop_back();
    _guids.pop_back();

    // Backward-shift deletion preserves linear-probe chains with zero tombstones
    const size_t mask = _lookup.size() - 1u;
    size_t hole = slot;
    size_t next = (hole + 1u) & mask;
    while ( _lookup[next]._index != EMPTY_SLOT )
    {
        const size_t ideal = HashGUID( _lookup[next]._guid ) & mask;
        const size_t distNext = (next - ideal) & mask;
        const size_t distHole = (next - hole) & mask;
        if ( distNext >= distHole )
        {
            _lookup[hole] = _lookup[next];
            hole = next;
        }
        next = (next + 1u) & mask;
    }
    _lookup[hole] = LookupSlot{};
}

const TransformValues* SimulationBaseline::findTransform( const I64 nodeGUID ) const noexcept
{
    if ( !_active )
    {
        return nullptr;
    }

    const size_t slot = findLookupSlot( nodeGUID );
    return slot != EMPTY_SLOT ? &_transforms[_lookup[slot]._index] : nullptr;
}

size_t SimulationBaseline::transformCount() const noexcept
{
    return _transforms.size();
}

SimulationBaseline::SceneDefaults& SimulationBaseline::sceneDefaults() noexcept
{
    return _sceneDefaults;
}

const SimulationBaseline::SceneDefaults& SimulationBaseline::sceneDefaults() const noexcept
{
    return _sceneDefaults;
}

void SimulationBaseline::rebaseSceneDefault( const SceneDefaultsField field, const SceneDefaults& live ) noexcept
{
    if ( !_active )
    {
        return;
    }

    switch ( field )
    {
        case SceneDefaultsField::TIME_HOUR:               _sceneDefaults._timeOfDay._hour = live._timeOfDay._hour; break;
        case SceneDefaultsField::TIME_MINUTE:             _sceneDefaults._timeOfDay._minutes = live._timeOfDay._minutes; break;
        case SceneDefaultsField::SUN_DAY:                 _sceneDefaults._sunDate._day = live._sunDate._day; break;
        case SceneDefaultsField::SUN_MONTH:               _sceneDefaults._sunDate._month = live._sunDate._month; break;
        case SceneDefaultsField::DAY_NIGHT_SPEED_FACTOR:  _sceneDefaults._dayNightSpeedFactor = live._dayNightSpeedFactor; break;
        default: break;
    }
}

SimulationBaseline::PlayerCameraList& SimulationBaseline::playerCameras() noexcept
{
    return _playerCameras;
}

const SimulationBaseline::PlayerCameraList& SimulationBaseline::playerCameras() const noexcept
{
    return _playerCameras;
}

void SimulationBaseline::rebasePlayerCamera( const U8 playerIndex, const float3& eye, const quatf& orientation ) noexcept
{
    for ( PlayerCameraDefault& camera : _playerCameras )
    {
        if ( camera._playerIndex == playerIndex )
        {
            camera._eye         = eye;
            camera._orientation = orientation;
        }
    }
}

SimulationBaseline::Stats& SimulationBaseline::stats() noexcept
{
    return _stats;
}

const SimulationBaseline::Stats& SimulationBaseline::stats() const noexcept
{
    return _stats;
}

void SimulationBaseline::refreshMemoryStat() noexcept
{
    _stats._memoryBytes = _transforms.capacity() * sizeof( TransformValues ) +
                          _guids.capacity() * sizeof( I64 ) +
                          _lookup.capacity() * sizeof( LookupSlot );
}

} //namespace Divide
