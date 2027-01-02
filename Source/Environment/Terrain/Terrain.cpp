// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/Terrain.h"

#include "Headers/GroundMaterial.h"
#include "Headers/TerrainChunk.h"
#include "Headers/TerrainDescriptor.h"
#include "Headers/TileRing.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Scenes/Headers/Scene.h"

#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Vegetation/Headers/VegetationPlacement.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "Physics/Headers/CollisionGeometry.h"

#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Material/Headers/SurfaceHeight.h"
#include "Platform/Headers/PlatformDefines.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

std::string TerrainHeightCacheName( const std::string_view descriptorPath,
                                    const std::string_view heightfieldFile,
                                    const vec2<U16> dimensions,
                                    const float2 altitudeRange, const U64 rawHash, const bool flipHeight )
{
    std::string name;
    name.reserve( descriptorPath.size() + heightfieldFile.size() + 48u );

    const auto append = [&name]( const std::string_view text )
    {
        for ( const char c : text )
        {
            const bool safe = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
            name.push_back( safe ? c : '_' );
        }
    };

    append( descriptorPath );
    name.push_back( '_' );
    append( heightfieldFile );
    U64 sourceHash = val_64_const;
    const auto hashPath = [&sourceHash](const std::string_view path)
    {
        for ( const char character : path )
        {
            sourceHash = (sourceHash ^ to_U64( to_U8( character ) )) * prime_64_const;
        }
        sourceHash = (sourceHash ^ 0u) * prime_64_const;
    };
    hashPath( descriptorPath );
    hashPath( heightfieldFile );
    name += Util::StringFormat<string>( "_{}x{}_{}_{}_{}_{:016x}_{}.cache",
                                        dimensions.x,
                                        dimensions.y,
                                        altitudeRange.x,
                                        altitudeRange.y,
                                        sourceHash, rawHash, flipHeight ).c_str();
    return name;
}

bool SameTerrainHeightSource( std::string_view cacheName, std::string_view otherCacheName ) noexcept
{
    const auto sourceHash = []( std::string_view name )
    {
        for ( U8 i = 0u; i < 2u; ++i ) // The content and the flip come after it
        {
            name = name.substr( 0u, std::min( name.rfind( '_' ), name.size() ) );
        }
        return name.substr( name.rfind( '_' ) + 1u );
    };
    return sourceHash( cacheName ) == sourceHash( otherCacheName );
}

namespace
{
    /// One takes about 144 MB for 2048 x 2048 samples
    void DeleteOldHeightCaches( const std::string_view currentName )
    {
        FileList   caches;
        const bool hasFolders = getAllFilesInDirectory( Paths::g_terrainCacheLocation, caches, "cache" );
        DIVIDE_UNUSED( hasFolders );
        for ( const FileEntry& cache : caches )
        {
            const string name = cache._name.string();
            if ( name != currentName && SameTerrainHeightSource( name, currentName ) )
            {
                const FileError deleted = deleteFile( Paths::g_terrainCacheLocation, name );
                DIVIDE_UNUSED( deleted );
            }
        }
    }
}

TerrainHeightSample TerrainHeightSampleAt( const F32 coordinate, const U32 sampleCount ) noexcept
{
    DIVIDE_ASSERT( sampleCount > 1u );
    const F32 position = std::clamp( coordinate * to_F32( sampleCount ) - 0.5f, 0.f, to_F32( sampleCount - 1u ) );
    const U32 first    = std::min( to_U32( position ), sampleCount - 2u );
    return TerrainHeightSample{ ._first = first, ._blend = position - to_F32( first ) };
}

U8 TerrainDominantLayer( const std::span<const FColour4> blendWeights, const std::span<const string> channelMaterials ) noexcept
{
    DIVIDE_ASSERT( channelMaterials.size() == blendWeights.size() * 4u );
    U8 dominant = TerrainLayerMap::NO_LAYER;
    F32 largest = 0.f;
    for ( size_t map = 0u; map < blendWeights.size(); ++map )
    {
        for ( U8 channel = 0u; channel < 4u; ++channel )
        {
            const size_t layer  = map * 4u + channel;
            const F32    weight = blendWeights[map][channel];
            if ( weight > largest && !channelMaterials[layer].empty() )
            {
                largest  = weight;
                dominant = to_U8( layer );
            }
        }
    }
    return dominant;
}

float2 TerrainMapCoordinates( const float2 position, const float2 centre, const vec2<U16>& size ) noexcept
{
    return { 0.5f + ( position.x - centre.x ) / size.width, 0.5f + ( position.y - centre.y ) / size.height };
}

TerrainLayerMap::TerrainLayerMap( vector<U8>&& layers, const U16 size ) noexcept
    : _layers( MOV( layers ) )
    , _size( size )
{
    DIVIDE_ASSERT( _layers.size() == to_size( size ) * size );
}

U8 TerrainLayerMap::at( const F32 u, const F32 v ) const noexcept
{
    const bool isInside = u >= 0.f && u <= 1.f && v >= 0.f && v <= 1.f;
    if ( !isInside || _size == 0u )
    {
        return NO_LAYER;
    }
    const size_t x = std::min( to_size( u * _size ), to_size( _size ) - 1u );
    const size_t y = std::min( to_size( v * _size ), to_size( _size ) - 1u );
    return _layers[y * _size + x];
}

U32 TerrainDecodedRawSampleIndex( const U32 width, const U32 height, const U32 terrainWidth, const U32 terrainHeight, const bool flipHeight ) noexcept
{
    const U32 coordY = flipHeight ? (terrainHeight - 1u - height) : height;
    return to_U32( TER_COORD( width, coordY, terrainWidth ) );
}

void TerrainComputeNormalRows( const std::span<VertexBuffer::Vertex> vertices,
                               const U32 terrainWidth,
                               const U32 terrainHeight,
                               const U32 firstRow,
                               const U32 lastRow ) noexcept
{
    constexpr U32 reach = TERRAIN_NORMAL_SAMPLE_REACH;
    const U32 rowEnd = std::min( lastRow, terrainHeight > reach ? terrainHeight - reach : 0u );
    for ( U32 j = std::max( firstRow, reach ); j < rowEnd; ++j )
    {
        for ( U32 i = reach; i + reach < terrainWidth; ++i )
        {
            const float3 vU = vertices[TER_COORD( i + reach, j, terrainWidth )]._position - vertices[TER_COORD( i - reach, j, terrainWidth )]._position;
            const float3 vV = vertices[TER_COORD( i, j + reach, terrainWidth )]._position - vertices[TER_COORD( i, j - reach, terrainWidth )]._position;

            VertexBuffer::Vertex& vert = vertices[TER_COORD( i, j, terrainWidth )];
            vert._normal  = Util::PACK_VEC3( Normalized( Cross( vV, vU ) ) );
            vert._tangent = Util::PACK_VEC3( Normalized( -vU ) );
        }
    }
}

TerrainRawSampleLoad ReadTerrainRawSamples( std::istream& stream, const I64 expectedBytes )
{
    TerrainRawSampleLoad result{};
    if ( expectedBytes <= 0 )
    {
        return result;
    }

    if ( !stream.seekg( 0, std::ios::end ) )
    {
        return result;
    }

    const I64 fileSize = to_I64( stream.tellg() );
    if ( fileSize <= 0 )
    {
        return result;
    }

    // Whole U16 samples only, so a trailing half sample is zero-filled with the rest of the tail.
    const I64 sampleBytes = to_I64( sizeof(U16) );
    const I64 readBytes = (std::min( fileSize, expectedBytes ) / sampleBytes) * sampleBytes;
    result._bytes.resize( to_size( expectedBytes ), 0u );
    if ( !stream.seekg( 0, std::ios::beg ).read( reinterpret_cast<char*>( result._bytes.data() ), readBytes ) ||
         stream.gcount() != readBytes )
    {
        result._bytes.clear();
        return result;
    }

    result._exactSize = fileSize == expectedBytes;
    result._truncated = fileSize < expectedBytes;
    return result;
}

TerrainCollisionRawUpdate LoadTerrainCollisionRaw( std::istream* const openedStream, const I64 expectedBytes )
{
    // Always start cleared so a reload after a missing RAW cannot keep a previous true.
    TerrainCollisionRawUpdate result{};
    if ( openedStream == nullptr )
    {
        return result;
    }

    TerrainRawSampleLoad loaded = ReadTerrainRawSamples( *openedStream, expectedBytes );
    result._bytes = MOV( loaded._bytes );
    result._collisionHeightDataValid = loaded._exactSize && !result._bytes.empty();
    result._hadTrailingBytes = !result._bytes.empty() && !loaded._exactSize && !loaded._truncated;
    result._truncated = !result._bytes.empty() && loaded._truncated;
    return result;
}

namespace
{
    constexpr U16 BYTE_BUFFER_VERSION = 4u;

    ResourcePath ClimatesLocation( U8 textureQuality )
    {
        CLAMP<U8>( textureQuality, 0u, 3u );

        return (textureQuality == 3u ? Paths::g_climatesHighResLocation
                 : textureQuality == 2u ? Paths::g_climatesMedResLocation
                 : Paths::g_climatesLowResLocation);
    }

    vector<U16> CreateTileQuadListIB()
    {
        vector<U16> indices(TessellationParams::QUAD_LIST_INDEX_COUNT, 0u);

        U16 index = 0u;

        // The IB describes one tile of NxN patches.
        // Four vertices per quad, with VTX_PER_TILE_EDGE-1 quads per tile edge.
        for (U8 y = 0u; y < TessellationParams::VTX_PER_TILE_EDGE - 1; ++y)
        {
            const U16 rowStart = y * TessellationParams::VTX_PER_TILE_EDGE;

            for (U8 x = 0u; x < TessellationParams::VTX_PER_TILE_EDGE - 1; ++x) {
                indices[index++] = rowStart + x;
                indices[index++] = rowStart + x + TessellationParams::VTX_PER_TILE_EDGE;
                indices[index++] = rowStart + x + TessellationParams::VTX_PER_TILE_EDGE + 1;
                indices[index++] = rowStart + x + 1;
            }
        }
        DIVIDE_ASSERT(index == TessellationParams::QUAD_LIST_INDEX_COUNT);

        return indices;
    }

    [[nodiscard]] FColour4 BlendMapWeights( const ImageTools::ImageData& image, const U16 x, const U16 y, const U16 mapSize )
    {
        // Sample positions inside a texel, per axis, so it averages the blend map texels it covers
        constexpr std::array<F32, 2> taps{ 0.25f, 0.75f };
        const vec3<U16>& imageSize = image.dimensions( 0u, 0u );
        FColour4 weights{ 0.f, 0.f, 0.f, 0.f };
        for ( const F32 tapY : taps )
        {
            for ( const F32 tapX : taps )
            {
                const I32 imageX = std::min( to_I32( ( x + tapX ) / mapSize * imageSize.width ), imageSize.width - 1 );
                const I32 imageY = std::min( to_I32( ( y + tapY ) / mapSize * imageSize.height ), imageSize.height - 1 );
                const UColour4 weight = image.getColour( imageX, imageY );
                weights += FColour4{ to_F32( weight.r ), to_F32( weight.g ), to_F32( weight.b ), to_F32( weight.a ) };
            }
        }
        return weights;
    }
}

struct TerrainMapImages
{
    /// The decoded file, or nullptr when it cannot be read
    [[nodiscard]] std::shared_ptr<ImageTools::ImageData> load( PlatformContext& context, const ResourcePath& location, const std::string_view file )
    {
        for ( const auto& [name, image] : _images )
        {
            if ( name == file )
            {
                return image;
            }
        }

        std::shared_ptr<ImageTools::ImageData> image = std::make_shared<ImageTools::ImageData>();
        if ( !image->loadDataMap( context, location, file ) || image->imageLayers().empty() )
        {
            image.reset();
        }
        _images.emplace_back( string{ file }, image );
        return image;
    }

    vector<std::pair<string, std::shared_ptr<ImageTools::ImageData>>> _images;
};

namespace
{
    /// Reads the images a terrain's placement rules name. An exclusion source whose image cannot be read excludes
    /// nothing, a rock map whose image cannot be read paints no rock, and a terrain whose forest mask cannot be read
    /// places its trees as if it had no forest.
    [[nodiscard]] VegetationPlacementMaps LoadPlacementMaps( PlatformContext& context,
                                                             TerrainMapImages& maps,
                                                             const ResourcePath& terrainLocation,
                                                             const VegetationPlacementRules& rules,
                                                             const std::string_view terrainName )
    {
        VegetationPlacementMaps placementMaps{};
        if ( rules._forest._enabled )
        {
            placementMaps._forestMask = maps.load( context, terrainLocation, rules._forest._file );
            if ( placementMaps._forestMask == nullptr )
            {
                Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_CANNOT_READ_FOREST_MASK" ), terrainName, rules._forest._file );
            }
        }

        vector<PlacementExclusionMap>& exclusionMaps = placementMaps._exclusions;
        exclusionMaps.reserve( rules._exclusions.size() );
        for ( size_t i = 0u; i < rules._exclusions.size(); ++i )
        {
            const PlacementExclusion& exclusion = rules._exclusions[i];
            std::shared_ptr<ImageTools::ImageData> image = maps.load( context, terrainLocation, exclusion._file );
            if ( image == nullptr )
            {
                Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_CANNOT_READ_EXCLUSION_MAP" ), terrainName, exclusion._file );
                continue;
            }
            exclusionMaps.push_back( PlacementExclusionMap
            {
                ._image          = MOV( image ),
                ._threshold      = exclusion._threshold,
                ._trunkClearance = exclusion._trunkClearance,
                ._channelMask    = exclusion._channelMask,
                ._source         = to_U8( i ),
                ._trees          = exclusion._trees,
                ._grass          = exclusion._grass
            } );
        }

        // Unlike the maps above, rock on its own changes nothing: its images are read only for a rule that answers to it
        if ( rules.readsRock() )
        {
            placementMaps._rocks.reserve( rules._rocks.size() );
            for ( size_t i = 0u; i < rules._rocks.size(); ++i )
            {
                const PlacementRockMap& rock = rules._rocks[i];
                std::shared_ptr<ImageTools::ImageData> image = maps.load( context, terrainLocation, rock._file );
                if ( image == nullptr )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_CANNOT_READ_ROCK_MAP" ), terrainName, rock._file );
                    continue;
                }
                placementMaps._rocks.push_back( PlacementRockImage{ ._image = MOV( image ), ._channelMask = rock._channelMask, ._source = to_U8( i ) } );
            }
        }
        return placementMaps;
    }

    [[nodiscard]] GroundPaint ReadGroundPaint( const ImageTools::ImageData& image,
                                               const GroundDecalEdge& edge,
                                               const float2 terrainMin,
                                               const float2 terrainMax )
    {
        const vec3<U16>& size = image.dimensions( 0u, 0u );
        GroundPaint paint{};
        paint._width     = size.width;
        paint._height    = size.height;
        paint._origin    = terrainMin;
        paint._texelSize = (terrainMax - terrainMin) / float2{ to_F32( size.width ), to_F32( size.height ) };
        paint._texels.resize( to_size( size.width ) * size.height );
        for ( I32 y = 0; y < size.height; ++y )
        {
            for ( I32 x = 0; x < size.width; ++x )
            {
                const bool isPainted = ExclusionCovers( image.getColour( x, y ), edge._channelMask, edge._threshold );
                paint._texels[to_size( y ) * size.width + x] = isPainted ? 1u : 0u;
            }
        }
        return paint;
    }
}

