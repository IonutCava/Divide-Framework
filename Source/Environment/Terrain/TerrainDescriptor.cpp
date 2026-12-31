// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainDescriptor.h"

#include "Environment/Vegetation/Headers/VegetationDescriptor.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"
namespace Divide
{
    namespace
    {
        constexpr U8                         g_minTerrainSideLength = 8u;
        constexpr F32                        MIN_TILE_FACTOR        = 1.f / Config::Terrain::TEXTURE_TILE_REPEATS; ///< One texture across the whole terrain
        constexpr F32                        MAX_TILE_FACTOR        = 255.f;
        constexpr std::array<const char*, 4> CHANNEL_NAMES          = { "red", "green", "blue", "alpha" };

        [[nodiscard]] string ChannelMaterial( const TerrainDescriptor& descriptor, const U8 blendMap, const U8 channel )
        {
            return GetVariable( descriptor, Util::StringFormat( "{}{}_mat", CHANNEL_NAMES[channel], blendMap ) );
        }
    }

string BuildTerrainTileFactorArrayHeader( const U8 layerCount )
{
    return Util::StringFormat( "const vec2 CURRENT_TILE_FACTORS[{}] = {{\n", layerCount * 4 );
}

string BuildTerrainLayerReliefLookup( const TerrainDescriptor::LayerReliefs& reliefs, const U8 layerCount )
{
    const auto toVec3 = []( const TerrainLayerRelief& relief )
    {
        return Util::StringFormat( "vec3( {:.6f}, {:.6f}, {:.6f} )", relief._depth, relief._bottom, relief._top );
    };

    // Not a constant array, for the reason given in BuildTerrainChannelLookup
    string ret = "vec3 TerrainLayerRelief( const uint layer )\n{\n";
    for ( U8 i = 0u; i < layerCount; ++i )
    {
        for ( U8 j = 0u; j < reliefs[i].size(); ++j )
        {
            if ( reliefs[i][j] != TerrainLayerRelief{} )
            {
                ret.append( Util::StringFormat( "    if ( layer == {}u ) return {};\n", i * 4u + j, toVec3( reliefs[i][j] ) ) );
            }
        }
    }
    ret.append( Util::StringFormat( "    return {};\n}}", toVec3( TerrainLayerRelief{} ) ) );
    return ret;
}

TerrainLayerRelief ReadTerrainLayerRelief( const XML::Node& layerData, const float2 tileFactors, const std::string_view descriptorPath )
{
    TerrainLayerRelief relief{};

    if ( const std::optional<std::string_view> text = layerData.attribute( "reliefDepth" ) )
    {
        F32 depth = 0.f;
        if ( XML::ParseValue( *text, depth ) && std::isfinite( depth ) && depth >= 0.f )
        {
            relief._depth = std::min( depth, Config::Terrain::MAX_RELIEF_DEPTH ) / std::max( tileFactors.s, tileFactors.t );
        }
        else
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_DESCRIPTOR_UNUSABLE_RELIEF_DEPTH" ), descriptorPath, *text );
        }
    }

    const F32 bottom = layerData.attribute( "reliefBottom", relief._bottom );
    const F32 top = layerData.attribute( "reliefTop", relief._top );
    if ( bottom >= 0.f && top <= 1.f && top - bottom >= Config::Terrain::MIN_RELIEF_HEIGHT_RANGE - EPSILON_F32 )
    {
        relief._bottom = bottom;
        relief._top = top;
    }
    else
    {
        Console::warnfn( LOCALE_STR( "WARN_TERRAIN_DESCRIPTOR_UNUSABLE_RELIEF_RANGE" ),
                         descriptorPath, bottom, top, Config::Terrain::MIN_RELIEF_HEIGHT_RANGE );
    }

    return relief;
}

TerrainCoverLayer ReadTerrainCoverLayer( const XML::Node& alphaMaps, const std::string_view descriptorPath )
{
    TerrainCoverLayer layer{};
    const XML::Node node = alphaMaps.child( "coverLayer" );
    layer._material = string{ node.text() };
    if ( layer._material.empty() )
    {
        return layer;
    }

    layer._tileFactors.s = CLAMPED( node.attribute( "s", 1.f ), 1.f, 255.f );
    layer._tileFactors.t = CLAMPED( node.attribute( "t", 1.f ), 1.f, 255.f );
    layer._relief        = ReadTerrainLayerRelief( node, layer._tileFactors, descriptorPath );
    layer._openness.x    = CLAMPED_01( node.attribute( "startOpenness", layer._openness.x ) );
    layer._openness.y    = std::min( CLAMPED_01( node.attribute( "fullOpenness", layer._openness.y ) ), layer._openness.x - 0.01f );
    layer._variation.x   = CLAMPED_01( node.attribute( "dryness", layer._variation.x ) );
    layer._variation.y   = CLAMPED_01( node.attribute( "brightness", layer._variation.y ) );

    for ( const XML::Node painted : alphaMaps.children( "tileFactor" ) )
    {
        const U8 material = painted.attribute<U8>( "material", 0u );
        const U8 channel  = painted.attribute<U8>( "channel", 0u );
        if ( material < layer._layerShares.size() && channel < 4u )
        {
            layer._layerShares[material][channel] = CLAMPED_01( painted.attribute( "cover", 1.f ) );
        }
    }
    return layer;
}

