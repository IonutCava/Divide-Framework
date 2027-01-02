// Copyright (c) 2026 DIVIDE-Studio

#ifndef _DECALS_FRAG_
#define _DECALS_FRAG_

// Opaque display shading shares projection and opacity between two evaluations, oldest decal first.
// The pre-pass writes normals and roughness. Forward shading reads them and folds the remaining channels.
// With SCENE_NORMALS_FORWARD_ONLY no screen-space pass reads the pre-pass normals, so the pre-pass skips decals
// and forward shading evaluates every channel once. PARALLAX_OFF compiles the relief march out.
// The decal normal blends over the receiver normal immediately. Every other channel folds into an affine pair
// (scale, bias), result = base * scale + bias, that initMaterialProperties applies after reading the material's own
// values and before deriving the BRDF inputs:
//   alpha blend: scale *= 1 - a, bias = bias * (1 - a) + d * a
//   multiply:    k = mix(1, d, a), scale *= k, bias *= k
//   add:         bias += d * a
// a = opacity * channel strength * angle fade * distance fade * lifetime fade.
// Shaders opt out with NO_DECALS; decals are also compiled out when the feature is disabled (MAX_DECALS_PER_CLUSTER 0).

#include "decalMath.cmn"

struct DecalResult
{
    vec3 _normalWV;
    DecalChannel3 _albedo;
    DecalChannel3 _emissive;
    DecalChannel1 _roughness;
    DecalChannel1 _metalness;
    DecalChannel1 _occlusion;
};

DecalResult DecalResultIdentity(in vec3 normalWV)
{
    DecalResult result;
    result._normalWV = normalWV;
    result._albedo = DecalChannel3Identity();
    result._emissive = DecalChannel3Identity();
    result._roughness = DecalChannel1Identity();
    result._metalness = DecalChannel1Identity();
    result._occlusion = DecalChannel1Identity();
    return result;
}

#if !defined(NO_DECALS) && MAX_DECALS_PER_CLUSTER > 0
#define HAS_DECALS
#endif //!NO_DECALS && MAX_DECALS_PER_CLUSTER > 0

#if defined( USE_SCENE_NORMALS ) && !defined( SCENE_NORMALS_FORWARD_ONLY )
#define DECAL_NORMALS_FROM_PRE_PASS
#endif

#if defined(HAS_DECALS)

#include "lightInput.cmn"
#include "decalInput.cmn"

DESCRIPTOR_SET_RESOURCE(PER_FRAME, DECAL_COLOUR_ARRAY) uniform sampler2DArray decalColourArray;
DESCRIPTOR_SET_RESOURCE(PER_FRAME, DECAL_NORMAL_ARRAY) uniform sampler2DArray decalNormalArray;
DESCRIPTOR_SET_RESOURCE(PER_FRAME, DECAL_SURFACE_ARRAY) uniform sampler2DArray decalSurfaceArray;

#if !defined( PARALLAX_OFF )
#include "decalParallax.frag"
#endif //!PARALLAX_OFF

#define DECAL_HAS_HEIGHT (1u << 24u)
#define DECAL_SELF_SHADOW (1u << 25u)
#define DECAL_PROJECTED_NORMAL (1u << 26u)
#define DECAL_NO_LAYER 255u
#define DECAL_CHANNEL_ALBEDO 0u
#define DECAL_CHANNEL_NORMAL 1u
#define DECAL_CHANNEL_ROUGHNESS 2u
#define DECAL_CHANNEL_METALNESS 3u
#define DECAL_CHANNEL_OCCLUSION 4u
#define DECAL_CHANNEL_EMISSIVE 5u
#define DECAL_CHANNEL_COUNT 6u

float DecalChannelStrength(in DecalDefinition definition, in uint channel)
{
    const uint word = channel < 4u ? definition._strengths.x : definition._strengths.y;
    return float((word >> (8u * (channel & 3u))) & 0xFFu) / 255.f;
}

uint DecalChannelBlendMode(in DecalDefinition definition, in uint channel)
{
    return (definition._blendModes >> (4u * channel)) & 0xFu;
}