FColour4 TerrainLayerAverage( const std::span<const U8> rgba8 ) noexcept
{
    const size_t texelCount = rgba8.size() / 4u;
    if ( texelCount == 0u )
    {
        return FColour4{ 0.f, 0.f, 0.f, 0.f };
    }

    std::array<std::array<U32, 256>, 3> counts{};
    U64 alpha = 0u;
    for ( size_t i = 0u; i < texelCount * 4u; i += 4u )
    {
        ++counts[0][rgba8[i + 0u]];
        ++counts[1][rgba8[i + 1u]];
        ++counts[2][rgba8[i + 2u]];
        alpha += rgba8[i + 3u];
    }

    std::array<D64, 3> sums{};
    for ( size_t value = 0u; value < 256u; ++value )
    {
        const D64 linear = Util::SRGBToLinear( to_F32( value ) / 255.f );
        for ( size_t channel = 0u; channel < 3u; ++channel )
        {
            sums[channel] += linear * counts[channel][value];
        }
    }

    const D64 scale = 1.0 / to_D64( texelCount );
    return FColour4{ to_F32( sums[0] * scale ),
                     to_F32( sums[1] * scale ),
                     to_F32( sums[2] * scale ),
                     to_F32( to_D64( alpha ) * scale / 255.0 ) };
}

FColour3 GroundColourScale( const FColour3& average, const FColour3& wanted ) noexcept
{
    FColour3 scale;
    for ( U8 channel = 0u; channel < 3u; ++channel )
    {
        // Also covers a channel that is black everywhere, which no scale can change
        const bool withinLimit = wanted[channel] < average[channel] * Config::Terrain::MAX_GROUND_COLOUR_SCALE;
        scale[channel] = withinLimit ? wanted[channel] / average[channel] : Config::Terrain::MAX_GROUND_COLOUR_SCALE;
    }
    return scale;
}

UColour4 TerrainGroundColourTexel( const std::span<const FColour4> blendWeights, const std::span<const FColour4> layerAverages ) noexcept
{
    FColour4 colour{ 0.f, 0.f, 0.f, 0.f };
    F32 totalWeight = 0.f;
    for ( size_t map = 0u; map < blendWeights.size(); ++map )
    {
        for ( U8 channel = 0u; channel < 4u; ++channel )
        {
            const F32 weight = blendWeights[map][channel];
            const size_t layer = map * 4u + channel;
            if ( layer < layerAverages.size() )
            {
                colour += layerAverages[layer] * weight;
            }
            totalWeight += weight;
        }
    }

    if ( totalWeight > 0.f )
    {
        colour /= totalWeight;
    }

    colour = Util::LinearToSRGB( colour );

    UColour4 texel{};
    for ( U8 channel = 0u; channel < 4u; ++channel )
    {
        texel[channel] = to_U8( std::lround( std::clamp( colour[channel], 0.f, 1.f ) * 255.f ) );
    }
    return texel;
}

void TessellationParams::fromDescriptor(const TerrainDescriptor& descriptor) noexcept
{
    WorldScale( descriptor._dimensions * 0.5f / to_F32( PATCHES_PER_TILE_EDGE ) );

    // Ring zero starts at index one. Tile widths double up to the outermost ring.
    const F32 outerTile = std::ldexp( descriptor._startWidth, to_I32( descriptor._ringCount ) - 2 );
    SnapGridSize( WorldScale() * outerTile / PATCHES_PER_TILE_EDGE );

    // Floor snapping can move the eye almost one grid interval towards either positive edge.
    const float2 halfExtent = WorldScale() * ( 0.5f * descriptor._startWidth * descriptor._ringTileCount[1] );
    _fineRingRadius = std::max( 0.f, ( halfExtent - SnapGridSize() ).minComponent() );
}

Terrain::Terrain( const ResourceDescriptor<Terrain>& descriptor )
    : Object3D(descriptor, GetSceneNodeType<Terrain>() )
    , _terrainQuadtree()
    , _descriptor( descriptor._propertyDescriptor )
{
    _tessParams.fromDescriptor( _descriptor );
    _renderState.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT, static_cast<RenderStagePass::VariantType>(ShadowType::CUBEMAP));
    _renderState.addToDrawExclusionMask(RenderStage::SHADOW, RenderPassType::COUNT, static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE));
}

string Terrain::uniqueName() const
{
    const string name = GetVariable( _descriptor, "terrainName" );
    return _descriptor._revision == 0u ? name : Util::StringFormat( "{}_r{}", name, _descriptor._revision );
}

