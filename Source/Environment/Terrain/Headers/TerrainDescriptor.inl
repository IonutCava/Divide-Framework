
/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_TERRAIN_DESCRIPTOR_INL_
#define DVD_TERRAIN_DESCRIPTOR_INL_

namespace Divide
{
    template<>
    inline size_t GetHash( const TerrainDescriptor& descriptor ) noexcept
    {
        size_t hash = 1337;

        for ( const auto& it : descriptor._variables )
        {
            Util::Hash_combine( hash, it.first, it.second );
        }

        for ( hashMap<U64, F32>::value_type it : descriptor._variablesf )
        {
            Util::Hash_combine( hash, it.first, it.second );
        }

        Util::Hash_combine( hash,
                            descriptor._groundVariation._patchSize,
                            descriptor._groundVariation._dryness,
                            descriptor._groundVariation._brightness );
        for ( const GroundVariationSettings::LayerShares* layers : { &descriptor._groundVariation._layerDryness, &descriptor._groundVariation._layerBrightness } )
        {
            for ( const float4& shares : *layers )
            {
                Util::Hash_combine( hash, shares.x, shares.y, shares.z, shares.w );
            }
        }

        for ( const GroundMaterialColour& colour : descriptor._materialColours )
        {
            Util::Hash_combine( hash, colour._material, colour._average.r, colour._average.g, colour._average.b );
        }

        const TerrainCoverLayer& cover = descriptor._coverLayer;
        if ( !cover._material.empty() )
        {
            Util::Hash_combine( hash,
                                cover._material,
                                cover._tileFactors.s,
                                cover._tileFactors.t,
                                cover._openness.x,
                                cover._openness.y,
                                cover._variation.x,
                                cover._variation.y,
                                cover._relief._depth,
                                cover._relief._bottom,
                                cover._relief._top );
            for ( const float4& shares : cover._layerShares )
            {
                Util::Hash_combine( hash, shares.x, shares.y, shares.z, shares.w );
            }
        }

        for ( const GrassMapEntry& grassMap : descriptor._grassMaps )
        {
            Util::Hash_combine( hash, grassMap._file, grassMap._channelMask );
        }

        for ( const GrassClutterEntry& clutter : descriptor._grassClutter )
        {
            Util::Hash_combine( hash,
                                clutter._albedo,
                                clutter._normal,
                                clutter._orm,
                                clutter._share,
                                clutter._scale,
                                clutter._bend,
                                clutter._heightScale,
                                clutter._patchSize,
                                clutter._liesFlat,
                                clutter._sheen._strength,
                                clutter._sheen._roughness,
                                clutter._sheen._tint );
        }

        for ( const GrassLayerSheen& sheen : descriptor._grassSheen )
        {
            Util::Hash_combine( hash, sheen._strength, sheen._roughness, sheen._tint );
        }

        Util::Hash_combine( hash,
                            descriptor._active,
                            descriptor._layerLookup,
                            descriptor._textureLayers,
                            descriptor._altitudeRange.x,
                            descriptor._altitudeRange.y,
                            descriptor._dimensions.x,
                            descriptor._dimensions.y,
                            descriptor._startWidth,
                            descriptor._revision,
                            descriptor._hasVegetation
                           );
        HashVegetationWind( hash, descriptor._grassWind, descriptor._treeWind );
        for ( const TreeSurfaceSettings& surface : descriptor._treeSurfaces )
        {
            Util::Hash_combine( hash, surface._groundHeight, surface._moss );
        }
        Util::Hash_combine( hash, descriptor._treeMoss._colourMap, descriptor._treeMoss._surfaceMap, descriptor._treeMoss._tileSize );
        // Terrains without placement rules keep the hash they had before rules existed
        if ( descriptor._vegetationPlacement._enabled )
        {
            Util::Hash_combine( hash, HashGrassPlacementRules( descriptor._vegetationPlacement, 0u ), HashTreePlacementRules( descriptor._vegetationPlacement, 0u ) );
        }

        const auto hashDecals = [&hash]( const vector<GroundDecalStyle>& styles )
        {
            for ( const GroundDecalStyle& style : styles )
            {
                Util::Hash_combine( hash,
                                    _ID( style._definition.c_str() ),
                                    style._size._min,
                                    style._size._max,
                                    style._offset._min,
                                    style._offset._max,
                                    style._brightness._min,
                                    style._brightness._max,
                                    style._aspect,
                                    style._depth,
                                    style._share,
                                    style._spacing,
                                    style._alongEdge );
            }
        };
        for ( const GroundDecalPlants& plants : descriptor._groundDecals._plants )
        {
            Util::Hash_combine( hash, plants._meshMask );
            hashDecals( plants._styles );
        }
        for ( const GroundDecalEdge& edge : descriptor._groundDecals._edges )
        {
            Util::Hash_combine( hash, edge._file, edge._threshold, edge._channelMask );
            hashDecals( edge._styles );
        }

        for ( U8 i = 0; i < descriptor._ringCount; ++i )
        {
            Util::Hash_combine( hash, descriptor._ringTileCount[i] );
        }

        return hash;
    }
} //namespace Divide

#endif //DVD_TERRAIN_DESCRIPTOR_INL_
