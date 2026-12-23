// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneScriptBindings.h"

#include "Headers/Script.h"

#include "Core/Headers/Console.h"
#include "Geometry/Animations/Headers/BlendedPose.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Scenes/Headers/Scene.h"

#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide {

namespace
{
    [[nodiscard]] Light* FindLight( const SceneGraphNode* node )
    {
        if ( PointLightComponent* point = node->get<PointLightComponent>() )
        {
            return point;
        }
        if ( SpotLightComponent* spot = node->get<SpotLightComponent>() )
        {
            return spot;
        }
        return node->get<DirectionalLightComponent>();
    }

    [[nodiscard]] bool IsColourInRange( const vec3<F32> colour, const F32 maxChannel ) noexcept
    {
        for ( const F32 channel : { colour.x, colour.y, colour.z } )
        {
            // Written so NaN fails the check
            if ( !(channel >= 0.f && channel <= maxChannel) )
            {
                return false;
            }
        }
        return true;
    }

    void CheckNonNegativeF32( const D64 value, const char* const error )
    {
        // Check the Luau number before narrowing so tiny negative values cannot round to zero
        if ( !std::isfinite( value ) || value < 0.0 || value > static_cast<D64>( F32_MAX ) )
        {
            throw std::invalid_argument( error );
        }
    }

    static_assert( Animation::BlendedPose::MAX_LAYERS == 4u, "The script error messages name the highest layer" );
    [[nodiscard]] U8 CheckedAnimationLayer( const I32 layer, const char* const error )
    {
        if ( layer < 1 || layer >= to_I32( Animation::BlendedPose::MAX_LAYERS ) )
        {
            throw std::invalid_argument( error );
        }
        return to_U8( layer );
    }

    constexpr const char* CALL_NAMES[] =
    {
        "findNode",
        "getPosition",
        "setPosition",
        "setRotation",
        "setScale",
        "getEmissive",
        "setEmissive",
        "setLightColour",
        "getLightIntensity",
        "setLightIntensity",
        "setLightRange",
        "getRectangleRadiance",
        "setRectangleRadiance",
        "fadeToBlack",
        "fadeFromBlack",
        "playAnimation",
        "setAnimationPlaying",
        "setAnimationSpeed",
        "setAnimationReverse",
        "setAnimationTimeOffset",
        "crossfadeAnimation",
        "playAnimationLayer",
        "stopAnimationLayer"
    };
}

SceneScriptBindings::SceneScriptBindings( SceneGraph* sceneGraph )
    : _sceneGraph( sceneGraph )
{
}

std::span<const char* const> SceneScriptBindings::CallNames() noexcept
{
    return CALL_NAMES;
}

