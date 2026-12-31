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

    if ( descriptor.treeMap )
    {
        Util::Hash_combine( hash, descriptor.treeMap->fullPath());
    }

    for ( U8 i = 0; i < descriptor.treeRotations.size(); ++i )
    {
        Util::Hash_combine( hash, descriptor.trunkDimensions[i].x, descriptor.trunkDimensions[i].y );
        Util::Hash_combine( hash,
                            descriptor.treeRotations[i].x,
                            descriptor.treeRotations[i].y,
                            descriptor.treeRotations[i].z
        );
    }

    Util::Hash_combine( hash,
                        descriptor.name,
                        descriptor.chunkSize,
                        descriptor.grassCameraPush._enabled,
                        descriptor.grassCameraPush._radius,
                        descriptor.grassCameraPush._bendAngle,
                        descriptor.grassCameraPush._height,
                        descriptor.grassCameraPush._springFrequency,
                        descriptor.grassCameraPush._springDamping,
                        descriptor.billboardTextureArray,
                        descriptor.billboardNormalArray,
                        descriptor.billboardORMArray,
                        descriptor.treeScales.x,
                        descriptor.treeScales.y,
                        descriptor.treeScales.z,
                        descriptor.treeScales.w,
                        descriptor.treeDensities.x,
                        descriptor.treeDensities.y,
                        descriptor.treeDensities.z,
                        descriptor.treeDensities.w,
                        descriptor.grassScales.x,
                        descriptor.grassScales.y,
                        descriptor.grassScales.z,
                        descriptor.grassScales.w
    );

    for ( const auto& treeMesh : descriptor.treeMeshes )
    {
        Util::Hash_combine( hash, treeMesh );
    }

    if ( descriptor.parentTerrain != nullptr )
    {
        Util::Hash_combine( hash, GetHash( descriptor.parentTerrain ) );
    }

    return hash;
}

} //namespace Divide

#endif //DVD_VEGETATION_DESCRIPTOR_INL_