vector<string> TerrainChannelMaterials( const TerrainDescriptor& descriptor )
{
    vector<string> materials;
    for ( U8 blendMap = 0u; blendMap < descriptor._textureLayers; ++blendMap )
    {
        for ( U8 channel = 0u; channel < CHANNEL_NAMES.size(); ++channel )
        {
            materials.push_back( ChannelMaterial( descriptor, blendMap, channel ) );
        }
    }
    return materials;
}

vector<string> TerrainSliceMaterials( const TerrainDescriptor& descriptor )
{
    vector<string> materials;
    for ( U8 blendMap = 0u; blendMap < descriptor._textureLayers; ++blendMap )
    {
        for ( U8 channel = 0u; channel < CHANNEL_NAMES.size(); ++channel )
        {
            string material = ChannelMaterial( descriptor, blendMap, channel );
            if ( !material.empty() && std::ranges::find( materials, material ) == materials.end() )
            {
                materials.push_back( MOV( material ) );
            }
        }
    }
    const string& cover = descriptor._coverLayer._material;
    if ( !cover.empty() && std::ranges::find( materials, cover ) == materials.end() )
    {
        materials.push_back( cover );
    }
    return materials;
}

string BuildTerrainChannelLookup( const TerrainDescriptor& descriptor )
{
    const vector<string> materials = TerrainSliceMaterials( descriptor );
    string slices;
    string masks;
    string coverShares;
    for ( U8 blendMap = 0u; blendMap < descriptor._textureLayers; ++blendMap )
    {
        U32 packed = 0u;
        std::array<U8, CHANNEL_NAMES.size()> painted{};
        for ( U8 channel = 0u; channel < CHANNEL_NAMES.size(); ++channel )
        {
            const auto it = std::ranges::find( materials, ChannelMaterial( descriptor, blendMap, channel ) );
            if ( it != materials.end() )
            {
                packed |= to_U32( it - materials.begin() ) << ( channel * 8u );
                painted[channel] = 1u;
            }
        }
        slices.append( Util::StringFormat( "    if ( layer / 4u == {}u ) return ( 0x{:08x}u >> ( ( layer & 3u ) * 8u ) ) & 255u;\n", blendMap, packed ) );
        masks.append( Util::StringFormat( "    if ( blendMap == {} ) return vec4( {}, {}, {}, {} );\n", blendMap, painted[0], painted[1], painted[2], painted[3] ) );
    }
    if ( const auto it = std::ranges::find( materials, descriptor._coverLayer._material ); it != materials.end() )
    {
        slices.append( Util::StringFormat( "    if ( layer / 4u == {}u ) return {}u;\n", descriptor._textureLayers, it - materials.begin() ) );
        for ( U8 blendMap = 0u; blendMap < descriptor._textureLayers; ++blendMap )
        {
            const float4& shares = descriptor._coverLayer._layerShares[blendMap];
            coverShares.append( Util::StringFormat( "    if ( blendMap == {} ) return vec4( {:.3f}, {:.3f}, {:.3f}, {:.3f} );\n", //format
                                                    blendMap,                                                                 //blendMap
                                                    shares.x,                                                                 //red
                                                    shares.y,                                                                 //green
                                                    shares.z,                                                                 //blue
                                                    shares.w ) );                                                             //alpha
        }
    }

    // No constant arrays: AMD's Vulkan driver (32.0.32031.5009) can read the wrong entries from them in terrain shaders
    return Util::StringFormat( "uint TerrainSlice( const uint layer )\n{{\n{}    return 0u;\n}}\n"
                               "vec4 TerrainChannelMask( const int blendMap )\n{{\n{}    return vec4( 0.f );\n}}\n"
                               "vec4 TerrainCoverShare( const int blendMap )\n{{\n{}    return vec4( 0.f );\n}}",
                               slices,
                               masks,
                               coverShares );
}

bool TerrainAltitudeRangeIsValid( const float2 altitudeRange ) noexcept
{
    const F32 minAltitude = altitudeRange.x;
    const F32 maxAltitude = altitudeRange.y;
    return std::isfinite( minAltitude ) && std::isfinite( maxAltitude ) &&
           minAltitude <= maxAltitude && std::isfinite( maxAltitude - minAltitude );
}

bool ReadTerrainAltitudeRange( const XML::Node& descTree, float2& rangeOut, const std::string_view descriptorPath )
{
    const XML::Node altitudeRange = descTree.child( "altitudeRange" );
    const auto readEndpoint = [&]( const char* name, const F32 defaultValue, F32& valueOut ) -> bool
    {
        const std::optional<std::string_view> text = altitudeRange.attribute( name );
        if ( !text )
        {
            valueOut = defaultValue;
            return true;
        }

        if ( XML::ParseValue( *text, valueOut ) )
        {
            return true;
        }

        Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_DESCRIPTOR_HAS_NON_NUMERIC_ALTITUDE" ), descriptorPath, name );
        return false;
    };

    F32 minAltitude = 0.f;
    F32 maxAltitude = 255.f;
    if ( !readEndpoint( "min", 0.0f, minAltitude ) ||
         !readEndpoint( "max", 255.0f, maxAltitude ) )
    {
        return false;
    }

    rangeOut.set( minAltitude, maxAltitude );
    return true;
}

void Init( TerrainDescriptor& descriptor, const std::string_view name)
{
    descriptor._name = name;
    for ( TerrainDescriptor::LayerDataEntry& entry : descriptor._layerDataEntries )
    {
        entry.fill( VECTOR2_UNIT );
    }
}

