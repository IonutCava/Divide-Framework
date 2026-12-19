-- Vertex

// Copyright (c) 2026 DIVIDE-Studio

#define COMPUTE_TBN
#include "vbInputData.vert"
#include "lightingDefaults.vert"

layout(location = ATTRIB_FREE_START + 0) out flat int _underwater;
layout(location = ATTRIB_FREE_START + 1) out vec4 _vertexWVP;
layout(location = ATTRIB_FREE_START + 2) out flat vec2 _windUV;

void main(void)
{
    const NodeTransformData data = fetchInputData();
    _vertexWVP = computeData(data);
    setClipPlanes();
    computeLightVectors(data);

    // The wind in the plane's texture space, where U runs along local +X and V along local -Z (WaterPlane::updateGeometry), scaled by the wind speed
    const vec4 inverseRotation = QuaternionInverse(data._transform._rotation);
    const vec3 windW = vec3(dvd_windDetails.x, 0.f, dvd_windDetails.z);
    const vec3 windLocal = QuaternionRotate(inverseRotation, windW);
    const vec2 windUV = vec2(windLocal.x, -windLocal.z);
    const float windLength = length(windUV);
    _windUV = windLength > M_EPSILON ? windUV * (dvd_windDetails.w / windLength) : vec2(0.f);

    _underwater = dvd_CameraPosition.y < VAR._vertexW.y ? 1 : 0;
    gl_Position = _vertexWVP;
}

-- Fragment

layout(location = ATTRIB_FREE_START + 0) in flat int _underwater;
layout(location = ATTRIB_FREE_START + 1) in vec4 _vertexWVP;
layout(location = ATTRIB_FREE_START + 2) in flat vec2 _windUV;

#define NO_OMR_TEX
#define NO_ENV_MAPPING
#define NO_SSAO

#if defined(PRE_PASS)
#include "prePass.frag"
#else //PRE_PASS
#include "BRDF.frag"
#include "output.frag"
#endif //PRE_PASS

#include "bumpMapping.frag"
#include "waterComposite.cmn"

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS) && !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFRACTOR)
#define WATER_FOAM_ENABLED

// Integer hash: stays exact at large world coordinates, unlike fract(sin()) hashes
float waterFoamHash(in ivec2 cell)
{
    const uvec2 v = uvec2(cell) * uvec2(1597334673u, 3812015801u);
    const uint n = (v.x ^ v.y) * 1597334673u;
    return float(n >> 8u) * (1.f / 16777216.f);
}

float waterFoamValueNoise(in vec2 p)
{
    const ivec2 cell = ivec2(floor(p));
    const vec2 f = fract(p);
    const vec2 u = f * f * (3.f - 2.f * f);
    return mix(mix(waterFoamHash(cell), waterFoamHash(cell + ivec2(1, 0)), u.x),
               mix(waterFoamHash(cell + ivec2(0, 1)), waterFoamHash(cell + ivec2(1, 1)), u.x), u.y);
}

// Two octaves in [0, 1], with features about 0.4 m across, drift downwind at different speeds and break the foam band into patches
float waterFoamNoise(in vec2 positionWXZ)
{
    const vec2 wind = dvd_windDetails.xz;
    const float windLength = length(wind);
    const vec2 drift = (windLength > M_EPSILON ? wind * (dvd_windDetails.w / windLength) : vec2(0.f)) * MSToSeconds(dvd_GameTimeMS);
    const vec2 p = positionWXZ * 2.5f;
    return 0.65f * waterFoamValueNoise(p - 0.13f * drift) +
           0.35f * waterFoamValueNoise(p * 2.3f - 0.14f * drift);
}

// The planar targets arrive already lit, but the foam is a rough white surface on the water: light it like the rest of the scene.
// Water skips environment mapping, so the foam reads its diffuse indirect light from the probes itself, the way ApplyIBL does.
vec3 waterFoamRadiance(in NodeMaterialData data, in vec3 normalWV, in vec3 viewWV, in vec4 positionDx, in vec4 positionDy)
{
    PBRMaterial material;
    material._specular = vec4(0.f);
    material._diffuseColour = vec3(WATER_FOAM_ALBEDO);
    material._F0 = vec3(0.04f);
    material._emissive = vec3(0.f);
    material._occlusion = 1.f;
    material._metallic = 0.f;
    material._roughness = 1.f;

    const uint probeID = dvd_ProbeIndex(data);
    vec3 irradiance = dvd_AmbientColour.rgb;
    if (probeID != SKY_LIGHT_LAYER_IDX || getWorldAO(positionDx, positionDy) >= 1.f)
    {
        const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
        irradiance = textureLod(texEnvIrradiance, vec4(normalW, float(probeID)), 0.f).rgb;
    }

    const vec3 indirect = irradiance * material._diffuseColour;
    return min(getLightContribution(material, normalWV, viewWV, dvd_ReceivesShadows(data), positionDx, positionDy, indirect), vec3(MAX_LIT_RADIANCE));
}
#endif //WATER_FOAM_ENABLED

