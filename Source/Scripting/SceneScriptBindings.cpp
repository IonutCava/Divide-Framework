// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/SceneScriptBindings.h"

#include "Headers/Script.h"
#include "Headers/SceneSounds.h"
#include "Rendering/Decals/Headers/DecalPool.h"

#include "Core/Headers/Console.h"
#include "Core/Headers/PlatformContext.h"
#include "Utility/Headers/Localization.h"
#include "Dynamics/Entities/Particles/Headers/ParticleEmitter.h"
#include "Geometry/Animations/Headers/BlendedPose.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Scenes/Headers/Scene.h"

#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/HeatHazeComponent.h"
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

    [[nodiscard]] bool IsColourInRange( const FColour3 colour, const F32 maxChannel ) noexcept
    {
        for ( const F32 channel : { colour.r, colour.g, colour.b } )
        {
            // Written so NaN fails the check
            if ( !(channel >= 0.f && channel <= maxChannel) )
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool IsNonNegativeF32( const D64 value ) noexcept
    {
        // Check before narrowing so tiny negative Luau numbers cannot round to zero.
        return value >= 0.0 && value <= F32_MAX;
    }

    void CheckFinite( const F32 value )
    {
        if ( !std::isfinite( value ) )
        {
            throw std::invalid_argument( "Expected a finite number" );
        }
    }

    [[nodiscard]] F32 CheckedAnimationFade( const D64 seconds )
    {
        if ( !IsNonNegativeF32( seconds ) )
        {
            throw std::invalid_argument( LOCALE_TEXT( "ERROR_SCRIPT_ANIMATION_FADE" ) );
        }
        return to_F32( seconds );
    }

    static_assert( Animation::BlendedPose::MAX_LAYERS == 4u, "The script error message names the highest layer" );
    [[nodiscard]] U8 CheckedAnimationLayer( const I32 layer )
    {
        if ( layer < 1 || layer >= to_I32( Animation::BlendedPose::MAX_LAYERS ) )
        {
            throw std::invalid_argument( LOCALE_TEXT( "ERROR_SCRIPT_ANIMATION_LAYER" ) );
        }
        return to_U8( layer );
    }

    constexpr const char* CALL_NAMES[] =
    {
        "spawnDecal",
        "findNode",
        "getPosition",
        "setPosition",
        "setRotation",
        "setScale",
        "snapTransform",
        "getEmissive",
        "setEmissive",
        "setLightColour",
        "getLightIntensity",
        "setLightIntensity",
        "setLightRange",
        "getRectangleRadiance",
        "setRectangleRadiance",
        "getHeatHazeStrength",
        "setHeatHazeStrength",
        "setHeatHazeEnabled",
        "emitParticleBurst",
        "fadeToBlack",
        "fadeFromBlack",
        "getCameraPosition",
        "preloadSound",
        "playSound",
        "playSoundAt",
        "loopSound",
        "loopSoundAt",
        "stopLoop",
        "playAnimation",
        "setAnimationPlaying",
        "setAnimationSpeed",
        "setAnimationReverse",
        "setAnimationTimeOffset",
        "crossfadeAnimation",
        "playAnimationLayer",
        "stopAnimationLayer",
        "setPlayerDepthOfField",
        "setPlayerBokeh",
        "setPlayerMotionBlur",
        "setPlayerNoise",
        "setPlayerVignette",
        "setPlayerUnderwater",
        "setPlayerFade",
        "clearPlayerEffect",
        "clearPlayerEffects",
        "getLocaleString"
    };
}

SceneScriptBindings::SceneScriptBindings( SceneGraph* sceneGraph, FindPlayerEffects&& findPlayerEffects )
    : _findPlayerEffects( MOV( findPlayerEffects ) )
    , _sounds( sceneGraph != nullptr ? std::make_unique<SceneSounds>( sceneGraph->parentScene().context().sfx() ) : nullptr )
    , _sceneGraph( sceneGraph )
{
}

std::span<const char* const> SceneScriptBindings::CallNames() noexcept
{
    return CALL_NAMES;
}

bool SceneScriptBindings::registerWith( Script& script )
{
    bool ret = true;
    const auto spawn = [this, &script]( const std::string_view name,
                                        const float3 position,
                                        const float3 yawPitchRoll,
                                        const float3 size,
                                        const F32 seconds,
                                        const I32 handle,
                                        const I32 variant )
    {
        if ( _sceneGraph == nullptr || script.runningBody() || seconds < 0.f || !( seconds < 4294967.f ) ||
             variant < 0 || variant > U16_MAX || handle < -1 )
        {
            return false;
        }
        for ( U8 i = 0u; i < 3u; ++i )
        {
            if ( !std::isfinite( position[i] ) || !std::isfinite( yawPitchRoll[i] ) ||
                 !( size[i] > 0.f && size[i] <= Config::Decals::MAX_AUTHORED_SIZE ) )
            {
                return false;
            }
        }
        const NodeEntry* owner = handle == -1 ? nullptr : entry( handle );
        if ( handle != -1 && ( owner == nullptr || owner->_transform == nullptr ) )
        {
            return false;
        }
        DecalPool& pool = *_sceneGraph->parentScene().decalPool();
        Decals::Placement placement{};
        placement._definition = pool.findDefinition( name );
        if ( placement._definition == Decals::INVALID_DEFINITION )
        {
            return false;
        }
        const auto& asset = pool.definitionAsset( placement._definition );
        const quatf rotation( Angle::to_RADIANS( Angle::DEGREES_F( yawPitchRoll.y ) ),
                              Angle::to_RADIANS( Angle::DEGREES_F( yawPitchRoll.x ) ),
                              Angle::to_RADIANS( Angle::DEGREES_F( yawPitchRoll.z ) ) );
        placement._position      = position;
        placement._size          = size;
        placement._axisX         = rotation * WORLD_X_AXIS;
        placement._axisY         = rotation * WORLD_Y_AXIS;
        placement._axisZ         = rotation * WORLD_Z_AXIS;
        placement._lifetimeMS    = seconds * 1000.f;
        placement._fadeOutMS     = std::min( 500.f, placement._lifetimeMS );
        placement._uvScaleOffset = Decals::SheetCellUVScaleOffset( asset._sheetColumns, asset._sheetRows, to_U16( variant ) );
        return pool.spawnDecal( 0u, placement, owner != nullptr ? owner->_guid : -1 );
    };
    ret = script.registerFunction( "spawnDecal", spawn ) && ret;
    ret = script.registerFunction( "findNode", [this]( const std::string_view name ) { return findNode( name ); } ) && ret;
    ret = script.registerFunction( "getPosition", [this]( const I32 handle ) { return getPosition( handle ); } ) && ret;
    ret = script.registerFunction( "setPosition", [this]( const I32 handle, const vec3<F32> position ) { setPosition( handle, position ); } ) && ret;
    ret = script.registerFunction( "setRotation", [this]( const I32 handle, const F32 yaw, const F32 pitch, const F32 roll ) { setRotation( handle, yaw, pitch, roll ); } ) && ret;
    ret = script.registerFunction( "setScale", [this]( const I32 handle, const vec3<F32> scale ) { setScale( handle, scale ); } ) && ret;
    ret = script.registerFunction( "snapTransform", [this]( const I32 handle ) { snapTransform( handle ); } ) && ret;
    ret = script.registerFunction( "getEmissive", [this]( const I32 handle ) { return getEmissive( handle ); } ) && ret;
    ret = script.registerFunction( "setEmissive", [this]( const I32 handle, const FColour3 colour ) { setEmissive( handle, colour ); } ) && ret;
    ret = script.registerFunction( "setLightColour", [this]( const I32 handle, const FColour3 colour ) { setLightColour( handle, colour ); } ) && ret;
    ret = script.registerFunction( "getLightIntensity", [this]( const I32 handle ) { return getLightIntensity( handle ); } ) && ret;
    ret = script.registerFunction( "setLightIntensity", [this]( const I32 handle, const F32 intensity ) { setLightIntensity( handle, intensity ); } ) && ret;
    ret = script.registerFunction( "getHeatHazeStrength", [this]( const I32 handle ) { return getHeatHazeStrength( handle ); } ) && ret;
    ret = script.registerFunction( "setHeatHazeStrength", [this]( const I32 handle, const F32 strength ) { setHeatHazeStrength( handle, strength ); } ) && ret;
    ret = script.registerFunction( "setHeatHazeEnabled", [this]( const I32 handle, const bool enabled ) { setHeatHazeEnabled( handle, enabled ); } ) && ret;
    ret = script.registerFunction( "setLightRange", [this]( const I32 handle, const F32 range ) { setLightRange( handle, range ); } ) && ret;
    ret = script.registerFunction( "getRectangleRadiance", [this]( const I32 handle ) { return getRectangleRadiance( handle ); } ) && ret;
    ret = script.registerFunction( "setRectangleRadiance", [this]( const I32 handle, const D64 radiance ) { setRectangleRadiance( handle, radiance ); } ) && ret;
    ret = script.registerFunction( "emitParticleBurst", [this, &script]( const D64 handle, const D64 count )
    {
        return emitParticleBurst( script, handle, count );
    } ) && ret;
    ret = script.registerFunction( "fadeToBlack", [this, &script]( const D64 seconds ) { return fade( script, true, seconds ); } ) && ret;
    ret = script.registerFunction( "fadeFromBlack", [this, &script]( const D64 seconds ) { return fade( script, false, seconds ); } ) && ret;
    ret = script.registerFunction( "getCameraPosition", [this, &script]() { return getCameraPosition( script ); } ) && ret;
    ret = script.registerFunction( "preloadSound", [this]( const std::string_view name )
    {
        if ( _sounds != nullptr )
        {
            _sounds->preload( name );
        }
    } ) && ret;
    ret = script.registerFunction( "playSound", [this, &script]( const std::string_view name, const F32 volume )
    {
        return _sounds != nullptr && !script.runningBody() && _sounds->play( name, nullptr, volume );
    } ) && ret;
    ret = script.registerFunction( "playSoundAt", [this, &script]( const std::string_view name, const vec3<F32> position, const F32 volume )
    {
        const float3 worldPosition{ position };
        return _sounds != nullptr && !script.runningBody() && _sounds->play( name, &worldPosition, volume );
    } ) && ret;
    ret = script.registerFunction( "loopSound", [this]( const std::string_view name, const F32 volume )
    {
        if ( _sounds != nullptr )
        {
            _sounds->loop( name, nullptr, volume );
        }
    } ) && ret;
    ret = script.registerFunction( "loopSoundAt", [this]( const std::string_view name, const vec3<F32> position, const F32 volume )
    {
        if ( _sounds != nullptr )
        {
            const float3 worldPosition{ position };
            _sounds->loop( name, &worldPosition, volume );
        }
    } ) && ret;
    ret = script.registerFunction( "stopLoop", [this]( const std::string_view name )
    {
        if ( _sounds != nullptr )
        {
            _sounds->stopLoop( name );
        }
    } ) && ret;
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
    ret = script.registerFunction( "crossfadeAnimation", [this, &script]( const I32 handle, const std::string_view name, const D64 seconds )
    {
        return !script.runningBody() && crossfadeAnimation( handle, name, seconds );
    } ) && ret;
    ret = script.registerFunction( "playAnimationLayer", [this, &script]( const I32 handle,
                                                                          const I32 layer,
                                                                          const std::string_view name,
                                                                          const std::string_view joint,
                                                                          const D64 seconds,
                                                                          const bool looping )
    {
        return !script.runningBody() && playAnimationLayer( handle, layer, name, joint, seconds, looping );
    } ) && ret;
    ret = script.registerFunction( "stopAnimationLayer", [this, &script]( const I32 handle, const I32 layer, const D64 seconds )
    {
        if ( !script.runningBody() )
        {
            stopAnimationLayer( handle, layer, seconds );
        }
    } ) && ret;
    ret = script.registerFunction( "setPlayerDepthOfField", [this, &script]( const I32 player, const F32 strength, const F32 focus, const vec3<F32> nearSide, const vec3<F32> farSide )
    {
        for ( const F32 value : { strength, focus, nearSide.x, nearSide.y, nearSide.z, farSide.x, farSide.y, farSide.z } )
        {
            CheckFinite( value );
        }
        return changePlayerEffects( script, player, [&]( ViewEffects& effects )
        {
            effects._depthOfField = ViewDepthOfField
            {
                ._strength   = strength,
                ._focalDepth = focus,
                ._nearStart  = nearSide.x,
                ._nearRange  = nearSide.y,
                ._farStart   = farSide.x,
                ._farRange   = farSide.y,
                ._nearRadius = nearSide.z,
                ._farRadius  = farSide.z
            };
        } );
    } ) && ret;
    ret = script.registerFunction( "setPlayerBokeh", [this, &script]( const I32 player, const F32 highlights, const F32 rim, const F32 catEye, const I32 blades )
    {
        for ( const F32 value : { highlights, rim, catEye } )
        {
            CheckFinite( value );
        }
        const ViewEffects* effects = playerEffects( script, player );
        if ( effects == nullptr || !effects->_depthOfField || effects->_depthOfField != _writtenEffects[to_size( player )]._depthOfField )
        {
            return false;
        }

        ViewDepthOfField depthOfField = *effects->_depthOfField;
        depthOfField._blur = DepthOfFieldBlur
        {
            ._highlights = highlights,
            ._rim        = rim,
            ._catEye     = catEye,
            ._blades     = to_U8( std::clamp( blades, 0, to_I32( DepthOfFieldBlur::MAX_BLADES ) ) ),
            ._type       = DepthOfFieldBlurType::BOKEH
        };
        return changePlayerEffects( script, player, [&depthOfField]( ViewEffects& effects ) { effects._depthOfField = depthOfField; } );
    } ) && ret;
    ret = script.registerFunction( "setPlayerMotionBlur", [this, &script]( const I32 player, const F32 strength )
    {
        CheckFinite( strength );
        return changePlayerEffects( script, player, [strength]( ViewEffects& effects ) { effects._motionBlur = strength; } );
    } ) && ret;
    ret = script.registerFunction( "setPlayerNoise", [this, &script]( const I32 player, const F32 strength )
    {
        CheckFinite( strength );
        return changePlayerEffects( script, player, [strength]( ViewEffects& effects ) { effects._noise = strength; } );
    } ) && ret;
    ret = script.registerFunction( "setPlayerVignette", [this, &script]( const I32 player, const F32 strength, const FColour3 colour )
    {
        CheckFinite( strength );
        if ( !IsColourInRange( colour, 1.f ) )
        {
            throw std::invalid_argument( "setPlayerVignette: each colour channel must be finite and in [0, 1]" );
        }
        return changePlayerEffects( script, player, [strength, colour]( ViewEffects& effects )
        {
            effects._vignette = strength;
            effects._vignetteColour = colour;
        } );
    } ) && ret;
    ret = script.registerFunction( "setPlayerUnderwater", [this, &script]( const I32 player, const F32 strength )
    {
        CheckFinite( strength );
        return changePlayerEffects( script, player, [strength]( ViewEffects& effects ) { effects._underwater = strength; } );
    } ) && ret;
    ret = script.registerFunction( "setPlayerFade", [this, &script]( const I32 player, const F32 strength, const FColour3 colour )
    {
        CheckFinite( strength );
        if ( !IsColourInRange( colour, 1.f ) )
        {
            throw std::invalid_argument( "setPlayerFade: each colour channel must be finite and in [0, 1]" );
        }
        return changePlayerEffects( script, player, [strength, colour]( ViewEffects& effects )
        {
            effects._fadeStrength = strength;
            effects._fadeColour = colour;
        } );
    } ) && ret;
    ret = script.registerFunction( "clearPlayerEffect", [this, &script]( const I32 player, const std::string_view name )
    {
        if ( name.empty() )
        {
            throw std::invalid_argument( "clearPlayerEffect: expected the name of an effect" );
        }
        return clearPlayerEffects( script, player, name );
    } ) && ret;
    ret = script.registerFunction( "clearPlayerEffects", [this, &script]( const I32 player ) { return clearPlayerEffects( script, player, {} ); } ) && ret;
    ret = script.registerFunction( "getLocaleString", []( const std::string_view key ) -> std::optional<string>
    {
        if ( key.empty() || key.size() > Locale::MAX_KEY_LENGTH )
        {
            return std::nullopt;
        }
        string value;
        if ( Locale::TryGet( key, value, false ) )
        {
            return value;
        }
        return std::nullopt;
    } ) && ret;
    script.onInterrupted( [this]() { releasePlayerEffects(); } );
    return ret;
}

SceneScriptBindings::~SceneScriptBindings() = default;

void SceneScriptBindings::onTick()
{
    _ticked = true;
    if ( _sounds != nullptr )
    {
        _sounds->onTick();
    }
}

vec3<F32> SceneScriptBindings::getCameraPosition( const Script& script ) const
{
    const Camera* camera = _ticked && _sceneGraph != nullptr && !script.runningBody() ? _sceneGraph->parentScene().playerCamera( to_U8( 0u ) ) : nullptr;
    return camera != nullptr ? camera->snapshot()._eye : VECTOR3_ZERO;
}

bool SceneScriptBindings::emitParticleBurst( const Script& script, const D64 handle, const D64 count )
{
    I32 nodeHandle    = 0;
    U32 particleCount = 0u;
    if ( script.runningBody() || !ScriptDetail::NumberTo( handle, nodeHandle ) ||
         !ScriptDetail::NumberTo( count, particleCount ) )
    {
        return false;
    }

    const NodeEntry* node = entry( nodeHandle );
    if ( node == nullptr || !node->_node->hasFlag( SceneGraphNode::Flags::ACTIVE ) ||
         node->_node->getNode().type() != SceneNodeType::TYPE_PARTICLE_EMITTER )
    {
        return false;
    }

    return node->_node->getNode<ParticleEmitter>().queueBurst( particleCount );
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

ViewEffects* SceneScriptBindings::playerEffects( const Script& script, const I32 player )
{
    if ( player < 0 || player >= to_I32( Config::MAX_LOCAL_PLAYER_COUNT ) )
    {
        throw std::out_of_range( "Expected a local player's index, counted from 0" );
    }
    // The interruption that follows a new body would drop values set by it
    if ( script.runningBody() )
    {
        return nullptr;
    }

    ViewEffects* effects = findPlayerEffects( to_U8( player ) );
    if ( effects == nullptr )
    {
        // The next player with this index must not lose values that happen to match
        _writtenEffects[to_size( player )] = {};
    }
    return effects;
}

ViewEffects* SceneScriptBindings::findPlayerEffects( const PlayerIndex idx ) const
{
    if ( _findPlayerEffects )
    {
        return _findPlayerEffects( idx );
    }
    return _sceneGraph != nullptr ? _sceneGraph->parentScene().playerViewEffects( idx ) : nullptr;
}

template<typename Change>
bool SceneScriptBindings::changePlayerEffects( const Script& script, const I32 player, Change&& change )
{
    ViewEffects* effects = playerEffects( script, player );
    if ( effects == nullptr )
    {
        return false;
    }

    change( *effects );
    change( _writtenEffects[to_size( player )] );
    return true;
}

bool SceneScriptBindings::clearPlayerEffects( const Script& script, const I32 player, const std::string_view name )
{
    // A wrong name is an error even while the player is not in the game
    if ( !name.empty() && !IsViewEffect( name ) )
    {
        throw std::invalid_argument( "clearPlayerEffect: no effect has that name" );
    }

    ViewEffects* effects = playerEffects( script, player );
    if ( effects == nullptr )
    {
        return false;
    }

    ReleaseViewEffects( *effects, _writtenEffects[to_size( player )], name );
    return true;
}

void SceneScriptBindings::releasePlayerEffects()
{
    for ( PlayerIndex idx = 0u; idx < Config::MAX_LOCAL_PLAYER_COUNT; ++idx )
    {
        ViewEffects& written = _writtenEffects[idx];
        if ( written == ViewEffects{} )
        {
            continue;
        }

        // A player who left took the values with them
        if ( ViewEffects* effects = findPlayerEffects( idx ) )
        {
            ReleaseViewEffects( *effects, written );
        }
        written = {};
    }
}

struct SceneScriptBindings::InitialPlayback
{
    SceneGraphNode* _root = nullptr;
    std::optional<F32>  _speed;
    std::optional<F32>  _offset;
    std::optional<bool> _playing;
    std::optional<bool> _reverse;
};

struct SceneScriptBindings::InitialWrites
{
    fixed_vector<InitialValues, 32, true> _nodes;
    vector<InitialPlayback>               _characters;
    AnimationComponent::PendingClips      _clips;
};

SceneScriptBindings::InitialPlayback& SceneScriptBindings::initialPlayback( SceneGraphNode* const node )
{
    // Handles for different parts of a character write the same settings, in script order.
    SceneGraphNode* const root = AnimationComponent::CharacterRoot( node );
    for ( InitialPlayback& playback : _initialWrites->_characters )
    {
        if ( playback._root == root )
        {
            return playback;
        }
    }
    InitialPlayback& playback = _initialWrites->_characters.emplace_back();
    playback._root = root;
    return playback;
}

SceneScriptBindings::InitialValues& SceneScriptBindings::initialValues( const I32 handle )
{
    for ( InitialValues& values : _initialWrites->_nodes )
    {
        if ( values._handle == handle )
        {
            return values;
        }
    }
    InitialValues& values = _initialWrites->_nodes.emplace_back();
    values._handle = handle;
    return values;
}

bool SceneScriptBindings::evaluateBody( Script& script )
{
    InitialWrites writes;
    {
        _initialWrites = &writes;
        SCOPE_EXIT
        {
            _initialWrites = nullptr;
        };
        if ( !script.eval() )
        {
            return false;
        }
    }

    for ( const InitialValues& values : writes._nodes )
    {
        if ( values._position )
        {
            setPosition( values._handle, *values._position );
        }
        if ( values._rotation )
        {
            setRotation( values._handle, values._rotation->x, values._rotation->y, values._rotation->z );
        }
        if ( values._scale )
        {
            setScale( values._handle, *values._scale );
        }
        if ( values._snapsTransform )
        {
            snapTransform( values._handle );
        }
        if ( values._emissive )
        {
            setEmissive( values._handle, *values._emissive );
        }
        if ( values._colour )
        {
            setLightColour( values._handle, *values._colour );
        }
        if ( values._intensity )
        {
            setLightIntensity( values._handle, *values._intensity );
        }
        if ( values._range )
        {
            setLightRange( values._handle, *values._range );
        }
        if ( values._radiance )
        {
            setRectangleRadiance( values._handle, *values._radiance );
        }
        if ( values._hazeStrength )
        {
            setHeatHazeStrength( values._handle, *values._hazeStrength );
        }
        if ( values._hazeEnabled )
        {
            setHeatHazeEnabled( values._handle, *values._hazeEnabled );
        }
    }
    writes._clips.apply();
    for ( const InitialPlayback& playback : writes._characters )
    {
        if ( playback._playing )
        {
            AnimationComponent::SetCharacterPlaying( playback._root, *playback._playing );
        }
        if ( playback._speed )
        {
            AnimationComponent::SetCharacterSpeed( playback._root, *playback._speed );
        }
        if ( playback._reverse )
        {
            AnimationComponent::SetCharacterReverse( playback._root, *playback._reverse );
        }
        if ( playback._offset )
        {
            AnimationComponent::SetCharacterTimeOffset( playback._root, *playback._offset );
        }
    }
    return true;
}

I32 SceneScriptBindings::findNode( const std::string_view name )
{
    SceneGraphNode* node = _sceneGraph != nullptr ? _sceneGraph->findNode( Str<128>( name.data(), name.size() ) ) : nullptr;
    if ( node == nullptr )
    {
        Console::errorfn( LOCALE_STR( "ERROR_SCRIPT_FINDNODE_COULD_NOT_FIND_SCENE" ), name );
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
    if ( _initialWrites != nullptr && handle >= 0 && to_size( handle ) < _nodes.size() )
    {
        if ( const auto& value = initialValues( handle )._position )
        {
            return *value;
        }
    }
    return Attorney::TransformComponentScript::pendingLocalValues( *node->_transform )._translation;
}

void SceneScriptBindings::setPosition( const I32 handle, const vec3<F32> position )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._position = position;
            return;
        }
        node->_transform->setPosition( position );
    }
}