bool LoadFromXML( TerrainDescriptor& descriptor, const XML::Node& pt, const std::string_view name )
{
    const ResourcePath terrainDescriptorPath{ pt.child( "descriptor" ).text() };

    if ( terrainDescriptorPath.empty() )
    {
        return false;
    }

    AddVariable( descriptor, "terrainName", name );
    AddVariable( descriptor, "descriptor", terrainDescriptorPath.string() );
    AddVariable( descriptor, "waterCaustics", pt.child( "waterCaustics" ).text() );
    AddVariable( descriptor, "underwaterAlbedoTexture", pt.child( "underwaterAlbedoTexture" ).textOr( "sandfloor009a.jpg" ) );
    AddVariable( descriptor, "underwaterDetailTexture", pt.child( "underwaterDetailTexture" ).textOr( "terrain_detail_NM.png" ) );
    AddVariable( descriptor, "tileNoiseTexture", pt.child( "tileNoiseTexture" ).textOr( "bruit_gaussien_2.jpg" ) );
    AddVariableF( descriptor, "underwaterTileScale", pt.child( "underwaterTileScale" ).value( 1.0f ) );
    AddVariableF( descriptor, "underwaterShorelineWidth", pt.child( "underwaterShorelineWidth" ).value( 0.75f ) );
    AddVariableF( descriptor, "underwaterShallowFade", pt.child( "underwaterShallowFade" ).value( 20.0f ) );
    ResourcePath alphaMapDescriptor;
    {
        XML::Document descDocument;
        const bool descriptorRead = XML::readXML( Paths::g_heightmapLocation / terrainDescriptorPath / "descriptor.xml", descDocument );
        DIVIDE_UNUSED( descriptorRead );
        const XML::Node descTree = descDocument.root();

        AddVariable( descriptor, "heightfield", descTree.child( "heightfield" ).text() );
        AddVariable( descriptor, "heightfieldTex", descTree.child( "heightfieldTex" ).text() );

        const XML::Node heightfieldResolution = descTree.child( "heightfieldResolution" );
        descriptor._dimensions.set( heightfieldResolution.attribute<U16>( "x", 0u ),
                                    heightfieldResolution.attribute<U16>( "y", 0u ) );

        const XML::Node tileSettings = descTree.child( "tileSettings" );
        descriptor._ringCount = to_U8( std::max( tileSettings.attribute<U8>( "ringCount", 4u ) + 1u, 2u ) );
        descriptor._startWidth = tileSettings.attribute<F32>( "startWidth", 0.25f );
        descriptor._ringTileCount[0] = 0u;

        U8 prevSize = 8u;
        for ( U8 i = 1; i < descriptor._ringCount; ++i )
        {
            descriptor._ringTileCount[i] = tileSettings.attribute<U8>( Util::StringFormat( "ring{}", i ), prevSize );
            prevSize = descriptor._ringTileCount[i];
        }
        if ( descriptor._dimensions.minComponent() < g_minTerrainSideLength )
        {
            return false;
        }
        if ( !ReadTerrainAltitudeRange( descTree, descriptor._altitudeRange, terrainDescriptorPath.string() ) ||
             !TerrainAltitudeRangeIsValid( descriptor._altitudeRange ) )
        {
            return false;
        }

        const XML::Node vegetation = descTree.child( "vegetation" );
        AddVariable( descriptor, "vegetationTextureLocation", vegetation.child( "vegetationTextureLocation" ).text() );
        const GrassCameraPushSettings pushDefaults{};
        const auto readPushSetting = [&]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
        {
            const F32 value = ReadVegetationTuning( vegetation.attribute( name ), name, fallback );
            return ClampVegetationTuning( name, value, fallback, minValue, maxValue, terrainDescriptorPath.string() );
        };
        const F32 grassCameraPushRadius = readPushSetting( "cameraPushRadius", pushDefaults._radius, GrassCameraPushSettings::MIN_RADIUS, F32_MAX );
        const F32 grassCameraPushBendAngle = readPushSetting( "cameraPushBendAngle", pushDefaults._bendAngle, 0.f, GrassCameraPushSettings::MAX_BEND_ANGLE );
        const F32 grassCameraPushHeight = readPushSetting( "cameraPushHeight", pushDefaults._height, GrassCameraPushSettings::MIN_HEIGHT, F32_MAX );
        const F32 grassCameraPushSpringFrequency = readPushSetting( "cameraPushSpringFrequency", pushDefaults._springFrequency, GrassCameraPushSettings::MIN_SPRING_FREQUENCY, GrassCameraPushSettings::MAX_SPRING_FREQUENCY );
        const F32 grassCameraPushSpringDamping = readPushSetting( "cameraPushSpringDamping", pushDefaults._springDamping, GrassCameraPushSettings::MIN_SPRING_DAMPING, GrassCameraPushSettings::MAX_SPRING_DAMPING );
        AddVariableF( descriptor, "grassCameraPush", vegetation.attribute( "cameraPush", true ) ? 1.0f : 0.0f );
        AddVariableF( descriptor, "grassCameraPushRadius", grassCameraPushRadius );
        AddVariableF( descriptor, "grassCameraPushBendAngle", grassCameraPushBendAngle );
        AddVariableF( descriptor, "grassCameraPushHeight", grassCameraPushHeight );
        AddVariableF( descriptor, "grassCameraPushSpringFrequency", grassCameraPushSpringFrequency );
        AddVariableF( descriptor, "grassCameraPushSpringDamping", grassCameraPushSpringDamping );
        const GrassGroundBlendSettings groundBlend = ReadGrassGroundBlend( vegetation, terrainDescriptorPath.string() );
        AddVariableF( descriptor, "grassRootBlendHeight", groundBlend._rootHeight );
        AddVariableF( descriptor, "grassRootBlendStrength", groundBlend._rootStrength );
        AddVariableF( descriptor, "grassRootOcclusion", groundBlend._rootOcclusion );
        AddVariableF( descriptor, "grassFootLift", groundBlend._footLift );
        AddVariableF( descriptor, "grassTintRed", groundBlend._tintColour.r );
        AddVariableF( descriptor, "grassTintGreen", groundBlend._tintColour.g );
        AddVariableF( descriptor, "grassTintBlue", groundBlend._tintColour.b );
        AddVariableF( descriptor, "grassTintStrength", groundBlend._tintStrength );
        AddVariableF( descriptor, "grassTintStart", groundBlend._tintStart );
        AddVariableF( descriptor, "grassTintEnd", groundBlend._tintEnd );
        const GrassPlacementSettings grassPlacement = ReadGrassPlacement( vegetation, terrainDescriptorPath.string() );
        AddVariableF( descriptor, "grassPlacementJitter", grassPlacement._jitter );
        AddVariableF( descriptor, "grassPlacementPatchSize", grassPlacement._patchSize );
        AddVariableF( descriptor, "grassPlacementPatchVariation", grassPlacement._patchVariation );
        AddVariableF( descriptor, "grassPlacementClumpVariation", grassPlacement._clumpVariation );
        AddVariableF( descriptor, "grassPlacementLean", grassPlacement._leanDegrees );
        AddVariableF( descriptor, "grassPlacementDensity", grassPlacement._density );
        AddVariableF( descriptor, "grassPlacementUpright", grassPlacement._upright );
        AddVariableF( descriptor, "grassPlacementTuft", grassPlacement._tuft );
        AddVariableF( descriptor, "vegetationPlacementSeed", to_F32( ReadVegetationPlacementSeed( vegetation, terrainDescriptorPath.string() ) ) );
        descriptor._grassWind = ReadGrassWind( vegetation, terrainDescriptorPath.string() );
        descriptor._treeWind = ReadTreeWind( vegetation, terrainDescriptorPath.string() );
        descriptor._treeMoss = ReadTreeMoss( vegetation, terrainDescriptorPath.string() );
        descriptor._vegetationPlacement = ReadVegetationPlacementRules( vegetation, terrainDescriptorPath.string() );
        descriptor._hasVegetation = !!vegetation;
        if ( descriptor._hasVegetation &&
             ( !ParseGrassMaps( vegetation, descriptor._grassMaps, terrainDescriptorPath.string() ) ||
               !ParseGrassClutter( vegetation, descriptor._grassClutter, terrainDescriptorPath.string() ) ) )
        {
            return false;
        }
        AddVariable( descriptor, "treeMap", vegetation.child( "treeMap" ).text() );

        for ( I32 j = 1; j < 5; ++j )
        {
            const XML::Node grassBillboard = vegetation.child( Util::StringFormat( "grassBillboard{}", j ) );
            AddVariable( descriptor, Util::StringFormat( "grassBillboard{}", j ), grassBillboard.text() );
            AddVariableF( descriptor, Util::StringFormat( "grassScale{}", j ), grassBillboard.attribute( "scale", 1.0f ) );
            AddVariableF( descriptor,
                          Util::StringFormat( "grassLean{}", j ),
                          ClampVegetationTuning( "lean", ReadVegetationTuning( grassBillboard.attribute( "lean" ), "lean", 1.f ), 1.f, 0.f, 1.f, terrainDescriptorPath.string() ) );
            AddVariableF( descriptor, Util::StringFormat( "grassHeightScale{}", j ), ReadGrassHeightScale( grassBillboard, terrainDescriptorPath.string() ) );
            AddVariable( descriptor, Util::StringFormat( "grassNormal{}", j ), grassBillboard.attribute( "normal" ).value_or( "" ) );
            AddVariable( descriptor, Util::StringFormat( "grassORM{}", j ), grassBillboard.attribute( "orm" ).value_or( "" ) );
            descriptor._grassSheen[j - 1] = ReadGrassLayerSheen( grassBillboard, terrainDescriptorPath.string() );
            WarnIfGrassBillboardLiesFlat( grassBillboard, terrainDescriptorPath.string() );
        }

        for ( size_t j = 1u; j <= MAX_VEGETATION_TREE_MESHES; ++j )
        {
            const XML::Node treeMesh = vegetation.child( Util::StringFormat( "treeMesh{}", j ) );
            AddVariable( descriptor, Util::StringFormat( "treeMesh{}", j ), treeMesh.text() );
            AddVariableF( descriptor, Util::StringFormat( "treeScale{}", j ), treeMesh.attribute( "scale", 1.0f ) );
            const F32 density = treeMesh.attribute( "density", 1.0f );
            if ( !std::isfinite( density ) || density < 0.f )
            {
                Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_INVALID_TREE_DENSITY_TREEMESH_TERRAIN_DESCRIPTOR" ), j, terrainDescriptorPath.string().c_str() );
                return false;
            }
            AddVariableF( descriptor, Util::StringFormat( "treeDensity{}", j ), density );
            F32 radius = treeMesh.attribute( "trunkRadius", 0.f );
            F32 height = treeMesh.attribute( "trunkHeight", 0.f );
            if ( ( radius != 0.f || height != 0.f ) &&
                 ( !std::isfinite( radius ) || !std::isfinite( height ) || radius <= 0.f || height <= 2.f * radius ) )
            {
                Console::warnfn( LOCALE_STR( "WARN_TERRAIN_IGNORING_INVALID_TRUNK_DIMENSIONS_TREEMESH" ), j, terrainDescriptorPath.string().c_str() );
                radius = 0.f;
                height = 0.f;
            }
            AddVariableF( descriptor, Util::StringFormat( "trunkRadius{}", j ), radius );
            AddVariableF( descriptor, Util::StringFormat( "trunkHeight{}", j ), height );
            AddVariableF( descriptor, Util::StringFormat( "treeRotationX{}", j ), treeMesh.attribute( "rotate_x", 0.0f ) );
            AddVariableF( descriptor, Util::StringFormat( "treeRotationY{}", j ), treeMesh.attribute( "rotate_y", 0.0f ) );
            AddVariableF( descriptor, Util::StringFormat( "treeRotationZ{}", j ), treeMesh.attribute( "rotate_z", 0.0f ) );
            const F32 drawDistance = ReadVegetationTuning( treeMesh.attribute( "drawDistance" ), "drawDistance", 0.f );
            AddVariableF( descriptor,
                          Util::StringFormat( "treeDrawDistance{}", j ),
                          ClampVegetationTuning( "drawDistance",                    //name
                                                 drawDistance,                      //value
                                                 0.f,                               //fallback
                                                 0.f,                               //minValue
                                                 F32_MAX,                           //maxValue
                                                 terrainDescriptorPath.string() ) ); //source
            const std::optional<bool> sways = treeMesh.tryAttribute<bool>( "wind" );
            if ( !sways && treeMesh.attribute( "wind" ).has_value() )
            {
                Console::warnfn( LOCALE_STR( "WARN_TERRAIN_TREE_MESH_WIND_NOT_A_BOOLEAN" ), terrainDescriptorPath.string().c_str(), j );
            }
            AddVariableF( descriptor, Util::StringFormat( "treeSways{}", j ), sways.value_or( true ) ? 1.f : 0.f );
            descriptor._treeSurfaces[j - 1u] = ReadTreeSurface( treeMesh, terrainDescriptorPath.string() );
        }

        descriptor._groundVariation = ReadGroundVariation( descTree, terrainDescriptorPath.string() );
        descriptor._groundDecals = ReadGroundDecals( descTree, terrainDescriptorPath.string() );

        const XML::Node alphaMaps = descTree.child( "alphaMaps" );
        AddVariableF( descriptor, "parallaxSelfShadow", alphaMaps.attribute( "parallaxSelfShadow", false ) ? 1.f : 0.f );
        AddVariableF( descriptor, "heightBlend", alphaMaps.attribute( "heightBlend", false ) ? 1.f : 0.f );
        alphaMapDescriptor = ResourcePath{ alphaMaps.attribute( "file" ).value_or( "" ) };
        descriptor._coverLayer = ReadTerrainCoverLayer( alphaMaps, terrainDescriptorPath.string() );
        descriptor._layerLookup = alphaMaps.attribute( "layerLookup", false );
        for ( const XML::Node layerData : alphaMaps.children( "tileFactor" ) )
        {
            const U8 matIndex = layerData.attribute<U8>( "material", 0u );
            if ( matIndex < descriptor._layerDataEntries.size() )
            {
                TerrainDescriptor::LayerDataEntry& entry = descriptor._layerDataEntries[matIndex];

                const U8 layerIndex = layerData.attribute<U8>( "channel", 0u );
                if ( layerIndex < 4 )
                {
                    float2& tileFactors = entry[layerIndex];
                    tileFactors.s = CLAMPED( layerData.attribute( "s", 1.f ), MIN_TILE_FACTOR, MAX_TILE_FACTOR );
                    tileFactors.t = CLAMPED( layerData.attribute( "t", 1.f ), MIN_TILE_FACTOR, MAX_TILE_FACTOR );
                    descriptor._layerReliefs[matIndex][layerIndex] = ReadTerrainLayerRelief( layerData, tileFactors, terrainDescriptorPath.string() );
                }
            }
        }
    }

    if ( alphaMapDescriptor.empty() )
    {
        return false;
    }

    constexpr const char* GROUND_COLOURS_FILE = "ground_colours.xml";
    if ( fileExists( Paths::g_heightmapLocation / GROUND_COLOURS_FILE ) )
    {
        XML::Document colourDocument;
        const bool coloursRead = XML::readXML( Paths::g_heightmapLocation / GROUND_COLOURS_FILE, colourDocument );
        DIVIDE_UNUSED( coloursRead );
        descriptor._materialColours = ReadGroundMaterialColours( colourDocument.root().child( "groundColours" ), GROUND_COLOURS_FILE );
    }

    {
        XML::Document alphaDocument;
        const bool alphaRead = XML::readXML( Paths::g_heightmapLocation / terrainDescriptorPath / alphaMapDescriptor, alphaDocument );
        DIVIDE_UNUSED( alphaRead );
        const XML::Node alphaData = alphaDocument.root().child( "AlphaData" );

        const U32 numLayers = alphaData.child( "nImages" ).value<U32>( 0u );
        if ( numLayers == 0u || numLayers > Config::Terrain::MAX_BLEND_MAPS )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_BLEND_MAP_COUNT" ), name, terrainDescriptorPath.string(), numLayers, Config::Terrain::MAX_BLEND_MAPS );
            return false;
        }

        const U8 numImages = alphaData.child( "nLayers" ).value<U8>( 0u );
        if ( numImages == 0 )
        {
            return false;
        }

        descriptor._textureLayers = to_U8( numLayers );
        if ( numLayers >= descriptor._layerReliefs.size() && !descriptor._coverLayer._material.empty() )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_NO_ROOM_FOR_COVER_LAYER" ), terrainDescriptorPath.string().c_str(), numLayers );
            descriptor._coverLayer = {};
        }

        I32 i = 0;
        for ( const XML::Node image : alphaData.child( "ImageList" ).children() )
        {
            if ( i == descriptor._textureLayers )
            {
                break;
            }
            const string layerOffsetStr = Util::to_string( i++ );
            AddVariable( descriptor, "blendMap" + layerOffsetStr, stripQuotes( string{ image.child( "FileName" ).text() }.c_str() ) );

            for ( const XML::Node layer : image.child( "LayerList" ).children() )
            {
                const string layerColour{ layer.child( "LayerColour" ).text() };
                // Only one material per channel!
                const std::string_view materialName = layer.child( "MtlList" ).firstChild().text();
                AddVariable( descriptor, layerColour + layerOffsetStr + "_mat", materialName );
            }
        }
    }

    return true;
}

