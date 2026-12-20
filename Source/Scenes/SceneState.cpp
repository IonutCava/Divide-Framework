

#include "Headers/SceneState.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    SceneFogSettings LoadSceneFogSettings( const XML::Node& sceneTree, const SceneFogSettings& defaults )
    {
        SceneFogSettings result = defaults;
        const XML::Node fog = sceneTree.child( "fog" );
        if ( !fog.valid() )
        {
            return result;
        }

        float4& colourAndDensity = result._details._colourAndDensity;
        const XML::Node colour = fog.child( "fogColour" );
        colourAndDensity.r                  = colour.attribute<F32>( "r", colourAndDensity.r );
        colourAndDensity.g                  = colour.attribute<F32>( "g", colourAndDensity.g );
        colourAndDensity.b                  = colour.attribute<F32>( "b", colourAndDensity.b );
        colourAndDensity.a                  = fog.child( "fogDensity" ).value( colourAndDensity.a );
        result._details._colourSunScatter.a = fog.child( "fogScatter" ).value( result._details._colourSunScatter.a );
        result._scattersLight               = fog.child( "scattersLight" ).value<bool>( result._scattersLight );
        return result;
    }

    void SaveSceneFogSettings( const XML::Node& sceneTree, const SceneFogSettings& settings )
    {
        const XML::Node fog = sceneTree.ensureChild( "fog" );
        const float4& colourAndDensity = settings._details._colourAndDensity;
        fog.ensureChild( "fogDensity" ).setValue( colourAndDensity.a );
        fog.ensureChild( "fogScatter" ).setValue( settings._details._colourSunScatter.a );
        fog.ensureChild( "fogColour" ).setAttribute( "r", colourAndDensity.r );
        fog.ensureChild( "fogColour" ).setAttribute( "g", colourAndDensity.g );
        fog.ensureChild( "fogColour" ).setAttribute( "b", colourAndDensity.b );
        fog.ensureChild( "scattersLight" ).setValue( settings._scattersLight );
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