void main()
{
#if !defined(PRE_PASS)
    const vec4 positionDx = dFdx(VAR._vertexW);
    const vec4 positionDy = dFdy(VAR._vertexW);
#endif
#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS) && !defined(OIT_PASS) && !defined(TRANSPARENCY_PASS)
    const vec3 normalWV = normalize(unpackNormal(sampleTexSceneNormals().rg));
#else
    // Two normal map layers cross at right angles while both drift downwind. Sampling ahead of a point moves the pattern back, hence the minus.
    const vec2 drift = _windUV * (MSToSeconds(dvd_GameTimeMS) * 0.05f);
    const vec2 across = vec2(-drift.y, drift.x);
    const vec2 uvNormal0 = (VAR._texCoord * _noiseTile) - (drift + across);
    const vec2 uvNormal1 = (VAR._texCoord * _noiseTile) - (drift - across);

    const vec3 normal0 = getNormalMap(texNormalMap, vec3(uvNormal0, 0));
    const vec3 normal1 = getNormalMap(texNormalMap, vec3(uvNormal1, 0));

    vec3 normal = normalPartialDerivativesBlend(normal0, normal1);
    const vec3 normalWV = normalize(getTBNWV() * normal);
#endif

    NodeMaterialData data = dvd_Materials[MATERIAL_IDX];

#if !defined(PRE_PASS)
    const vec3 viewWV = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewWV), 0.f);
    const IBLGradients gradients = IBL_GRADIENTS(vec3(0.f), vec2(0.f));
#if defined(MAIN_DISPLAY_PASS)
#if defined(OIT_PASS) || defined(TRANSPARENCY_PASS)
    const float waterRoughness = getRoughness(data, VAR._texCoord, 0.f, vertexNormalDerivativesSq());
#else
    const float waterRoughness = sampleTexSceneNormals().b;
#endif
#endif
    const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
    const vec3 incident = normalize(dvd_CameraPosition - VAR._vertexW.xyz);

    const vec2 waterUV = clamp(0.5f * Homogenize(_vertexWVP).xy + 0.5f, vec2(0.001f), vec2(0.999f));
#if !defined(SKIP_REFLECT_REFRACT) && (defined(USE_PLANAR_REFLECTOR) || defined(USE_PLANAR_REFRACTOR))
    const vec2 waveOffset = WATER_WAVE_OFFSET(normalWV.xy, normalize(VAR._normalWV).xy, _noiseFactor);
    const vec2 distortedUV = clamp(waterUV + waveOffset, vec2(0.001f), vec2(0.999f));
#endif
#if !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFLECTOR)
    const vec2 reflectionUVDx = dFdx(distortedUV);
    const vec2 reflectionUVDy = dFdy(distortedUV);
#endif
#if !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFRACTOR)
    const vec3 refractColour = texture(texRefract, distortedUV).rgb;
#else
    const vec3 refractColour = vec3(0.f);
#endif
    const vec3 refractionColour = overlayVec( refractColour, _refractionTint);

#if defined(MATERIAL_DEBUG_VIEWS)
    switch ( MATERIAL_DEBUG_VIEWS )
    {
        case DEBUG_REFRACTIONS:
            writeScreenColour(vec4(refractionColour, 1.f), vec3( 0.f ), normalWV );
            return;
        case DEBUG_REFLECTIONS:
#if !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFLECTOR)
            writeScreenColour(textureGrad(texReflect, distortedUV, reflectionUVDx, reflectionUVDy), vec3( 0.f ), normalWV );
#else
            writeScreenColour(vec4(0.f, 0.f, 0.f, 1.f), vec3( 0.f ), normalWV );
#endif
            return;
    }
#endif //MATERIAL_DEBUG_VIEWS

    vec3 surfaceColour = dvd_BaseColour(data).rgb;
#if !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFRACTOR)
    surfaceColour = refractionColour;
#if defined(USE_PLANAR_REFLECTOR)
    if (_underwater == 0)
    {
        vec3 reflectionColour = textureGrad(texReflect, distortedUV, reflectionUVDx, reflectionUVDy).rgb;
#if defined(MAIN_DISPLAY_PASS)
        reflectionColour = ApplySSR(waterRoughness, reflectionColour);
#endif
        const float cosine = Saturate(dot(incident, normalW));
        const float fresnel = WATER_FRESNEL(cosine);
        surfaceColour = WATER_COMPOSITE(refractionColour, reflectionColour, fresnel);
    }
