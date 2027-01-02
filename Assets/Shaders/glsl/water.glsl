-- Vertex

// Copyright (c) 2026 DIVIDE-Studio

#define COMPUTE_TBN
#include "vbInputData.vert"
#include "lightingDefaults.vert"

layout(location = ATTRIB_FREE_START + 0) out flat int _underwater;
layout(location = ATTRIB_FREE_START + 1) out flat vec2 _windUV;
layout(location = ATTRIB_FREE_START + 2) out flat vec3 _planeCentreW;
layout(location = ATTRIB_FREE_START + 3) out flat vec3 _planeAxisU;
layout(location = ATTRIB_FREE_START + 4) out flat vec3 _planeAxisV;

// Its dot product with an offset from the plane's centre, in world space, is the change in that texture coordinate
vec3 planeAxis(in vec3 edgeCentreW, in float edgeCoord)
{
    const vec3 toEdgeW = edgeCentreW - _planeCentreW;
    return toEdgeW * ((edgeCoord - 0.5f) / dot(toEdgeW, toEdgeW));
}

void main(void)
{
    const NodeTransformData data = fetchInputData();
    const vec4 vertexWVP = computeData(data);
    setClipPlanes();
    computeLightVectors(data);

    // The wind in the plane's texture space, where U runs along local +X and V along local -Z (WaterPlane::updateGeometry), scaled by the wind speed
    const vec4 inverseRotation = QuaternionInverse(data._transform._rotation);
    const vec3 windW = vec3(dvd_windDetails.x, 0.f, dvd_windDetails.z);
    const vec3 windLocal = QuaternionRotate(inverseRotation, windW);
    const vec2 windUV = vec2(windLocal.x, -windLocal.z);
    const float windLength = length(windUV);
    _windUV = windLength > M_EPSILON ? windUV * (dvd_windDetails.w / windLength) : vec2(0.f);

    _planeCentreW = Transform(vec4(0.f, 0.f, 0.f, 1.f), data._transform).xyz;
    _planeAxisU = planeAxis(Transform(vec4(dvd_Vertex.x, 0.f, 0.f, 1.f), data._transform).xyz, VAR._texCoord.x);
    _planeAxisV = planeAxis(Transform(vec4(0.f, 0.f, dvd_Vertex.z, 1.f), data._transform).xyz, VAR._texCoord.y);

    _underwater = dvd_CameraPosition.y < VAR._vertexW.y ? 1 : 0;
    gl_Position = vertexWVP;
}

-- Fragment

layout(location = ATTRIB_FREE_START + 0) in flat int _underwater;
layout(location = ATTRIB_FREE_START + 1) in flat vec2 _windUV;
layout(location = ATTRIB_FREE_START + 2) in flat vec3 _planeCentreW;
layout(location = ATTRIB_FREE_START + 3) in flat vec3 _planeAxisU;
layout(location = ATTRIB_FREE_START + 4) in flat vec3 _planeAxisV;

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
#include "skyTwilight.cmn"
#include "waterComposite.cmn"
#include "valueNoise.cmn"

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS)
// The lower a wave turns the reflected ray towards the flat surface, the more the screen-space march finds the water itself or
// skims past everything the planar reflection shows, so fade it from full on calm water to none for a ray into the surface.
vec3 waterSSR(in float roughness, in vec3 reflectionColour, in vec3 viewWV, in vec3 normalWV)
{
    const vec3 flatNormalWV = normalize(VAR._normalWV);
    const float rayRise = dot(reflect(-viewWV, normalWV), flatNormalWV);
    const float calmRayRise = max(dot(viewWV, flatNormalWV), M_EPSILON);
    const float weight = smoothstep(0.f, 1.f, rayRise / calmRayRise);
    return weight > 0.f ? mix(reflectionColour, ApplySSR(roughness, reflectionColour), weight) : reflectionColour;
}
#endif

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS) && !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFRACTOR)
#define WATER_FOAM_ENABLED

// Two octaves in [0, 1], with features about 0.4 m across, drift downwind at different speeds and break the foam band into patches
float waterFoamNoise(in vec2 positionWXZ)
{
    const vec2 wind = dvd_windDetails.xz;
    const float windLength = length(wind);
    const vec2 drift = (windLength > M_EPSILON ? wind * (dvd_windDetails.w / windLength) : vec2(0.f)) * MSToSeconds(dvd_GameTimeMS);
    const vec2 p = positionWXZ * 2.5f;
    return 0.65f * valueNoise(p - 0.13f * drift) +
           0.35f * valueNoise(p * 2.3f - 0.14f * drift);
}