GroundVariationSettings ReadGroundVariation( const XML::Node& descTree, const std::string_view source )
{
    const auto read = [source]( const XML::Node& node, const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
    {
        const F32 value = ReadVegetationTuning( node.attribute( name ), name, fallback );
        return ClampVegetationTuning( name,     //name
                                      value,    //value
                                      fallback, //fallback
                                      minValue, //minValue
                                      maxValue, //maxValue
                                      source ); //source
    };

    GroundVariationSettings settings{};
    const XML::Node variation = descTree.child( "groundVariation" );
    settings._patchSize  = read( variation, "patchSize", settings._patchSize, Config::Terrain::GROUND_VARIATION_MIN_PATCH_SIZE, F32_MAX );
    settings._dryness    = read( variation, "dryness", settings._dryness, 0.f, 1.f );
    settings._brightness = read( variation, "brightness", settings._brightness, 0.f, 1.f );

    for ( const XML::Node layer : descTree.child( "alphaMaps" ).children( "tileFactor" ) )
    {
        const U8 material = layer.attribute<U8>( "material", 0u );
        const U8 channel  = layer.attribute<U8>( "channel", 0u );
        if ( material < settings._layerDryness.size() && channel < 4u )
        {
            settings._layerDryness[material][channel]    = read( layer, "dryness", 1.f, 0.f, 1.f );
            settings._layerBrightness[material][channel] = read( layer, "brightness", 1.f, 0.f, 1.f );
        }
    }
    return settings;
}

vector<GroundMaterialColour> ReadGroundMaterialColours( const XML::Node& groundColours, const std::string_view source )
{
    const auto usable = []( const F32 channel ) { return channel >= 0.f && channel <= 1.f; };

    vector<GroundMaterialColour> colours;
    for ( const XML::Node material : groundColours.children( "material" ) )
    {
        GroundMaterialColour colour{ ._material = string{ material.attribute( "name" ).value_or( "" ) } };
        colour._average.r = material.attribute( "r", -1.f );
        colour._average.g = material.attribute( "g", -1.f );
        colour._average.b = material.attribute( "b", -1.f );
        if ( colour._material.empty() || !usable( colour._average.r ) || !usable( colour._average.g ) || !usable( colour._average.b ) )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_GROUND_COLOUR_UNUSABLE" ), source, colour._material );
            continue;
        }
        colours.push_back( MOV( colour ) );
    }
    return colours;
}

