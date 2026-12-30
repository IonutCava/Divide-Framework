

#include "Headers/SamplerDescriptor.h"
#include "Utility/Headers/XMLNode.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        template<typename Enum>
        [[nodiscard]] Enum ParseSamplerEnum( const std::optional<std::string_view> name, const char* const* names, const Enum fallback, const std::string_view field )
        {
            if ( !name.has_value() )
            {
                return fallback;
            }

            for ( U8 i = 0u; i < to_U8( Enum::COUNT ); ++i )
            {
                if ( *name == names[i] )
                {
                    return static_cast<Enum>( i );
                }
            }

            const std::string_view fallbackName = fallback == Enum::COUNT ? "none" : names[to_base( fallback )];
            Console::warnfn( LOCALE_STR( "WARN_TEXTURE_SAMPLER_XML_UNKNOWN_USING" ), field, *name, fallbackName );
            return fallback;
        }

        [[nodiscard]] std::optional<std::string_view> ChildText( const XML::Node& node, const std::string_view name )
        {
            const XML::Node child = node.child( name );
            return child.valid() ? std::optional<std::string_view>{ child.text() } : std::nullopt;
        }
    } //namespace

    TextureBorderColour NearestBuiltInBorderColour( const TextureBorderColour colour, const UColour4 customColour ) noexcept
    {
        if ( !IsCustomBorderColour( colour ) )
        {
            return colour;
        }

        if ( colour == TextureBorderColour::CUSTOM_F32 )
        {
            if ( customColour.a < 128u )
            {
                return TextureBorderColour::TRANSPARENT_BLACK_F32;
            }

            const U32 channelSum = to_U32( customColour.r ) + customColour.g + customColour.b;
            return channelSum >= 3u * 128u ? TextureBorderColour::OPAQUE_WHITE_F32 : TextureBorderColour::OPAQUE_BLACK_F32;
        }

        // Integer built-ins are 0 or 1 per channel, so any non-zero channel is nearest to 1.
        if ( customColour.a == 0u )
        {
            return TextureBorderColour::TRANSPARENT_BLACK_INT;
        }

        const U32 litChannels = to_U32( customColour.r > 0u ) + to_U32( customColour.g > 0u ) + to_U32( customColour.b > 0u );
        return litChannels >= 2u ? TextureBorderColour::OPAQUE_WHITE_INT : TextureBorderColour::OPAQUE_BLACK_INT;
    }

    namespace XMLParser
    {
        void saveToXML( const SamplerDescriptor& sampler, const XML::Node& node )
        {
            const XML::Node filter = node.ensureChild( "Filter" );
            filter.setAttribute( "min", Names::textureFilter[to_base( sampler._minFilter )] );
            filter.setAttribute( "mag", Names::textureFilter[to_base( sampler._magFilter )] );
            filter.setAttribute( "sampling", Names::textureMipSampling[to_base( sampler._mipSampling )] );

            const XML::Node map = node.ensureChild( "Map" );
            map.setAttribute( "U", Names::textureWrap[to_base( sampler._wrapU )] );
            map.setAttribute( "V", Names::textureWrap[to_base( sampler._wrapV )] );
            map.setAttribute( "W", Names::textureWrap[to_base( sampler._wrapW )] );

            if ( sampler._depthCompareFunc != ComparisonFunction::COUNT )
            {
                node.ensureChild( "comparisonFunction" ).setText( Names::compFunctionNames[to_base( sampler._depthCompareFunc )] );
            }
            else
            {
                node.removeChild( node.child( "comparisonFunction" ) );
            }

            node.ensureChild( "anisotropy" ).setValue( to_U32( sampler._anisotropyLevel ) );
            node.ensureChild( "minLOD" ).setValue( sampler._lod._min );
            node.ensureChild( "maxLOD" ).setValue( sampler._lod._max );
            node.ensureChild( "biasLOD" ).setValue( sampler._lod._bias );
            node.ensureChild( "borderColour" ).setText( Names::textureBorderColour[to_base( sampler._borderColour )] );

            if ( IsCustomBorderColour( sampler._borderColour ) )
            {
                const XML::Node custom = node.ensureChild( "customBorderColour" );
                custom.setAttribute( "r", sampler._customBorderColour.r );
                custom.setAttribute( "g", sampler._customBorderColour.g );
                custom.setAttribute( "b", sampler._customBorderColour.b );
                custom.setAttribute( "a", sampler._customBorderColour.a );
            }
            else
            {
                node.removeChild( node.child( "customBorderColour" ) );
            }
        }

        SamplerDescriptor loadFromXML( const XML::Node& node )
        {
            const SamplerDescriptor defaults{};
            SamplerDescriptor sampler = defaults;

            const XML::Node filter = node.child( "Filter" );
            sampler._minFilter = ParseSamplerEnum( filter.attribute( "min" ), Names::textureFilter, defaults._minFilter, "min filter" );
            sampler._magFilter = ParseSamplerEnum( filter.attribute( "mag" ), Names::textureFilter, defaults._magFilter, "mag filter" );
            sampler._mipSampling = ParseSamplerEnum( filter.attribute( "sampling" ), Names::textureMipSampling, defaults._mipSampling, "mip sampling" );

            const XML::Node map = node.child( "Map" );
            sampler._wrapU = ParseSamplerEnum( map.attribute( "U" ), Names::textureWrap, defaults._wrapU, "U wrap" );
            sampler._wrapV = ParseSamplerEnum( map.attribute( "V" ), Names::textureWrap, defaults._wrapV, "V wrap" );
            sampler._wrapW = ParseSamplerEnum( map.attribute( "W" ), Names::textureWrap, defaults._wrapW, "W wrap" );

            sampler._depthCompareFunc = ParseSamplerEnum( ChildText( node, "comparisonFunction" ), Names::compFunctionNames, defaults._depthCompareFunc, "comparison function" );
            sampler._anisotropyLevel = node.child( "anisotropy" ).value( defaults._anisotropyLevel );
            sampler._lod._min = node.child( "minLOD" ).value( defaults._lod._min );
            sampler._lod._max = node.child( "maxLOD" ).value( defaults._lod._max );
            sampler._lod._bias = node.child( "biasLOD" ).value( defaults._lod._bias );
            sampler._borderColour = ParseSamplerEnum( ChildText( node, "borderColour" ), Names::textureBorderColour, defaults._borderColour, "border colour" );

            const XML::Node custom = node.child( "customBorderColour" );
            sampler._customBorderColour = UColour4
            {
                custom.attribute( "r", defaults._customBorderColour.r ),
                custom.attribute( "g", defaults._customBorderColour.g ),
                custom.attribute( "b", defaults._customBorderColour.b ),
                custom.attribute( "a", defaults._customBorderColour.a )
            };

            return sampler;
        }
    } //namespace XMLParser
} //namespace Divide
