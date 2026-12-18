// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ToneMapSettings.h"
#include "Core/Headers/Configuration.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] std::optional<ToneMapFunction> ParseFunction( const std::string_view name ) noexcept
        {
            for ( U8 i = 0u; i < to_base( ToneMapFunction::COUNT ); ++i )
            {
                if ( name == Names::toneMapFunctions[i] )
                {
                    return static_cast<ToneMapFunction>( i );
                }
            }
            return std::nullopt;
        }
    }

    ToneMapParams ResolveToneMap( const Configuration& config, const SceneToneMapSettings& scene ) noexcept
    {
        const auto& global = config.rendering.postFX.toneMap;
        const ToneMapFunction function = scene._function ? *scene._function
            : ParseFunction( global.mappingFunction.c_str() ).value_or( ToneMapFunction::NONE );
        return {
            function,
            scene._manualExposureFactor.value_or( global.manualExposureFactor ),
            function != ToneMapFunction::NONE && scene._adaptive.value_or( global.adaptive )
        };
    }

    SceneToneMapSettings LoadSceneToneMapSettings( const XML::Node& sceneTree )
    {
        SceneToneMapSettings settings;
        const XML::Node toneMap = sceneTree.child( "postFX" ).child( "toneMap" );
        if ( !toneMap )
        {
            return settings;
        }

        const XML::Node function = toneMap.child( "mappingFunction" );
        const XML::Node manual = toneMap.child( "manualExposureFactor" );
        const XML::Node adaptive = toneMap.child( "adaptive" );
        const std::string_view name = function.text();
        const size_t first = name.find_first_not_of( " \t\r\n" );
        if ( first != std::string_view::npos )
        {
            const size_t last = name.find_last_not_of( " \t\r\n" );
            settings._function = ParseFunction( name.substr( first, last - first + 1u ) );
        }
        settings._manualExposureFactor = manual.tryValue<F32>();
        settings._adaptive = adaptive.tryValue<bool>();
        if ( settings._manualExposureFactor && ( !std::isfinite( *settings._manualExposureFactor ) || *settings._manualExposureFactor <= 0.f ) )
        {
            settings._manualExposureFactor.reset();
        }
        if ( ( function && !settings._function ) || ( manual && !settings._manualExposureFactor ) || ( adaptive && !settings._adaptive ) )
        {
            Console::warnfn( "Invalid scene postFX.toneMap fields will inherit global settings." );
        }
        return settings;
    }

    void SaveSceneToneMapSettings( const XML::Node& sceneTree, const SceneToneMapSettings& settings )
    {
        const XML::Node postFX = sceneTree.child( "postFX" );
        if ( const XML::Node previous = postFX.child( "toneMap" ) )
        {
            postFX.removeChild( previous );
            if ( !postFX.firstChild() && settings == SceneToneMapSettings{} )
            {
                sceneTree.removeChild( postFX );
            }
        }
        if ( settings == SceneToneMapSettings{} )
        {
            return;
        }

        const XML::Node toneMap = sceneTree.ensureChild( "postFX" ).ensureChild( "toneMap" );
        if ( settings._function )
        {
            toneMap.ensureChild( "mappingFunction" ).setText( Names::toneMapFunctions[to_base( *settings._function )] );
        }
        if ( settings._manualExposureFactor )
        {
            toneMap.ensureChild( "manualExposureFactor" ).setValue( *settings._manualExposureFactor );
        }
        if ( settings._adaptive.has_value() )
        {
            toneMap.ensureChild( "adaptive" ).setValue( *settings._adaptive );
        }
    }
}
