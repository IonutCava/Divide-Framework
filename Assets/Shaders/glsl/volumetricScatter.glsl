-- Fragment.March

// Shadowed single scattering from directional lights and spotlights.
// Output: rgb = in-scattered radiance, a = view distance of the depth sample used (for reprojection and upsampling).

#include "utility.frag"

// Largest view distance (alpha) and in-scatter radiance (RGB) stored in the half-float scatter targets (half max is 65504).
#define MAX_STORED_DISTANCE 65000.f
#define MAX_STORED_RADIANCE 65000.f
#include "shadowMapping.frag"
#include "cloudShadow.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texDepth;

uniform mat4 invProjectionMatrix;
uniform mat4 invViewMatrix;
// x = density, y = anisotropy, z = max distance, w = intensity
uniform vec4 mediumParams;
// x = sample count, y = noise frame offset, z = scene fog falloff (0 = constant density), w = scene fog density
uniform vec4 marchParams;

layout(location = 0) out vec4 _scatterOut;

float InterleavedGradientNoise(in vec2 pixel)
{
    return fract(52.9829189f * fract(dot(pixel, vec2(0.06711056f, 0.00583715f))));
}

float PhaseHenyeyGreenstein(in float cosTheta, in float g)
{
    const float g2 = g * g;
    return (1.f - g2) / (4.f * M_PI * pow(max(1.f + g2 - 2.f * g * cosTheta, 1e-4f), 1.5f));
}

float MediumDensity(in vec3 positionW)
{
    const float fogFalloff = marchParams.z;
    if (fogFalloff > M_EPSILON)
    {
        // Same extinction as ApplyFog (b * c * exp(-b * y)), clamped so samples far below the ground stay finite.
        return fogFalloff * marchParams.w * exp(min(-positionW.y * fogFalloff, 8.f));
    }
    return mediumParams.x;
}

#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
#include "spotAttenuation.cmn"

vec3 SpotInScatter(in int index, in vec3 positionW, in vec3 rayDirW)
{
    const vec4 lightPosition = dvd_SpotShadowTransforms[index].dvd_shadowLightPosition;
    const vec3 delta = positionW - lightPosition.xyz;
    const float distanceSq = dot(delta, delta);
    const vec3 cone = dvd_SpotShadowTransforms[index].dvd_shadowLightCone.xyz;
    if (distanceSq <= 1e-10f || distanceSq > Squared(cone.z))
    {
        return vec3(0.f);
    }

    const vec3 direction = delta * inversesqrt(distanceSq);
    const vec4 lightDirection = dvd_SpotShadowTransforms[index].dvd_shadowLightDirection;
    const float theta = dot(direction, lightDirection.xyz);
    const float att = SpotAttenuation(theta, lightDirection.w, cone.x, cone.y, cone.z, distanceSq);
    if (att <= 0.f)
    {
        return vec3(0.f);
    }

    // Very wide cones can extend beyond the shadow camera. Only scatter inside its coverage.
    const vec4 sc = dvd_SpotShadowTransforms[index].dvd_shadowLightVP * vec4(positionW, 1.f);
    if (!SPOT_SHADOW_INSIDE_FRUSTUM(sc.x, sc.y, sc.z, sc.w))
    {
        return vec3(0.f);
    }
    // Spot moments store radial distance. A volume sample has no receiver plane or surface derivatives.
    const vec4 details = dvd_SpotShadowTransforms[index].dvd_shadowLightDetails;
    const vec2 moments = textureLod(singleDepthMaps, vec3(sc.xy / sc.w, details.y), 0.f).rg;
    const float bias = clamp(details.z, 0.f, 0.01f);
    const float depth = sqrt(distanceSq) / lightPosition.w - bias;
    const float shadow = chebyshevUpperBound(moments, depth, LOCAL_SHADOW_GRAZING_VARIANCE(dvd_MinVariance));
    const float visibility = Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(shadow, details.w));
    const float phase = PhaseHenyeyGreenstein(dot(rayDirW, -direction), mediumParams.y);
    return dvd_SpotShadowTransforms[index].dvd_shadowLightScattering.rgb * (att * phase * visibility);
}
#endif