bool Terrain::load( PlatformContext& context )
{
    const string name = uniqueName();

    Console::printfn( LOCALE_STR( "TERRAIN_LOAD_START" ), name );

    ResourcePath terrainLocation = Paths::g_heightmapLocation;
    terrainLocation /= ResourcePath {GetVariable( _descriptor, "descriptor") };

    const U8 textureQuality = context.config().terrain.textureQuality;

    // Noise texture
    SamplerDescriptor noiseMediumSampler = {};
    noiseMediumSampler._wrapU = TextureWrap::REPEAT;
    noiseMediumSampler._wrapV = TextureWrap::REPEAT;
    noiseMediumSampler._wrapW = TextureWrap::REPEAT;
    noiseMediumSampler._anisotropyLevel = 16u;

    ResourceDescriptor<Texture> textureNoiseMedium("Terrain Noise Map_" + name);
    textureNoiseMedium.assetLocation(Paths::g_imagesLocation);
    textureNoiseMedium.assetName("medium_noise.png");

    TextureDescriptor& noiseMediumDescriptor = textureNoiseMedium._propertyDescriptor;
    noiseMediumDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    noiseMediumDescriptor._textureOptions._alphaChannelTransparency = false;
    noiseMediumDescriptor._textureOptions._isNormalMap = false;

    // Blend maps
    ResourceDescriptor<Texture> textureBlendMap("Terrain Blend Map_" + name);
    textureBlendMap.assetLocation(terrainLocation);

    // Albedo maps and roughness
    ResourceDescriptor<Texture> textureAlbedoMaps("Terrain Albedo Maps_" + name);
    textureAlbedoMaps.assetLocation(ClimatesLocation(textureQuality));

    // Normals
    ResourceDescriptor<Texture> textureNormalMaps("Terrain Normal Maps_" + name);
    textureNormalMaps.assetLocation(ClimatesLocation(textureQuality));

    // AO and displacement
    ResourceDescriptor<Texture> textureExtraMaps("Terrain Extra Maps_" + name);
    textureExtraMaps.assetLocation(ClimatesLocation(textureQuality));

    //temp data
    string layerOffsetStr;

    U8 layerCount = _descriptor._textureLayers;

    vector<ResourcePath> textures[to_base( TextureUsageType::COUNT)] = {};
    vector<string> splatTextures = {};

    const char* textureNames[to_base( TextureUsageType::COUNT)] =
    {
        "Albedo_roughness", "Normal", "Displacement"
    };

    for (U8 i = 0u; i < layerCount; ++i) {
        layerOffsetStr = Util::to_string(i);
        splatTextures.push_back(GetVariable( _descriptor, "blendMap" + layerOffsetStr));
    }

    for ( const string& material : TerrainSliceMaterials( _descriptor ) )
    {
        for ( U8 k = 0u; k < to_base( TextureUsageType::COUNT ); ++k )
        {
            const char* const extension = k == to_base( TextureUsageType::ALBEDO_ROUGHNESS ) ? "png" : "jpg";
            textures[k].push_back( GroundImage( ClimatesLocation( textureQuality ), material, textureNames[k], extension ) );
        }
    }

    string blendMapArray  = "";
    string albedoMapArray = "";
    string normalMapArray = "";
    string extraMapArray  = "";

    U16 extraMapCount = 0;
    for (const auto& tex : textures[to_base( TextureUsageType::ALBEDO_ROUGHNESS)])
    {
        if ( !albedoMapArray.empty() )
        {
            albedoMapArray.append( "," );
        }

        albedoMapArray.append(tex.string());
    }

    for (const auto& tex : textures[to_base( TextureUsageType::NORMAL)])
    {
        if ( !normalMapArray.empty() )
        {
            normalMapArray.append( "," );
        }

        normalMapArray.append(tex.string());
    }

    for (U8 i = to_U8( TextureUsageType::DISPLACEMENT_AO); i < to_U8( TextureUsageType::COUNT); ++i)
    {
        for (const auto& tex : textures[i])
        {
            if ( !extraMapArray.empty() )
            {
                extraMapArray.append( "," );
            }

            extraMapArray.append(tex.string());
            ++extraMapCount;
        }
    }

    for (const string& tex : splatTextures)
    {
        if (!blendMapArray.empty())
        {
            blendMapArray.append( "," );
        }
        blendMapArray.append(tex);
    }

    SamplerDescriptor heightMapSampler = {};
    heightMapSampler._wrapU = TextureWrap::CLAMP_TO_BORDER;
    heightMapSampler._wrapV = TextureWrap::CLAMP_TO_BORDER;
    heightMapSampler._wrapW = TextureWrap::CLAMP_TO_BORDER;
    heightMapSampler._mipSampling = TextureMipSampling::NONE;
    heightMapSampler._minFilter = TextureFilter::LINEAR;
    heightMapSampler._magFilter = TextureFilter::LINEAR;
    heightMapSampler._anisotropyLevel = 0u;

    SamplerDescriptor blendMapSampler = {};
    blendMapSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
    blendMapSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
    blendMapSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
    blendMapSampler._anisotropyLevel = 16u;

    SamplerDescriptor albedoSampler = {};
    albedoSampler._wrapU = TextureWrap::REPEAT;
    albedoSampler._wrapV = TextureWrap::REPEAT;
    albedoSampler._wrapW = TextureWrap::REPEAT;
    albedoSampler._anisotropyLevel = 16u;

    textureAlbedoMaps.assetName( albedoMapArray );
    textureBlendMap.assetName( blendMapArray );
    textureNormalMaps.assetName( normalMapArray );
    textureExtraMaps.assetName( extraMapArray );

    TextureDescriptor& albedoDescriptor = textureAlbedoMaps._propertyDescriptor;
    albedoDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    albedoDescriptor._packing = GFXImagePacking::NORMALIZED_SRGB;
    albedoDescriptor._layerCount = to_U16(textures[to_base( TextureUsageType::ALBEDO_ROUGHNESS)].size());
    albedoDescriptor._textureOptions._alphaChannelTransparency = false; //roughness
    albedoDescriptor._textureOptions._isNormalMap = false;

    TextureDescriptor& blendMapDescriptor = textureBlendMap._propertyDescriptor;
    blendMapDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    blendMapDescriptor._layerCount = to_U16(splatTextures.size());
    blendMapDescriptor._textureOptions._alphaChannelTransparency = false; //splat lookup
    blendMapDescriptor._textureOptions._isNormalMap = false;

    TextureDescriptor& normalDescriptor = textureNormalMaps._propertyDescriptor;
    normalDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    normalDescriptor._layerCount = to_U16(textures[to_base( TextureUsageType::NORMAL)].size());
    normalDescriptor._textureOptions._alphaChannelTransparency = false; //not really needed
    normalDescriptor._textureOptions._isNormalMap = true;

    textureExtraMaps._propertyDescriptor = SurfaceHeightDescriptor( extraMapCount );

    ResourceDescriptor<Material> terrainMaterialDescriptor( ownResourceName( "terrainMaterial" ) );
    Handle<Material> terrainMaterialHandle = CreateResource(terrainMaterialDescriptor);
    Material* terrainMaterial = Get(terrainMaterialHandle);
    if ( terrainMaterial == nullptr )
    {
        return false;
    }

    terrainMaterial->ignoreXMLData(true);

    terrainMaterial->updatePriorirty(Material::UpdatePriority::Medium);

    const vec2<U16> terrainDimensions = _descriptor._dimensions;
    const float2 altitudeRange = _descriptor._altitudeRange;

    Console::d_printfn(LOCALE_STR("TERRAIN_INFO"), terrainDimensions.width, terrainDimensions.height);

    terrainMaterial->properties().shadingMode(ShadingMode::PBR_MR);

    const Configuration::Terrain terrainConfig = context.config().terrain;
    const bool heightBlend = terrainConfig.heightBlend && GetVariableF( _descriptor, "heightBlend" ) > 0.f;
    const bool validHeight = extraMapCount > 0u;
    const bool useHeight   = validHeight && tessParams().fineRingRadius() > 0.f;
    const bool useBlend    = heightBlend && useHeight;
    if ( !validHeight )
    {
        Console::warnfn( LOCALE_STR( "WARN_TERRAIN_LACKS_HEIGHT_LAYERS" ), name.c_str() );
    }
    if ( useHeight )
    {
        const auto radius = Util::StringFormat( "TERRAIN_FINE_RADIUS {:.9e}", tessParams().fineRingRadius() );
        terrainMaterial->addShaderDefine( ShaderType::FRAGMENT, radius );
    }
    if ( useBlend )
    {
        terrainMaterial->addShaderDefine( ShaderType::FRAGMENT, "TERRAIN_HEIGHT_BLEND" );
    }
    if ( useHeight )
    {
        terrainMaterial->addShaderDefine( ShaderType::FRAGMENT, "TERRAIN_POM" );
        terrainMaterial->properties().bumpMethod( BumpMethod::PARALLAX_OCCLUSION );
    }
    else
    {
        terrainMaterial->properties().bumpMethod( BumpMethod::NONE );
    }

    terrainMaterial->properties().baseColour(FColour4(DefaultColours::WHITE.rgb * 0.5f, 1.0f));
    terrainMaterial->properties().metallic(0.0f);
    terrainMaterial->properties().roughness(0.8f);
    terrainMaterial->properties().parallaxFactor(0.3f);
    terrainMaterial->properties().parallaxSelfShadow( GetVariableF( _descriptor, "parallaxSelfShadow" ) > 0.f );
    terrainMaterial->properties().toggleTransparency(false);

    const TerrainDescriptor::LayerData& layerTileData = _descriptor._layerDataEntries;
    TerrainDescriptor::LayerReliefs layerReliefs      = _descriptor._layerReliefs;
    const TerrainCoverLayer& coverLayer               = _descriptor._coverLayer;
    // The cover layer follows the painted ones in every array
    const bool hasCover       = !coverLayer._material.empty();
    const U8 shaderLayerCount = layerCount + ( hasCover ? 1u : 0u );
    if ( hasCover )
    {
        layerReliefs[layerCount].fill( coverLayer._relief );
    }
    string tileFactorStr = BuildTerrainTileFactorArrayHeader( shaderLayerCount );
    for (U8 i = 0u; i < layerCount; ++i) {
        const TerrainDescriptor::LayerDataEntry& entry = layerTileData[i];
        for (U8 j = 0u; j < 4u; ++j) {
            const float2 factors = entry[j];
            tileFactorStr.append("        ");
            tileFactorStr.append(Util::StringFormat("vec2({:.6f}, {:.6f}),\n", factors.s, factors.t));
        }
    }
    if ( hasCover )
    {
        for ( U8 j = 0u; j < 4u; ++j )
        {
            tileFactorStr.append( Util::StringFormat( "        vec2({:.6f}, {:.6f}),\n", coverLayer._tileFactors.s, coverLayer._tileFactors.t ) );
        }
    }
    tileFactorStr.pop_back();
    tileFactorStr.pop_back();
    tileFactorStr.append("\n};");

    string helperTextures { GetVariable( _descriptor, "waterCaustics" ) + "," +
                            GetVariable( _descriptor, "underwaterAlbedoTexture" ) + "," +
                            GetVariable( _descriptor, "underwaterDetailTexture" ) + "," +
                            GetVariable( _descriptor, "tileNoiseTexture") };

    ResourceDescriptor<Texture> textureWaterCaustics("Terrain Helper Textures_" + name);
    textureWaterCaustics.assetLocation(Paths::g_imagesLocation);
    textureWaterCaustics.assetName(helperTextures);
    TextureDescriptor& helperTexDescriptor = textureWaterCaustics._propertyDescriptor;
    helperTexDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    helperTexDescriptor._textureOptions._alphaChannelTransparency = false;

    ResourceDescriptor<Texture> heightMapTexture("Terrain Heightmap_" + name);
    heightMapTexture.assetLocation(terrainLocation);
    heightMapTexture.assetName(GetVariable(_descriptor, "heightfieldTex"));
    TextureDescriptor& heightMapDescriptor = heightMapTexture._propertyDescriptor;
    heightMapDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    heightMapDescriptor._dataType = GFXDataFormat::FLOAT_16;
    heightMapDescriptor._baseFormat = GFXImageFormat::RED;
    heightMapDescriptor._packing = GFXImagePacking::UNNORMALIZED;
    heightMapDescriptor._mipMappingState = MipMappingState::OFF;
    heightMapDescriptor._textureOptions._alphaChannelTransparency = false;
    heightMapDescriptor._textureOptions._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;

    terrainMaterial->properties().isStatic(true);
    terrainMaterial->properties().isInstanced(true);
    terrainMaterial->properties().texturesInFragmentStageOnly(false);
    if ( !terrainMaterial->setTexture( TextureSlot::UNIT0, textureAlbedoMaps, albedoSampler, TextureOperation::NONE, true ) ||
         !terrainMaterial->setTexture( TextureSlot::UNIT1, textureNoiseMedium, noiseMediumSampler, TextureOperation::NONE, true ) ||
         !terrainMaterial->setTexture( TextureSlot::OPACITY, textureBlendMap, blendMapSampler, TextureOperation::NONE, true ) ||
         !terrainMaterial->setTexture( TextureSlot::NORMALMAP, textureNormalMaps, albedoSampler, TextureOperation::NONE ) ||
         !terrainMaterial->setTexture( TextureSlot::HEIGHTMAP, heightMapTexture, heightMapSampler, TextureOperation::NONE, true ) ||
         !terrainMaterial->setTexture( TextureSlot::SPECULAR, textureWaterCaustics, albedoSampler, TextureOperation::NONE, true ) ||
         !terrainMaterial->setTexture( TextureSlot::METALNESS,
                                       textureExtraMaps,
                                       albedoSampler,
                                       TextureOperation::NONE,
                                       useHeight ) ||
         !terrainMaterial->setTexture( TextureSlot::EMISSIVE, GetResourceRef( Texture::DefaultTexture2DArray() ), albedoSampler, TextureOperation::NONE ) )
    {
        DestroyResource( terrainMaterialHandle );
        return false;
    }

    const float2 WorldScale = tessParams().WorldScale();

    terrainMaterial->addShaderDefine("ENABLE_TBN");
    terrainMaterial->addShaderDefine("TEXTURE_TILE_SIZE " + Util::to_string(Config::Terrain::TEXTURE_TILE_REPEATS));
    terrainMaterial->addShaderDefine("TERRAIN_HEIGHT_OFFSET " + Util::to_string(altitudeRange.x));
    terrainMaterial->addShaderDefine("WORLD_SCALE_X " + Util::to_string(WorldScale.width));
    terrainMaterial->addShaderDefine("WORLD_SCALE_Y " + Util::to_string(altitudeRange.y - altitudeRange.x));
    terrainMaterial->addShaderDefine("WORLD_SCALE_Z " + Util::to_string(WorldScale.height));
    terrainMaterial->addShaderDefine("INV_CONTROL_VTX_PER_TILE_EDGE " + Util::to_string(1.f / TessellationParams::VTX_PER_TILE_EDGE));
    terrainMaterial->addShaderDefine(Util::StringFormat("CONTROL_VTX_PER_TILE_EDGE {}", TessellationParams::VTX_PER_TILE_EDGE));
    terrainMaterial->addShaderDefine(Util::StringFormat("PATCHES_PER_TILE_EDGE {}", TessellationParams::PATCHES_PER_TILE_EDGE));
    terrainMaterial->addShaderDefine(Util::StringFormat("MAX_TEXTURE_LAYERS {}", layerCount));
    terrainMaterial->addShaderDefine("STATIC_TERRAIN");
    if (terrainConfig.detailLevel > 1)
    {
        terrainMaterial->addShaderDefine("REDUCE_TEXTURE_TILE_ARTIFACT");
    }
    terrainMaterial->addShaderDefine(ShaderType::FRAGMENT, tileFactorStr, false);
    if ( useHeight )
    {
        terrainMaterial->addShaderDefine( ShaderType::FRAGMENT, BuildTerrainLayerReliefLookup( layerReliefs, shaderLayerCount ), false );
    }
    terrainMaterial->addShaderDefine( ShaderType::FRAGMENT, BuildTerrainChannelLookup( _descriptor ), false );
    terrainMaterial->addShaderDefine( ShaderType::FRAGMENT, Util::StringFormat( "TERRAIN_SLICE_COUNT {}", std::max( albedoDescriptor._layerCount, U16_ONE ) ) );

    if (!terrainMaterial->properties().receivesShadows())
    {
        terrainMaterial->addShaderDefine(ShaderType::FRAGMENT, "DISABLE_SHADOW_MAPPING");
    }

    terrainMaterial->computeShaderCBK([name, terrainConfig, useHeight, &config = context.config()](Material* material, const RenderStagePass stagePass) {
        
        const Terrain::WireframeMode wMode = terrainConfig.wireframe 
                                                    ? Terrain::WireframeMode::EDGES 
                                                    : terrainConfig.showNormals
                                                            ? Terrain::WireframeMode::NORMALS
                                                            : terrainConfig.showLoDs 
                                                                ? Terrain::WireframeMode::LODS
                                                                : terrainConfig.showTessLevels 
                                                                    ? Terrain::WireframeMode::TESS_LEVELS
                                                                    : terrainConfig.showBlendMap 
                                                                        ? Terrain::WireframeMode::BLEND_MAP
                                                                        : Terrain::WireframeMode::NONE;

        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "terrainTess.glsl";

        ShaderModuleDescriptor tescModule = {};
        tescModule._moduleType = ShaderType::TESSELLATION_CTRL;
        tescModule._sourceFile = "terrainTess.glsl";

        ShaderModuleDescriptor teseModule = {};
        teseModule._moduleType = ShaderType::TESSELLATION_EVAL;
        teseModule._sourceFile = "terrainTess.glsl";

        ShaderModuleDescriptor geomModule = {};
        geomModule._moduleType = ShaderType::GEOMETRY;
        geomModule._sourceFile = "terrainTess.glsl";
        geomModule._defines.emplace_back("INPUT_PRIMITIVE_SIZE 3");

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back(vertModule);
        shaderDescriptor._modules.push_back(tescModule);
        shaderDescriptor._modules.push_back(teseModule);

        const bool hasGeometryPass = wMode == Terrain::WireframeMode::EDGES || wMode == Terrain::WireframeMode::NORMALS;
        if (hasGeometryPass)
        {
            shaderDescriptor._modules.push_back(geomModule);
        }

        const bool depthOnly = IsDepthPass(stagePass) && !IsShadowPass(stagePass) && !IsZPrePass(stagePass);
        if (!depthOnly)
        {
            shaderDescriptor._modules.emplace_back(ShaderType::FRAGMENT, "terrainTess.glsl");
        }

        string propName;
        for (ShaderModuleDescriptor& shaderModule : shaderDescriptor._modules) {
            string shaderPropName;

            if (wMode != Terrain::WireframeMode::NONE) {
                if (hasGeometryPass) {
                    shaderPropName += ".DebugView";
                    shaderModule._defines.emplace_back("TOGGLE_DEBUG");
                }

                if (wMode == Terrain::WireframeMode::EDGES) {
                    shaderPropName += ".WireframeView";
                    shaderModule._defines.emplace_back("TOGGLE_WIREFRAME");
                } else if (wMode == Terrain::WireframeMode::NORMALS) {
                    shaderPropName += ".PreviewNormals";
                    shaderModule._defines.emplace_back("TOGGLE_NORMALS");
                } else if (wMode == Terrain::WireframeMode::LODS) {
                    shaderPropName += ".PreviewLoDs";
                    shaderModule._defines.emplace_back("TOGGLE_LODS");
                } else if (wMode == Terrain::WireframeMode::TESS_LEVELS) {
                    shaderPropName += ".PreviewTessLevels";
                    shaderModule._defines.emplace_back("TOGGLE_TESS_LEVEL");
                } else if (wMode == Terrain::WireframeMode::BLEND_MAP) {
                    shaderPropName += ".PreviewBlendMap";
                    shaderModule._defines.emplace_back("TOGGLE_BLEND_MAP");
                }
            }

            if (shaderPropName.length() > propName.length()) {
                propName = shaderPropName;
            }
        }

        if (stagePass._stage == RenderStage::SHADOW) {
            // World AO is a depth-only target. Every other shadow map stores moments.
            const bool storesMoments = !ShadowMap::IsWorldAOPass(stagePass);
            for (ShaderModuleDescriptor& shaderModule : shaderDescriptor._modules) {
                if (shaderModule._moduleType == ShaderType::FRAGMENT) {
                    shaderModule._variant = storesMoments ? "Shadow.VSM" : "Shadow";
                }
            }
            shaderDescriptor._name = ((storesMoments ? "Terrain_ShadowVSM-" : "Terrain_ShadowDepth-") + name + propName).c_str();
        } else if (stagePass._stage == RenderStage::DISPLAY) {
            if ( useHeight && Material::ShadesReliefForward( config ) )
            {
                shaderDescriptor._globalDefines.emplace_back( "RELIEF_FORWARD_ONLY", true );
            }
            if (stagePass._passType == RenderPassType::PRE_PASS) {
                for (ShaderModuleDescriptor& shaderModule : shaderDescriptor._modules) {
                    if (shaderModule._moduleType == ShaderType::FRAGMENT) {
                        shaderModule._variant = "PrePass";
                    }
                    shaderModule._defines.emplace_back("PRE_PASS");
                }
                shaderDescriptor._name = ("Terrain_PrePass-" + name + propName).c_str();
            } else {
                if ( useHeight && material->properties().parallaxSelfShadow() )
                {
                    shaderDescriptor._globalDefines.emplace_back( "SURFACE_RELIEF_SHADOW", true );
                }
                shaderDescriptor._name = ("Terrain_Colour-" + name + propName).c_str();
            }
        } else { // Not RenderStage::DISPLAY
            if (depthOnly)
            {
                for (ShaderModuleDescriptor& shaderModule : shaderDescriptor._modules) {
                    shaderModule._defines.emplace_back("LOW_QUALITY");
                    shaderModule._defines.emplace_back("MAX_TESS_LEVEL 16");
                }

                shaderDescriptor._name = ("Terrain_PrePass_LowQuality-" + name + propName).c_str();
            } else {
                for (ShaderModuleDescriptor& shaderModule : shaderDescriptor._modules) {
                    if (shaderModule._moduleType == ShaderType::FRAGMENT) {
                        shaderModule._variant = "LQPass";
                    }

                    shaderModule._defines.emplace_back("LOW_QUALITY");
                    shaderModule._defines.emplace_back("MAX_TESS_LEVEL 16");
                }
                if (stagePass._stage == RenderStage::REFLECTION) {
                    shaderDescriptor._name = ("Terrain_Colour_LowQuality_Reflect-" + name + propName).c_str();
                } else {
                    shaderDescriptor._name = ("Terrain_Colour_LowQuality-" + name + propName).c_str();
                }
            }
        }

        return shaderDescriptor;
    });
    
    terrainMaterial->computeRenderStateCBK( []( [[maybe_unused]] Material* material,
                                                const RenderStagePass stagePass,
                                                RenderStateBlock& blockInOut )
    {
        blockInOut._cullMode          = CullMode::BACK; // Cube captures only rotate the camera, so nothing is mirrored there
        blockInOut._tessControlPoints = 4u;
        blockInOut._zFunc             = IsDepthPass( stagePass ) ? ComparisonFunction::LEQUAL : ComparisonFunction::EQUAL;
    } );

    AttributeMap vertexFormat{};
    auto& vertBindings = vertexFormat._vertexBindings.emplace_back();
    vertBindings._bufferBindIndex = 0u;
    vertBindings._perVertexInputRate = false;
    vertBindings._strideInBytes = 2 * (4u * sizeof(F32));

    {
        AttributeDescriptor& desc = vertexFormat._attributes[to_base(AttribLocation::POSITION)];
        desc._vertexBindingIndex = vertBindings._bufferBindIndex;
        desc._componentsPerElement = 4u;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = 0u * sizeof(F32);
    }
    {
        AttributeDescriptor& desc = vertexFormat._attributes[to_base(AttribLocation::COLOR)];
        desc._vertexBindingIndex = vertBindings._bufferBindIndex;
        desc._componentsPerElement = 4u;
        desc._dataType = GFXDataFormat::FLOAT_32;
        desc._normalized = false;
        desc._strideInBytes = 4u * sizeof(F32);
    }
    terrainMaterial->setPipelineLayout(PrimitiveTopology::PATCH, vertexFormat);

    setMaterialTemplate( terrainMaterialHandle, vertexFormat );

    TerrainMapImages maps{};
    const vector<string> channelMaterials = TerrainChannelMaterials( _descriptor );
    const vector<FColour4> sliceAverages = scaleGroundColours( textureQuality );
    if ( _descriptor._hasVegetation )
    {
        bakeGroundColourMap( context, maps, splatTextures, channelMaterials, sliceAverages );
    }
    if ( _descriptor._layerLookup )
    {
        _layerNames = channelMaterials;
        bakeLayerMap( context, maps, splatTextures );
    }

    if (!loadResources(context, maps))
    {
        Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_LOAD" ), name );
        return false;
    }

    return Object3D::load( context );
}

