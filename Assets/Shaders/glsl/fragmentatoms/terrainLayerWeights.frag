// Copyright (c) 2026 DIVIDE-Studio

#ifndef _TERRAIN_LAYER_WEIGHTS_FRAG_
#define _TERRAIN_LAYER_WEIGHTS_FRAG_

#include "groundCover.cmn"

#if defined( HAS_GROUND_COVER )
#define TERRAIN_LAYER_GROUPS ( MAX_TEXTURE_LAYERS + 1 )
#define TERRAIN_LAYERS ( MAX_TEXTURE_LAYERS * 4 + 1 )
#else //HAS_GROUND_COVER
#define TERRAIN_LAYER_GROUPS MAX_TEXTURE_LAYERS
#define TERRAIN_LAYERS ( MAX_TEXTURE_LAYERS * 4 )
#endif //HAS_GROUND_COVER

// Keep the painted coverage fixed throughout the march, even when the detail UV crosses a splat boundary.
vec4 g_terrainWeights[TERRAIN_LAYER_GROUPS];

void readTerrainWeights( vec2 splatUV )
{
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        g_terrainWeights[i] = texture( texOpacityMap, vec3( splatUV, i ) ) * TerrainChannelMask( i );
    }
#if defined( HAS_GROUND_COVER )
    const float cover = groundCover( VAR._vertexW.xyz );
    float covered = 0.f;
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        const vec4 given = g_terrainWeights[i] * TerrainCoverShare( i ) * cover;
        g_terrainWeights[i] -= given;
        covered += dot( given, vec4( 1.f ) );
    }
    g_terrainWeights[MAX_TEXTURE_LAYERS] = vec4( covered, 0.f, 0.f, 0.f );
#endif //HAS_GROUND_COVER
}

#endif //_TERRAIN_LAYER_WEIGHTS_FRAG_