void SceneScriptBindings::setRotation( const I32 handle, const F32 yaw, const F32 pitch, const F32 roll )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._rotation = float3{ yaw, pitch, roll };
            return;
        }
        node->_transform->setRotation( Angle::DEGREES_F( pitch ), Angle::DEGREES_F( yaw ), Angle::DEGREES_F( roll ) );
    }
}

void SceneScriptBindings::setScale( const I32 handle, const vec3<F32> scale )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._scale = scale;
            return;
        }
        node->_transform->setScale( scale );
    }
}

void SceneScriptBindings::snapTransform( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_transform != nullptr )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._snapsTransform = true;
            return;
        }
        node->_transform->snap();
    }
}

vec3<F32> SceneScriptBindings::getEmissive( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    const RenderingComponent* rendering = node != nullptr ? node->_node->get<RenderingComponent>() : nullptr;
    if ( _initialWrites != nullptr && handle >= 0 && to_size( handle ) < _nodes.size() )
    {
        if ( const auto& value = initialValues( handle )._emissive )
        {
            return *value;
        }
    }
    return rendering != nullptr ? rendering->getEmissive() : VECTOR3_ZERO;
}

void SceneScriptBindings::setEmissive( const I32 handle, const FColour3 colour )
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
    if ( _initialWrites != nullptr )
    {
        initialValues( handle )._emissive = colour;
        return;
    }
    rendering->setEmissiveOverride( colour );
}