void Terrain::bakeLayerMap( PlatformContext& context, TerrainMapImages& maps, const std::span<const string> blendMaps )
{
    const ResourcePath terrainLocation{ Paths::g_heightmapLocation / GetVariable( _descriptor, "descriptor" ) };
    vector<std::shared_ptr<ImageTools::ImageData>> blendImages( blendMaps.size() );
    for ( size_t i = 0u; i < blendMaps.size(); ++i )
    {
        blendImages[i] = maps.load( context, terrainLocation, blendMaps[i] );
        if ( blendImages[i] == nullptr )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_DOES_NOT_KNOW_ITS_TEXTURE" ), resourceName().c_str(), blendMaps[i] );
            return;
        }
    }

    constexpr U16 mapSize = Config::Terrain::LAYER_MAP_SIZE;
    vector<U8> layers( to_size( mapSize ) * mapSize );
    vector<FColour4> blendWeights( blendImages.size() );
    for ( U16 y = 0u; y < mapSize; ++y )
    {
        for ( U16 x = 0u; x < mapSize; ++x )
        {
            for ( size_t i = 0u; i < blendImages.size(); ++i )
            {
                blendWeights[i] = BlendMapWeights( *blendImages[i], x, y, mapSize );
            }
            layers[to_size( y ) * mapSize + x] = TerrainDominantLayer( blendWeights, _layerNames );
        }
    }
    _layerMap = TerrainLayerMap{ MOV( layers ), mapSize };
}

bool Terrain::unload()
{
    for ( TerrainChunk* chunk : _terrainChunks )
    {
        Attorney::TerrainChunkVegetation::destroyVegetation( *chunk );
    }
    DestroyResource(_vegetation);
    DestroyResource( _groundColourMap );
    return Object3D::unload();
}

vector<FColour4> Terrain::scaleGroundColours( const U8 textureQuality )
{
    // The smallest copy of a map gives the same average as the one the terrain draws
    const ResourcePath locations[] = { Paths::g_climatesLowResLocation, ClimatesLocation( textureQuality ) };
    const vector<string> materials = TerrainSliceMaterials( _descriptor );
    _sliceColourScale.assign( std::max<size_t>( materials.size(), 1u ), FColour4{ 1.f, 1.f, 1.f, 1.f } );

    vector<FColour4> averages( materials.size() );
    vector<U8> pixels;
    bool allRead = true;
    for ( size_t i = 0u; i < materials.size(); ++i )
    {
        const ResourcePath albedoMap = GroundImage( ClimatesLocation( textureQuality ), materials[i], "Albedo_roughness", "png" );
        U16 width                    = 0u;
        U16 height                   = 0u;
        const bool read              = std::ranges::any_of( locations, [&albedoMap, &pixels, &width, &height]( const ResourcePath& location )
        {
            return fileExists( location / albedoMap ) && ImageTools::LoadRGBA8( location, albedoMap.string(), pixels, width, height );
        } );
        if ( !read )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_CANNOT_READ_ALBEDO_MAP" ), resourceName().c_str(), albedoMap.string() );
            allRead = false;
            continue;
        }

        averages[i]       = TerrainLayerAverage( pixels );
        const auto wanted = std::ranges::find( _descriptor._materialColours, materials[i], &GroundMaterialColour::_material );
        // The map that stands in for a missing one keeps its own colours
        if ( wanted != _descriptor._materialColours.end() && albedoMap.fileSystemPath().parent_path() == materials[i] )
        {
            _sliceColourScale[i].rgb = GroundColourScale( averages[i].rgb, wanted->_average );
            averages[i]              = averages[i] * _sliceColourScale[i];
        }
    }
    return allRead ? averages : vector<FColour4>{};
}

void Terrain::bakeGroundColourMap( PlatformContext& context,
                                   TerrainMapImages& maps,
                                   const std::span<const string> blendMaps,
                                   const std::span<const string> channelMaterials,
                                   const std::span<const FColour4> sliceAverages )
{
    const auto fail = [this]( const char* message, const std::string_view file )
    {
        Console::warnfn( message, resourceName().c_str(), file );
    };

    const ResourcePath terrainLocation = Paths::g_heightmapLocation / GetVariable( _descriptor, "descriptor" );
    vector<std::shared_ptr<ImageTools::ImageData>> blendImages;
    blendImages.reserve( blendMaps.size() );
    for ( const string& blendMap : blendMaps )
    {
        std::shared_ptr<ImageTools::ImageData> image = maps.load( context, terrainLocation, blendMap );
        if ( image == nullptr )
        {
            fail( LOCALE_STR( "WARN_TERRAIN_GROUND_COLOUR_CANNOT_READ_BLEND_MAP" ), blendMap );
            return;
        }
        blendImages.push_back( MOV( image ) );
    }

    const vector<string> materials = TerrainSliceMaterials( _descriptor );
    if ( sliceAverages.size() != materials.size() )
    {
        fail( LOCALE_STR( "WARN_TERRAIN_GROUND_COLOUR_CANNOT_READ_ALBEDO_MAPS" ), terrainLocation.string() );
        return;
    }

    vector<FColour4> layerAverages( channelMaterials.size() );
    vector<F32> channelMask( channelMaterials.size(), 0.f );
    for ( size_t i = 0u; i < channelMaterials.size(); ++i )
    {
        const auto it = std::ranges::find( materials, channelMaterials[i] );
        if ( it != materials.end() )
        {
            layerAverages[i] = sliceAverages[to_size( it - materials.begin() )];
            channelMask[i]   = 1.f;
        }
    }

    const TerrainCoverLayer& cover = _descriptor._coverLayer;
    const auto coverMaterial       = std::ranges::find( materials, cover._material );
    const bool hasCover            = coverMaterial != materials.end();
    vector<FColour4> coveredAverages;
    if ( hasCover )
    {
        const FColour4& coverAverage = sliceAverages[to_size( coverMaterial - materials.begin() )];
        coveredAverages.resize( layerAverages.size() );
        for ( size_t i = 0u; i < layerAverages.size(); ++i )
        {
            coveredAverages[i] = Lerp( layerAverages[i], coverAverage, cover._layerShares[i / 4u][i % 4u] );
        }
    }

    constexpr U16 mapSize      = Config::Terrain::GROUND_COLOUR_MAP_SIZE;
    constexpr size_t sliceSize = to_size( mapSize ) * mapSize * 4u;
    const U16 sliceCount       = hasCover ? 2u : 1u;
    vector<U8> texels( sliceSize * sliceCount );
    vector<FColour4> blendWeights( blendImages.size() );
    for ( U16 y = 0u; y < mapSize; ++y )
    {
        for ( U16 x = 0u; x < mapSize; ++x )
        {
            for ( size_t i = 0u; i < blendImages.size(); ++i )
            {
                blendWeights[i] = BlendMapWeights( *blendImages[i], x, y, mapSize );
                for ( U8 channel = 0u; channel < 4u; ++channel )
                {
                    blendWeights[i][channel] *= channelMask[i * 4u + channel];
                }
            }

            const size_t offset  = ( to_size( y ) * mapSize + x ) * 4u;
            const UColour4 texel = TerrainGroundColourTexel( blendWeights, layerAverages );
            std::memcpy( &texels[offset], texel._v, 4u );
            if ( hasCover )
            {
                const UColour4 coveredTexel = TerrainGroundColourTexel( blendWeights, coveredAverages );
                std::memcpy( &texels[sliceSize + offset], coveredTexel._v, 4u );
            }
        }
    }

    TextureDescriptor mapDescriptor{};
    mapDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
    mapDescriptor._packing = GFXImagePacking::NORMALIZED_SRGB;
    mapDescriptor._layerCount = sliceCount;
    mapDescriptor._mipMappingState = MipMappingState::OFF;
    mapDescriptor._textureOptions._alphaChannelTransparency = false; //roughness
    mapDescriptor._textureOptions._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;

    ResourceDescriptor<Texture> groundColourMap( ownResourceName( "Terrain Ground Colour" ), mapDescriptor );
    groundColourMap.waitForReady( true );
    _groundColourMap = CreateResource( groundColourMap );
    if ( _groundColourMap == INVALID_HANDLE<Texture> ||
         Get( _groundColourMap )->createWithData( std::as_bytes( std::span{ texels } ), vec3<U16>{ mapSize, mapSize, 1u }, {} ) == ImageUsage::UNDEFINED )
    {
        DestroyResource( _groundColourMap );
        fail( LOCALE_STR( "WARN_TERRAIN_GROUND_COLOUR_CANNOT_CREATE_TEXTURE" ), resourceName().c_str() );
    }
}

string Terrain::ownResourceName( const std::string_view use ) const
{
    return Util::StringFormat( "{}_{}_{}", use, resourceName(), getGUID() );
}

SamplerDescriptor TerrainFieldSampler() noexcept
{
    SamplerDescriptor sampler = {};
    sampler._wrapU           = TextureWrap::CLAMP_TO_EDGE;
    sampler._wrapV           = TextureWrap::CLAMP_TO_EDGE;
    sampler._wrapW           = TextureWrap::CLAMP_TO_EDGE;
    sampler._mipSampling     = TextureMipSampling::NONE;
    sampler._anisotropyLevel = 0u;
    return sampler;
}

namespace
{
    /// One byte per texel, laid over the terrain. Returns an invalid handle when the texture cannot be filled.
    [[nodiscard]] Handle<Texture> CreateFieldTexture( const std::string_view name,
                                                      const std::span<const U8> texels,
                                                      const U16 size )
    {
        TextureDescriptor descriptor{};
        descriptor._texType                                  = TextureType::TEXTURE_2D_ARRAY;
        descriptor._layerCount                               = 1u;
        descriptor._baseFormat                               = GFXImageFormat::RED;
        descriptor._mipMappingState                          = MipMappingState::OFF;
        descriptor._textureOptions._alphaChannelTransparency = false;
        descriptor._textureOptions._outputFormat             = ImageTools::ImageOutputFormat::UNCOMPRESSED;

        ResourceDescriptor<Texture> resource( name, descriptor );
        resource.waitForReady( true );
        Handle<Texture> texture = CreateResource( resource );
        if ( texture == INVALID_HANDLE<Texture> )
        {
            return texture;
        }

        // Tightly packed single bytes: rows need no padding
        PixelAlignment alignment{};
        alignment._alignment = 1u;

        const vec3<U16> dimensions{ size, size, 1u };
        if ( Get( texture )->createWithData( std::as_bytes( texels ), dimensions, alignment ) == ImageUsage::UNDEFINED )
        {
            DestroyResource( texture );
            return INVALID_HANDLE<Texture>;
        }
        return texture;
    }
}