void main()
{
    const ivec2 depthSize = textureSize(texDepth, 0);
    const ivec2 depthPixel = clamp(ivec2(VAR._texCoord * vec2(depthSize)), ivec2(0), depthSize - 1);
    const float depth = texelFetch(texDepth, depthPixel, 0).r;

    const vec3 viewPosition = ViewSpacePos(VAR._texCoord, depth, invProjectionMatrix);
    const float sceneDistance = length(viewPosition);
    const float storedDistance = min(sceneDistance, MAX_STORED_DISTANCE);
    const vec3 cameraW = invViewMatrix[3].xyz;
    const vec3 rayDirW = normalize(mat3(invViewMatrix) * viewPosition);

    vec3 lightPhaseColour[MAX_SHADOW_CASTING_DIR_LIGHTS];
    bool anyLight = false;
    for (int light = 0; light < MAX_SHADOW_CASTING_DIR_LIGHTS; ++light)
    {
        const vec4 scattering = dvd_CSMShadowTransforms[light].dvd_shadowLightScattering;
        lightPhaseColour[light] = vec3(0.f);
        if (scattering.w > 0.f)
        {
            const float cosTheta = dot(rayDirW, -dvd_CSMShadowTransforms[light].dvd_shadowLightDirection.xyz);
            lightPhaseColour[light] = scattering.rgb * PhaseHenyeyGreenstein(cosTheta, mediumParams.y);
            anyLight = true;
        }
    }

    const float marchLength = min(sceneDistance, mediumParams.z);
    uint spotMask = 0u;
#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
    // Reject rays missing a spot's bounding sphere before entering the sample loop.
    for (uint activeSpots = dvd_ScatteringSpotMask; activeSpots != 0u; activeSpots &= activeSpots - 1u)
    {
        const int light = findLSB(activeSpots);
        const vec3 center = dvd_SpotShadowTransforms[light].dvd_shadowLightPosition.xyz +
                            dvd_SpotShadowTransforms[light].dvd_shadowLightDirection.xyz * dvd_SpotShadowTransforms[light].dvd_shadowLightCone.w;
        const vec3 offset = center - cameraW;
        const vec3 closest = offset - rayDirW * clamp(dot(offset, rayDirW), 0.f, marchLength);
        if (dot(closest, closest) <= dvd_SpotShadowTransforms[light].dvd_shadowLightScattering.w)
        {
            spotMask |= 1u << light;
        }
    }
#endif
    if (!anyLight && spotMask == 0u)
    {
        _scatterOut = vec4(0.f, 0.f, 0.f, storedDistance);
        return;
    }

    const int sampleCount = int(marchParams.x);
    const float invSampleCount = 1.f / float(sampleCount);
    const float jitter = InterleavedGradientNoise(gl_FragCoord.xy + marchParams.y * vec2(5.588238f));

    vec3 inScatter = vec3(0.f);
    float transmittance = 1.f;
    for (int i = 0; i < sampleCount; ++i)
    {
        // Quadratic step spacing: short steps near the camera resolve shafts through nearby occluders (foliage, windows),
        // long steps further out only carry the smooth haze.
        const float segmentStart = float(i) * invSampleCount;
        const float segmentEnd = segmentStart + invSampleCount;
        const float startDistance = marchLength * segmentStart * segmentStart;
        const float stepLength = marchLength * segmentEnd * segmentEnd - startDistance;
        const vec3 positionW = cameraW + rayDirW * (startDistance + jitter * stepLength);
        const float stepTransmittance = exp(-MediumDensity(positionW) * stepLength);

        vec3 lit = vec3(0.f);
        for (int light = 0; light < MAX_SHADOW_CASTING_DIR_LIGHTS; ++light)
        {
            if (dvd_CSMShadowTransforms[light].dvd_shadowLightScattering.w > 0.f)
            {
                const vec4 lightDirection = dvd_CSMShadowTransforms[light].dvd_shadowLightDirection;
                const float cloudShadow = lightDirection.w > 0.f ? getCloudShadowW( positionW, -lightDirection.xyz ) : 1.f;
                lit += lightPhaseColour[light] * ( getVolumeShadowDirectional( light, positionW ) * cloudShadow );
            }
        }

#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
        for (uint remaining = spotMask; remaining != 0u; remaining &= remaining - 1u)
        {
            lit += SpotInScatter(findLSB(remaining), positionW, rayDirW);
        }
#endif

        // Energy-conserving step integral (scattering == extinction): S * (1 - exp(-sigma * dx)) / sigma * sigma.
        inScatter += transmittance * lit * (1.f - stepTransmittance);
        transmittance *= stepTransmittance;
    }

    _scatterOut = vec4(min(inScatter * mediumParams.w, vec3(MAX_STORED_RADIANCE)), storedDistance);
}

-- Fragment.Temporal

#include "utility.frag"

// Largest view distance (alpha) and in-scatter radiance (RGB) stored in the half-float scatter targets (half max is 65504).
#define MAX_STORED_DISTANCE 65000.f

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texCurrent;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texHistory;

uniform mat4 invProjectionMatrix;
uniform mat4 invViewMatrix;
uniform mat4 previousViewMatrix;
uniform mat4 previousViewProjectionMatrix;
// 0 = no usable history
uniform float historyWeight;

