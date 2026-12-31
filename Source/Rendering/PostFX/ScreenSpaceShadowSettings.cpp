// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ScreenSpaceShadowSettings.h"
#include "Core/Headers/Configuration.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide::ScreenSpaceShadows
{
    namespace
    {
        [[nodiscard]] F32 PositiveOrZero( const F32 value ) noexcept
        {
            return std::isfinite( value ) ? std::max( value, 0.f ) : 0.f;
        }

        [[nodiscard]] std::optional<F32> ReadPositive( const XML::Node& node )
        {
            std::optional<F32> value = node.tryValue<F32>();
            if ( value && ( !std::isfinite( *value ) || *value < 0.f ) )
            {
                value.reset();
            }
            return value;
        }
    }

    ScreenSpaceShadowParams Resolve( const Configuration& config, const SceneScreenSpaceShadowSettings& scene ) noexcept
    {
        const auto& global = config.rendering.postFX.screenSpaceShadows;
        return {
            ._strength = std::min( PositiveOrZero( scene._strength.value_or( global.strength ) ), 1.f ),
            ._reach = PositiveOrZero( scene._reach.value_or( global.reach ) ),
            ._thickness = PositiveOrZero( global.thickness ),
            ._fadeDistance = PositiveOrZero( global.fadeDistance ),
            ._sampleCount = CLAMPED( global.sampleCount, MIN_SAMPLE_COUNT, MAX_SAMPLE_COUNT ),
            ._rayCount = CLAMPED( global.rayCount, MIN_RAY_COUNT, MAX_RAY_COUNT )
        };
    }

    bool HasEffect( const ScreenSpaceShadowParams& params ) noexcept
    {
        return params._strength > 0.f && params._reach > 0.f && params._thickness > 0.f && params._fadeDistance > 0.f;
    }

    SceneScreenSpaceShadowSettings LoadSceneScreenSpaceShadowSettings( const XML::Node& sceneTree )
    {
        SceneScreenSpaceShadowSettings settings;
        const XML::Node node = sceneTree.child( "postFX" ).child( "screenSpaceShadows" );
        if ( !node )
        {
            return settings;
        }

        const XML::Node strength = node.child( "strength" );
        const XML::Node reach = node.child( "reach" );
        settings._strength = ReadPositive( strength );
        settings._reach = ReadPositive( reach );
        if ( ( strength && !settings._strength ) || ( reach && !settings._reach ) )
        {
            Console::warnfn( LOCALE_STR( "WARN_POSTFX_INVALID_SCENE_POSTFX_SS_SHADOWS_FIELDS_WILL" ) );
        }
        return settings;
    }

    void SaveSceneScreenSpaceShadowSettings( const XML::Node& sceneTree, const SceneScreenSpaceShadowSettings& settings )
    {
        const XML::Node postFX = sceneTree.child( "postFX" );
        if ( const XML::Node previous = postFX.child( "screenSpaceShadows" ) )
        {
            postFX.removeChild( previous );
            if ( !postFX.firstChild() && settings == SceneScreenSpaceShadowSettings{} )
            {
                sceneTree.removeChild( postFX );
            }
        }
        if ( settings == SceneScreenSpaceShadowSettings{} )
        {
            return;
        }

        const XML::Node node = sceneTree.ensureChild( "postFX" ).ensureChild( "screenSpaceShadows" );
        if ( settings._strength )
        {
            node.ensureChild( "strength" ).setValue( *settings._strength );
        }
        if ( settings._reach )
        {
            node.ensureChild( "reach" ).setValue( *settings._reach );
        }
    }
}