std::optional<ResourceDescriptor<Terrain>> TerrainResourceDescriptor( const XML::Node& pt, const std::string_view nodeName, const U32 revision )
{
    TerrainDescriptor terrain{};
    Init( terrain, Util::StringFormat( "{}_descriptor", nodeName ) );
    terrain._revision = revision;
    if ( !LoadFromXML( terrain, pt, nodeName ) )
    {
        return std::nullopt;
    }
    ResourceDescriptor<Terrain> descriptor( nodeName, terrain );
    descriptor.flag( terrain._active );
    return descriptor;
}

bool ParseGrassMaps( const XML::Node& vegetationNode, TerrainDescriptor::GrassMaps& mapsOut, const std::string_view terrainDescriptorName )
{
    mapsOut.clear();

    for ( const XML::Node grassMap : vegetationNode.children( "grassMap" ) )
    {
        if ( mapsOut.size() == MAX_GRASS_MAP_LAYERS )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_DESCRIPTOR_DEFINES_MORE_THAN_GRASSMAP" ), terrainDescriptorName, MAX_GRASS_MAP_LAYERS );
            return false;
        }

        string file{ grassMap.text() };
        const U32 channelMask = grassMap.attribute<U32>( "channelMask", 15u );
        if ( file.empty() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_GRASSMAP_LAYER_TERRAIN_DESCRIPTOR_HAS_NO" ), terrainDescriptorName );
            return false;
        }
        if ( channelMask > 15u )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_GRASS_CHANNEL_MASKS_MUST_BE_RGBA" ), terrainDescriptorName );
            return false;
        }

        mapsOut.push_back( GrassMapEntry{ MOV( file ), to_U8( channelMask ) } );
    }

    if ( mapsOut.empty() )
    {
        Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_DESCRIPTOR_NEEDS_LEAST_ONE_GRASSMAP" ), terrainDescriptorName );
        return false;
    }

    return true;
}