#endif
#elif !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFLECTOR)
    if (_underwater == 1)
    {
        const vec4 baseColour = dvd_BaseColour(data);
        const PBRMaterial material = initMaterialProperties(data, baseColour.rgb, VAR._texCoord, normalWV, NdotV, vertexNormalDerivativesSq());
        writeScreenColour(getPixelColour(baseColour, data, normalWV, material, viewWV, gradients, positionDx, positionDy), vec3(0.f), normalWV);
        return;
    }
    surfaceColour = textureGrad(texReflect, distortedUV, reflectionUVDx, reflectionUVDy).rgb;
#if defined(MAIN_DISPLAY_PASS)
    surfaceColour = ApplySSR(waterRoughness, surfaceColour);
#endif
#else
    const vec4 baseColour = dvd_BaseColour(data);
    const PBRMaterial material = initMaterialProperties(data, baseColour.rgb, VAR._texCoord, normalWV, NdotV, vertexNormalDerivativesSq());
    writeScreenColour(getPixelColour(baseColour, data, normalWV, material, viewWV, gradients, positionDx, positionDy), vec3(0.f), normalWV);
    return;
#endif

    float foam = 0.f;
#if defined(WATER_FOAM_ENABLED)
    if (_underwater == 0 && _foamIntensity > 0.f)
    {
        // The refraction pass stores the foam edge in its alpha channel. Reading it undistorted keeps the line still under the waves.
        const float foamEdge = textureLod(texRefract, waterUV, 0.f).a;
        if (foamEdge > 0.f)
        {
            foam = WATER_FOAM(foamEdge, waterFoamNoise(VAR._vertexW.xz), _foamIntensity);
        }
        if (foam > 0.f)
        {
            surfaceColour = mix(surfaceColour, waterFoamRadiance(data, normalize(VAR._normalWV), viewWV, positionDx, positionDy), foam);
        }
    }
#endif //WATER_FOAM_ENABLED

#if defined(MAIN_DISPLAY_PASS)
#if defined(MATERIAL_DEBUG_VIEWS)
    if ( MATERIAL_DEBUG_VIEWS != DEBUG_NONE )
    {
        const PBRMaterial material = initMaterialProperties( data,                          //matData
                                                             surfaceColour,                 //albedo
                                                             VAR._texCoord,                 //uv
                                                             normalWV,                      //N
                                                             NdotV,                         //nDotV
                                                             vertexNormalDerivativesSq() ); //normalDerivativesSq
        vec3 debugColour;
        if ( getDebugColour( material,       //material
                             data,           //materialData
                             VAR._texCoord,  //uv
                             normalWV,       //normalWV
                             positionDx,     //positionDx
                             positionDy,     //positionDy
                             gradients,      //gradients
                             debugColour ) ) //debugColour
        {
            writeScreenColour( vec4( debugColour, 1.f ), vec3( 0.f ), normalWV );
            return;
        }
    }
#endif //MATERIAL_DEBUG_VIEWS
    if (VAR._SelectionFlag != SELECTION_FLAG_NONE)
    {
        const vec3 selectionColours[4] = vec3[](
            vec3(1.f, 0.f, 0.f), vec3(0.75f, 0.25f, 0.f),
            vec3(0.f, 1.f, 0.f), vec3(0.f, 0.75f, 0.25f)
        );
        surfaceColour = mix(selectionColours[VAR._SelectionFlag - 1u], surfaceColour, smoothstep(0.25f, 0.45f, NdotV));
    }
#endif

    const vec3 sunDirection = -GetSunFWDDirection();
    const float nightWeight = WATER_NIGHT_WEIGHT(sunDirection.y);
    const float daylight = WATER_DAYLIGHT(nightWeight);
    const float moonlight = WATER_MOONLIGHT(nightWeight);

    // Keep distant planar target edges hidden even when the fog is moonlit.
    const float fogDensity = smoothstep(_fogStartEndDistances.x, _fogStartEndDistances.y, length(VAR._vertexWV));
    const vec3 fogColour = _waterDistanceFogColour * WATER_FOG_LIGHT(sunDirection.y);
    vec3 outColour = mix(ApplyFog(surfaceColour), fogColour, fogDensity);

    // Opposing sun and moon reflections share a cosine with opposite signs.
    const float specular = dot(reflect(-sunDirection, normalW), incident);
    outColour += (1.f - foam) * WATER_HIGHLIGHT_WEIGHT(sunDirection.y, specular, daylight, moonlight) * pow(Saturate(abs(specular)), _specularShininess);
    writeScreenColour(vec4(outColour, 1.f), vec3( 0.f ), normalWV );

#else //!PRE_PASS
    const float roughness = dvd_OMR(data).b;
    writeGBuffer(normalWV, roughness);
#endif //PRE_PASS
}
