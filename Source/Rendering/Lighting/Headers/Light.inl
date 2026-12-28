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

#pragma once
#ifndef DVD_LIGHT_COMPONENT_INL_
#define DVD_LIGHT_COMPONENT_INL_

namespace Divide
{
    inline void Light::getDiffuseColour( FColour3& colourOut ) const noexcept { Util::ToFloatColour( _colour.rgb, colourOut ); }

    inline FColour3 Light::getDiffuseColour() const noexcept { return Util::ToFloatColour( _colour.rgb ); }

    inline void Light::setDiffuseColour( const FColour3& newDiffuseColour ) noexcept { setDiffuseColour( Util::ToByteColour( newDiffuseColour ) ); }

    inline void Light::toggleEnabled() noexcept { enabled( !enabled() ); }

    inline const LightType& Light::getLightType() const noexcept { return _type; }

    inline F32 Light::distanceSquared( const float3& pos ) const noexcept { return positionCache().distanceSquared( pos ); }

    inline Light::ShadowView& Light::activeShadowView() noexcept { return _shadowViews[_shadowView]; }

    inline const Light::ShadowView& Light::activeShadowView() const noexcept { return _shadowViews[_shadowView]; }

    inline const Light::ShadowProperties& Light::getShadowProperties() const noexcept { return activeShadowView()._properties; }

    inline const mat4<F32>& Light::getShadowVPMatrix( const U8 index ) const noexcept { DIVIDE_ASSERT( index < 6 ); return getShadowProperties()._lightVP[index]; }

    inline F32 Light::getShadowFloatValues( const U8 index ) const noexcept { DIVIDE_ASSERT( index < 6 ); return getShadowProperties()._lightPosition[index].w; }

    inline const float4& Light::getShadowLightPos( const U8 index ) const noexcept { DIVIDE_ASSERT( index < 6 ); return getShadowProperties()._lightPosition[index]; }

    inline void Light::setShadowVPMatrix( const U8 index, const mat4<F32>& newValue ) noexcept
    {
        DIVIDE_ASSERT( index < 6 );
        ShadowProperties& properties = activeShadowView()._properties;
        properties._lightVP[index].set( newValue );
        properties._dirty = true;
    }

    inline void Light::setShadowFloatValue( const U8 index, const F32 newValue ) noexcept
    {
        DIVIDE_ASSERT( index < 6 );
        ShadowProperties& properties = activeShadowView()._properties;
        properties._lightPosition[index].w = newValue;
        properties._dirty = true;
    }

    inline void Light::setShadowLightPos( const U8 index, const float3& newValue ) noexcept
    {
        ShadowProperties& properties = activeShadowView()._properties;
        properties._lightPosition[index].xyz = newValue;
        properties._dirty = true;
    }

    inline void Light::setShadowArrayOffset( const U16 offset ) noexcept {
        if ( getShadowArrayOffset() != offset )
        {
            ShadowProperties& properties = activeShadowView()._properties;
            properties._lightDetails.y = offset == ALL_LAYERS ? -1.f : to_F32( offset );
            properties._dirty = true;
        }
    }

    inline void Light::cleanShadowProperties() noexcept
    {
        ShadowView& view = activeShadowView();
        view._properties._dirty = false;
        view._staticDirty = false;
        view._dynamicDirty = false;
        view._layersDirty = 0u;
        view._pendingCascades = 0u;
        view._dynamicLayersDirty = 0u;
        view._viewDirty = false;
    }

    inline U16 Light::getShadowArrayOffset() const noexcept
    {
        const F32 offset = getShadowProperties()._lightDetails.y;
        if ( offset < 0.f )
        {
            return ALL_LAYERS;
        }

        return to_U16( offset );
    }

    inline void Light::shadowView( const U8 view ) noexcept
    {
        DIVIDE_ASSERT( view < _shadowViews.size() );
        _shadowView = view;
        // Bias and strength are edited once for every view.
        float4& details = activeShadowView()._properties._lightDetails;
        details.x = _shadowDetails.x;
        details.z = _shadowDetails.z;
        details.w = _shadowDetails.w;
    }

    inline U8 Light::shadowView() const noexcept { return _shadowView; }

    inline U8 Light::shadowViewCount() const noexcept { return to_U8( _shadowViews.size() ); }

    inline void Light::invalidateShadows() noexcept
    {
        for ( ShadowView& view : _shadowViews )
        {
            view._staticDirty = true;
            view._dynamicDirty = true;
        }
    }

    inline void Light::clearShadowArrayOffsets( const U8 firstView ) noexcept
    {
        for ( size_t i = firstView; i < _shadowViews.size(); ++i )
        {
            ShadowView& view = _shadowViews[i];
            view._properties._lightDetails.y = -1.f;
            view._properties._dirty = true;
        }
    }

    inline bool Light::hasShadowArrayOffset( const U8 firstView ) const noexcept
    {
        for ( size_t i = firstView; i < _shadowViews.size(); ++i )
        {
            if ( _shadowViews[i]._properties._lightDetails.y >= 0.f )
            {
                return true;
            }
        }
        return false;
    }

    inline bool Light::staticShadowsDirty() const noexcept { return activeShadowView()._staticDirty; }

    inline void Light::staticShadowsDirty( const bool state ) noexcept { activeShadowView()._staticDirty = state; }

    inline bool Light::dynamicShadowsDirty() const noexcept { return activeShadowView()._dynamicDirty; }

    inline void Light::dynamicShadowsDirty( const bool state ) noexcept { activeShadowView()._dynamicDirty = state; }

    inline U32 Light::shadowLayersDirty() const noexcept { return activeShadowView()._layersDirty; }

    inline void Light::shadowLayersDirty( const U32 mask ) noexcept { activeShadowView()._layersDirty = mask; }

    inline U32 Light::pendingShadowCascades() const noexcept { return activeShadowView()._pendingCascades; }

    inline void Light::pendingShadowCascades( const U32 mask ) noexcept { activeShadowView()._pendingCascades = mask; }

    inline U32 Light::dynamicShadowLayersDirty() const noexcept { return activeShadowView()._dynamicLayersDirty; }

    inline void Light::dynamicShadowLayersDirty( const U32 mask ) noexcept { activeShadowView()._dynamicLayersDirty = mask; }

    inline U32 Light::dynamicShadowLayers() const noexcept { return activeShadowView()._dynamicLayers; }

    inline void Light::dynamicShadowLayers( const U32 mask ) noexcept { activeShadowView()._dynamicLayers = mask; }

    inline bool Light::shadowViewDirty() const noexcept { return activeShadowView()._viewDirty; }

    inline void Light::shadowViewDirty( const bool state ) noexcept { activeShadowView()._viewDirty = state; }

} //namespace Divide

#endif //DVD_LIGHT_COMPONENT_INL_