GrassLayerSheen ReadGrassLayerSheen( const XML::Node& layerNode, const std::string_view terrainDescriptorName )
{
    const GrassLayerSheen defaults{};
    const auto readTuning = [&layerNode, terrainDescriptorName]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
    {
        const F32 value = ReadVegetationTuning( layerNode.attribute( name ), name, fallback );
        return ClampVegetationTuning( name, value, fallback, minValue, maxValue, terrainDescriptorName );
    };

    GrassLayerSheen sheen{};
    sheen._strength  = readTuning( "sheen", defaults._strength, 0.f, 1.f );
    sheen._roughness = readTuning( "sheenRoughness", defaults._roughness, GrassLayerSheen::MIN_ROUGHNESS, 1.f );
    sheen._tint      = readTuning( "sheenTint", defaults._tint, 0.f, 1.f );
    return sheen;
}

bool ParseGrassClutter( const XML::Node& vegetationNode, TerrainDescriptor::GrassClutter& clutterOut, const std::string_view terrainDescriptorName )
{
    clutterOut.clear();

    const GrassClutterEntry defaults{};
    for ( const XML::Node clutter : vegetationNode.children( "grassClutter" ) )
    {
        if ( clutterOut.size() == MAX_GRASS_CLUTTER_CARDS )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_DESCRIPTOR_DEFINES_MORE_THAN_GRASSCLUTTER" ), terrainDescriptorName, MAX_GRASS_CLUTTER_CARDS );
            return false;
        }

        string file{ clutter.text() };
        if ( file.empty() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TERRAIN_GRASSCLUTTER_CARD_HAS_NO_IMAGE" ), terrainDescriptorName );
            return false;
        }

        const auto readTuning = [&clutter, terrainDescriptorName]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
        {
            const F32 value = ReadVegetationTuning( clutter.attribute( name ), name, fallback );
            return ClampVegetationTuning( name, value, fallback, minValue, maxValue, terrainDescriptorName );
        };

        GrassClutterEntry& entry = clutterOut.emplace_back();
        entry._albedo    = MOV( file );
        entry._normal    = clutter.attribute( "normal" ).value_or( "" );
        entry._orm       = clutter.attribute( "orm" ).value_or( "" );
        entry._share     = readTuning( "share", defaults._share, 0.f, 1.f );
        entry._scale     = readTuning( "scale", defaults._scale, GrassClutterEntry::MIN_SCALE, GrassClutterEntry::MAX_SCALE );
        entry._bend      = readTuning( "bend", defaults._bend, 0.f, 1.f );
        entry._heightScale = ReadGrassHeightScale( clutter, terrainDescriptorName );
        entry._patchSize = readTuning( "patchSize", defaults._patchSize, 0.f, F32_MAX );
        if ( entry._patchSize > 0.f )
        {
            entry._patchSize = readTuning( "patchSize", defaults._patchSize, GrassClutterEntry::MIN_PATCH_SIZE, F32_MAX );
        }
        entry._sheen     = ReadGrassLayerSheen( clutter, terrainDescriptorName );
        if ( const std::optional<std::string_view> flat = clutter.attribute( "flat" ); flat && !XML::ParseValue( *flat, entry._liesFlat ) )
        {
            Console::warnfn( LOCALE_STR( "WARN_TERRAIN_CLUTTER_CARD_FLAT_NOT_A_BOOLEAN" ),
                             entry._albedo,
                             terrainDescriptorName,
                             *flat );
            entry._liesFlat = defaults._liesFlat;
        }
    }

    return true;
}

