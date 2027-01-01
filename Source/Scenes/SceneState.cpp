

#include "Headers/SceneState.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLNode.h"
#include "Core/Headers/Console.h"

namespace Divide
{
    FogDetails LoadSceneFog( const XML::Node& sceneTree, const FogDetails& defaults )
    {
        FogDetails result = defaults;
        const XML::Node fog = sceneTree.child( "fog" );
        if ( !fog.valid() )
        {
            return result;
        }

        const XML::Node colour = fog.child( "fogColour" );
        result._colourAndDensity.r = colour.attribute<F32>( "r", result._colourAndDensity.r );
        result._colourAndDensity.g = colour.attribute<F32>( "g", result._colourAndDensity.g );
        result._colourAndDensity.b = colour.attribute<F32>( "b", result._colourAndDensity.b );
        result._colourAndDensity.a = fog.child( "fogDensity" ).value( result._colourAndDensity.a );
        result._colourSunScatter.a = fog.child( "fogScatter" ).value( result._colourSunScatter.a );
        return result;
    }

    void SaveSceneFog( const XML::Node& sceneTree, const FogDetails& fog )
    {
        const XML::Node fogNode = sceneTree.ensureChild( "fog" );
        fogNode.ensureChild( "fogDensity" ).setValue( fog._colourAndDensity.a );
        fogNode.ensureChild( "fogScatter" ).setValue( fog._colourSunScatter.a );
        fogNode.ensureChild( "fogColour" ).setAttribute( "r", fog._colourAndDensity.r );
        fogNode.ensureChild( "fogColour" ).setAttribute( "g", fog._colourAndDensity.g );
        fogNode.ensureChild( "fogColour" ).setAttribute( "b", fog._colourAndDensity.b );
    }

    F32 LoadSceneWorldAOCeiling( const XML::Node& sceneTree )
    {
        const XML::Node node = sceneTree.child( "options" ).child( "worldAOCeiling" );
        if ( !node )
        {
            return F32_MAX;
        }

        constexpr F32 MAX_CEILING_HEIGHT = 1e6f; // metres, beyond which F32 loses the detail below a metre
        const std::optional<F32> ceiling = node.tryValue<F32>();
        if ( !ceiling || !( std::abs( *ceiling ) <= MAX_CEILING_HEIGHT ) )
        {
            Console::warnfn( LOCALE_STR( "WARN_SCENE_INVALID_WORLD_AO_CEILING" ) );
            return F32_MAX;
        }
        return *ceiling;
    }

    void SaveSceneWorldAOCeiling( const XML::Node& sceneTree, const F32 ceiling )
    {
        if ( ceiling < F32_MAX )
        {
            sceneTree.ensureChild( "options" ).ensureChild( "worldAOCeiling" ).setValue( ceiling );
        }
        else if ( const XML::Node previous = sceneTree.child( "options" ).child( "worldAOCeiling" ) )
        {
            sceneTree.child( "options" ).removeChild( previous );
        }
    }

    std::optional<FColour3> LoadSceneNightFogColour( const XML::Node& sceneTree )
    {
        const XML::Node colour = sceneTree.child( "fog" ).child( "fogNightColour" );
        if ( !colour.valid() )
        {
            return std::nullopt;
        }
        return FColour3{ colour.attribute<F32>( "r", 0.f ), colour.attribute<F32>( "g", 0.f ), colour.attribute<F32>( "b", 0.f ) };
    }

    void SaveSceneNightFogColour( const XML::Node& sceneTree, const std::optional<FColour3>& colour )
    {
        if ( colour.has_value() )
        {
            const XML::Node node = sceneTree.ensureChild( "fog" ).ensureChild( "fogNightColour" );
            node.setAttribute( "r", colour->r );
            node.setAttribute( "g", colour->g );
            node.setAttribute( "b", colour->b );
        }
    }

    FColour3 FogColourInDarkness( const FColour3& day, const std::optional<FColour3>& night, const F32 darkness ) noexcept
    {
        return night.has_value() ? Lerp( day, *night, darkness ) : day;
    }

    bool LoadSavedStateEnabled( const XML::Node& sceneTree )
    {
        return sceneTree.child( "savedState" ).attribute( "enabled", true );
    }

    void SaveSavedStateEnabled( const XML::Node& sceneTree, const bool enabled )
    {
        sceneTree.ensureChild( "savedState" ).setAttribute( "enabled", enabled );
    }

    SceneReflectionSettings LoadSceneReflectionSettings( const XML::Node& sceneTree )
    {
        SceneReflectionSettings settings{};
        const XML::Node reflection = sceneTree.child( "reflection" );
        if ( !reflection )
        {
            return settings;
        }

        const XML::Node dynamicObjects = reflection.child( "includeDynamicObjects" );
        settings._includeDynamicObjects = dynamicObjects.tryValue<bool>();
        if ( dynamicObjects && !settings._includeDynamicObjects )
        {
            Console::warnfn( LOCALE_STR( "WARN_SCENE_INVALID_REFLECTION_FIELDS_WILL_INHERIT" ) );
        }
        return settings;
    }

