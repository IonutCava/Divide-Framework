// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneScript.h"
#include "Core/Math/Headers/MathHelper.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
bool SceneScript::EnabledFor( const XML::Node& projectConfig, const std::string_view sceneName ) noexcept
{
    for ( const XML::Node scene : projectConfig.child( "sceneScripts" ).children( "scene" ) )
    {
        if ( !sceneName.empty() && scene.text() == sceneName )
        {
            return true;
        }
    }
    return false;
}

SceneScript::SceneScript( const ResourcePath& sceneDirectory, SceneGraph* graph )
    : _bindings( graph )
    , _script( (sceneDirectory / "scripts/scene.luau").string() )
{
    if ( _bindings.registerWith( _script ) )
    {
        _update    = _script.followFunction( "updateScene" );
        _evaluated = _bindings.evaluateBody( _script );
    }
}

bool SceneScript::update( const U64 deltaTimeUS )
{
    // The editor can still run the scene update loop while game time is paused.
    if ( deltaTimeUS == 0u )
    {
        return true;
    }
    _bindings.onTick();
    return _script.call( _update, Time::MicrosecondsToSeconds<D64>( deltaTimeUS ) );
}
}
