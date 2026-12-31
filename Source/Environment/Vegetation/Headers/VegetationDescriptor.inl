/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#ifndef DVD_VEGETATION_DESCRIPTOR_INL_
#define DVD_VEGETATION_DESCRIPTOR_INL_


namespace Divide
{
inline F32 ReadVegetationTuning( const std::optional<std::string_view> text, const char* key, const F32 fallback )
{
    if ( !text )
    {
        return fallback;
    }

    F32 value = fallback;
    if ( !XML::ParseValue( *text, value ) )
    {
        Console::warnfn( LOCALE_STR( "WARN_VEGETATION_SETTING_HAS_VALUE_WHICH_NOT" ), key, *text, fallback );
        return fallback;
    }
    return value;
}

/// Broken tuning is logged and replaced rather than rejected, so one bad value never stops a terrain from loading.
inline F32 ClampVegetationTuning( const char* name, const F32 value, const F32 fallback, const F32 minValue, const F32 maxValue, const std::string_view source )
{
    if ( std::isfinite( value ) && value >= minValue && value <= maxValue )
    {
        return value;
    }

    const F32 clamped = std::isfinite( value ) ? std::clamp( value, minValue, maxValue ) : fallback;
    Console::warnfn( LOCALE_STR( "WARN_VEGETATION_SETTING_OUTSIDE_USING" ), name, value, source, minValue, maxValue, clamped );
    return clamped;
}

inline void GrassCameraPushSettings::saveToXML( const XML::Node& pt ) const
{
    const XML::Node vegetation = pt.ensureChild( "vegetation" );
    vegetation.ensureChild( "cameraPush" ).setValue( _enabled );
    vegetation.ensureChild( "cameraPushRadius" ).setValue( _radius );
    vegetation.ensureChild( "cameraPushBendAngle" ).setValue( _bendAngle );
    vegetation.ensureChild( "cameraPushHeight" ).setValue( _height );
    vegetation.ensureChild( "cameraPushSpringFrequency" ).setValue( _springFrequency );
    vegetation.ensureChild( "cameraPushSpringDamping" ).setValue( _springDamping );
}

inline void GrassCameraPushSettings::loadFromXML( const XML::Node& pt )
{
    const XML::Node vegetation = pt.child( "vegetation" );
    const auto read = [&vegetation]( const char* key, const F32 fallback )
    {
        const XML::Node setting = vegetation.child( key );
        return ReadVegetationTuning( setting ? std::optional<std::string_view>{ setting.text() } : std::nullopt, key, fallback );
    };
    const auto readPositive = [&read]( const char* key, const F32 fallback )
    {
        const F32 value = read( key, fallback );
        return std::isfinite( value ) && value > 0.f ? value : fallback;
    };
    const auto readNonNegative = [&read]( const char* key, const F32 fallback )
    {
        const F32 value = read( key, fallback );
        return std::isfinite( value ) && value >= 0.f ? value : fallback;
    };

    _enabled = vegetation.child( "cameraPush" ).value( _enabled );
    _radius = std::max( readPositive( "cameraPushRadius", _radius ), MIN_RADIUS );
    _bendAngle = std::min( readNonNegative( "cameraPushBendAngle", _bendAngle ), MAX_BEND_ANGLE );
    _height = std::max( readPositive( "cameraPushHeight", _height ), MIN_HEIGHT );
    _springFrequency = std::clamp( readPositive( "cameraPushSpringFrequency", _springFrequency ), MIN_SPRING_FREQUENCY, MAX_SPRING_FREQUENCY );
    _springDamping = std::clamp( readPositive( "cameraPushSpringDamping", _springDamping ), MIN_SPRING_DAMPING, MAX_SPRING_DAMPING );
}

inline GrassGroundBlendSettings ReadGrassGroundBlend( const XML::Node& vegetationNode, const std::string_view source )
{
    const XML::Node groundBlend = vegetationNode.child( "groundBlend" );
    const auto read = [&]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
    {
        const F32 value = ReadVegetationTuning( groundBlend.attribute( name ), name, fallback );
        return ClampVegetationTuning( name, value, fallback, minValue, maxValue, source );
    };

    GrassGroundBlendSettings settings{};
    settings._rootHeight    = read( "rootHeight", settings._rootHeight, GrassGroundBlendSettings::MIN_ROOT_HEIGHT, 1.f );
    settings._rootStrength  = read( "rootStrength", settings._rootStrength, 0.f, 1.f );
    settings._rootOcclusion = read( "rootOcclusion", settings._rootOcclusion, 0.f, 1.f );
    settings._footLift      = read( "footLift", settings._footLift, 0.f, 1.f );
    settings._tintColour.r  = read( "tintRed", settings._tintColour.r, 0.f, 1.f );
    settings._tintColour.g  = read( "tintGreen", settings._tintColour.g, 0.f, 1.f );
    settings._tintColour.b  = read( "tintBlue", settings._tintColour.b, 0.f, 1.f );
    settings._tintStrength  = read( "tintStrength", settings._tintStrength, 0.f, 1.f );
    settings._tintStart     = read( "tintStart", settings._tintStart, 0.f, 1.f );
    // The band may not end before it starts
    settings._tintEnd       = read( "tintEnd", std::max( settings._tintEnd, settings._tintStart ), settings._tintStart, 1.f );
    return settings;
}

inline GrassPlacementSettings ReadGrassPlacement( const XML::Node& vegetationNode, const std::string_view source )
{
    const XML::Node placement = vegetationNode.child( "grassPlacement" );
    const auto read = [&]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
    {
        const F32 value = ReadVegetationTuning( placement.attribute( name ), name, fallback );
        return ClampVegetationTuning( name, value, fallback, minValue, maxValue, source );
    };

    GrassPlacementSettings settings{};
    settings._jitter         = read( "jitter", settings._jitter, 0.f, Config::Vegetation::GRASS_MAX_JITTER );
    settings._patchSize      = read( "patchSize", settings._patchSize, Config::Vegetation::GRASS_MIN_PATCH_SIZE, F32_MAX );
    settings._patchVariation = read( "patchVariation", settings._patchVariation, 0.f, Config::Vegetation::GRASS_MAX_PATCH_VARIATION );
    settings._clumpVariation = read( "clumpVariation", settings._clumpVariation, 0.f, Config::Vegetation::GRASS_MAX_CLUMP_VARIATION );
    settings._leanDegrees    = read( "lean", settings._leanDegrees, 0.f, Config::Vegetation::GRASS_MAX_LEAN_DEGREES );
    settings._density        = read( "density", settings._density, Config::Vegetation::GRASS_MIN_DENSITY, Config::Vegetation::GRASS_MAX_DENSITY );
    settings._upright        = read( "upright", settings._upright, 0.f, 1.f );
    settings._tuft           = read( "tuft", settings._tuft, 0.f, 1.f );
    return settings;
}

inline U32 ReadVegetationPlacementSeed( const XML::Node& vegetationNode, const std::string_view source )
{
    const char* name = "placementSeed";
    const F32 value = ReadVegetationTuning( vegetationNode.attribute( name ), name, 0.f );
    return to_U32( std::round( ClampVegetationTuning( name, value, 0.f, 0.f, to_F32( Config::Vegetation::MAX_PLACEMENT_SEED ), source ) ) );
}

inline GrassWindSettings ReadGrassWind( const XML::Node& vegetationNode, const std::string_view source )
{
    const XML::Node wind = vegetationNode.child( "grassWind" );
    const auto read = [&]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
    {
        const F32 value = ReadVegetationTuning( wind.attribute( name ), name, fallback );
        return ClampVegetationTuning( name, value, fallback, minValue, maxValue, source );
    };

    GrassWindSettings settings{};
    settings._lean             = read( "lean", settings._lean, 0.f, GrassWindSettings::MAX_TURN_DEGREES );
    settings._calm             = read( "calm", settings._calm, 0.f, 1.f );
    settings._sway             = read( "sway", settings._sway, 0.f, GrassWindSettings::MAX_TURN_DEGREES );
    settings._swayFrequency    = read( "swayFrequency", settings._swayFrequency, GrassWindSettings::MIN_FREQUENCY, GrassWindSettings::MAX_FREQUENCY );
    settings._flutter          = read( "flutter", settings._flutter, 0.f, GrassWindSettings::MAX_TURN_DEGREES );
    settings._flutterFrequency = read( "flutterFrequency", settings._flutterFrequency, GrassWindSettings::MIN_FREQUENCY, GrassWindSettings::MAX_FREQUENCY );
    settings._lullSway         = read( "lullSway", settings._lullSway, 0.f, 1.f );
    settings._variety          = read( "variety", settings._variety, 0.f, GrassWindSettings::MAX_VARIETY );
    settings._stiffness        = read( "stiffness", settings._stiffness, 0.f, 1.f );
    settings._gustHighlight    = read( "gustHighlight", settings._gustHighlight, 0.f, 1.f );
    return settings;
}

inline TreeSurfaceSettings ReadTreeSurface( const XML::Node& treeMeshNode, const std::string_view source )
{
    const auto read = [&treeMeshNode, source]( const char* name, const F32 maxValue )
    {
        return ClampVegetationTuning( name,                                                              //name
                                      ReadVegetationTuning( treeMeshNode.attribute( name ), name, 0.f ), //value
                                      0.f,                                                               //fallback
                                      0.f,                                                               //minValue
                                      maxValue,                                                          //maxValue
                                      source );                                                          //source
    };

    TreeSurfaceSettings settings{};
    settings._groundHeight = read( "ground", Config::Vegetation::TREE_MAX_GROUND_BLEND_HEIGHT );
    settings._moss         = read( "moss", 1.f );
    return settings;
}

inline TreeMossSettings ReadTreeMoss( const XML::Node& vegetationNode, const std::string_view source )
{
    const XML::Node moss = vegetationNode.child( "treeMoss" );

    TreeMossSettings settings{};
    settings._colourMap  = string{ moss.text() };
    settings._surfaceMap = string{ moss.attribute( "surface" ).value_or( "" ) };
    settings._tileSize   = ClampVegetationTuning( "tile",                                                                       //name
                                                  ReadVegetationTuning( moss.attribute( "tile" ), "tile", settings._tileSize ), //value
                                                  settings._tileSize,                                                           //fallback
                                                  Config::Vegetation::TREE_MIN_MOSS_TILE_SIZE,                                  //minValue
                                                  F32_MAX,                                                                      //maxValue
                                                  source );                                                                     //source
    return settings;
}

inline TreeWindSettings ReadTreeWind( const XML::Node& vegetationNode, const std::string_view source )
{
    const XML::Node wind = vegetationNode.child( "treeWind" );
    const auto read = [&]( const char* name, const F32 fallback, const F32 minValue, const F32 maxValue )
    {
        const F32 value = ReadVegetationTuning( wind.attribute( name ), name, fallback );
        return ClampVegetationTuning( name, value, fallback, minValue, maxValue, source );
    };

    TreeWindSettings settings{};
    settings._lean             = read( "lean", settings._lean, 0.f, TreeWindSettings::MAX_SHARE );
    settings._calm             = read( "calm", settings._calm, 0.f, 1.f );
    settings._sway             = read( "sway", settings._sway, 0.f, TreeWindSettings::MAX_SHARE );
    settings._swayFrequency    = read( "swayFrequency", settings._swayFrequency, TreeWindSettings::MIN_FREQUENCY, TreeWindSettings::MAX_FREQUENCY );
    settings._branch           = read( "branch", settings._branch, 0.f, TreeWindSettings::MAX_SHARE );
    settings._branchFrequency  = read( "branchFrequency", settings._branchFrequency, TreeWindSettings::MIN_FREQUENCY, TreeWindSettings::MAX_FREQUENCY );
    settings._flutter          = read( "flutter", settings._flutter, 0.f, TreeWindSettings::MAX_SHARE );
    settings._flutterFrequency = read( "flutterFrequency", settings._flutterFrequency, TreeWindSettings::MIN_FREQUENCY, TreeWindSettings::MAX_FREQUENCY );
    settings._variety          = read( "variety", settings._variety, 0.f, TreeWindSettings::MAX_VARIETY );
    return settings;
}

inline XML::Document VegetationSavedSettings( const XML::Node& nodeXML )
{
    XML::Document settings;
    if ( const XML::Node vegetation = nodeXML.child( "vegetation" ) )
    {
        settings.root().appendCopy( vegetation );
    }
    return settings;
}

template<>
inline size_t GetHash( const VegetationDescriptor& descriptor ) noexcept
{
    size_t hash = 1337;

    for ( const GrassMapLayer& layer : descriptor.grassMaps )
    {
        if ( layer._image )
        {
            Util::Hash_combine( hash, layer._image->fullPath() );
        }
        Util::Hash_combine( hash, layer._channelMask );
    }

    for ( const GrassClutterCard& card : descriptor.grassClutter )
    {
        Util::Hash_combine( hash, card._share, card._scale, card._bend, card._heightScale, card._patchSize, card._layer, card._liesFlat );
    }

    for ( const GrassLayerSheen& sheen : descriptor.grassSheen )
    {
        Util::Hash_combine( hash, sheen._strength, sheen._roughness, sheen._tint );
    }

    if ( descriptor.treeMap )
    {
        Util::Hash_combine( hash, descriptor.treeMap->fullPath());
    }

    for ( size_t i = 0u; i < MAX_VEGETATION_TREE_MESHES; ++i )
    {
        Util::Hash_combine( hash, descriptor.trunkDimensions[i].x, descriptor.trunkDimensions[i].y );
        Util::Hash_combine( hash,
                            descriptor.treeRotations[i].x,
                            descriptor.treeRotations[i].y,
                            descriptor.treeRotations[i].z,
                            descriptor.treeScales[i],
                            descriptor.treeDensities[i],
                            descriptor.treeDrawDistances[i],
                            descriptor.treeSways[i],
                            descriptor.treeSurfaces[i]._groundHeight,
                            descriptor.treeSurfaces[i]._moss
        );
    }
    Util::Hash_combine( hash, descriptor.treeMoss._colourMap, descriptor.treeMoss._surfaceMap, descriptor.treeMoss._tileSize );

    HashVegetationWind( hash, descriptor.grassWind, descriptor.treeWind );
    Util::Hash_combine( hash,
                        descriptor.name,
                        descriptor.chunkSize,
                        descriptor.grassCameraPush._enabled,
                        descriptor.grassCameraPush._radius,
                        descriptor.grassCameraPush._bendAngle,
                        descriptor.grassCameraPush._height,
                        descriptor.grassCameraPush._springFrequency,
                        descriptor.grassCameraPush._springDamping,
                        descriptor.grassGroundBlend._tintColour.r,
                        descriptor.grassGroundBlend._tintColour.g,
                        descriptor.grassGroundBlend._tintColour.b,
                        descriptor.grassGroundBlend._rootHeight,
                        descriptor.grassGroundBlend._rootStrength,
                        descriptor.grassGroundBlend._rootOcclusion,
                        descriptor.grassGroundBlend._footLift,
                        descriptor.grassGroundBlend._tintStrength,
                        descriptor.grassGroundBlend._tintStart,
                        descriptor.grassGroundBlend._tintEnd,
                        descriptor.grassPlacement._jitter,
                        descriptor.grassPlacement._patchSize,
                        descriptor.grassPlacement._patchVariation,
                        descriptor.grassPlacement._clumpVariation,
                        descriptor.grassPlacement._leanDegrees,
                        descriptor.grassPlacement._density,
                        descriptor.grassPlacement._upright,
                        descriptor.grassPlacement._tuft,
                        descriptor.placementSeed,
                        descriptor.billboardTextureArray,
                        descriptor.billboardNormalArray,
                        descriptor.billboardORMArray,
                        descriptor.grassScales.x,
                        descriptor.grassScales.y,
                        descriptor.grassScales.z,
                        descriptor.grassScales.w,
                        descriptor.grassLeans.x,
                        descriptor.grassLeans.y,
                        descriptor.grassLeans.z,
                        descriptor.grassLeans.w,
                        descriptor.grassHeightScales.x,
                        descriptor.grassHeightScales.y,
                        descriptor.grassHeightScales.z,
                        descriptor.grassHeightScales.w
    );

    for ( const auto& treeMesh : descriptor.treeMeshes )
    {
        Util::Hash_combine( hash, treeMesh );
    }

    if ( descriptor.placementRules._enabled )
    {
        Util::Hash_combine( hash, HashGrassPlacementRules( descriptor.placementRules, 0u ), HashTreePlacementRules( descriptor.placementRules, 0u ) );
    }

    if ( descriptor.parentTerrain != nullptr )
    {
        Util::Hash_combine( hash, GetHash( descriptor.parentTerrain ) );
    }

    return hash;
}

} //namespace Divide

#endif //DVD_VEGETATION_DESCRIPTOR_INL_