bool Terrain::coverageTint( const TerrainCoverageTint& tint )
{
    Material* material = Get( _materialTemplate );
    if ( material == nullptr || tint._size == 0u || tint._coverage.size() != to_size( tint._size ) * tint._size )
    {
        return false;
    }

    Handle<Texture> mask = CreateFieldTexture( ownResourceName( "Terrain Coverage Tint" ), tint._coverage, tint._size );
    if ( mask == INVALID_HANDLE<Texture> )
    {
        return false;
    }

    // The material takes over the mask. Its shaders reserve the occlusion slot for themselves (NO_OCCLUSION_TEX).
    if ( !material->setTexture( TextureSlot::OCCLUSION, mask, TerrainFieldSampler(), TextureOperation::NONE ) )
    {
        DestroyResource( mask );
        return false;
    }

    // Tells the editor the slot holds the mask, not ambient occlusion
    material->setTextureLabel( TextureSlot::OCCLUSION, tint._label != nullptr ? tint._label : LOCALE_TEXT( "TERRAIN_COVERAGE_TINT" ) );
    material->addShaderDefine( ShaderType::FRAGMENT, "HAS_COVERAGE_TINT" );
    _coverageTint.set( tint._colour, std::clamp( tint._strength, 0.f, 1.f ) );
    return true;
}

void Terrain::addSkyOpennessDefines( Material& material ) const
{
    const BoundingBox& bounds = getBounds();
    material.addShaderDefine( ShaderType::FRAGMENT,
                              Util::StringFormat( "SKY_OPENNESS_UV vec4({:.6f}, {:.6f}, {:.9f}, {:.9f})",
                                                  bounds._min.x,
                                                  bounds._min.z,
                                                  1.f / ( bounds._max.x - bounds._min.x ),
                                                  1.f / ( bounds._max.z - bounds._min.z ) ) );

    const TerrainCoverLayer& cover = _descriptor._coverLayer;
    if ( !cover._material.empty() )
    {
        const auto define = [&material]( const string& text ) { material.addShaderDefine( ShaderType::FRAGMENT, text ); };
        define( Util::StringFormat( "GROUND_COVER_OPENNESS vec2({:.4f}, {:.4f})", cover._openness.x, cover._openness.y ) );
        define( Util::StringFormat( "GROUND_COVER_VARIATION vec2({:.4f}, {:.4f})", cover._variation.x, cover._variation.y ) );
    }
}

Handle<Texture> Terrain::skyOpenness( const std::span<const U8> openness, const U16 size, const char* label )
{
    Material* material = Get( _materialTemplate );
    if ( material == nullptr || size == 0u || openness.size() != to_size( size ) * size )
    {
        return INVALID_HANDLE<Texture>;
    }

    Handle<Texture> map = CreateFieldTexture( ownResourceName( "Terrain Sky Openness" ), openness, size );
    if ( map == INVALID_HANDLE<Texture> )
    {
        return map;
    }

    if ( !material->setTexture( TextureSlot::ROUGHNESS, map, TerrainFieldSampler(), TextureOperation::NONE, true ) )
    {
        DestroyResource( map );
        return INVALID_HANDLE<Texture>;
    }

    material->setTextureLabel( TextureSlot::ROUGHNESS, label );
    addSkyOpennessDefines( *material );
    return map;
}

void Terrain::coverageTintFade( const F32 startDistance, const F32 endDistance ) noexcept
{
    _coverageTintStart.store( startDistance, std::memory_order_relaxed );
    _coverageTintEnd.store( endDistance, std::memory_order_relaxed );
}

bool Terrain::loadResources( PlatformContext& context, TerrainMapImages& maps )
{
    _loadContext = &context;

    ResourcePath terrainMapLocation{ Paths::g_heightmapLocation / GetVariable( _descriptor, "descriptor" ) };
    ResourcePath terrainRawFile{ GetVariable( _descriptor, "heightfield" ) };

    const vec2<U16> terrainDimensions = _descriptor._dimensions;

    const F32 minAltitude = _descriptor._altitudeRange.x;
    const F32 maxAltitude = _descriptor._altitudeRange.y;
    if ( terrainDimensions.x < 5u || terrainDimensions.y < 5u ||
         !TerrainAltitudeRangeIsValid( _descriptor._altitudeRange ) )
    {
        return false;
    }
    BoundingBox& terrainBB = _boundingBox;

    terrainBB.set( float3( -terrainDimensions.x * 0.5f, minAltitude, -terrainDimensions.y * 0.5f ),
                   float3( terrainDimensions.x * 0.5f, maxAltitude, terrainDimensions.y * 0.5f ) );

    const float3& bMin = terrainBB._min;
    const float3& bMax = terrainBB._max;

    const size_t expectedVertexCount = to_size( terrainDimensions.x ) * terrainDimensions.y;
    const bool flipHeight = !ImageTools::UseUpperLeftOrigin();
    const auto rawSize = to_I64( expectedVertexCount * sizeof(U16) );
    vector<U8> raw;
    U64 rawHash = val_64_const;
    {
        std::ifstream stream;
        std::istream* opened = nullptr;
        if ( readFile( terrainMapLocation, terrainRawFile.string(), FileType::BINARY, stream ) == FileError::NONE )
        {
            opened = &stream;
        }
        TerrainCollisionRawUpdate loaded = LoadTerrainCollisionRaw( opened, rawSize );
        raw = MOV( loaded._bytes );
        _collisionHeightDataValid = loaded._collisionHeightDataValid;
        if ( loaded._hadTrailingBytes )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_RAW_HAS_TRAILING_BYTES_CPU" ),
                             resourceName().c_str(), terrainRawFile.string().c_str() );
        }
        else if ( loaded._truncated )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_RAW_SHORTER_THAN_EXPECTED_MISSING" ),
                             resourceName().c_str(), terrainRawFile.string().c_str() );
        }
        for ( const U8 value : raw )
        {
            rawHash = (rawHash ^ value) * prime_64_const;
        }
    }
    _heightfieldContentHash = rawHash;
    if ( !_collisionHeightDataValid )
    {
        Console::warnfn( LOCALE_STR( "WARN_TERRAIN_HAS_NO_COLLIDER_EXPECTED_BYTES" ),
                         resourceName().c_str(), rawSize, terrainRawFile.string().c_str() );
    }

    const std::string heightCacheName = TerrainHeightCacheName( GetVariable( _descriptor, "descriptor" ),
                                                                terrainRawFile.string(),
                                                                terrainDimensions,
                                                                _descriptor._altitudeRange, rawHash, flipHeight );

    _physicsVerts.clear();
    ByteBuffer terrainCache;
    const size_t vertexBytes = expectedVertexCount * sizeof(VertexBuffer::Vertex);
    if ( _collisionHeightDataValid && terrainCache.loadFromFile( Paths::g_terrainCacheLocation, heightCacheName ) &&
         terrainCache.bufferSize() == sizeof(U16) + vertexBytes + sizeof(U8) )
    {
        U16 version = 0u;
        terrainCache >> version;
        if ( version == BYTE_BUFFER_VERSION )
        {
            _physicsVerts.resize( expectedVertexCount );
            terrainCache.read( reinterpret_cast<Byte*>(_physicsVerts.data()), vertexBytes );
        }
    }

    if ( _physicsVerts.empty() )
    {

        constexpr F32 ushortMax = 1.f + U16_MAX;

        const U32 terrainWidth  = terrainDimensions.x;
        const U32 terrainHeight = terrainDimensions.y;

        _physicsVerts.resize( to_size( terrainWidth ) * terrainHeight );

        const F32 altitudeRange = maxAltitude - minAltitude;

        const F32 bXRange = bMax.x - bMin.x;
        const F32 bZRange = bMax.z - bMin.z;


        ParallelForDescriptor descriptor = {};
        descriptor._iterCount = terrainHeight;
        descriptor._partitionSize = std::min(terrainHeight, 64u);
        Parallel_For(context.taskPool(TaskPoolType::HIGH_PRIORITY), descriptor, [&](const U32 start, const U32 end)
        {
            for ( U32 height = start; height < end; ++height )
            {
                for ( U32 width = 0; width < terrainWidth; ++width )
                {
                    const U32 idxTER = TER_COORD( width, height, terrainWidth );
                    float3& vertexData = _physicsVerts[idxTER]._position;


                    U32 heightSample = 0u;

                    if ( !raw.empty() )
                    {
                        const size_t idx = to_size( TerrainDecodedRawSampleIndex( width, height, terrainWidth, terrainHeight, flipHeight ) ) * sizeof(U16);
                        heightSample = to_U32(raw[idx]) | (to_U32(raw[idx + 1u]) << 8u);
                    }
                    const F32 yOffset = altitudeRange * (to_F32(heightSample) / ushortMax) + minAltitude;


                    //Surely the id is unique and memory has also been allocated beforehand
                    vertexData.set( bMin.x + to_F32( width ) * bXRange / (terrainWidth - 1),       //X
                                    yOffset,                                                     //Y
                                    bMin.z + to_F32( height ) * bZRange / (terrainHeight - 1) );    //Z
                }
            }
        });

        constexpr U32 offset = TERRAIN_NORMAL_SAMPLE_REACH;
        Parallel_For(context.taskPool(TaskPoolType::HIGH_PRIORITY), descriptor, [this, terrainWidth, terrainHeight](const U32 start, const U32 end)
        {
            TerrainComputeNormalRows( _physicsVerts, terrainWidth, terrainHeight, start, end );
        });

        for ( U32 j = 0u; j < offset; ++j )
        {
            for ( U32 i = 0u; i < terrainWidth; ++i )
            {
                U32 idx0 = TER_COORD( i, j, terrainWidth );
                U32 idx1 = TER_COORD( i, offset, terrainWidth );

                _physicsVerts[idx0]._normal  = _physicsVerts[idx1]._normal;
                _physicsVerts[idx0]._tangent = _physicsVerts[idx1]._tangent;

                idx0 = TER_COORD( i, terrainHeight - 1 - j, terrainWidth );
                idx1 = TER_COORD( i, terrainHeight - 1 - offset, terrainWidth );

                _physicsVerts[idx0]._normal  = _physicsVerts[idx1]._normal;
                _physicsVerts[idx0]._tangent = _physicsVerts[idx1]._tangent;
            }
        }

        for ( U32 i = 0u; i < offset; ++i )
        {
            for ( U32 j = 0u; j < terrainHeight; ++j )
            {
                U32 idx0 = TER_COORD( i, j, terrainWidth );
                U32 idx1 = TER_COORD( offset, j, terrainWidth );

                _physicsVerts[idx0]._normal  = _physicsVerts[idx1]._normal;
                _physicsVerts[idx0]._tangent = _physicsVerts[idx1]._tangent;

                idx0 = TER_COORD( terrainWidth - 1 - i, j, terrainWidth );
                idx1 = TER_COORD( terrainWidth - 1 - offset, j, terrainWidth );

                _physicsVerts[idx0]._normal  = _physicsVerts[idx1]._normal;
                _physicsVerts[idx0]._tangent = _physicsVerts[idx1]._tangent;
            }
        }

        if ( _collisionHeightDataValid )
        {
            terrainCache.clear();
            terrainCache << BYTE_BUFFER_VERSION;
            terrainCache.append( _physicsVerts.data(), _physicsVerts.size() );
            // Always store the footer the reader checks. dumpToFile skips its own append when the
            // payload already ends in BUFFER_FORMAT_VERSION, which would drop the byte the size check requires.
            terrainCache << ByteBuffer::BUFFER_FORMAT_VERSION;
            if ( terrainCache.dumpToFile( Paths::g_terrainCacheLocation, heightCacheName ) )
            {
                DeleteOldHeightCaches( heightCacheName );
            }
            else
            {
                Console::warnfn( LOCALE_STR( "WARN_TERRAIN_COULD_NOT_WRITE_ITS_HEIGHT" ), resourceName().c_str() );
            }
        }
    }

    postBuild(context);

    if ( _descriptor._hasVegetation )
    {
        createVegetation( context, maps );
    }

    if ( Vegetation* vegetationPtr = Get( _vegetation ) )
    {
        const ResourcePath terrainLocation{ Paths::g_heightmapLocation / GetVariable( _descriptor, "descriptor" ) };
        vegetationPtr->preparePlacement( context, LoadPlacementMaps( context, maps, terrainLocation, _descriptor._vegetationPlacement, resourceName().c_str() ) );
    }

    // Every chunk's trees stand before any chunk's grass is placed: grass rules can answer to the canopy over it
    const auto& chunks = terrainChunks();
    ParallelForDescriptor vegetationJobs{};
    vegetationJobs._iterCount = _descriptor._hasVegetation ? to_U32( chunks.size() ) : 0u;
    vegetationJobs._partitionSize = 1u;
    Parallel_For( context.taskPool( TaskPoolType::HIGH_PRIORITY ), vegetationJobs,
                  [&chunks, &context, vegetation = _vegetation]( const U32 start, const U32 end )
    {
        for ( U32 i = start; i < end; ++i )
        {
            Attorney::TerrainChunkVegetation::initVegetation( *chunks[i], context, vegetation );
        }
    } );
    if ( Vegetation* vegetationPtr = Get( _vegetation ) )
    {
        vegetationPtr->prepareGrassPlacement( context );
    }
    Parallel_For( context.taskPool( TaskPoolType::HIGH_PRIORITY ), vegetationJobs,
                  [&chunks]( const U32 start, const U32 end )
    {
        for ( U32 i = start; i < end; ++i )
        {
            Attorney::TerrainChunkVegetation::placeGrass( *chunks[i] );
        }
    } );
    // Nothing reads what the placement rules were measured from once every chunk is placed. The census and the
    // instance buffers take what was placed
    if ( Vegetation* vegetationPtr = Get( _vegetation ) )
    {
        vegetationPtr->releasePlacementFields();
        vegetationPtr->allocateInstanceBuffers( context );
        vegetationPtr->takeCensus();
        vegetationPtr->shadeGround();
    }
    layGroundDecals( context, maps );

    static std::atomic<U64> s_collisionHeightRevision{ 0u };
    _collisionHeightRevision = ++s_collisionHeightRevision;
    Console::printfn( LOCALE_STR( "TERRAIN_LOAD_END" ), resourceName() );
    return true;
}

TerrainFields Terrain::environmentFields( const TerrainFieldSettings& settings, TaskPool* pool ) const
{
    constexpr U16 FIELD_SIZE = Config::Terrain::ENVIRONMENT_FIELD_SIZE;

    const ScalarField heights = SampleTerrainHeights( FIELD_SIZE, [this]( const F32 u, const F32 v )
    {
        return getVert( u, v, true )._position.y;
    }, pool );

    const BoundingBox& bounds = getBounds();
    const float2 texelSize{ (bounds._max.x - bounds._min.x) / FIELD_SIZE, (bounds._max.z - bounds._min.z) / FIELD_SIZE };
    return BuildTerrainFields( heights, texelSize, settings, pool );
}

