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

std::span<const char* const> SceneScriptBindings::CallNames() noexcept
{
    return g_callNames;
}

void SceneScriptBindings::registerWith( Script& script )
{
    script.registerFunction( [this]( const std::string& name ) { return findNode( name ); }, "findNode" );
    script.registerFunction( [this]( const I32 handle ) { return getPosition( handle ); }, "getPosition" );
    script.registerFunction( [this]( const I32 handle, const D64 x, const D64 y, const D64 z ) { setPosition( handle, x, y, z ); }, "setPosition" );
    script.registerFunction( [this]( const I32 handle, const D64 yaw, const D64 pitch, const D64 roll ) { setRotation( handle, yaw, pitch, roll ); }, "setRotation" );
    script.registerFunction( [this]( const I32 handle, const D64 x, const D64 y, const D64 z ) { setScale( handle, x, y, z ); }, "setScale" );
    script.registerFunction( [this]( const I32 handle, const D64 r, const D64 g, const D64 b ) { setLightColour( handle, r, g, b ); }, "setLightColour" );
    script.registerFunction( [this]( const I32 handle, const D64 intensity ) { setLightIntensity( handle, intensity ); }, "setLightIntensity" );
    script.registerFunction( [this]( const I32 handle, const D64 range ) { setLightRange( handle, range ); }, "setLightRange" );
}

I32 SceneScriptBindings::findNode( const std::string& name )
{
    SceneGraphNode* node = _sceneGraph != nullptr ? _sceneGraph->findNode( Str<128>( name.c_str() ) ) : nullptr;
    if ( node == nullptr )
    {
        Console::errorfn( "Script: findNode could not find a scene node named [ {} ]", name );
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

std::vector<D64> SceneScriptBindings::getPosition( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    if ( node == nullptr || node->_transform == nullptr )
    {
        return { 0.0, 0.0, 0.0 };
    }

    // Pending values include changes not yet applied by the transform system, such as a
    // position set earlier in the same frame
    const float3 position = Attorney::TransformComponentScript::pendingLocalValues( *node->_transform )._translation;
    return { to_D64( position.x ), to_D64( position.y ), to_D64( position.z ) };
}

void SceneScriptBindings::setPosition( const I32 handle, const D64 x, const D64 y, const D64 z )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        node->_transform->setPosition( to_F32( x ), to_F32( y ), to_F32( z ) );
    }
}

void SceneScriptBindings::setRotation( const I32 handle, const D64 yaw, const D64 pitch, const D64 roll )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        node->_transform->setRotation( Angle::DEGREES_F( to_F32( pitch ) ),
                                       Angle::DEGREES_F( to_F32( yaw ) ),
                                       Angle::DEGREES_F( to_F32( roll ) ) );
    }
}

void SceneScriptBindings::setScale( const I32 handle, const D64 x, const D64 y, const D64 z )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        node->_transform->setScale( to_F32( x ), to_F32( y ), to_F32( z ) );
    }
}

void SceneScriptBindings::setLightColour( const I32 handle, const D64 r, const D64 g, const D64 b )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        node->_light->setDiffuseColour( FColour3( to_F32( r ), to_F32( g ), to_F32( b ) ) );
    }
}

void SceneScriptBindings::setLightIntensity( const I32 handle, const D64 intensity )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        node->_light->intensity( to_F32( intensity ) );
    }
}

void SceneScriptBindings::setLightRange( const I32 handle, const D64 range )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        node->_light->range( to_F32( range ) );
    }
}

} //namespace Divide