void SceneScriptBindings::setLightColour( const I32 handle, const FColour3 colour )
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
    if ( _initialWrites != nullptr )
    {
        initialValues( handle )._colour = colour;
        return;
    }
    node->_light->setDiffuseColour( colour );
}

F32 SceneScriptBindings::getLightIntensity( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    if ( _initialWrites != nullptr && handle >= 0 && to_size( handle ) < _nodes.size() )
    {
        if ( const auto& value = initialValues( handle )._intensity )
        {
            return *value;
        }
    }
    return node != nullptr && node->_light != nullptr ? node->_light->intensity() : 0.f;
}

void SceneScriptBindings::setLightIntensity( const I32 handle, const F32 intensity )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._intensity = intensity;
            return;
        }
        node->_light->intensity( intensity );
    }
}

void SceneScriptBindings::setLightRange( const I32 handle, const F32 range )
{
    const NodeEntry* node = entry( handle );
    if ( node != nullptr && node->_light != nullptr )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._range = range;
            return;
        }
        node->_light->range( range );
    }
}

bool SceneScriptBindings::playAnimation( const I32 handle, const std::string_view name )
{
    const NodeEntry* const node = entry( handle );
    if ( node == nullptr )
    {
        return false;
    }
    return _initialWrites != nullptr ? _initialWrites->_clips.select( node->_node, name )
                                     : AnimationComponent::PlayCharacterAnimation( node->_node, name );
}