void Terrain::layGroundDecals( PlatformContext& context, TerrainMapImages& maps )
{
    const GroundDecalRules& rules = _descriptor._groundDecals;
    const float2 terrainCentre = getBounds().getCenter().xz();
    const float2 halfSize{ _descriptor._dimensions.width * 0.5f, _descriptor._dimensions.height * 0.5f };
    const float2 terrainMin = terrainCentre - halfSize;
    const float2 terrainMax = terrainCentre + halfSize;
    const auto groundAt = [this, terrainMin, terrainMax]( const float2 position ) -> std::optional<GroundDecals::Ground>
    {
        if ( position.x <= terrainMin.x || position.y <= terrainMin.y ||
             position.x >= terrainMax.x || position.y >= terrainMax.y )
        {
            return std::nullopt;
        }
        const Vert vert = getVertFromGlobal( position.x, position.y, true );
        return GroundDecals::Ground{ ._position = vert._position, ._normal = Normalized( vert._normal ) };
    };

    const U32 missingMeshes = MissingPlantMeshes( rules, TreeMeshNumbers( _descriptor ) );
    for ( U32 mesh = 0u; mesh < MAX_VEGETATION_TREE_MESHES; ++mesh )
    {
        if ( ((missingMeshes >> mesh) & 1u) != 0u )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_GROUND_DECALS_ROUND_MISSING_MESH" ),
                             resourceName().c_str(), mesh + 1u, mesh + 1u );
        }
    }

    GroundDecals decals{};
    if ( Vegetation* vegetationPtr = Get( _vegetation ); vegetationPtr != nullptr && !rules._plants.empty() )
    {
        const vector<PlantFoot> feet = vegetationPtr->plantFeet();
        for ( const GroundDecalPlants& plants : rules._plants )
        {
            decals.addPlants( plants, feet, groundAt );
        }
    }

    const ResourcePath terrainLocation{ Paths::g_heightmapLocation / GetVariable( _descriptor, "descriptor" ) };
    for ( const GroundDecalEdge& edge : rules._edges )
    {
        const std::shared_ptr<ImageTools::ImageData> image = maps.load( context, terrainLocation, edge._file );
        if ( image == nullptr )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_CANNOT_READ_GROUND_DECAL_EDGE" ),
                              resourceName().c_str(), edge._file );
            continue;
        }
        const GroundPaint paint = ReadGroundPaint( *image, edge, terrainMin, terrainMax );
        decals.addEdge( edge, TraceGroundEdge( paint ), groundAt );
    }
    _groundDecals = MOV( decals );
}

void Terrain::createVegetation( PlatformContext& context, TerrainMapImages& maps )
{
    VegetationDescriptor vegDetails = {};
    vegDetails.parentTerrain = this;
    vegDetails.chunkSize = getQuadtree().targetChunkDimension();
    DIVIDE_ASSERT( vegDetails.chunkSize > 0u );

    vegDetails.treeMeshNumbers = TreeMeshNumbers( _descriptor );
    for ( const U8 number : vegDetails.treeMeshNumbers )
    {
        const size_t i         = number + 1u;
        const size_t meshIndex = vegDetails.treeMeshes.size();
        vegDetails.treeMeshes.push_back( GetVariable( _descriptor, Util::StringFormat( "treeMesh{}", i ) ) );
        vegDetails.treeScales[meshIndex]        = GetVariableF( _descriptor, Util::StringFormat( "treeScale{}", i ) );
        vegDetails.treeDensities[meshIndex]     = GetVariableF( _descriptor, Util::StringFormat( "treeDensity{}", i ) );
        vegDetails.treeDrawDistances[meshIndex] = GetVariableF( _descriptor, Util::StringFormat( "treeDrawDistance{}", i ) );
        vegDetails.treeSways[meshIndex]         = GetVariableF( _descriptor, Util::StringFormat( "treeSways{}", i ) ) > 0.5f;
        vegDetails.treeSurfaces[meshIndex]      = _descriptor._treeSurfaces[number];
            vegDetails.trunkDimensions[meshIndex].set( GetVariableF( _descriptor, Util::StringFormat( "trunkRadius{}", i ) ),
                                                       GetVariableF( _descriptor, Util::StringFormat( "trunkHeight{}", i ) ) );
        vegDetails.treeRotations[meshIndex].set( GetVariableF( _descriptor, Util::StringFormat( "treeRotationX{}", i ) ),
                                                 GetVariableF( _descriptor, Util::StringFormat( "treeRotationY{}", i ) ),
                                                 GetVariableF( _descriptor, Util::StringFormat( "treeRotationZ{}", i ) ) );
    }

    vegDetails.grassWind = _descriptor._grassWind;
    vegDetails.treeWind  = _descriptor._treeWind;
    vegDetails.treeMoss  = _descriptor._treeMoss;
    vegDetails.grassCameraPush._enabled = GetVariableF( _descriptor, "grassCameraPush" ) > 0.5f;
    vegDetails.grassCameraPush._radius = GetVariableF( _descriptor, "grassCameraPushRadius" );
    vegDetails.grassCameraPush._bendAngle = GetVariableF( _descriptor, "grassCameraPushBendAngle" );
    vegDetails.grassCameraPush._height = GetVariableF( _descriptor, "grassCameraPushHeight" );
    vegDetails.grassCameraPush._springFrequency = GetVariableF( _descriptor, "grassCameraPushSpringFrequency" );
    vegDetails.grassCameraPush._springDamping = GetVariableF( _descriptor, "grassCameraPushSpringDamping" );
    vegDetails.grassGroundBlend._rootHeight = GetVariableF( _descriptor, "grassRootBlendHeight" );
    vegDetails.grassGroundBlend._rootStrength = GetVariableF( _descriptor, "grassRootBlendStrength" );
    vegDetails.grassGroundBlend._rootOcclusion = GetVariableF( _descriptor, "grassRootOcclusion" );
    vegDetails.grassGroundBlend._footLift = GetVariableF( _descriptor, "grassFootLift" );
    vegDetails.grassGroundBlend._tintColour.set( GetVariableF( _descriptor, "grassTintRed" ),
                                                 GetVariableF( _descriptor, "grassTintGreen" ),
                                                 GetVariableF( _descriptor, "grassTintBlue" ) );
    vegDetails.grassGroundBlend._tintStrength = GetVariableF( _descriptor, "grassTintStrength" );
    vegDetails.grassGroundBlend._tintStart = GetVariableF( _descriptor, "grassTintStart" );
    vegDetails.grassGroundBlend._tintEnd = GetVariableF( _descriptor, "grassTintEnd" );
    vegDetails.grassPlacement._jitter         = GetVariableF( _descriptor, "grassPlacementJitter" );
    vegDetails.grassPlacement._patchSize      = GetVariableF( _descriptor, "grassPlacementPatchSize" );
    vegDetails.grassPlacement._patchVariation = GetVariableF( _descriptor, "grassPlacementPatchVariation" );
    vegDetails.grassPlacement._clumpVariation = GetVariableF( _descriptor, "grassPlacementClumpVariation" );
    vegDetails.grassPlacement._leanDegrees    = GetVariableF( _descriptor, "grassPlacementLean" );
    vegDetails.grassPlacement._density        = GetVariableF( _descriptor, "grassPlacementDensity" );
    vegDetails.grassPlacement._upright        = GetVariableF( _descriptor, "grassPlacementUpright" );
    vegDetails.grassPlacement._tuft           = GetVariableF( _descriptor, "grassPlacementTuft" );
    vegDetails.placementSeed = to_U32( GetVariableF( _descriptor, "vegetationPlacementSeed" ) );
    vegDetails.placementRules = _descriptor._vegetationPlacement;

    GrassBillboardLists billboards = BuildGrassBillboardLists( _descriptor );
    vegDetails.billboardTextureArray = MOV( billboards._albedo );
    vegDetails.billboardNormalArray = MOV( billboards._normals );
    vegDetails.billboardORMArray = MOV( billboards._orm );
    vegDetails.grassScales = billboards._scales;
    vegDetails.grassLeans = billboards._leans;
    vegDetails.grassHeightScales = billboards._heightScales;
    vegDetails.grassSheen = billboards._sheen;
    for ( U8 i = 0u; i < billboards._clutterCount; ++i )
    {
        const GrassClutterEntry& clutter = _descriptor._grassClutter[i];
        GrassClutterCard& card = vegDetails.grassClutter.emplace_back();
        card._share     = clutter._share;
        card._scale     = clutter._scale;
        card._bend      = clutter._bend;
        card._heightScale = clutter._heightScale;
        card._patchSize = clutter._patchSize;
        card._layer     = to_U8( billboards._clutterFirstLayer + i );
        card._liesFlat  = clutter._liesFlat;
    }

    vegDetails.name = resourceName() + "_vegetation";
    if ( vegDetails.placementRules._enabled )
    {
        AssignTreeRules( vegDetails.placementRules, vegDetails.treeMeshNumbers, resourceName().c_str() );
        WarnAboutUnusedPlacementRules( vegDetails.placementRules, billboards._clutterFirstLayer, vegDetails.grassClutter.size(), resourceName().c_str() );
        ResolveGrassSlotRules( vegDetails.placementRules, billboards._clutterFirstLayer, vegDetails.grassClutter.size() );
    }

    const ResourcePath terrainLocation{ Paths::g_heightmapLocation / GetVariable( _descriptor, "descriptor" ) };

    for ( const GrassMapEntry& grassMap : _descriptor._grassMaps )
    {
        std::shared_ptr<ImageTools::ImageData> image = maps.load( context, terrainLocation, grassMap._file );
        if ( image == nullptr )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_CANNOT_READ_GRASS_MAP" ), resourceName().c_str(), grassMap._file );
            continue;
        }
        GrassMapLayer& layer = vegDetails.grassMaps.emplace_back();
        layer._image = MOV( image );
        layer._channelMask = grassMap._channelMask;
    }
    // Placement only reads its maps, so a tree map that is also a grass, exclusion or forest map is one image
    const string treeMap = GetVariable( _descriptor, "treeMap" );
    if ( !treeMap.empty() )
    {
        vegDetails.treeMap = maps.load( context, terrainLocation, treeMap );
    }
    if ( vegDetails.treeMap == nullptr && ( !treeMap.empty() || !vegDetails.treeMeshes.empty() ) )
    {
        Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_CANNOT_READ_TREE_MAP" ), resourceName().c_str(), treeMap );
        vegDetails.treeMeshes.clear();
    }

    {
        LockGuard<Mutex> lock( _vegetationLock );
        vegDetails.grassCameraPush.loadFromXML( _savedVegetationSettings.root() );
    }

    ResourceDescriptor<Vegetation> descriptor{ vegDetails.name, vegDetails };
    descriptor.assetName( vegDetails.name );
    const Handle<Vegetation> vegetation = CreateResource( descriptor );

    LockGuard<Mutex> lock( _vegetationLock );
    _vegetation = vegetation;
    // The node XML may have arrived while the vegetation was being created.
    if ( Vegetation* vegetationPtr = Get( _vegetation ) )
    {
        vegetationPtr->loadSettingsFromXML( _savedVegetationSettings.root() );
    }
}

CollisionGeometry Terrain::collisionGeometry() const
{
    const bool usable = _collisionHeightDataValid && getState() == ResourceState::RES_LOADED;
    return {
        ._vertices = usable ? &getVerts() : nullptr,
        ._revision = _collisionHeightRevision,
        ._gridSize = getDimensions(),
        ._shape    = CollisionShape::HEIGHTFIELD,
    };
}

void Terrain::clearGeometryRejection(SceneGraphNode& node)
{
    if (RigidBodyComponent* body = node.get<RigidBodyComponent>())
    {
        RigidBodyComponent::Attorney::rejectGeometry( *body, false );
    }
}

void Terrain::clearLoadedGeometryRejection()
{
    if (_loadContext == nullptr || !Runtime::isMainThread() || !_collisionHeightDataValid)
    {
        return;
    }

    const auto& projects = _loadContext->kernel().projectManager();
    if (projects == nullptr || projects->activeProject() == nullptr)
    {
        return;
    }

    Scene* scene = projects->activeProject()->getActiveScene();
    if (scene == nullptr || scene->sceneGraph() == nullptr)
    {
        return;
    }

    for (SceneGraphNode* node : scene->sceneGraph()->getNodesByType(SceneNodeType::TYPE_TERRAIN))
    {
        if (node != nullptr && &node->getNode<Terrain>() == this)
        {
            clearGeometryRejection(*node);
        }
    }
}

