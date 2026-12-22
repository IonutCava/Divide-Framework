

#include "Headers/SceneState.h"
#include "Platform/Video/Headers/RenderStagePass.h"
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

        const std::optional<F32> ceiling = node.tryValue<F32>();
        if ( !ceiling || !std::isfinite( *ceiling ) )
        {
            Console::warnfn( "Invalid worldAOCeiling. The scene uses no world AO ceiling." );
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
            Console::warnfn( "Invalid rain intensity. The scene stays dry." );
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