bool SceneScriptBindings::registerWith( Script& script )
{
    bool ret = true;
    ret = script.registerFunction( "findNode", [this]( const std::string_view name ) { return findNode( name ); } ) && ret;
    ret = script.registerFunction( "getPosition", [this]( const I32 handle ) { return getPosition( handle ); } ) && ret;
    ret = script.registerFunction( "setPosition", [this]( const I32 handle, const vec3<F32> position ) { setPosition( handle, position ); } ) && ret;
    ret = script.registerFunction( "setRotation", [this]( const I32 handle, const F32 yaw, const F32 pitch, const F32 roll ) { setRotation( handle, yaw, pitch, roll ); } ) && ret;
    ret = script.registerFunction( "setScale", [this]( const I32 handle, const vec3<F32> scale ) { setScale( handle, scale ); } ) && ret;
    ret = script.registerFunction( "getEmissive", [this]( const I32 handle ) { return getEmissive( handle ); } ) && ret;
    ret = script.registerFunction( "setEmissive", [this]( const I32 handle, const vec3<F32> colour ) { setEmissive( handle, colour ); } ) && ret;
    ret = script.registerFunction( "setLightColour", [this]( const I32 handle, const vec3<F32> colour ) { setLightColour( handle, colour ); } ) && ret;
    ret = script.registerFunction( "getLightIntensity", [this]( const I32 handle ) { return getLightIntensity( handle ); } ) && ret;
    ret = script.registerFunction( "setLightIntensity", [this]( const I32 handle, const F32 intensity ) { setLightIntensity( handle, intensity ); } ) && ret;
    ret = script.registerFunction( "setLightRange", [this]( const I32 handle, const F32 range ) { setLightRange( handle, range ); } ) && ret;
    ret = script.registerFunction( "getRectangleRadiance", [this]( const I32 handle ) { return getRectangleRadiance( handle ); } ) && ret;
    ret = script.registerFunction( "setRectangleRadiance", [this]( const I32 handle, const D64 radiance ) { setRectangleRadiance( handle, radiance ); } ) && ret;
    ret = script.registerFunction( "fadeToBlack", [this, &script]( const D64 seconds ) { return fade( script, true, seconds ); } ) && ret;
    ret = script.registerFunction( "fadeFromBlack", [this, &script]( const D64 seconds ) { return fade( script, false, seconds ); } ) && ret;
    ret = script.registerFunction( "playAnimation", [this]( const I32 handle, const std::string_view name )
    {
        return playAnimation( handle, name );
    } ) && ret;
    ret = script.registerFunction( "setAnimationPlaying", [this]( const I32 handle, const bool playing )
    {
        setAnimationPlaying( handle, playing );
    } ) && ret;
    ret = script.registerFunction( "setAnimationSpeed", [this]( const I32 handle, const D64 speed )
    {
        setAnimationSpeed( handle, speed );
    } ) && ret;
    ret = script.registerFunction( "setAnimationReverse", [this]( const I32 handle, const bool reverse )
    {
        setAnimationReverse( handle, reverse );
    } ) && ret;
    ret = script.registerFunction( "setAnimationTimeOffset", [this]( const I32 handle, const D64 seconds )
    {
        setAnimationTimeOffset( handle, seconds );
    } ) && ret;
    ret = script.registerFunction( "crossfadeAnimation", [this]( const I32 handle, const std::string_view name, const D64 seconds )
    {
        return crossfadeAnimation( handle, name, seconds );
    } ) && ret;
    ret = script.registerFunction( "playAnimationLayer", [this]( const I32 handle,
                                                                 const I32 layer,
                                                                 const std::string_view name,
                                                                 const std::string_view joint,
                                                                 const D64 seconds,
                                                                 const bool looping )
    {
        return playAnimationLayer( handle, layer, name, joint, seconds, looping );
    } ) && ret;
    ret = script.registerFunction( "stopAnimationLayer", [this]( const I32 handle, const I32 layer, const D64 seconds )
    {
        stopAnimationLayer( handle, layer, seconds );
    } ) && ret;
    return ret;
}

bool SceneScriptBindings::fade( const Script& script, const bool toBlack, const D64 seconds ) const
{
    const D64 durationMS = Time::SecondsToMilliseconds<D64>( seconds );
    if ( !std::isfinite( durationMS ) || durationMS <= 0.0 )
    {
        throw std::invalid_argument( "Expected positive finite seconds representable in milliseconds" );
    }
    // A hot reload then behaves like a scene load, and a rejected reload body cannot leave a fade running
    if ( script.runningBody() )
    {
        return false;
    }
    return _sceneGraph != nullptr && _sceneGraph->parentScene().setScreenFade( toBlack, durationMS );
}

I32 SceneScriptBindings::findNode( const std::string_view name )
{
    SceneGraphNode* node = _sceneGraph != nullptr ? _sceneGraph->findNode( Str<128>( name.data(), name.size() ) ) : nullptr;
    if ( node == nullptr )
    {
        Console::errorfn( "Script: findNode could not find a scene node named [ {} ]", name );
        return -1;
    }

    const I64 guid = node->getGUID();
    for ( size_t i = 0u; i < _nodes.size(); ++i )
    {
        if ( _nodes[i]._guid == guid )
        {
            return to_I32( i );
        }
    }

    _nodes.push_back( NodeEntry{ guid, _sceneGraph->structureRevision(), node, node->get<TransformComponent>(), FindLight( node ) } );
    return to_I32( _nodes.size() - 1u );
}