// Neighbouring stretches of shore take their waves at different times
float waterSwashPhase(in vec2 positionWXZ)
{
    return fract(MSToSeconds(dvd_GameTimeMS) / WATER_SWASH_SECONDS + 1.5f * valueNoise(positionWXZ * 0.08f));
}

// The planar targets arrive already lit, but the foam is a rough white surface on the water: light it like the rest of the scene.
// Water skips environment mapping, so the foam reads its diffuse indirect light from the probes itself, the way ApplyIBL does.
vec3 waterFoamRadiance(in NodeMaterialData data, in vec3 normalWV, in vec3 viewWV, in vec4 positionDx, in vec4 positionDy)
{
    PBRMaterial material;
    material._specular      = vec4( 0.f );
    material._diffuseColour = vec3( WATER_FOAM_ALBEDO );
    material._F0            = vec3( 0.04f );
    material._F90           = 1.f;
    material._emissive      = vec3( 0.f );
    material._occlusion     = 1.f;
    material._metallic      = 0.f;
    material._roughness     = 1.f;

    const uint probeID      = dvd_ProbeIndex(data);
    const float groundLight = probeID == SKY_LIGHT_LAYER_IDX ? getGroundLight( VAR._vertexW.xyz ) : 1.f;
    vec3 irradiance         = getFlatAmbient( groundLight );
    if (probeID != SKY_LIGHT_LAYER_IDX || getWorldAO(positionDx, positionDy) >= 1.f)
    {
        const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
        const vec3 lostIrradiance = getGroundRadianceLostToClouds( groundLight ) * GROUND_SHARE_OF_IRRADIANCE( normalW.y );
        irradiance = max( textureLod( texEnvIrradiance, vec4( normalW, float( probeID ) ), 0.f ).rgb - lostIrradiance, vec3( 0.f ) );
    }

    const vec3 indirect = irradiance * material._diffuseColour;
    return min(getLightContribution(material, normalWV, viewWV, dvd_ReceivesShadows(data), positionDx, positionDy, indirect), vec3(MAX_LIT_RADIANCE));
}
#endif //WATER_FOAM_ENABLED

#if !defined(PRE_PASS)
// The colour that hides the edges of the planar targets in the distance
vec3 waterDistanceColour( in vec3 cameraToPoint, in float sunHeight, in vec3 sunGlow )
{
    const vec4 horizon = _underwater == 0 ? getHorizonSky( cameraToPoint ) : vec4( 0.f );
    if ( horizon.a > 0.f )
    {
        return horizon.rgb;
    }

    // As the sun sinks it takes the colour of the fog on the land there.
    // Without fog the land goes dark at night, and so does the water.
    const vec3 nightFogColour = dvd_fogDetails._colourAndDensity.a > 0.f ? dvd_fogDetails._colourAndDensity.rgb
                                                                         : _waterDistanceFogColour * WATER_NIGHT_FLOOR;
    return mix( nightFogColour, _waterDistanceFogColour, SKY_HAZE_LIGHT( sunHeight ) ) + sunGlow;
}
#endif //!PRE_PASS

bool isPerspectiveView()
{
    return dvd_ProjectionMatrix[2][3] != 0.f;
}

vec2 waterScreenUV()
{
    return (gl_FragCoord.xy - dvd_ViewPort.xy) / dvd_ViewPort.zw;
}

// Interpolating across a quad this large is off by a few pixels that change whenever the camera moves, so follow the view ray instead
vec3 waterPositionW()
{
    const vec2 ndc = 2.f * waterScreenUV() - 1.f;
    const vec2 rayWV = (ndc + dvd_ProjectionMatrix[2].xy) / vec2(dvd_ProjectionMatrix[0][0], dvd_ProjectionMatrix[1][1]);
    const vec3 rayW = mat3(dvd_InverseViewMatrix) * vec3(rayWV, -1.f);
    const vec3 planeNormalW = cross(_planeAxisU, _planeAxisV);
    const float planeDistance = dot(planeNormalW, _planeCentreW - dvd_CameraPosition);
    const float raySlope = dot(planeNormalW, rayW);
    return isPerspectiveView() && planeDistance * raySlope > 0.f ? dvd_CameraPosition + rayW * (planeDistance / raySlope) : VAR._vertexW.xyz;
}