void SceneScriptBindings::setAnimationPlaying( const I32 handle, const bool playing )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        if ( _initialWrites != nullptr )
        {
            initialPlayback( node->_node )._playing = playing;
            return;
        }
        AnimationComponent::SetCharacterPlaying( node->_node, playing );
    }
}

void SceneScriptBindings::setAnimationSpeed( const I32 handle, const D64 speed )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        if ( !IsNonNegativeF32( speed ) )
        {
            throw std::invalid_argument( LOCALE_TEXT( "ERROR_SCRIPT_ANIMATION_SPEED" ) );
        }
        if ( _initialWrites != nullptr )
        {
            initialPlayback( node->_node )._speed = to_F32( speed );
            return;
        }
        AnimationComponent::SetCharacterSpeed( node->_node, to_F32( speed ) );
    }
}

void SceneScriptBindings::setAnimationReverse( const I32 handle, const bool reverse )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        if ( _initialWrites != nullptr )
        {
            initialPlayback( node->_node )._reverse = reverse;
            return;
        }
        AnimationComponent::SetCharacterReverse( node->_node, reverse );
    }
}

void SceneScriptBindings::setAnimationTimeOffset( const I32 handle, const D64 seconds )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        if ( !IsNonNegativeF32( seconds ) )
        {
            throw std::invalid_argument( LOCALE_TEXT( "ERROR_SCRIPT_ANIMATION_OFFSET" ) );
        }
        if ( _initialWrites != nullptr )
        {
            initialPlayback( node->_node )._offset = to_F32( seconds );
            return;
        }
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

    return AnimationComponent::CrossfadeCharacterAnimation( node->_node, name, CheckedAnimationFade( seconds ) );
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

    const U8 index = CheckedAnimationLayer( layer );
    return AnimationComponent::PlayCharacterLayer( node->_node,
                                                   index,
                                                   name,
                                                   {
                                                       ._joint       = joint,
                                                       ._fadeSeconds = CheckedAnimationFade( seconds ),
                                                       ._loop        = looping
                                                   } );
}