void Terrain::postLoad(SceneGraphNode* sgn)
{
    if (sgn != nullptr && _collisionHeightDataValid)
    {
        clearGeometryRejection(*sgn);
    }

    if ( sgn != nullptr && !_groundDecals.decals().empty() && sgn->sceneGraph()->parentScene().loadComplete() )
    {
        Console::warnfn( LOCALE_STR( "WARN_TERRAIN_TOO_LATE_FOR_GROUND_DECALS" ),
                         resourceName().c_str() );
    }

    if (!_initialSetupDone)
    {
        PlatformContext& pContext = sgn->context();
        registerEditorComponent( pContext );
        DIVIDE_ASSERT(_editorComponent != nullptr);

        _editorComponent->onChangedCbk([this](const std::string_view field) {onEditorChange(field); });

        EditorComponentField tessTriangleWidthField = {};
        tessTriangleWidthField._name = TessellationParams::TESSELLATED_TRIANGLE_WIDTH_FIELD.data();
        tessTriangleWidthField._dataGetter = [&](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            *static_cast<U32*>(dataOut) = tessParams().tessellatedTriangleWidth();
        };
        tessTriangleWidthField._dataSetter = [this, sgn](const void* data, [[maybe_unused]] void* user_data) noexcept
        {
            const U32 width = *static_cast<const U32*>(data);
            if (width != tessParams().tessellatedTriangleWidth())
            {
                _tessParams.tessellatedTriangleWidth(width);
                // Shadow casters share this tessellation. invalidateShadowBounds marks the cached cascades dirty, and rebakes
                // World AO only if this terrain contributes to it, which terrain does not by default.
                if ( const BoundsComponent* boundsComp = sgn->get<BoundsComponent>(); boundsComp != nullptr )
                {
                    sgn->sceneGraph()->invalidateShadowBounds( *sgn, boundsComp->getBoundingSphere(),
                                                               sgn->usageContext() == NodeUsageContext::NODE_STATIC );
                }
            }
        };
        tessTriangleWidthField._type = EditorComponentFieldType::SLIDER_TYPE;
        tessTriangleWidthField._readOnly = false;
        tessTriangleWidthField._serialise = true;
        tessTriangleWidthField._basicType = PushConstantType::UINT;
        tessTriangleWidthField._range = { 1.0f, 50.0f };
        tessTriangleWidthField._step = 1.0f;

        _editorComponent->registerField(MOV(tessTriangleWidthField));

        EditorComponentField toggleBoundsField = {};
        toggleBoundsField._name = "Toggle Quadtree Bounds";
        toggleBoundsField._type = EditorComponentFieldType::BUTTON;
        toggleBoundsField._readOnly = false;
        _editorComponent->registerField(MOV(toggleBoundsField));

        auto& sMgr = pContext.kernel().projectManager();

        EditorComponentField grassVisibilityDistanceField = {};
        grassVisibilityDistanceField._name = "Grass visibility distance";
        grassVisibilityDistanceField._range = { 0.01f, 10000.0f };
        grassVisibilityDistanceField._serialise = false;
        grassVisibilityDistanceField._dataGetter = [&sMgr](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            const SceneRenderState& rState = sMgr->activeProject()->getActiveScene()->state()->renderState();
            *static_cast<F32*>(dataOut) = rState.grassVisibility();
        };
        grassVisibilityDistanceField._dataSetter = [&sMgr](const void* data, [[maybe_unused]] void* user_data) noexcept
        {
            SceneRenderState& rState = sMgr->activeProject()->getActiveScene()->state()->renderState();
            rState.grassVisibility(*static_cast<const F32*>(data)); 
        };
        grassVisibilityDistanceField._type = EditorComponentFieldType::PUSH_TYPE;
        grassVisibilityDistanceField._basicType = PushConstantType::FLOAT;
        grassVisibilityDistanceField._readOnly = false;
        _editorComponent->registerField(MOV(grassVisibilityDistanceField));

        EditorComponentField treeVisibilityDistanceField = {};
        treeVisibilityDistanceField._name = "Tree visibility distance";
        treeVisibilityDistanceField._range = { 0.01f, 10000.0f };
        treeVisibilityDistanceField._serialise = false;
        treeVisibilityDistanceField._dataGetter = [&sMgr](void* dataOut, [[maybe_unused]] void* user_data) noexcept
        {
            const SceneRenderState& rState = sMgr->activeProject()->getActiveScene()->state()->renderState();
            *static_cast<F32*>(dataOut) = rState.treeVisibility();
        };
        treeVisibilityDistanceField._dataSetter = [&sMgr](const void* data, [[maybe_unused]] void* user_data) noexcept
        {
            SceneRenderState& rState = sMgr->activeProject()->getActiveScene()->state()->renderState();
            rState.treeVisibility(*static_cast<const F32*>(data));
        };
        treeVisibilityDistanceField._type = EditorComponentFieldType::PUSH_TYPE;
        treeVisibilityDistanceField._basicType = PushConstantType::FLOAT;
        treeVisibilityDistanceField._readOnly = false;
        _editorComponent->registerField(MOV(treeVisibilityDistanceField));

        EditorComponentField underwaterShorelineWidthField = {};
        underwaterShorelineWidthField._name = "Underwater shoreline width";
        underwaterShorelineWidthField._range = { 0.01f, 10.0f };
        underwaterShorelineWidthField._serialise = false;
        underwaterShorelineWidthField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* user_data ) noexcept
        {
            *static_cast<F32*>( dataOut ) = GetVariableF( _descriptor, "underwaterShorelineWidth" );
        };
        underwaterShorelineWidthField._dataSetter = [this]( const void* data, [[maybe_unused]] void* user_data ) noexcept
        {
            AddVariableF( _descriptor, "underwaterShorelineWidth", *static_cast<const F32*>( data ) );
        };
        underwaterShorelineWidthField._type = EditorComponentFieldType::PUSH_TYPE;
        underwaterShorelineWidthField._basicType = PushConstantType::FLOAT;
        underwaterShorelineWidthField._readOnly = false;
        _editorComponent->registerField( MOV( underwaterShorelineWidthField ) );

        EditorComponentField underwaterShallowFadeField = {};
        underwaterShallowFadeField._name = "Underwater shallow fade";
        underwaterShallowFadeField._range = { 0.1f, 200.0f };
        underwaterShallowFadeField._serialise = false;
        underwaterShallowFadeField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* user_data ) noexcept
        {
            *static_cast<F32*>( dataOut ) = GetVariableF( _descriptor, "underwaterShallowFade" );
        };
        underwaterShallowFadeField._dataSetter = [this]( const void* data, [[maybe_unused]] void* user_data ) noexcept
        {
            AddVariableF( _descriptor, "underwaterShallowFade", *static_cast<const F32*>( data ) );
        };
        underwaterShallowFadeField._type = EditorComponentFieldType::PUSH_TYPE;
        underwaterShallowFadeField._basicType = PushConstantType::FLOAT;
        underwaterShallowFadeField._readOnly = false;
        _editorComponent->registerField( MOV( underwaterShallowFadeField ) );

        EditorComponentField underwaterTileScaleField = {};
        underwaterTileScaleField._name = "Underwater tile scale";
        underwaterTileScaleField._range = { 1.0f, 500.0f };
        underwaterTileScaleField._serialise = false;
        underwaterTileScaleField._dataGetter = [this]( void* dataOut, [[maybe_unused]] void* user_data ) noexcept
        {
            *static_cast<F32*>( dataOut ) = GetVariableF( _descriptor, "underwaterTileScale" );
        };
        underwaterTileScaleField._dataSetter = [this]( const void* data, [[maybe_unused]] void* user_data ) noexcept
        {
            AddVariableF( _descriptor, "underwaterTileScale", *static_cast<const F32*>( data ) );
        };
        underwaterTileScaleField._type = EditorComponentFieldType::PUSH_TYPE;
        underwaterTileScaleField._basicType = PushConstantType::FLOAT;
        underwaterTileScaleField._readOnly = false;
        _editorComponent->registerField( MOV( underwaterTileScaleField ) );

        _initialSetupDone = true;
    }

    if ( _descriptor._hasVegetation )
    {
        addVegetationNodes( sgn );
    }

    sgn->get<RenderingComponent>()->lockLoD(0u);

    SceneNode::postLoad(sgn);
}

void Terrain::addVegetationNodes( SceneGraphNode* sgn )
{
    ResourceDescriptor<TransformNode> vegTransformDescriptor{ "Vegetation" };
    Handle<TransformNode> vegTransformHandle = CreateResource( vegTransformDescriptor );

    SceneGraphNodeDescriptor vegetationParentNode;
    vegetationParentNode._serialize = false;
    vegetationParentNode._persistOnReset = true;
    vegetationParentNode._name = "Vegetation";
    vegetationParentNode._usageContext = NodeUsageContext::NODE_STATIC;
    vegetationParentNode._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
    vegetationParentNode._nodeHandle = FromHandle( vegTransformHandle );

    SceneGraphNode* vegParent = sgn->addChildNode( vegetationParentNode );
    DIVIDE_ASSERT( vegParent != nullptr );

    SceneGraphNodeDescriptor vegetationNodeDescriptor;
    vegetationNodeDescriptor._serialize = false;
    vegetationNodeDescriptor._persistOnReset = true;
    vegetationNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
    constexpr auto CHUNK_COMPONENTS = to_base( ComponentType::TRANSFORM ) |
                                      to_base( ComponentType::BOUNDS ) |
                                      to_base( ComponentType::RENDERING );

    for ( const TerrainChunk* chunk : _terrainChunks )
    {
        const VegetationInstance* instance = Attorney::TerrainChunkVegetation::getVegetation( *chunk );
        vegetationNodeDescriptor._componentMask = CHUNK_COMPONENTS;
        if ( instance != nullptr && instance->hasTrunkColliders() )
        {
            vegetationNodeDescriptor._componentMask |= to_base( ComponentType::RIGID_BODY );
        }
        vegetationNodeDescriptor._nodeHandle = FromSharedHandle( _vegetation );
        Util::StringFormatTo( vegetationNodeDescriptor._name, "Vegetation_chunk_{}", chunk->id() );
        vegetationNodeDescriptor._dataFlag = chunk->id();
        SceneGraphNode* chunkNode = vegParent->addChildNode( vegetationNodeDescriptor );
        chunkNode->get<BoundsComponent>()->collisionsEnabled( false ); // the box covers the whole chunk
    }
}

bool Terrain::postLoad()
{
    clearLoadedGeometryRejection();
    return Object3D::postLoad();
}

void Terrain::onEditorChange(const std::string_view field)
{
    if (field == "Toggle Quadtree Bounds")
    {
        toggleBoundingBoxes();
    }
}

vector<uint3> GenerateTerrainTriangles( const U16 width, const U16 height, TaskPool* pool )
{
    vector<uint3> triangles;
    if ( width < 2u || height < 2u )
    {
        return triangles;
    }

    const U32 cellsPerRow = to_U32( width - 1u );
    const U32 rowCount = to_U32( height - 1u );
    const U32 trianglesPerRow = cellsPerRow * 2u;
    const U32 stride = to_U32( width );
    triangles.resize( to_size( trianglesPerRow ) * rowCount );

    const auto generateRows = [&triangles, cellsPerRow, trianglesPerRow, stride]( const U32 startRow, const U32 endRow )
    {
        //Ref : https://www.3dgep.com/multi-textured-terrain-in-opengl/
        for ( U32 row = startRow; row < endRow; ++row )
        {
            uint3* out = triangles.data() + to_size( row ) * trianglesPerRow;
            for ( U32 col = 0u; col < cellsPerRow; ++col )
            {
                const U32 vertexIndex = TER_COORD( col, row, stride );
                // Top triangle (T0)
                *out++ = uint3( vertexIndex, vertexIndex + stride + 1u, vertexIndex + 1u );
                // Bottom triangle (T1)
                *out++ = uint3( vertexIndex, vertexIndex + stride, vertexIndex + stride + 1u );
            }
        }
    };

    const bool parallel = pool != nullptr &&
                          pool->threads().size() >= 2u &&
                          to_size( width ) * height > Config::Terrain::PARALLEL_TRIANGLE_VERTEX_THRESHOLD;
    if ( !parallel )
    {
        generateRows( 0u, rowCount );
        return triangles;
    }

    ParallelForDescriptor descriptor = {};
    descriptor._iterCount = rowCount;
    descriptor._partitionSize = std::max( 1u, Config::Terrain::TRIANGLE_PARTITION_VERTICES / stride );
    descriptor._priority = TaskPriority::HIGH;
    Parallel_For( *pool, descriptor, [&generateRows]( const U32 start, const U32 end )
    {
        generateRows( start, end );
    } );

    return triangles;
}

void Terrain::postBuild( PlatformContext& context )
{
    const U16 terrainWidth = _descriptor._dimensions.width;
    const U16 terrainHeight = _descriptor._dimensions.height;
    {
        const vector<uint3> triangles = GenerateTerrainTriangles( terrainWidth, terrainHeight, &context.taskPool( TaskPoolType::HIGH_PRIORITY ) );
        addTriangles(0, triangles);
    }

    // Approximate bounding box
    const F32 halfWidth = terrainWidth * 0.5f;
    _boundingBox.setMin(-halfWidth, _descriptor._altitudeRange.min, -halfWidth);
    _boundingBox.setMax(halfWidth, _descriptor._altitudeRange.max, halfWidth);

    _terrainQuadtree.build(_boundingBox, _descriptor._dimensions, this);

    // The terrain's final bounding box is the QuadTree's root bounding box
    setBounds(_terrainQuadtree.computeBoundingBox());

    {
        // widths[0] doesn't define a ring hence -1
        const U8 ringCount = _descriptor._ringCount - 1;
        _tileRings.reserve(ringCount);
        F32 tileWidth = _descriptor._startWidth;
        for (U8 i = 0; i < ringCount ; ++i) {
            const U8 count0 = _descriptor._ringTileCount[i + 0];
            const U8 count1 = _descriptor._ringTileCount[i + 1];
            _tileRings.emplace_back( TileRing{ count0 / 2, count1, tileWidth });
            tileWidth *= 2.0f;
        }

        vector<U16> indices = CreateTileQuadListIB();

        // Create a single buffer to hold the data for all of our tile rings
        _terrainVBBuffer = context.gfx().newGPUBuffer(1u, Util::StringFormat("{}_buffer_vb", resourceName()).c_str() );
        _terrainIBBuffer = context.gfx().newGPUBuffer(1u, Util::StringFormat("{}_buffer_ib", resourceName()).c_str() );
        { 
            GPUBuffer::SetBufferParams ibParams = {};
            ibParams._usageType = BufferUsageType::INDEX_BUFFER;
            ibParams._updateFrequency = BufferUpdateFrequency::ONCE;
            ibParams._elementCount = indices.size();
            ibParams._elementSize = sizeof(U16);
            ibParams._initialData = { (bufferPtr)indices.data(), indices.size() * ibParams._elementSize };

            {
                const BufferLock lock = _terrainIBBuffer->setBuffer(ibParams);
                DIVIDE_UNUSED(lock);
            }
            vector<TileRing::InstanceData> vbData;
            vbData.reserve(TessellationParams::QUAD_LIST_INDEX_COUNT * ringCount);

            GPUBuffer::SetBufferParams params = {};
            params._elementSize = sizeof(TileRing::InstanceData);
            params._usageType = BufferUsageType::VERTEX_BUFFER;
            params._updateFrequency = BufferUpdateFrequency::ONCE;
            params._bindIdx = 0u;

            for (size_t i = 0u; i < ringCount; ++i)
            {
                vector<TileRing::InstanceData> ringData = _tileRings[i].createInstanceDataVB(to_I32(i));
                vbData.insert(cend(vbData), cbegin(ringData), cend(ringData));
                params._elementCount += to_U32(ringData.size());
            }

            params._initialData = { (Byte*)vbData.data(), vbData.size() * sizeof(TileRing::InstanceData) };
            {
                const BufferLock lock = _terrainVBBuffer->setBuffer(params);
                DIVIDE_UNUSED(lock);
            }
        }
        _bufferHandles = {_terrainVBBuffer->_handle, _terrainIBBuffer->_handle};
    }
}