void WarnIfGrassBillboardLiesFlat( const XML::Node& billboardNode, const std::string_view terrainDescriptorName )
{
    if ( billboardNode.attribute( "flat" ) )
    {
        Console::warnfn( LOCALE_STR( "WARN_TERRAIN_GRASS_BILLBOARD_CANNOT_BE_FLAT" ),
                         billboardNode.text(),
                         terrainDescriptorName );
    }
}

F32 ReadGrassHeightScale( const XML::Node& layerNode, const std::string_view source )
{
    const char* name = "heightScale";
    return ClampVegetationTuning( name,
                                  ReadVegetationTuning( layerNode.attribute( name ), name, 1.f ),
                                  1.f,
                                  Config::Vegetation::GRASS_MIN_HEIGHT_SCALE,
                                  Config::Vegetation::GRASS_MAX_HEIGHT_SCALE,
                                  source );
}

vector<U8> TreeMeshNumbers( const TerrainDescriptor& descriptor )
{
    vector<U8> numbers;
    for ( U8 i = 0u; i < MAX_VEGETATION_TREE_MESHES; ++i )
    {
        if ( !GetVariable( descriptor, Util::StringFormat( "treeMesh{}", i + 1u ) ).empty() )
        {
            numbers.push_back( i );
        }
    }
    return numbers;
}

