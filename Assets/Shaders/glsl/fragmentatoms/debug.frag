// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _DEBUG_FRAG_
#define _DEBUG_FRAG_

#include "lightingCalc.frag"
#include "turboColormap.frag"
#include "utility.frag"

// Blending and alpha-to-coverage need the real alpha, so tone mapping still applies to those debug colours
#if defined(OIT_PASS) || defined(TRANSPARENCY_PASS) || defined(ALPHA_TO_COVERAGE)
#define DebugColourAlpha(ALPHA) (ALPHA)
#else //OIT_PASS || TRANSPARENCY_PASS || ALPHA_TO_COVERAGE
// The scattering view replaces the whole picture later, so its pixels stay normal
#define DebugColourAlpha(ALPHA) (dvd_MaterialDebugFlag == DEBUG_VOLUMETRIC_SCATTERING ? (ALPHA) : DEBUG_PIXEL_ALPHA)
#endif //OIT_PASS || TRANSPARENCY_PASS || ALPHA_TO_COVERAGE

// The scene-wide view wins over the material's own
int getDebugView(in NodeMaterialData materialData)
{
    return dvd_MaterialDebugFlag != DEBUG_NONE ? dvd_MaterialDebugFlag : dvd_MaterialDebugView(materialData);
}

bool getDebugColour(in PBRMaterial material, in NodeMaterialData materialData, in vec2 uv, in vec3 normalWV,
                    in vec4 positionDx, in vec4 positionDy, in IBLGradients gradients, out vec3 debugColour) {

    const vec3 viewVec = computeViewDirectionWV();

    debugColour = vec3(0.f);

    bool returnFlag = true;
    switch (getDebugView(materialData)) {
        case DEBUG_NONE:
        case DEBUG_SSR:
        case DEBUG_VELOCITY:
        case DEBUG_SSR_BLEND:
        case DEBUG_DEPTH: {
            returnFlag = false;
        } break;
        case DEBUG_ALBEDO:
        {
            debugColour = material._diffuseColour;
        } break;
        case DEBUG_LIGHTING:
        {
            PBRMaterial materialCopy = material;
            materialCopy._diffuseColour = vec3(1.f);
            materialCopy._emissive = vec3(0.f);
            debugColour = getFlatAmbient( getGroundLight( VAR._vertexW.xyz ) ) * materialCopy._diffuseColour * materialCopy._occlusion;
#if defined(ENABLE_VERTEX_OCCLUSION)
            // The ambient term is indirect light, so it takes the same factor getIndirectOcclusion() applies.
            debugColour *= VAR._vertexOcclusion;
#endif //ENABLE_VERTEX_OCCLUSION
            debugColour = getLightContribution(materialCopy, normalWV, viewVec, dvd_ReceivesShadows(materialData), positionDx, positionDy, debugColour);
        } break;
        case DEBUG_SPECULAR:
        {
            debugColour = material._specular.rgb;
        } break;
        case DEBUG_KS:
        {
            const vec3 H = normalize(normalWV + viewVec);
            const vec3 kS = computeFresnelSchlickRoughness(H, viewVec, material._F0, material._F90, material._roughness);
            debugColour = kS;
        } break;
        case DEBUG_IBL:
        {
            const float NdotV = max(dot(normalWV, viewVec), 0.f);
            vec3 iblRadiance = vec3(0.f);
    #if defined(SKY_LIGHT_SHARE) || (!defined(NO_ENV_MAPPING) && !defined(NO_IBL))
            PBRMaterial materialCopy = material;
            materialCopy._diffuseColour = vec3(1.f - material._metallic);
            iblRadiance = ApplyIBL(materialCopy, viewVec, normalWV, NdotV, VAR._vertexW.xyz, dvd_ProbeIndex(materialData), positionDx, positionDy, gradients);
    #endif
            debugColour = iblRadiance;
        } break;
        case DEBUG_SSAO: {
            #if !defined(NO_SSAO)
                debugColour = vec3(SampleScreenTexture(texSSAO).r);
            #else //!NO_SSAO
                debugColour = vec3(1.f);
            #endif //!NO_SSAO
        } break;
        case DEBUG_UV: {
            debugColour = vec3(fract(uv), 0.f);
        } break;
        case DEBUG_EMISSIVE: {
            debugColour = material._emissive;
        } break;
        case DEBUG_ROUGHNESS: {
            debugColour = vec3(material._roughness);
        } break;
        case DEBUG_METALNESS: {
            debugColour = vec3(material._metallic);
        } break;
        case DEBUG_NORMALS:
        {
            const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
            debugColour = abs(normalW);
        } break;
        case DEBUG_TANGENTS: {
            debugColour = normalize(mat3(dvd_InverseViewMatrix) * getTBNWV()[0]);
        } break;
        case DEBUG_BITANGENTS: {
            debugColour = normalize(mat3(dvd_InverseViewMatrix) * getTBNWV()[1]);
        } break;
        case DEBUG_SHADOW_MAPS:
        {
            debugColour = dvd_ReceivesShadows(materialData) ? vec3(getShadowMultiplier(normalWV, positionDx, positionDy)) : vec3(1.f);
        } break;
        case DEBUG_CSM_SPLITS:
        {
            #if defined(DISABLE_SHADOW_MAPPING)
                debugColour =  vec3(0.f);
            #else //DISABLE_SHADOW_MAPPING
                vec3 colour = vec3(0.f);

                const uint dirLightCount = dvd_LightData.x;
                for (int lightIdx = 0; lightIdx < dirLightCount; ++lightIdx)
                {
                    const Light light = dvd_LightSource[lightIdx];
                    const int shadowIndex = dvd_LightSource[lightIdx]._options.y;
                    if (shadowIndex > -1)
                    {
                        switch (getCSMSlice(dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightPosition))
                        {
                            case  0: colour.r += 0.15f; break;
                            case  1: colour.g += 0.25f; break;
                            case  2: colour.b += 0.40f; break;
                            case  3: colour += 1 * vec3(0.15f, 0.25f, 0.40f); break;
                            case  4: colour += 2 * vec3(0.15f, 0.25f, 0.40f); break;
                            case  5: colour += 3 * vec3(0.15f, 0.25f, 0.40f); break;
                        };
                        break;
                    }
                }

                debugColour = colour;
            #endif //DISABLE_SHADOW_MAPPING
        } break;
        case DEBUG_LIGHT_HEATMAP:
        {
            LightGrid cluster = lightGrid[GetClusterIndex( gl_FragCoord )];
            uint lights = cluster._countPoint + cluster._countSpot;

            // show possible clipping
            if (lights == 0) {
                --lights;
            }
            else if (lights == MAX_LIGHTS_PER_CLUSTER) {
                ++lights;
            }

            debugColour = turboColormap(float(lights) / MAX_LIGHTS_PER_CLUSTER);
        } break;
        case DEBUG_PARALLAX_HEIGHT: debugColour = vec3( g_visibleRelief.x ); break;
        case DEBUG_PARALLAX_DEPTH: debugColour = vec3( clamp( g_visibleRelief.y, 0.f, 1.f ) ); break;
        case DEBUG_PARALLAX_SOURCES: debugColour = ToLinearAccurate( reliefSources( int( MATERIAL_IDX ) ) ); break;
        case DEBUG_PARALLAX_METRICS: debugColour = ToLinearAccurate( reliefMetrics() ); break;
        case DEBUG_PARALLAX_STEPS:
        {
            if ( g_visibleRelief.z > 0.f )
            {
                debugColour = turboColormap( g_visibleRelief.z / 32.f );
            }
        } break;
        case DEBUG_PARALLAX_OVERDRAW:
        {
            if ( g_decalRays > 0 )
            {
                debugColour = turboColormap( min( float( g_decalSteps ) / 64.f, 1.f ) );
            }
        } break;
        case DEBUG_PARALLAX_SHADOW:
        {
            getLightContribution( material, normalWV, viewVec, dvd_ReceivesShadows( materialData ), positionDx, positionDy, vec3( 0.f ) );
            debugColour = vec3( g_reliefVisibility );
        } break;
        case DEBUG_DECAL_HEATMAP:
        {
            const LightGrid cluster = lightGrid[GetClusterIndex( gl_FragCoord )];
            // Clusters whose slice overflowed show white; empty clusters keep the scene's albedo, darkened
            if ( DecalOverflowed( cluster ) )
            {
                debugColour = vec3( 1.f );
            }
            else if ( DecalCount( cluster ) == 0u )
            {
                debugColour = material._diffuseColour * 0.25f;
            }
            else
            {
                debugColour = turboColormap( float( DecalCount( cluster ) ) / max( float( MAX_DECALS_PER_CLUSTER ), 1.f ) );
            }
        } break;
        case DEBUG_DEPTH_CLUSTERS:
        {
            const vec3 colors[8] = vec3[](
                vec3( 0, 0, 0 ), vec3( 0, 0, 1 ), vec3( 0, 1, 0 ), vec3( 0, 1, 1 ),
                vec3( 1, 0, 0 ), vec3( 1, 0, 1 ), vec3( 1, 1, 0 ), vec3( 1, 1, 1 )
            );
            debugColour = colors[uint(mod( GetClusterZIndex( gl_FragCoord.z ), 8 ))];
        } break;
        case DEBUG_DEPTH_CLUSTER_AABBS :
        {
            const uint clusterIdx = GetClusterIndex(gl_FragCoord);
            debugColour = turboColormap( float( clusterIdx ) / (CLUSTERS_X * CLUSTERS_Y * CLUSTERS_Z) );
        }break;
        case DEBUG_REFRACTIONS:
        case DEBUG_REFLECTIONS: {
            debugColour = ApplySSR(material._roughness, vec3(0.f));
        } break;
        case DEBUG_MATERIAL_IDS: {
            debugColour = turboColormap(float(MATERIAL_IDX + 1) / dvd_Materials.length());
        } break;
        case DEBUG_SHADING_MODE: {
            debugColour = turboColormap(float(dvd_ShadingMode(materialData) + 1) / SHADING_COUNT); break;
        } break;
        case DEBUG_WORLD_AO:
        {
    #if defined(SKY_LIGHT_SHARE)
            debugColour = vec3( worldAOSkyVisibility( VAR._vertexW.xyz, WORLD_AO_DEPTH_BIAS ) );
    #else //SKY_LIGHT_SHARE
            debugColour = vec3( getWorldAO( positionDx, positionDy ) );
    #endif //SKY_LIGHT_SHARE
        } break;
        case DEBUG_SHADOW_PENUMBRA:
        {
            float penumbraFraction = 0.f;
            for (int lightIdx = 0; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx)
            {
                const int shadowIndex = dvd_LightSource[lightIdx]._options.y;
                if (shadowIndex > -1)
                {
                    const vec3 lightVec = normalize(-dvd_LightSource[lightIdx]._directionWV.xyz);
                    directionalShadowVisibility(shadowIndex, TanAcosNdL(GetNdotL(normalWV, lightVec)), normalWV, positionDx, positionDy, penumbraFraction);
                    break;
                }
            }
            debugColour = turboColormap(penumbraFraction);
        } break;
        case DEBUG_LOD_LEVELS:
        {
            // LoD 0 green, 1 yellow, 2 orange, 3 red, shaded by albedo luminance so shapes stay readable.
            // Diffuse plus F0 approximates the albedo, including metals, whose diffuse colour is black.
            const vec3 lodColours[4] = vec3[](vec3(0.1f, 0.85f, 0.1f), vec3(0.95f, 0.9f, 0.1f), vec3(1.f, 0.5f, 0.f), vec3(0.95f, 0.1f, 0.1f));
            const vec3 albedoApprox = min(material._diffuseColour + material._F0, vec3(1.f));
            const float shade = 0.35f + 0.65f * dot(albedoApprox, vec3(0.2126f, 0.7152f, 0.0722f));
            debugColour = lodColours[min(VAR._LoDLevel, 3u)] * shade;
        } break;
    }

    return returnFlag;
}

#endif //_DEBUG_FRAG_