vec2 waterTexCoord(in vec3 positionW)
{
    const vec3 offsetW = positionW - _planeCentreW;
    return vec2(dot(_planeAxisU, offsetW), dot(_planeAxisV, offsetW)) + 0.5f;
}

#if defined(PRE_PASS)
vec2 waveOffset0;
vec2 waveOffset1;

float waveHeight(in vec2 uv, in vec2 uvDx, in vec2 uvDy)
{
    return 0.5f * (textureGrad(texHeight, vec3(uv - waveOffset0, 0.f), uvDx, uvDy).r +
                   textureGrad(texHeight, vec3(uv - waveOffset1, 0.f), uvDx, uvDy).r);
}

#define PARALLAX_MARCH_NAME WaveMarch
#define PARALLAX_SHADOW_NAME WaveShadow
#define PARALLAX_SAMPLE_HEIGHT(UV, DX, DY) waveHeight(UV, DX, DY)
#include "parallaxMarch.cmn"

// The point of the waves that the view ray through a point of the flat surface meets, in the same texture space
vec2 waveSurfaceUV(in vec2 uv, in vec2 uvDx, in vec2 uvDy, in vec3 positionW)
{
    const vec3 toSurface = positionW - dvd_CameraPosition;
    const vec3 viewW = normalize(toSurface);
    const vec3 planeNormalW = normalize(cross(_planeAxisU, _planeAxisV));
    const float tilesPerMetre = max(length(_planeAxisU) * _noiseTile.x, length(_planeAxisV) * _noiseTile.y);
    const float facing = abs(dot(viewW, planeNormalW));
    const float eyeHeight = abs(dot(toSurface, planeNormalW)) * tilesPerMetre;
    const float pixelSize = max(length(uvDx), length(uvDy));
    const float depth = WATER_WAVE_DEPTH(_waveHeightScale * WATER_WAVE_FADE(pixelSize), facing, eyeHeight);
    if (_underwater == 1 || depth <= 0.f || !isPerspectiveView())
    {
        return uv;
    }

    const float maxSteps = 32.f;
    const vec2 viewUV = vec2(dot(viewW, _planeAxisU), dot(viewW, _planeAxisV)) * _noiseTile;

    ParallaxRay ray;
    ray._uvBounds = vec4(0.f);
    ray._shift = viewUV * (depth / (max(facing, M_EPSILON) * tilesPerMetre));
    ray._uv = uv - 0.5f * ray._shift;
    ray._dUVdx = uvDx;
    ray._dUVdy = uvDy;
    ray._curvature = vec3(0.f);
    ray._steps = int(ceil(maxSteps * Saturate(length(ray._shift) / WATER_WAVE_MAX_SHIFT)));
    ray._flags = 0u;
    return WaveMarch(ray)._uv;
}
#endif //PRE_PASS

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
    const vec3 positionW = waterPositionW();
    const vec2 flatTexCoord = waterTexCoord(positionW) * _noiseTile;
    const vec2 texCoordDx = dFdx(flatTexCoord);
    const vec2 texCoordDy = dFdy(flatTexCoord);
#if defined(PRE_PASS)
    waveOffset0 = drift + across;
    waveOffset1 = drift - across;
    const vec2 texCoord = waveSurfaceUV(flatTexCoord, texCoordDx, texCoordDy, positionW);
#else
    const vec2 texCoord = flatTexCoord;
#endif
    const vec2 uvNormal0 = texCoord - (drift + across);
    const vec2 uvNormal1 = texCoord - (drift - across);

    const vec3 normal0 = normalize(2.f * textureGrad(texNormalMap, vec3(uvNormal0, 0.f), texCoordDx, texCoordDy).rgb - 1.f);
    const vec3 normal1 = normalize(2.f * textureGrad(texNormalMap, vec3(uvNormal1, 0.f), texCoordDx, texCoordDy).rgb - 1.f);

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

    const vec2 waterUV = clamp(waterScreenUV(), vec2(0.001f), vec2(0.999f));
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
    const vec3 sunDirection = -GetSunFWDDirection();
    const float nightWeight = SKY_NIGHT_WEIGHT( sunDirection.y );
    // The overlay doubles dark colours, which would make water glow at night. There the tint only absorbs.
    const vec3 refractionColour = mix(overlayVec( refractColour, _refractionTint), refractColour * _refractionTint, nightWeight);