void SceneScriptBindings::stopAnimationLayer( const I32 handle, const I32 layer, const D64 seconds )
{
    if ( const NodeEntry* const node = entry( handle ) )
    {
        const U8 index = CheckedAnimationLayer( layer );
        AnimationComponent::StopCharacterLayer( node->_node, index, CheckedAnimationFade( seconds ) );
    }
}

HeatHazeComponent* SceneScriptBindings::heatHaze( const I32 handle )
{
    const NodeEntry* node = entry( handle );
    return node != nullptr ? node->_node->get<HeatHazeComponent>() : nullptr;
}

F32 SceneScriptBindings::getHeatHazeStrength( const I32 handle )
{
    const HeatHazeComponent* haze = heatHaze( handle );
    if ( haze == nullptr )
    {
        return 0.f;
    }
    if ( _initialWrites != nullptr )
    {
        if ( const auto& value = initialValues( handle )._hazeStrength )
        {
            return *value;
        }
    }
    return haze->settings().strength();
}

void SceneScriptBindings::setHeatHazeStrength( const I32 handle, const F32 strength )
{
    if ( HeatHazeComponent* haze = heatHaze( handle ) )
    {
        if ( _initialWrites != nullptr )
        {
            HeatHazeSettings checked{};
            checked.strength( getHeatHazeStrength( handle ) );
            checked.strength( strength );
            initialValues( handle )._hazeStrength = checked.strength();
            return;
        }
        haze->settings().strength( strength );
    }
}

void SceneScriptBindings::setHeatHazeEnabled( const I32 handle, const bool enabled )
{
    if ( HeatHazeComponent* haze = heatHaze( handle ) )
    {
        if ( _initialWrites != nullptr )
        {
            initialValues( handle )._hazeEnabled = enabled;
            return;
        }
        haze->enabled( enabled );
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
    if ( _initialWrites != nullptr && handle >= 0 && to_size( handle ) < _nodes.size() )
    {
        if ( const auto& value = initialValues( handle )._radiance )
        {
            return *value;
        }
    }
    return rectangle != nullptr ? rectangle->_radiance : 0.f;
}

void SceneScriptBindings::setRectangleRadiance( const I32 handle, const D64 radiance )
{
    RectangleEmitter* rectangle = activeRectangle( handle );
    if ( rectangle == nullptr )
    {
        return;
    }

    if ( !IsNonNegativeF32( radiance ) )
    {
        throw std::invalid_argument( LOCALE_TEXT( "ERROR_SCRIPT_RECTANGLE_RADIANCE" ) );
    }
    if ( _initialWrites != nullptr )
    {
        initialValues( handle )._radiance = to_F32( radiance );
        return;
    }
    rectangle->_radiance = to_F32( radiance );
}

} //namespace Divide
