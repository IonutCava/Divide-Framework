// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneScriptBindings.h"

#include "Headers/Script.h"

#include "Core/Headers/Console.h"
#include "Graphs/Headers/SceneGraph.h"

#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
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

    constexpr const char* g_callNames[] =
    {
        "findNode",
        "getPosition",
        "setPosition",
        "setRotation",
        "setScale",
        "setLightColour",
        "setLightIntensity",
        "setLightRange"
    };
}

SceneScriptBindings::SceneScriptBindings( SceneGraph* sceneGraph )
    : _structureRevision( sceneGraph != nullptr ? sceneGraph->structureRevision() : 0u )
    , _sceneGraph( sceneGraph )
{
}

eastl::span<const char* const> SceneScriptBindings::CallNames() noexcept
{
    return g_callNames;
}

bool SceneScriptBindings::registerWith( Script& script )
{
    bool ret = true;
    ret = script.registerFunction( "findNode", [this]( const eastl::string_view name ) { return findNode( name ); } ) && ret;
    ret = script.registerFunction( "getPosition", [this]( const I32 handle ) { return getPosition( handle ); } ) && ret;
    ret = script.registerFunction( "setPosition", [this]( const I32 handle, const vec3<F32> position ) { setPosition( handle, position ); } ) && ret;
    ret = script.registerFunction( "setRotation", [this]( const I32 handle, const F32 yaw, const F32 pitch, const F32 roll ) { setRotation( handle, yaw, pitch, roll ); } ) && ret;
    ret = script.registerFunction( "setScale", [this]( const I32 handle, const vec3<F32> scale ) { setScale( handle, scale ); } ) && ret;
    ret = script.registerFunction( "setLightColour", [this]( const I32 handle, const vec3<F32> colour ) { setLightColour( handle, colour ); } ) && ret;
    ret = script.registerFunction( "setLightIntensity", [this]( const I32 handle, const F32 intensity ) { setLightIntensity( handle, intensity ); } ) && ret;
    ret = script.registerFunction( "setLightRange", [this]( const I32 handle, const F32 range ) { setLightRange( handle, range ); } ) && ret;
    return ret;
}

I32 SceneScriptBindings::findNode( const eastl::string_view name )
{
    SceneGraphNode* node = _sceneGraph != nullptr ? _sceneGraph->findNode( Str<128>( name.data(), name.size() ) ) : nullptr;
    if ( node == nullptr )
    {
        Console::errorfn( "Script: findNode could not find a scene node named [ {} ]", std::string_view{ name.data(), name.size() } );
        return -1;
    }

    refreshNodes();

    const I64 guid = node->getGUID();
    for ( size_t i = 0u; i < _nodes.size(); ++i )
    {
        if ( _nodes[i]._guid == guid )
        {
            return to_I32( i );
        }
    }

    _nodes.push_back( NodeEntry{ guid, node, node->get<TransformComponent>(), FindLight( node ) } );
    return to_I32( _nodes.size() - 1u );
}

void SceneScriptBindings::refreshNodes()
{
    const U64 structureRevision = _sceneGraph->structureRevision();
    if ( structureRevision == _structureRevision )
    {
        return;
    }
    _structureRevision = structureRevision;

    // Handles are indices, so dead entries are cleared in place rather than erased
    for ( NodeEntry& node : _nodes )
    {
        if ( node._guid == -1 )
        {
            continue;
        }

        SceneGraphNode* liveNode = _sceneGraph->findNodeByGUID( node._guid );
        node = liveNode != nullptr
             ? NodeEntry{ node._guid, liveNode, liveNode->get<TransformComponent>(), FindLight( liveNode ) }
             : NodeEntry{};
    }
}

const SceneScriptBindings::NodeEntry* SceneScriptBindings::entry( const I32 handle )
{
    if ( _sceneGraph == nullptr || handle < 0 || to_size( handle ) >= _nodes.size() )
    {
        return nullptr;
    }

    refreshNodes();

    const NodeEntry& node = _nodes[to_size( handle )];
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

void SceneScriptBindings::setLightColour( const I32 handle, const vec3<F32> colour )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        node->_light->setDiffuseColour( colour );
    }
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

} //namespace Divide