GrassBillboardLists BuildGrassBillboardLists( const TerrainDescriptor& descriptor )
{
    GrassBillboardLists lists{};
    bool everyBillboardHasNormals = true;
    bool everyBillboardHasORM = true;
    bool anyBillboardHasNormals = false;
    bool anyBillboardHasORM = false;
    U8 layerCount = 0u;
    const auto addLayer = [&]( const string& image, const string& normalMap, const string& ormMap, const GrassLayerSheen& sheen )
    {
        lists._sheen[layerCount++] = sheen;
        everyBillboardHasNormals = everyBillboardHasNormals && !normalMap.empty();
        everyBillboardHasORM = everyBillboardHasORM && !ormMap.empty();
        anyBillboardHasNormals = anyBillboardHasNormals || !normalMap.empty();
        anyBillboardHasORM = anyBillboardHasORM || !ormMap.empty();

        const char* separator = lists._albedo.empty() ? "" : ",";
        lists._albedo.append( separator ).append( image );
        lists._normals.append( separator ).append( normalMap );
        lists._orm.append( separator ).append( ormMap );
    };

    for ( U8 i = 1u; i <= MAX_GRASS_BILLBOARDS; ++i )
    {
        const string image = GetVariable( descriptor, Util::StringFormat( "grassBillboard{}", i ) );
        if ( image.empty() )
        {
            continue;
        }

        addLayer( image,
                  GetVariable( descriptor, Util::StringFormat( "grassNormal{}", i ) ),
                  GetVariable( descriptor, Util::StringFormat( "grassORM{}", i ) ),
                  descriptor._grassSheen[i - 1u] );
        // This billboard's settings hold for its layer and for every later one, until a later billboard takes its own
        const F32 scale = GetVariableF( descriptor, Util::StringFormat( "grassScale{}", i ) );
        const F32 lean = GetVariableF( descriptor, Util::StringFormat( "grassLean{}", i ) );
        const F32 heightScale = GetVariableF( descriptor, Util::StringFormat( "grassHeightScale{}", i ) );
        for ( U8 layer = lists._clutterFirstLayer; layer < MAX_GRASS_BILLBOARDS; ++layer )
        {
            lists._scales[layer] = scale;
            lists._leans[layer] = lean;
            lists._heightScales[layer] = heightScale;
        }
        ++lists._clutterFirstLayer;
    }
    if ( lists._clutterFirstLayer == 0u && !descriptor._grassClutter.empty() )
    {
        // Clutter stands in for grass clumps, so without a grass billboard there is nothing for it to replace
        Console::warnfn( LOCALE_STR( "WARN_TERRAIN_GRASSCLUTTER_WITHOUT_BILLBOARD" ), descriptor._name.c_str() );
    }
    else
    {
        for ( const GrassClutterEntry& clutter : descriptor._grassClutter )
        {
            addLayer( clutter._albedo, clutter._normal, clutter._orm, clutter._sheen );
            ++lists._clutterCount;
        }
    }
    if ( lists._clutterCount == 0u && lists._clutterFirstLayer > 0u )
    {
        // Without clutter a clump can roll past the last billboard and still draw it, so those layers take its sheen
        for ( U8 layer = lists._clutterFirstLayer; layer < MAX_GRASS_BILLBOARDS; ++layer )
        {
            lists._sheen[layer] = lists._sheen[lists._clutterFirstLayer - 1u];
        }
    }

    const auto dropPartialList = [&descriptor]( string& list, const bool complete, const bool named, const char* attribute )
    {
        if ( !complete )
        {
            if ( named )
            {
                Console::warnfn( LOCALE_STR( "WARN_TERRAIN_GRASS_BILLBOARD_MAPS_INCOMPLETE" ), descriptor._name.c_str(), attribute );
            }
            list.clear();
        }
    };
    dropPartialList( lists._normals, everyBillboardHasNormals, anyBillboardHasNormals, "normal" );
    dropPartialList( lists._orm, everyBillboardHasORM, anyBillboardHasORM, "orm" );

    return lists;
}

void SaveToXML( const TerrainDescriptor& descriptor, const XML::Node& pt)
{
    pt.ensureChild( "descriptor" ).setText( GetVariable( descriptor, "descriptor" ) );
    pt.ensureChild( "waterCaustics" ).setText( GetVariable( descriptor, "waterCaustics" ) );
    pt.ensureChild( "underwaterAlbedoTexture" ).setText( GetVariable( descriptor, "underwaterAlbedoTexture" ) );
    pt.ensureChild( "underwaterDetailTexture" ).setText( GetVariable( descriptor, "underwaterDetailTexture" ) );
    pt.ensureChild( "tileNoiseTexture" ).setText( GetVariable( descriptor, "tileNoiseTexture" ) );
    pt.ensureChild( "underwaterTileScale" ).setValue( GetVariableF( descriptor, "underwaterTileScale" ) );
    pt.ensureChild( "underwaterShorelineWidth" ).setValue( GetVariableF( descriptor, "underwaterShorelineWidth" ) );
    pt.ensureChild( "underwaterShallowFade" ).setValue( GetVariableF( descriptor, "underwaterShallowFade" ) );
}

void AddVariable( TerrainDescriptor& descriptor,  const std::string_view name, const std::string_view value )
{
    descriptor._variables[_ID(name)] = value;
}

void AddVariableF( TerrainDescriptor& descriptor, const std::string_view name, const F32 value )
{
    descriptor._variablesf[_ID( name )] = value;
}

string GetVariable( const TerrainDescriptor& descriptor, const std::string_view name )
{
    auto it = descriptor._variables.find( _ID( name ) );
    if ( it != std::end( descriptor. _variables ) )
    {
        return it->second;
    }

    return "";
}

 F32 GetVariableF( const TerrainDescriptor& descriptor, const std::string_view name )
{
    const auto it = descriptor._variablesf.find( _ID( name ) );
    if ( it != std::end( descriptor._variablesf ) )
    {
        return it->second;
    }
    return 0.f;
}

U32 MaxNodesPerStage( const TerrainDescriptor& descriptor ) noexcept
{
    // Quadtree, so assume worst case scenario
    return descriptor._dimensions.maxComponent() / 4;
}

[[nodiscard]] U8 TileRingCount( const TerrainDescriptor& descriptor, const U8 index ) noexcept
{
    DIVIDE_ASSERT( index < descriptor._ringCount );

    return descriptor._ringTileCount[index];
}

} //namespace Divide