#if defined(MATERIAL_DEBUG_VIEWS)
    switch (getDebugView(data)) {
        case DEBUG_REFRACTIONS:
            writeScreenColour(vec4(refractionColour, DebugColourAlpha(1.f)), vec3( 0.f ), normalWV );
            return;
        case DEBUG_REFLECTIONS:
#if !defined(SKIP_REFLECT_REFRACT) && defined(USE_PLANAR_REFLECTOR)
            writeScreenColour(vec4(textureGrad(texReflect, distortedUV, reflectionUVDx, reflectionUVDy).rgb, DebugColourAlpha(1.f)), vec3( 0.f ), normalWV );
#else
            writeScreenColour(vec4(0.f, 0.f, 0.f, DebugColourAlpha(1.f)), vec3( 0.f ), normalWV );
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
        reflectionColour = waterSSR(waterRoughness, reflectionColour, viewWV, normalWV);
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
    surfaceColour = waterSSR(waterRoughness, surfaceColour, viewWV, normalWV);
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
            const vec3 positionW = waterPositionW();
            const float swash = WATER_SWASH(foamEdge, waterSwashPhase(positionW.xz));
            foam = WATER_FOAM(swash, waterFoamNoise(positionW.xz), _foamIntensity);
        }
        if (foam > 0.f)
        {
            surfaceColour = mix(surfaceColour, waterFoamRadiance(data, normalize(VAR._normalWV), viewWV, positionDx, positionDy), foam);
        }
    }
#endif //WATER_FOAM_ENABLED

#if defined(MAIN_DISPLAY_PASS)
#if defined(MATERIAL_DEBUG_VIEWS)
    if (getDebugView(data) != DEBUG_NONE)
    {
        const PBRMaterial material = initMaterialProperties(data, surfaceColour, VAR._texCoord, normalWV, NdotV, vertexNormalDerivativesSq());
        vec3 debugColour;
        if (getDebugColour(material, data, VAR._texCoord, normalWV, positionDx, positionDy, gradients, debugColour))
        {
            writeScreenColour(vec4(debugColour, DebugColourAlpha(1.f)), vec3(0.f), normalWV);
            return;
        }
    }
#endif //MATERIAL_DEBUG_VIEWS
#endif

    const float daylight = WATER_DAYLIGHT(nightWeight);
    const float moonlight = dvd_sunIntensity > 0.f ? WATER_MOONLIGHT(nightWeight) * (1.f - dvd_dusk) : 0.f;

#if defined(NO_FOG)
    vec3 outColour     = surfaceColour;
    const vec3 sunGlow = vec3( 0.f );
#else //NO_FOG
    const Haze haze    = getHaze();
    vec3 outColour     = ApplyHaze( surfaceColour, haze );
    const vec3 sunGlow = haze.sunGlow;
#endif //NO_FOG

    const float distanceFade = smoothstep( _fogStartEndDistances.x, _fogStartEndDistances.y, length( VAR._vertexWV ) );
    if ( distanceFade > 0.f )
    {
        outColour = mix( outColour, waterDistanceColour( VAR._vertexW.xyz - dvd_CameraPosition, sunDirection.y, sunGlow ), distanceFade );
    }

    // Opposing sun and moon reflections share a cosine with opposite signs.
    const float specular = dot(reflect(-sunDirection, normalW), incident);
    const float sunlight = daylight * (specular > 0.f && sunDirection.y > 0.f ? getCloudShadowW( VAR._vertexW.xyz, sunDirection ) : 1.f);
    outColour += (1.f - foam) * WATER_HIGHLIGHT_WEIGHT(sunDirection.y, specular, sunlight, moonlight) * pow(Saturate(abs(specular)), _specularShininess);
    writeScreenColour(vec4(outColour, 1.f), vec3( 0.f ), normalWV );

#else //!PRE_PASS
    const float roughness = dvd_OMR(data).b;
    writeGBuffer(normalWV, roughness);
#endif //PRE_PASS
}