const SceneScriptBindings::NodeEntry* SceneScriptBindings::entry( const I32 handle )
{
    if ( _sceneGraph == nullptr || handle < 0 || to_size( handle ) >= _nodes.size() )
    {
        return nullptr;
    }

    // Handles are indices, so a dead entry is cleared in place rather than erased
    NodeEntry& node = _nodes[to_size( handle )];
    const U64 structureRevision = _sceneGraph->structureRevision();
    if ( node._guid != -1 && node._revision != structureRevision )
    {
        SceneGraphNode* liveNode = _sceneGraph->findNodeByGUID( node._guid );
        node = liveNode != nullptr
             ? NodeEntry{ node._guid, structureRevision, liveNode, liveNode->get<TransformComponent>(), FindLight( liveNode ) }
             : NodeEntry{};
    }

    return node._node != nullptr ? &node : nullptr;
}

vec3<F32> SceneScriptBindings::getPosition( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    if ( node == nullptr || node->_transform == nullptr )
    {
        return VECTOR3_ZERO;
    }

    // Pending values include changes not yet applied by the transform system, such as a
    // position set earlier in the same frame
    return Attorney::TransformComponentScript::pendingLocalValues( *node->_transform )._translation;
}

void SceneScriptBindings::setPosition( const I32 handle, const vec3<F32> position )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        node->_transform->setPosition( position );
    }
}

void SceneScriptBindings::setRotation( const I32 handle, const F32 yaw, const F32 pitch, const F32 roll )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        node->_transform->setRotation( Angle::DEGREES_F( pitch ), Angle::DEGREES_F( yaw ), Angle::DEGREES_F( roll ) );
    }
}

void SceneScriptBindings::setScale( const I32 handle, const vec3<F32> scale )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        node->_transform->setScale( scale );
    }
}

vec3<F32> SceneScriptBindings::getEmissive( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    const RenderingComponent* rendering = node != nullptr ? node->_node->get<RenderingComponent>() : nullptr;
    return rendering != nullptr ? rendering->getEmissive() : VECTOR3_ZERO;
}

void SceneScriptBindings::setEmissive( const I32 handle, const vec3<F32> colour )
{
    const NodeEntry* node = entry( handle );
    RenderingComponent* rendering = node != nullptr ? node->_node->get<RenderingComponent>() : nullptr;
    if ( rendering == nullptr || rendering->getMaterialInstance() == INVALID_HANDLE<Material> )
    {
        return;
    }

    if ( !IsColourInRange( colour, F32_MAX ) )
    {
        throw std::invalid_argument( "setEmissive: each colour channel must be finite and non-negative" );
    }
    rendering->setEmissiveOverride( colour );
}

void SceneScriptBindings::setLightColour( const I32 handle, const vec3<F32> colour )
{
    const NodeEntry* node = entry( handle );
    if ( node == nullptr || node->_light == nullptr )
    {
        return;
    }

    if ( !IsColourInRange( colour, 1.f ) )
    {
        throw std::invalid_argument( "setLightColour: each colour channel must be finite and in [0, 1]" );
    }
    node->_light->setDiffuseColour( colour );
}

F32 SceneScriptBindings::getLightIntensity( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    return node != nullptr && node->_light != nullptr ? node->_light->intensity() : 0.f;
}

void SceneScriptBindings::setLightIntensity( const I32 handle, const F32 intensity )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        node->_light->intensity( intensity );
    }
}

void SceneScriptBindings::setLightRange( const I32 handle, const F32 range )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        node->_light->range( range );
    }
}