// positionDx and positionDy are the fragment's world-position derivatives, taken in uniform control flow by the caller
DecalResult evaluateDecals(in NodeMaterialData materialData, in vec3 positionW, in vec3 normalWV, in vec3 positionDx, in vec3 positionDy)
{
    DecalResult result = DecalResultIdentity(normalWV);

    const uint receiverMask = dvd_DecalReceiverMask(materialData);
    if (receiverMask == 0u)
    {
        return result;
    }

    const uint cluster = GetClusterIndex(gl_FragCoord);
    const uvec4 grid = lightGrid[cluster];
    const uint count = DecalCount(grid);
    if (count == 0u)
    {
        return result;
    }

    const uint sliceStart = DecalSliceStart( cluster );
    const vec2 tileUV     = fract( ( gl_FragCoord.xy - dvd_ViewPort.xy ) / dvd_ClusterSizes );
    const uvec2 subtile   = uvec2( tileUV * float( DECAL_SUBTILES ) );
    uint candidates = globalLightIndexList[DecalColumns( sliceStart ) + subtile.x] &
                      globalLightIndexList[DecalRows( sliceStart ) + subtile.y];
    if ( candidates == 0u )
    {
        return result;
    }

    const uint nowMS = dvd_GameClockMS;
    const float cameraDistance = distance(positionW, dvd_CameraPosition);
    vec3 normalW = normalize( mat3( dvd_InverseViewMatrix ) * normalWV );
#if defined( PRE_PASS ) || defined( USE_SCENE_NORMALS )
    const vec3 toViewer        = dvd_ProjectionMatrix[2][3] == 0.f ? dvd_InverseViewMatrix[2].xyz
                                                                    : dvd_CameraPosition - positionW;
    const vec3 receiverNormalW = decalReceiverNormal( positionDx, positionDy, toViewer );
    if ( all( equal( receiverNormalW, vec3( 0.f ) ) ) )
    {
        return result;
    }
#else
    const vec3 receiverNormalW = normalW;
#endif
    bool normalChanged = false;

#if defined( DECAL_RELIEF_SHADOW ) && !defined( PARALLAX_OFF )
    const bool reliefShadow = dvd_ParallaxQuality > 0 && dvd_ParallaxSelfShadow && dvd_ReceivesShadows( materialData );
#endif
#if defined( DECAL_NORMALS_FROM_PRE_PASS )
    // Decals that only write normals still cast relief shadows, or cover those of older decals
#if defined( PARALLAX_OFF )
    const bool keepNormalOnly = false;
#elif defined( MATERIAL_DEBUG_VIEWS )
    const bool keepNormalOnly = dvd_ParallaxQuality > 0;
#elif defined( DECAL_RELIEF_SHADOW )
    const bool keepNormalOnly = reliefShadow;
#else
    const bool keepNormalOnly = false;
#endif
#endif

    // The slice is stored newest first; blending runs oldest first so newer decals land on top
    while ( candidates != 0u )
    {
        const uint entry = uint( findMSB( candidates ) );
        candidates ^= 1u << entry;
        const DecalRecord record = dvd_Decals[globalLightIndexList[sliceStart + entry]];
        if ((DecalProjectsOntoMask(record) & receiverMask) == 0u)
        {
            continue;
        }

        const vec4 row0 = record._worldToDecal[0];
        const vec4 row1 = record._worldToDecal[1];
        const vec4 row2 = record._worldToDecal[2];
        const vec3 local = DecalTransformPoint(row0, row1, row2, positionW);
        if (!DecalInsideBox(local))
        {
            continue;
        }

        const DecalDefinition definition = dvd_DecalDefinitions[DecalDefinitionIndex(record)];
        const float fade = record._tintOpacity.a *
                           DecalAngleFade(receiverNormalW, DecalAxis(row2), definition._fades.x, definition._fades.y) *
                           (definition._fades.w > 0.f ? DecalRangeFade(cameraDistance, definition._fades.z, definition._fades.w) : 1.f) *
                           DecalLifetimeFade(nowMS, DecalSpawnTimeMS(record), DecalLifetimeMS(record), DecalFadeOutMS(record));
        if (fade <= 0.f)
        {
            continue;
        }

        vec2 uv = DecalSubRectUV(DecalBoxUV(local), record._uvScaleOffset);
        const vec2 dUVdx = DecalUVGradient(row0, row1, row2, positionDx, record._uvScaleOffset);
        const vec2 dUVdy = DecalUVGradient(row0, row1, row2, positionDy, record._uvScaleOffset);

        const uint colourLayer = definition._layers & 0xFFu;
        const uint normalLayer = (definition._layers >> 8u) & 0xFFu;
        const uint surfaceLayer = (definition._layers >> 16u) & 0xFFu;

#if defined( PRE_PASS )
        // A projected sheet bends the normal without a normal texture
        if ( normalLayer == DECAL_NO_LAYER && ( definition._layers & DECAL_PROJECTED_NORMAL ) == 0u )
        {
            continue;
        }
#elif defined( DECAL_NORMALS_FROM_PRE_PASS )
        const bool writesNormal = normalLayer != DECAL_NO_LAYER || ( definition._layers & DECAL_PROJECTED_NORMAL ) != 0u;
        if ( colourLayer == DECAL_NO_LAYER && surfaceLayer == DECAL_NO_LAYER && !( keepNormalOnly && writesNormal ) )
        {
            continue;
        }
#endif

#if !defined( PARALLAX_OFF )
#if defined( MATERIAL_DEBUG_VIEWS )
        const int previousRays = g_decalRays;
#endif
        ParallaxHit hit = ParallaxHit( uv, 0.f, false );
        if (dvd_ParallaxQuality > 0 && normalLayer != DECAL_NO_LAYER && (definition._layers & DECAL_HAS_HEIGHT) != 0u)
        {
            const vec3 toEye = dvd_ProjectionMatrix[2][3] == 0.f ? dvd_InverseViewMatrix[2].xyz * cameraDistance
                                                                  : dvd_CameraPosition - positionW;
            hit = decalParallaxHit( uv,                             //uv
                                    dUVdx,                          //dx
                                    dUVdy,                          //dy
                                    record._uvScaleOffset,          //cell
                                    definition._parallax,           //settings
                                    positionDx,                     //px
                                    positionDy,                     //py
                                    toEye,                          //toEye
                                    cameraDistance,                 //distanceToEye
                                    normalLayer,                    //layer
                                    colourLayer != DECAL_NO_LAYER,  //hasColour
                                    surfaceLayer != DECAL_NO_LAYER, //hasSurface
                                    dvd_ParallaxQuality );          //quality
            if (hit._clipped)
            {
                continue;
            }
            uv = hit._uv;
        }
#endif //!PARALLAX_OFF

        vec4 colour = vec4(1.f);
        if (colourLayer != DECAL_NO_LAYER)
        {
            colour = textureGrad(decalColourArray, vec3(uv, float(colourLayer)), dUVdx, dUVdy);
        }
        const float opacity = fade * colour.a;
        if (opacity <= 0.f)
        {
            continue;
        }
#if defined( MATERIAL_DEBUG_VIEWS ) && !defined( PARALLAX_OFF )
        if ( g_decalRays != previousRays )
        {
            g_visibleDecal = int( globalLightIndexList[sliceStart + entry] );
            recordReliefHit( hit._t );
        }
#endif

#if defined( DECAL_RELIEF_SHADOW ) && !defined( PARALLAX_OFF )
        if ( reliefShadow && ( normalLayer != DECAL_NO_LAYER || ( definition._layers & DECAL_PROJECTED_NORMAL ) != 0u ) )
        {
            vec2 visibility = vec2( 1.f );
            if ( hit._t > 0.f && ( definition._layers & DECAL_SELF_SHADOW ) != 0u )
            {
                visibility = decalLightVisibility( hit, record._uvScaleOffset.xy, positionDx, positionDy, receiverNormalW );
            }
            // Height owns its own coverage. A flat overlay only replaces the
            // underlying relief where it also replaces the receiver normal.
            const float coverage = ( definition._layers & DECAL_HAS_HEIGHT ) != 0u
                                 ? opacity
                                 : opacity * DecalChannelStrength( definition, DECAL_CHANNEL_NORMAL );
            g_decalVisibility = mix( g_decalVisibility, visibility, coverage );
        }
#endif
#if !defined( PRE_PASS )
        const vec3 albedo = colour.rgb * record._tintOpacity.rgb;
        if (colourLayer != DECAL_NO_LAYER)
        {
            result._albedo = DecalFold3(result._albedo, albedo, opacity * DecalChannelStrength(definition, DECAL_CHANNEL_ALBEDO),
                                        DecalChannelBlendMode(definition, DECAL_CHANNEL_ALBEDO));
        }

#endif
#if !defined( DECAL_NORMALS_FROM_PRE_PASS )
        const float normalWeight = opacity * DecalChannelStrength(definition, DECAL_CHANNEL_NORMAL);
        vec3 tangentNormal = vec3(0.f, 0.f, 1.f);
        if (normalLayer != DECAL_NO_LAYER)
        {
            const vec4 normalTexel = textureGrad(decalNormalArray, vec3(uv, float(normalLayer)), dUVdx, dUVdy);
            const vec2 normalXY = normalTexel.rg * 2.f - 1.f;
            tangentNormal = vec3(normalXY, sqrt(Saturate(1.f - dot(normalXY, normalXY))));
            result._roughness = DecalFold1(result._roughness, normalTexel.b, opacity * DecalChannelStrength(definition, DECAL_CHANNEL_ROUGHNESS),
                                           DecalChannelBlendMode(definition, DECAL_CHANNEL_ROUGHNESS));
        }
        if (normalWeight > 0.f)
        {
            // A projected sheet flattens the receiver even without a normal texture
            if ((definition._layers & DECAL_PROJECTED_NORMAL) != 0u)
            {
                normalW = DecalProjectedNormal(receiverNormalW, normalW, DecalAxis(row0), DecalAxis(row1), DecalAxis(row2), tangentNormal, normalWeight);
                normalChanged = true;
            }
            else if (normalLayer != DECAL_NO_LAYER)
            {
                const DecalTangentFrame frame = DecalBuildTangentFrame(normalW, DecalAxis(row0), DecalAxis(row1));
                normalW = DecalBlendNormal(frame, tangentNormal, normalWeight);
                normalChanged = true;
            }
        }

#endif
#if !defined( PRE_PASS )
        if (surfaceLayer != DECAL_NO_LAYER)
        {
            const vec4 surface = textureGrad(decalSurfaceArray, vec3(uv, float(surfaceLayer)), dUVdx, dUVdy);
            result._occlusion = DecalFold1(result._occlusion, surface.r, opacity * DecalChannelStrength(definition, DECAL_CHANNEL_OCCLUSION),
                                           DecalChannelBlendMode(definition, DECAL_CHANNEL_OCCLUSION));
            result._metalness = DecalFold1(result._metalness, surface.g, opacity * DecalChannelStrength(definition, DECAL_CHANNEL_METALNESS),
                                           DecalChannelBlendMode(definition, DECAL_CHANNEL_METALNESS));
            result._emissive = DecalFold3(result._emissive, albedo * surface.b, opacity * DecalChannelStrength(definition, DECAL_CHANNEL_EMISSIVE),
                                          DecalChannelBlendMode(definition, DECAL_CHANNEL_EMISSIVE));
        }
#endif
    }

    if (normalChanged)
    {
        result._normalWV = normalize(mat3(dvd_ViewMatrix) * normalW);
    }
    return result;
}

#else //HAS_DECALS

DecalResult evaluateDecals(in NodeMaterialData materialData, in vec3 positionW, in vec3 normalWV, in vec3 positionDx, in vec3 positionDy)
{
    return DecalResultIdentity(normalWV);
}

#endif //HAS_DECALS

#endif //_DECALS_FRAG_
