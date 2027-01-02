// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalDefinitionAsset.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide::Decals
{
    namespace
    {
        void AppendError( string* errorOut, const std::string_view message )
        {
            if ( errorOut == nullptr )
            {
                return;
            }
            if ( !errorOut->empty() )
            {
                errorOut->append( "; " );
            }
            errorOut->append( message.data(), message.size() );
        }

        template<typename T>
        [[nodiscard]] bool ReadAttribute( const XML::Node& node, const std::string_view name, T& valueOut, string* errorOut )
        {
            if ( !node.attribute( name ) )
            {
                return true;
            }
            if ( const std::optional<T> value = node.tryAttribute<T>( name ) )
            {
                valueOut = *value;
                return true;
            }
            AppendError( errorOut, Util::StringFormat( "<{}> attribute '{}' has an invalid value", node.name(), name ) );
            return false;
        }

        template<typename T>
        [[nodiscard]] bool ReadValue( const XML::Node& node, T& valueOut, string* errorOut )
        {
            if ( !node )
            {
                return true;
            }
            if ( const std::optional<T> value = node.tryValue<T>() )
            {
                valueOut = *value;
                return true;
            }
            AppendError( errorOut, Util::StringFormat( "<{}> is not a number", node.name() ) );
            return false;
        }

        [[nodiscard]] bool ReadU8( const XML::Node& node, const std::string_view attribute, U8& valueOut, string* errorOut )
        {
            U32 value = valueOut;
            const bool read = attribute.empty() ? ReadValue( node, value, errorOut ) : ReadAttribute( node, attribute, value, errorOut );
            if ( !read )
            {
                return false;
            }
            if ( value > U8_MAX )
            {
                AppendError( errorOut, Util::StringFormat( "<{}> value {} is above 255", node.name(), value ) );
                return false;
            }
            valueOut = to_U8( value );
            return true;
        }
    } // namespace

    BlendMode StringToBlendMode( const std::string_view name ) noexcept
    {
        for ( U8 i = 0u; i < to_base( BlendMode::COUNT ); ++i )
        {
            if ( name == Names::blendMode[i] )
            {
                return static_cast<BlendMode>( i );
            }
        }
        return BlendMode::COUNT;
    }

    U8& DefinitionLayer( Definition& definition, const TextureArray array ) noexcept
    {
        switch ( array )
        {
            case TextureArray::NORMAL:  return definition._normalLayer;
            case TextureArray::SURFACE: return definition._surfaceLayer;
            case TextureArray::COLOUR:
            case TextureArray::COUNT:
            default: break;
        }
        return definition._colourLayer;
    }

    U8 DefinitionLayer( const Definition& definition, const TextureArray array ) noexcept
    {
        return DefinitionLayer( const_cast<Definition&>( definition ), array );
    }

    bool IsDecalAssetName( const std::string_view name ) noexcept
    {
        return isPlainFileName( name );
    }

    bool LoadDefinitionXML( const XML::Node& root, DefinitionAsset& assetOut, string* errorOut )
    {
        bool valid = true;
        Definition& definition = assetOut._definition;

        if ( const XML::Node version = root.child( "version" ) )
        {
            const std::optional<U32> value = version.tryValue<U32>();
            if ( !value || *value != DEFINITION_XML_VERSION )
            {
                AppendError( errorOut, Util::StringFormat( "unsupported <version> '{}'", version.text() ) );
                valid = false;
            }
        }

        if ( const XML::Node textures = root.child( "textures" ) )
        {
            for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
            {
                if ( const std::optional<std::string_view> file = textures.attribute( Names::textureArray[i] ) )
                {
                    assetOut._textures[i] = Str<64>( file->data(), file->size() );
                    if ( !file->empty() && !IsDecalAssetName( *file ) )
                    {
                        AppendError( errorOut, Util::StringFormat( "<textures> {} '{}' is not a file name in the decal texture folder", Names::textureArray[i], *file ) );
                        valid = false;
                    }
                }
            }
        }

        if ( const XML::Node sheet = root.child( "sheet" ) )
        {
            U8 columns = assetOut._sheetColumns;
            U8 rows = assetOut._sheetRows;
            if ( ReadU8( sheet, "columns", columns, errorOut ) && ReadU8( sheet, "rows", rows, errorOut ) && columns > 0u && rows > 0u )
            {
                assetOut._sheetColumns = columns;
                assetOut._sheetRows = rows;
            }
            else
            {
                AppendError( errorOut, "<sheet> needs at least one column and one row" );
                valid = false;
            }
        }

        if ( const XML::Node channels = root.child( "channels" ) )
        {
            for ( U8 i = 0u; i < to_base( Channel::COUNT ); ++i )
            {
                const XML::Node channel = channels.child( Names::channel[i] );
                if ( !channel )
                {
                    continue;
                }

                F32 strength = definition._strengths[i];
                if ( ReadAttribute( channel, "strength", strength, errorOut ) && strength >= 0.f && strength <= 1.f )
                {
                    definition._strengths[i] = strength;
                }
                else
                {
                    AppendError( errorOut, Util::StringFormat( "<{}> strength must be between 0 and 1", Names::channel[i] ) );
                    valid = false;
                }

                if ( const std::optional<std::string_view> blendName = channel.attribute( "blend" ) )
                {
                    const BlendMode blend = StringToBlendMode( *blendName );
                    // DecalStore rejects every normal blend mode but ALPHA, which would drop the whole definition
                    const bool supported = blend != BlendMode::COUNT && ( i != to_base( Channel::NORMAL ) || blend == BlendMode::ALPHA );
                    if ( supported )
                    {
                        definition._blendModes[i] = blend;
                    }
                    else
                    {
                        AppendError( errorOut, Util::StringFormat( "<{}> blend '{}' is not supported", Names::channel[i], *blendName ) );
                        valid = false;
                    }
                }

                if ( i == to_base( Channel::NORMAL ) && channel.attribute( "projected" ) )
                {
                    if ( const std::optional<bool> projected = channel.tryAttribute<bool>( "projected" ) )
                    {
                        definition._flags = *projected ? to_U8( definition._flags | DefinitionFlags::PROJECTED_NORMAL )
                                                       : to_U8( definition._flags & ~DefinitionFlags::PROJECTED_NORMAL );
                    }
                    else
                    {
                        AppendError( errorOut, Util::StringFormat( "<{}> attribute 'projected' is not true or false", Names::channel[i] ) );
                        valid = false;
                    }
                }
            }
        }

        if ( const XML::Node angleFade = root.child( "angleFade" ) )
        {
            F32 start = definition._angleFadeStart.value;
            F32 end = definition._angleFadeEnd.value;
            if ( ReadAttribute( angleFade, "start", start, errorOut ) && ReadAttribute( angleFade, "end", end, errorOut ) &&
                 start >= 0.f && start < end && end <= 180.f )
            {
                definition._angleFadeStart = start;
                definition._angleFadeEnd = end;
            }
            else
            {
                AppendError( errorOut, "<angleFade> needs 0 <= start < end <= 180" );
                valid = false;
            }
        }

        if ( const XML::Node distanceFade = root.child( "distanceFade" ) )
        {
            F32 start = definition._fadeStartDistance;
            F32 end = definition._fadeEndDistance;
            if ( ReadAttribute( distanceFade, "start", start, errorOut ) && ReadAttribute( distanceFade, "end", end, errorOut ) &&
                 start >= 0.f && ( end == 0.f || end > start ) )
            {
                definition._fadeStartDistance = start;
                definition._fadeEndDistance = end;
            }
            else
            {
                AppendError( errorOut, "<distanceFade> needs start >= 0 and an end of 0 or past the start" );
                valid = false;
            }
        }

        definition._flags = to_U8( definition._flags & ~DefinitionFlags::SELF_SHADOW );
        if ( const XML::Node parallax = root.child( "parallax" ) )
        {
            bool selfShadow = false;
            if ( !ReadAttribute( parallax, "selfShadow", selfShadow, errorOut ) )
            {
                valid = false;
            }
            if ( selfShadow )
            {
                definition._flags |= DefinitionFlags::SELF_SHADOW;
            }
            F32 scale = definition._parallaxScale;
            F32 distance = definition._parallaxDistance;
            U8 minSteps = definition._parallaxMinSteps;
            U8 maxSteps = definition._parallaxMaxSteps;
            if ( ReadAttribute( parallax, "scale", scale, errorOut ) && ReadAttribute( parallax, "distance", distance, errorOut ) &&
                 ReadU8( parallax, "minSteps", minSteps, errorOut ) && ReadU8( parallax, "maxSteps", maxSteps, errorOut ) &&
                 scale >= 0.f && distance >= 0.f && minSteps > 0u && minSteps <= maxSteps )
            {
                definition._parallaxScale = scale;
                definition._parallaxDistance = distance;
                definition._parallaxMinSteps = minSteps;
                definition._parallaxMaxSteps = maxSteps;
            }
            else
            {
                AppendError( errorOut, "<parallax> needs scale and distance >= 0 and 0 < minSteps <= maxSteps" );
                valid = false;
            }
        }
        // Only a definition with a parallax scale pays for the height march
        definition._flags = definition._parallaxScale > 0.f ? to_U8( definition._flags | DefinitionFlags::HAS_HEIGHT )
                                                            : to_U8( definition._flags & ~DefinitionFlags::HAS_HEIGHT );

        valid = ReadU8( root.child( "sortPriority" ), {}, definition._sortPriority, errorOut ) && valid;
        valid = ReadU8( root.child( "projectsOnto" ), {}, definition._projectsOntoMask, errorOut ) && valid;

        return valid;
    }

    void SaveDefinitionXML( const DefinitionAsset& asset, const XML::Node& root )
    {
        const Definition& definition = asset._definition;

        root.ensureChild( "version" ).setValue( DEFINITION_XML_VERSION );

        const XML::Node textures = root.ensureChild( "textures" );
        for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
        {
            textures.setAttribute( Names::textureArray[i], std::string_view{ asset._textures[i].c_str(), asset._textures[i].size() } );
        }

        const XML::Node sheet = root.ensureChild( "sheet" );
        sheet.setAttribute( "columns", to_U32( asset._sheetColumns ) );
        sheet.setAttribute( "rows", to_U32( asset._sheetRows ) );

        const XML::Node channels = root.ensureChild( "channels" );
        for ( U8 i = 0u; i < to_base( Channel::COUNT ); ++i )
        {
            const XML::Node channel = channels.ensureChild( Names::channel[i] );
            channel.setAttribute( "strength", definition._strengths[i] );
            channel.setAttribute( "blend", std::string_view{ Names::blendMode[to_base( definition._blendModes[i] )] } );
            // Written when set, or to clear an earlier value
            const bool projected = ( definition._flags & DefinitionFlags::PROJECTED_NORMAL ) != 0u;
            if ( i == to_base( Channel::NORMAL ) && ( projected || channel.attribute( "projected" ) ) )
            {
                channel.setAttribute( "projected", projected );
            }
        }

        const XML::Node angleFade = root.ensureChild( "angleFade" );
        angleFade.setAttribute( "start", definition._angleFadeStart.value );
        angleFade.setAttribute( "end", definition._angleFadeEnd.value );

        const XML::Node distanceFade = root.ensureChild( "distanceFade" );
        distanceFade.setAttribute( "start", definition._fadeStartDistance );
        distanceFade.setAttribute( "end", definition._fadeEndDistance );

        const XML::Node parallax = root.ensureChild( "parallax" );
        parallax.setAttribute( "selfShadow", ( definition._flags & DefinitionFlags::SELF_SHADOW ) != 0u );
        parallax.setAttribute( "scale", definition._parallaxScale );
        parallax.setAttribute( "distance", definition._parallaxDistance );
        parallax.setAttribute( "minSteps", to_U32( definition._parallaxMinSteps ) );
        parallax.setAttribute( "maxSteps", to_U32( definition._parallaxMaxSteps ) );

        root.ensureChild( "sortPriority" ).setValue( to_U32( definition._sortPriority ) );
        root.ensureChild( "projectsOnto" ).setValue( to_U32( definition._projectsOntoMask ) );
    }

    float4 SheetCellUVScaleOffset( const U8 columns, const U8 rows, const U16 variant ) noexcept
    {
        const U32 columnCount = std::max( to_U32( columns ), 1u );
        const U32 rowCount = std::max( to_U32( rows ), 1u );
        const U32 cell = variant % ( columnCount * rowCount );
        const U32 column = cell % columnCount;
        // Variants count down from the top row, and V grows upwards
        const U32 rowFromBottom = rowCount - 1u - cell / columnCount;
        const F32 scaleU = 1.f / to_F32( columnCount );
        const F32 scaleV = 1.f / to_F32( rowCount );
        return { scaleU, scaleV, to_F32( column ) * scaleU, to_F32( rowFromBottom ) * scaleV };
    }

    U32 AssignTextureLayers( const std::span<DefinitionAsset> assets, LayerFiles& filesOut )
    {
        U32 dropped = 0u;
        for ( vector<Str<64>>& files : filesOut )
        {
            files.clear();
        }

        for ( DefinitionAsset& asset : assets )
        {
            for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
            {
                const TextureArray array = static_cast<TextureArray>( i );
                U8& layer = DefinitionLayer( asset._definition, array );
                layer = NO_LAYER;

                const Str<64>& file = asset._textures[i];
                if ( file.empty() )
                {
                    continue;
                }

                vector<Str<64>>& files = filesOut[i];
                const auto existing = std::find( files.cbegin(), files.cend(), file );
                if ( existing != files.cend() )
                {
                    layer = to_U8( std::distance( files.cbegin(), existing ) );
                }
                else if ( files.size() < Config::Decals::MAX_ARRAY_LAYERS )
                {
                    layer = to_U8( files.size() );
                    files.push_back( file );
                }
                else
                {
                    ++dropped;
                }
            }
        }
        return dropped;
    }

} // namespace Divide::Decals
