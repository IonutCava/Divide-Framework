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
            return SimulationResetPolicy::UNSUPPORTED;

        case ComponentType::COUNT:
            break;
    }

    return SimulationResetPolicy::COUNT;
}

bool SimulationBaseline::active() const noexcept
{
    return _active;
}

void SimulationBaseline::begin( const size_t expectedNodeCount )
{
    _lookup.clear();
    _transforms.clear();
    _guids.clear();
    _playerCameras.clear();
    _sceneDefaults = {};
    _stats = {};

    _transforms.reserve( expectedNodeCount );
    _guids.reserve( expectedNodeCount );
    _lookup.reserve( expectedNodeCount );
    _active = true;
}

void SimulationBaseline::end() noexcept
{
    _lookup = decltype(_lookup){};
    _transforms.set_capacity( 0u );
    _guids.set_capacity( 0u );
    _playerCameras.set_capacity( 0u );
    _active = false;
}

void SimulationBaseline::captureTransform( const I64 nodeGUID, const TransformValues& authored )
{
    if ( !_active )
    {
        return;
    }

    const auto it = _lookup.find( nodeGUID );
    if ( it != _lookup.end() )
    {
        _transforms[it->second] = authored;
        return;
    }

    _lookup.try_emplace( nodeGUID, _transforms.size() );
    _transforms.push_back( authored );
    _guids.push_back( nodeGUID );
}

void SimulationBaseline::rebaseTransform( const I64 nodeGUID, const U32 transformPartsMask, const TransformValues& live )
{
    if ( !_active )
    {
        return;
    }

    const auto it = _lookup.find( nodeGUID );
    if ( it == _lookup.end() )
    {
        captureTransform( nodeGUID, live );
        return;
    }

    TransformValues& stored = _transforms[it->second];
    if ( (transformPartsMask & to_U32( TransformType::TRANSLATION )) != 0u )
    {
        stored._translation = live._translation;
    }
    if ( (transformPartsMask & to_U32( TransformType::ROTATION )) != 0u )
    {
        stored._orientation = live._orientation;
    }
    if ( (transformPartsMask & to_U32( TransformType::SCALE )) != 0u )
    {
        stored._scale = live._scale;
    }
}

void SimulationBaseline::forgetTransform( const I64 nodeGUID ) noexcept
{
    if ( !_active )
    {
        return;
    }

    const auto it = _lookup.find( nodeGUID );
    if ( it == _lookup.end() )
    {
        return;
    }

    const size_t index = it->second;
    const size_t lastIndex = _transforms.size() - 1u;
    if ( index != lastIndex )
    {
        const I64 movedGUID = _guids[lastIndex];
        _transforms[index] = _transforms[lastIndex];
        _guids[index] = movedGUID;
        _lookup[movedGUID] = index;
    }

    _transforms.pop_back();
    _guids.pop_back();
    _lookup.erase( nodeGUID );
}

const TransformValues* SimulationBaseline::findTransform( const I64 nodeGUID ) const noexcept
{
    if ( !_active )
    {
        return nullptr;
    }

    const auto it = _lookup.find( nodeGUID );
    return it != _lookup.end() ? &_transforms[it->second] : nullptr;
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
        case SceneDefaultsField::TIME_OF_DAY:             _sceneDefaults._timeOfDay = live._timeOfDay; break;
        case SceneDefaultsField::SUN_DATE:                _sceneDefaults._sunDate = live._sunDate; break;
        case SceneDefaultsField::DAY_NIGHT_SPEED_FACTOR:  _sceneDefaults._dayNightSpeedFactor = live._dayNightSpeedFactor; break;
        default: break;
    }
}

vector<SimulationBaseline::PlayerCameraDefault>& SimulationBaseline::playerCameras() noexcept
{
    return _playerCameras;
}

const vector<SimulationBaseline::PlayerCameraDefault>& SimulationBaseline::playerCameras() const noexcept
{
    return _playerCameras;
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
                          _playerCameras.capacity() * sizeof( PlayerCameraDefault ) +
                          _lookup.bucket_count() * sizeof( void* ) +
                          _lookup.size() * (sizeof( hashMap<I64, size_t>::value_type ) + sizeof( void* ));
}

} //namespace Divide