bool SceneScriptBindings::playAnimation( const I32 handle, const std::string_view name )
{
    const NodeEntry* const node = entry( handle );
    return node != nullptr && AnimationComponent::PlayCharacterAnimation( node->_node, name );
}

void SceneScriptBindings::setAnimationPlaying( const I32 handle, const bool playing )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        AnimationComponent::SetCharacterPlaying( node->_node, playing );
    }
}

void SceneScriptBindings::setAnimationSpeed( const I32 handle, const D64 speed )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        CheckNonNegativeF32( speed, "setAnimationSpeed: the speed must be finite, non-negative and in float range" );
        AnimationComponent::SetCharacterSpeed( node->_node, to_F32( speed ) );
    }
}

void SceneScriptBindings::setAnimationReverse( const I32 handle, const bool reverse )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        AnimationComponent::SetCharacterReverse( node->_node, reverse );
    }
}

void SceneScriptBindings::setAnimationTimeOffset( const I32 handle, const D64 seconds )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        CheckNonNegativeF32( seconds,
                             "setAnimationTimeOffset: the offset must be finite, non-negative and in float range" );
        AnimationComponent::SetCharacterTimeOffset( node->_node, to_F32( seconds ) );
    }
}

bool SceneScriptBindings::crossfadeAnimation( const I32 handle, const std::string_view name, const D64 seconds )
{
    const NodeEntry* const node = entry( handle );
    if ( node == nullptr )
    {
        return false;
    }

    CheckNonNegativeF32( seconds, "crossfadeAnimation: the fade must be finite, non-negative and in float range" );
    return AnimationComponent::CrossfadeCharacterAnimation( node->_node, name, to_F32( seconds ) );
}

bool SceneScriptBindings::playAnimationLayer( const I32 handle,
                                              const I32 layer,
                                              const std::string_view name,
                                              const std::string_view joint,
                                              const D64 seconds,
                                              const bool looping )
{
    const NodeEntry* const node = entry( handle );
    if ( node == nullptr )
    {
        return false;
    }

    const U8 index = CheckedAnimationLayer( layer, "playAnimationLayer: the layer must be from 1 to 3" );
    CheckNonNegativeF32( seconds, "playAnimationLayer: the fade must be finite, non-negative and in float range" );
    return AnimationComponent::PlayCharacterLayer( node->_node,
                                                   index,
                                                   name,
                                                   {
                                                       ._joint       = joint,
                                                       ._fadeSeconds = to_F32( seconds ),
                                                       ._loop        = looping
                                                   } );
}

void SceneScriptBindings::stopAnimationLayer( const I32 handle, const I32 layer, const D64 seconds )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        const U8 index = CheckedAnimationLayer( layer, "stopAnimationLayer: the layer must be from 1 to 3" );
        CheckNonNegativeF32( seconds, "stopAnimationLayer: the fade must be finite, non-negative and in float range" );
        AnimationComponent::StopCharacterLayer( node->_node, index, to_F32( seconds ) );
    }
}

RectangleEmitter* SceneScriptBindings::activeRectangle( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    if ( node == nullptr || node->_light == nullptr || node->_light->getLightType() != LightType::POINT )
    {
        return nullptr;
    }

    RectangleEmitter& rectangle = static_cast<PointLightComponent*>(node->_light)->rectangle();
    return rectangle.active() ? &rectangle : nullptr;
}

F32 SceneScriptBindings::getRectangleRadiance( const I32 handle )
{
    const RectangleEmitter* rectangle = activeRectangle( handle );
    return rectangle != nullptr ? rectangle->_radiance : 0.f;
}

void SceneScriptBindings::setRectangleRadiance( const I32 handle, const D64 radiance )
{
    RectangleEmitter* rectangle = activeRectangle( handle );
    if ( rectangle == nullptr )
    {
        return;
    }

    CheckNonNegativeF32( radiance,
                         "setRectangleRadiance: radiance must be finite, non-negative and in float range" );
    rectangle->_radiance = to_F32( radiance );
}

} //namespace Divide