    void SaveSceneReflectionSettings( const XML::Node& sceneTree, const SceneReflectionSettings& settings )
    {
        if ( const XML::Node previous = sceneTree.child( "reflection" ) )
        {
            sceneTree.removeChild( previous );
        }
        if ( settings == SceneReflectionSettings{} )
        {
            return;
        }

        const XML::Node reflection = sceneTree.ensureChild( "reflection" );
        if ( settings._includeDynamicObjects )
        {
            reflection.ensureChild( "includeDynamicObjects" ).setValue( *settings._includeDynamicObjects );
        }
    }

    F32 LoadSceneRain( const XML::Node& sceneTree )
    {
        const XML::Node node = sceneTree.child( "weather" ).child( "rain" );
        if ( !node )
        {
            return 0.f;
        }

        const std::optional<F32> intensity = node.tryValue<F32>();
        if ( !intensity || !std::isfinite( *intensity ) )
        {
            Console::warnfn( LOCALE_STR( "WARN_SCENE_INVALID_RAIN" ) );
            return 0.f;
        }
        return CLAMPED_01( *intensity );
    }

    void SaveSceneRain( const XML::Node& sceneTree, const F32 intensity )
    {
        if ( intensity > 0.f )
        {
            sceneTree.ensureChild( "weather" ).ensureChild( "rain" ).setValue( intensity );
        }
        else if ( const XML::Node previous = sceneTree.child( "weather" ).child( "rain" ) )
        {
            sceneTree.child( "weather" ).removeChild( previous );
        }
    }

    void SceneStatePerPlayer::resetMoveDirections() noexcept
    {
        _moveFB.reset();
        _moveLR.reset();
        _moveUD.reset();
        _angleUD.reset();
        _angleLR.reset();
        _roll.reset();
        _zoom.reset();
    }

    void SceneStatePerPlayer::resetAll() noexcept
    {
        resetMoveDirections();

        _viewEffects = {};
        _cameraUnderwater = false;
        _cameraUpdated = false;
        _overrideCamera = nullptr;
    }

    SceneState::SceneState( Scene& parentScene )
        : SceneComponent( parentScene ),
        _renderState( parentScene )
    {
    }

    SceneRenderState::SceneRenderState( Scene& parentScene ) noexcept
        : SceneComponent( parentScene )
    {
        enableOption( RenderOptions::RENDER_GEOMETRY );
        _lodThresholds.set( 25, 45, 85, 165 );
    }

    void SceneRenderState::renderMask( const U16 mask )
    {
        constexpr bool validateRenderMask = false;

        if constexpr( validateRenderMask )
        {
            const auto validateMask = [mask]() -> U16
            {
                U16 validMask = 0;
                for ( U16 stateIt = 1u; stateIt <= to_base( RenderOptions::COUNT ); ++stateIt )
                {
                    const U16 bitState = toBit( stateIt );

                    if ( mask & bitState )
                    {
                        validMask |= bitState;
                    }
                }
                return validMask;
            };

            const U16 parsedMask = validateMask();
            DIVIDE_ASSERT( parsedMask != 0 && parsedMask == mask,
                           "SceneRenderState::renderMask error: Invalid state specified!" );
            _stateMask = parsedMask;
        }
        else
        {
            _stateMask = mask;
        }
    }

    bool SceneRenderState::isEnabledOption( const RenderOptions option ) const noexcept
    {
        return _stateMask & to_base(option);
    }

    void SceneRenderState::enableOption( const RenderOptions option ) noexcept
    {
        _stateMask |= to_base(option);
    }

    void SceneRenderState::disableOption( const RenderOptions option ) noexcept
    {
        _stateMask &= ~to_base(option);
    }

    void SceneRenderState::toggleOption( const RenderOptions option ) noexcept
    {
        toggleOption( option, !isEnabledOption( option ) );
    }

    void SceneRenderState::toggleOption( const RenderOptions option, const bool state ) noexcept
    {
        if ( state )
        {
            enableOption( option );
        }
        else
        {
            disableOption( option );
        }
    }

    vec4<U16> SceneRenderState::lodThresholds( const RenderStage stage ) const noexcept
    {
        // Hack dumping ground. Scene specific lod management can be tweaked here to keep the components clean
        if ( stage == RenderStage::REFLECTION || stage == RenderStage::REFRACTION )
        {
            // cancel out LoD Level 0
            return {
                0u,
                _lodThresholds.y,
                _lodThresholds.z,
                _lodThresholds.w };
        }
        if ( stage == RenderStage::SHADOW )
        {
            return _lodThresholds * 3u;
        }

        return _lodThresholds;
    }
} // namespace Divide