void Terrain::toggleBoundingBoxes()
{
    _terrainQuadtree.toggleBoundingBoxes();
    rebuildDrawCommands(true);
}

void Terrain::prepareRender(SceneGraphNode* sgn,
                            RenderingComponent& rComp,
                            RenderPackage& pkg,
                            GFX::MemoryBarrierCommand& postDrawMemCmd,
                            const RenderStagePass renderStagePass,
                            const CameraSnapshot& cameraSnapshot,
                            const bool refreshData)
{
    if (renderStagePass._stage == RenderStage::DISPLAY && renderStagePass._passType == RenderPassType::MAIN_PASS)
    {
        _terrainQuadtree.drawBBox(sgn->context().gfx());
    }

    rComp.setIndexBufferElementOffset(_terrainIBBuffer->firstIndexOffsetCount());

    const F32 triangleWidth = to_F32( tessParams().tessellatedTriangleWidth() );

    const float2 SNAP_GRID_SIZE = tessParams().SnapGridSize();
    const CameraSnapshot& displaySnapshot = sgn->sceneGraph()->parentScene().displayCamera()->snapshot();
    float3 cullingEye = displaySnapshot._eye;
    const float2 eyeXZ = cullingEye.xz();

    float2 snappedXZ = eyeXZ;
    for (U8 i = 0; i < 2; ++i) {
        if (SNAP_GRID_SIZE[i] > 0.f) {
            snappedXZ[i] = std::floor(snappedXZ[i] / SNAP_GRID_SIZE[i]) * SNAP_GRID_SIZE[i];
        }
    }

    float2 uvEye = snappedXZ;
    uvEye /= tessParams().WorldScale();
    uvEye *= -1;
    uvEye /= (TessellationParams::PATCHES_PER_TILE_EDGE * 2);

    const float2 dXZ = eyeXZ - snappedXZ;
    snappedXZ = eyeXZ - dXZ;
        
    cullingEye.x += snappedXZ[0];
    cullingEye.z += snappedXZ[1];

    const mat4<F32> terrainWorldMat(float3(snappedXZ[0], 0.f, snappedXZ[1]),
                                    float3(tessParams().WorldScale()[0], 1.f, tessParams().WorldScale()[1]),
                                    mat3<F32>());

    STUBBED("ToDo: Convert terrain uniforms from UBO to push constants! -Ionut");
    UniformData* uniforms = pkg.pushConstantsCmd()._uniformData;
    uniforms->set(_ID("dvd_terrainWorld"), PushConstantType::MAT4, terrainWorldMat);
    uniforms->set(_ID("dvd_uvEyeOffset"), PushConstantType::VEC2, uvEye);
    uniforms->set(_ID("dvd_tessTriangleWidth"),  PushConstantType::FLOAT, triangleWidth);
    // Shadow passes measure tessellation against the displayed camera's view, as the display pass does.
    float4 tessEye( cameraSnapshot._eye, 0.f );
    if ( TerrainTessFromPlayerEye( renderStagePass._stage ) )
    {
        tessEye = float4( displaySnapshot._eye, displaySnapshot._projectionMatrix.m[0][0] * to_F32( sgn->context().gfx().renderingResolution().width ) );
    }
    uniforms->set(_ID("dvd_tessEye"), PushConstantType::VEC4, tessEye);
    uniforms->set(_ID("dvd_frustumPlanes"), PushConstantType::VEC4, cameraSnapshot._frustumPlanes );
    uniforms->set(_ID("dvd_underwaterShorelineWidth"), PushConstantType::FLOAT, GetVariableF( _descriptor, "underwaterShorelineWidth" ));
    uniforms->set(_ID("dvd_underwaterShallowFade"), PushConstantType::FLOAT, GetVariableF( _descriptor, "underwaterShallowFade" ));
    uniforms->set(_ID("dvd_underwaterTileScale"), PushConstantType::FLOAT, GetVariableF( _descriptor, "underwaterTileScale" ));
    const GroundVariationSettings& groundVariation = _descriptor._groundVariation;
    uniforms->set(_ID("dvd_groundVariation"), PushConstantType::VEC4, groundVariation.shaderValue());
    uniforms->set(_ID("dvd_groundLayerDryness"), PushConstantType::VEC4, groundVariation._layerDryness.data(), _descriptor._textureLayers);
    uniforms->set(_ID("dvd_groundLayerBrightness"), PushConstantType::VEC4, groundVariation._layerBrightness.data(), _descriptor._textureLayers);
    uniforms->set(_ID("dvd_groundSliceScale"), PushConstantType::VEC4, _sliceColourScale.data(), _sliceColourScale.size());
    if ( _coverageTint.a > 0.f )
    {
        // Past any distance a scene draws, so an unset fade leaves the ground untinted without overflowing in the shader
        constexpr F32 maxFadeDistance = 1.e9f;
        const F32 fadeStart = std::min( _coverageTintStart.load( std::memory_order_relaxed ), maxFadeDistance );
        // The end stays past the start, by a step a float this large can still hold
        const F32 fadeEnd = std::clamp( _coverageTintEnd.load( std::memory_order_relaxed ), fadeStart + std::max( 1.f, fadeStart * 0.001f ), 2.f * maxFadeDistance );
        uniforms->set(_ID("dvd_coverageTint"), PushConstantType::VEC4, _coverageTint);
        uniforms->set(_ID("dvd_coverageTintFade"), PushConstantType::VEC2, float2( fadeStart, fadeEnd ));
    }

    Object3D::prepareRender(sgn, rComp, pkg, postDrawMemCmd, renderStagePass, cameraSnapshot, refreshData);
}

void Terrain::buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut)
{
    GenericDrawCommand& cmd = cmdsOut.emplace_back();
    toggleOption( cmd, CmdRenderOptions::RENDER_INDIRECT );

    cmd._sourceBuffers =_bufferHandles.data();
    cmd._sourceBuffersCount = to_U32(_bufferHandles.size());
    cmd._cmd.indexCount = to_U32(TessellationParams::QUAD_LIST_INDEX_COUNT);
    cmd._cmd.instanceCount = 0u;
    for (const auto& tileRing : _tileRings)
    {
        cmd._cmd.instanceCount += to_U32( tileRing.tileCount() );
    }

    Object3D::buildDrawCommands(sgn, cmdsOut);
}

const vector<VertexBuffer::Vertex>& Terrain::getVerts() const noexcept
{
    return _physicsVerts;
}

U8 Terrain::dominantLayer( const F32 x, const F32 z ) const noexcept
{
    const float3 centre = _boundingBox.getCenter();
    const float2 uv     = TerrainMapCoordinates( { x, z }, { centre.x, centre.z }, _descriptor._dimensions );
    return _layerMap.at( uv.x, uv.y );
}

Terrain::Vert Terrain::getVertFromGlobal(F32 x, F32 z, const bool smooth) const
{
    x -= _boundingBox.getCenter().x;
    z -= _boundingBox.getCenter().z;
    const vec2<U16>& dim = _descriptor._dimensions;
    const F32 xClamp = (0.5f * dim.width + x) / dim.width;
    const F32 zClamp = (0.5f * dim.height - z) / dim.height;
    return getVert(xClamp, 1 - zClamp, smooth);
}

Terrain::Vert Terrain::getVert(const F32 x_clampf, const F32 z_clampf, const bool smooth) const
{
    return smooth ? getSmoothVert(x_clampf, z_clampf)
                  : getVert(x_clampf, z_clampf);
}

Terrain::Vert Terrain::getSmoothVert(const F32 x_clampf, const F32 z_clampf) const
{
    DIVIDE_ASSERT(!(x_clampf < 0.0f || z_clampf < 0.0f || 
             x_clampf > 1.0f || z_clampf > 1.0f));

    const vec2<U16>& dim   = _descriptor._dimensions;
    const float3& bbMin = _boundingBox._min;
    const float3& bbMax = _boundingBox._max;

    const auto [column, columnBlend] = TerrainHeightSampleAt( x_clampf, dim.width );
    const auto [row, rowBlend]       = TerrainHeightSampleAt( z_clampf, dim.height );
    const int2 posI( to_I32( column ), to_I32( row ) );
    const float2 posD( columnBlend, rowBlend );

    DIVIDE_ASSERT(posI.width  >= 0 && posI.width  < to_I32(dim.width)  - 1 &&
           posI.height >= 0 && posI.height < to_I32(dim.height) - 1);

    const VertexBuffer::Vertex& tempVert1 = _physicsVerts[TER_COORD(posI.width,     posI.height,     to_I32(dim.width))];
    const VertexBuffer::Vertex& tempVert2 = _physicsVerts[TER_COORD(posI.width + 1, posI.height,     to_I32(dim.width))];
    const VertexBuffer::Vertex& tempVert3 = _physicsVerts[TER_COORD(posI.width,     posI.height + 1, to_I32(dim.width))];
    const VertexBuffer::Vertex& tempVert4 = _physicsVerts[TER_COORD(posI.width + 1, posI.height + 1, to_I32(dim.width))];

    const float3 normals[4]{
        Util::UNPACK_VEC3(tempVert1._normal),
        Util::UNPACK_VEC3(tempVert2._normal),
        Util::UNPACK_VEC3(tempVert3._normal),
        Util::UNPACK_VEC3(tempVert4._normal)
    };

    const float3 tangents[4]{
        Util::UNPACK_VEC3(tempVert1._tangent),
        Util::UNPACK_VEC3(tempVert2._tangent),
        Util::UNPACK_VEC3(tempVert3._tangent),
        Util::UNPACK_VEC3(tempVert4._tangent)
    };

    Vert ret = {};
    ret._position.set(
        // X
        bbMin.x + x_clampf * (bbMax.x - bbMin.x),

        //Y
        tempVert1._position.y * (1.0f - posD.width) * (1.0f - posD.height) +
        tempVert2._position.y *         posD.width  * (1.0f - posD.height) +
        tempVert3._position.y * (1.0f - posD.width) *         posD.height +
        tempVert4._position.y *         posD.width  *         posD.height,

        //Z
        bbMin.z + z_clampf * (bbMax.z - bbMin.z));

    ret._normal.set(normals[0] * (1.0f - posD.width) * (1.0f - posD.height) +
                    normals[1] *         posD.width  * (1.0f - posD.height) +
                    normals[2] * (1.0f - posD.width) *         posD.height +
                    normals[3] *         posD.width  *         posD.height);

    ret._tangent.set(tangents[0] * (1.0f - posD.width) * (1.0f - posD.height) +
                     tangents[1] *         posD.width  * (1.0f - posD.height) +
                     tangents[2] * (1.0f - posD.width) *         posD.height +
                     tangents[3] *         posD.width  *         posD.height);

    ret._normal.normalize();
    ret._tangent.normalize();
    return ret;

}

Terrain::Vert Terrain::getVert(const F32 x_clampf, const F32 z_clampf) const
{
    DIVIDE_ASSERT(!(x_clampf < 0.0f || z_clampf < 0.0f ||
             x_clampf > 1.0f || z_clampf > 1.0f));

    const vec2<U16>& dim = _descriptor._dimensions;
    
    int2 posI(to_I32(x_clampf * dim.width), 
                   to_I32(z_clampf * dim.height));

    if (posI.width >= to_I32(dim.width) - 1) {
        posI.width = dim.width - 2;
    }

    if (posI.height >= to_I32(dim.height) - 1) {
        posI.height = dim.height - 2;
    }

    DIVIDE_ASSERT(posI.width  >= 0 && posI.width  < to_I32(dim.width)  - 1 &&
           posI.height >= 0 && posI.height < to_I32(dim.height) - 1);

    const VertexBuffer::Vertex& tempVert1 = _physicsVerts[TER_COORD(posI.width, posI.height, to_I32(dim.width))];

    Vert ret = {};
    ret._position.set(tempVert1._position);
    ret._normal.set(Util::UNPACK_VEC3(tempVert1._normal));
    ret._tangent.set(Util::UNPACK_VEC3(tempVert1._tangent));

    return ret;
}

vec2<U16> Terrain::getDimensions() const noexcept
{
    return _descriptor._dimensions;
}

float2 Terrain::getAltitudeRange() const noexcept
{
    return _descriptor._altitudeRange;
}

std::shared_ptr<const VegetationCensus> Terrain::vegetationCensus() const
{
    LockGuard<Mutex> lock( _vegetationLock );
    if ( Vegetation* vegetation = Get( _vegetation ) )
    {
        return vegetation->census();
    }
    return nullptr;
}

void Terrain::saveToXML(const XML::Node& pt) const
{
    SaveToXML(_descriptor, pt);
    {
        LockGuard<Mutex> w_lock( _vegetationLock );
        if ( _vegetation != INVALID_HANDLE<Vegetation> )
        {
            if ( const Vegetation* vegetation = Get( _vegetation ) )
            {
                vegetation->saveSettingsToXML( pt );
            }
        }
    }
    Object3D::saveToXML(pt);
}

void Terrain::loadFromXML(const XML::Node& pt)
{
    Object3D::loadFromXML(pt);

    LockGuard<Mutex> lock( _vegetationLock );
    _savedVegetationSettings = VegetationSavedSettings( pt );
    if ( _vegetation != INVALID_HANDLE<Vegetation> )
    {
        if ( Vegetation* vegetation = Get( _vegetation ) )
        {
            vegetation->loadSettingsFromXML( _savedVegetationSettings.root() );
        }
    }
}

} //namespace Divide