layout(location = 0) out vec4 _scatterOut;

void main()
{
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec4 current = texelFetch(texCurrent, pixel, 0);
    _scatterOut = current;
    if (historyWeight <= 0.f)
    {
        return;
    }

    // Direction through this pixel for the symmetric perspective projection, independent of the depth convention.
    const vec2 ndc = 2.f * VAR._texCoord - 1.f;
    const vec3 viewRay = normalize(vec3(ndc.x * invProjectionMatrix[0][0], ndc.y * invProjectionMatrix[1][1], -1.f));
    const vec4 positionW = invViewMatrix * vec4(viewRay * current.a, 1.f);
    const vec4 previousClip = previousViewProjectionMatrix * positionW;
    if (previousClip.w <= 0.f)
    {
        return;
    }

    const vec2 previousUV = previousClip.xy / previousClip.w * 0.5f + 0.5f;
    if (any(lessThan(previousUV, vec2(0.f))) || any(greaterThan(previousUV, vec2(1.f))))
    {
        return;
    }

    const vec4 history = texture(texHistory, previousUV);
    const float expectedDistance = min(length((previousViewMatrix * positionW).xyz), MAX_STORED_DISTANCE);
    if (abs(history.a - expectedDistance) > 0.1f * expectedDistance + 0.5f)
    {
        return;
    }

    // Clamp history to this frame's neighbourhood to stop ghosting when occluders move.
    const ivec2 maxPixel = textureSize(texCurrent, 0) - 1;
    vec3 neighbourMin = current.rgb;
    vec3 neighbourMax = current.rgb;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const vec3 neighbour = texelFetch(texCurrent, clamp(pixel + ivec2(x, y), ivec2(0), maxPixel), 0).rgb;
            neighbourMin = min(neighbourMin, neighbour);
            neighbourMax = max(neighbourMax, neighbour);
        }
    }

    _scatterOut.rgb = mix(current.rgb, clamp(history.rgb, neighbourMin, neighbourMax), historyWeight);
}

-- Fragment.Composite

#include "utility.frag"

// Largest view distance (alpha) and in-scatter radiance (RGB) stored in the half-float scatter targets (half max is 65504).
#define MAX_STORED_DISTANCE 65000.f
#include "sceneData.cmn"
#define HALF_FLOAT_MAX 65504.f

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texScatter;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texDepth;

uniform mat4 invProjectionMatrix;

layout(location = 0) out vec4 _colourOut;

void main()
{
    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const vec4 screenColour = texelFetch(texScreen, pixel, 0);
    if (dvd_MaterialDebugFlag != DEBUG_NONE && dvd_MaterialDebugFlag != DEBUG_VOLUMETRIC_SCATTERING)
    {
        _colourOut = screenColour;
        return;
    }
    const float depth = texelFetch(texDepth, pixel, 0).r;
    const float sceneDistance = min(length(ViewSpacePos(VAR._texCoord, depth, invProjectionMatrix)), MAX_STORED_DISTANCE);

    // Depth-aware 3x3 tent upsample: blurs the jittered march and keeps shafts off foreground edges.
    const ivec2 scatterSize = textureSize(texScatter, 0);
    const ivec2 centre = clamp(ivec2(VAR._texCoord * vec2(scatterSize)), ivec2(0), scatterSize - 1);
    const float invDistance = 1.f / max(sceneDistance, 0.01f);

    vec3 scatter = vec3(0.f);
    float totalWeight = 0.f;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const vec4 tap = texelFetch(texScatter, clamp(centre + ivec2(x, y), ivec2(0), scatterSize - 1), 0);
            const float spatialWeight = (x == 0 ? 2.f : 1.f) * (y == 0 ? 2.f : 1.f);
            const float depthWeight = exp(-abs(tap.a - sceneDistance) * invDistance * 20.f);
            const float weight = spatialWeight * depthWeight;
            scatter += tap.rgb * weight;
            totalWeight += weight;
        }
    }

    // No tap at this pixel's depth (thin foreground at reduced resolution): add nothing rather than background in-scatter.
    scatter = totalWeight > 1e-4f ? scatter / totalWeight : vec3(0.f);

    if (dvd_MaterialDebugFlag == DEBUG_VOLUMETRIC_SCATTERING)
    {
        // Debug views skip tonemapping: compress so faint shafts and bright glow both stay readable.
        _colourOut = vec4(vec3(1.f) - exp(-scatter * 4.f), 1.f);
        return;
    }
    _colourOut = vec4(min(screenColour.rgb + scatter, vec3(HALF_FLOAT_MAX)), screenColour.a);
}
