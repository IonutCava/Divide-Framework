// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _SHADOW_MAPPING_FRAG_
#define _SHADOW_MAPPING_FRAG_

DESCRIPTOR_SET_RESOURCE(PER_FRAME, 5) uniform sampler2DArray    layeredDepthMaps;

#include "shadowUtils.frag"
#include "shadowStrength.cmn"
#include "spotShadowProjection.cmn"
#include "csmShadow.cmn"
#include "softShadows.cmn"

float chebyshevUpperBound( in vec2 moments, in float distance, in float minVariance )
{
    // Compute and clamp minimum variance to avoid numeric issues that may occur during filtering
    const float variance = max( moments.y - Squared( moments.x ), minVariance );
    // Compute probabilistic upper bound.
    const float mD = moments.x - distance;

    const float p_max = variance / (variance + Squared( mD ));

    // Reduce light bleed
    const float p = SHADOW_REDUCE_LIGHT_BLEED( p_max, dvd_LightBleedBias );

    return max( p, (distance <= moments.x ? 1.f : 0.f) );
}

#if !defined(DISABLE_WORLD_AO)
// One layer per level, finest first: top-down depth of the static scene around the camera.
DESCRIPTOR_SET_RESOURCE(PER_FRAME, 3) uniform sampler2DArray    worldAODepthMaps;

// Interpolates sky visibility instead of depth: a depth blended across a roof edge belongs to neither side.
// Blends are written as A + (B - A) * T so that equal inputs give exactly that value: open ground reads exactly 1.
float sampleWorldAOLevel(in int level, in vec2 uv, in float depth)
{
    const vec2 texel = uv * WORLD_AO_RESOLUTION - 0.5f;
    const vec2 base = floor(texel);
    const vec2 f = texel - base;
    // Gathered at the corner the four texels share, so the footprint always matches the weights. Order: (0,1) (1,1) (1,0) (0,0).
    const vec4 depths = textureGather(worldAODepthMaps, vec3((base + 1.f) / WORLD_AO_RESOLUTION, level));
    const vec4 visible = step(vec4(depth), depths);
    const vec2 rows = visible.wx + (visible.zy - visible.wx) * f.x;
    return rows.x + (rows.y - rows.x) * f.y;
}

// 1 where nothing static stands between the fragment and the sky straight above it, 0 where something does.
float getWorldAO(in vec4 positionDx, in vec4 positionDy)
{
    // Geometric normal from the position derivatives, flipped to face the viewer. An orthographic projection
    // (w row of 0, 0, 0, 1) views along the camera's back axis instead of from its position.
    const vec3 faceCross = cross(positionDx.xyz, positionDy.xyz);
    const vec3 toViewer = dvd_ProjectionMatrix[2][3] == 0.f ? dvd_InverseViewMatrix[2].xyz : dvd_CameraPosition - VAR._vertexW.xyz;
    const vec3 faceNormal = dot(faceCross, toViewer) < 0.f ? -faceCross : faceCross;
    const vec3 normalW = faceNormal / max(length(faceNormal), 1e-20f);
    const float depthBias = WORLD_AO_DEPTH_BIAS_FOR_FACING(normalW.y);
    const vec3 probe = VAR._vertexW.xyz + vec3(normalW.x, 0.f, normalW.z) * WORLD_AO_PROBE_DISTANCE;

    // Coarsest level first, each finer one laid over it. Every level is sampled and nothing branches: in the alpha-tested
    // tree pass a branch per level cost several times what the fetch it skipped did.
    // Past the last level nothing is known, which counts as open sky.
    float visibility = 1.f;
    for (int level = WORLD_AO_LEVEL_COUNT - 1; level >= 0; --level)
    {
        const vec2 details = dvd_WorldAOLevelDetails[level].xy;
        const vec3 coords = (dvd_WorldAOVPMatrix[level] * vec4(probe, 1.f)).xyz;
        const vec2 fromCentre = abs(coords.xy - 0.5f) * 2.f;
        const float edge = max(fromCentre.x, fromCentre.y);
        // The coarsest level ends at its border, the others hand over before theirs. An unrendered level takes no part.
        const float inside = level + 1 < WORLD_AO_LEVEL_COUNT ? WORLD_AO_LEVEL_WEIGHT(edge) : float(edge < 1.f);
        const float weight = details.x > 0.f ? inside : 0.f;
        // An empty texel holds the far plane. Clamp so a fragment below the mapped height range still sees past it.
        const float depth = min(coords.z - depthBias * details.y, 1.f);
        visibility += (sampleWorldAOLevel(level, coords.xy, depth) - visibility) * weight;
    }

    return visibility;
}
#else //DISABLE_WORLD_AO
#define getWorldAO(DX, DY) 1.f
#endif //DISABLE_WORLD_AO

#if !defined(DISABLE_SHADOW_MAPPING)

#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
DESCRIPTOR_SET_RESOURCE(PER_FRAME, 4) uniform sampler2DArray    singleDepthMaps;
#endif //DISABLE_SHADOW_MAPPING_SPOT

#if !defined(DISABLE_SHADOW_MAPPING_POINT)
DESCRIPTOR_SET_RESOURCE(PER_FRAME, 6) uniform samplerCubeArray  cubeDepthMaps;
#endif //DISABLE_SHADOW_MAPPING_POINT

#if !defined(DISABLE_SHADOW_MAPPING_CSM)
// Mip-filtered moments over the pixel's footprint, widened to at least widthUV along each of its principal axes
// (eigenvectors of [a b; b c]) so anisotropic filtering never narrows the requested width on the minor axis.
vec2 sampleMomentsOverWidth(in vec3 coords, in vec2 uvDx, in vec2 uvDy, in float widthUV, out bool widened)
{
    const float a = uvDx.x * uvDx.x + uvDy.x * uvDy.x;
    const float b = uvDx.x * uvDx.y + uvDy.x * uvDy.y;
    const float c = uvDx.y * uvDx.y + uvDy.y * uvDy.y;
    const float halfTrace = 0.5f * (a + c);
    const float axisSpread = sqrt(Squared(0.5f * (a - c)) + b * b);
    const float minorSq = halfTrace - axisSpread;
    const float widthSq = Squared(widthUV);
    widened = widthSq > minorSq;
    if (!widened)
    {
        return textureGrad(layeredDepthMaps, coords, uvDx, uvDy).rg;
    }

    const float majorSq = halfTrace + axisSpread;
    const vec2 majorVector = a >= c ? vec2(majorSq - c, b) : vec2(b, majorSq - a);
    const float majorLengthSq = dot(majorVector, majorVector);
    const vec2 majorAxis = majorLengthSq > 0.f ? majorVector * inversesqrt(majorLengthSq) : vec2(1.f, 0.f);
    const vec2 minorAxis = vec2(-majorAxis.y, majorAxis.x);
    return textureGrad(layeredDepthMaps, coords, majorAxis * sqrt(max(majorSq, widthSq)), minorAxis * widthUV).rg;
}

#define CSM_UV_PER_METRE(VP) length(vec3((VP)[0].x, (VP)[1].x, (VP)[2].x))

// Length of the pixel footprint's major axis: the one sampleMomentsOverWidth filters along.
float footprintMajorUV(in vec2 uvDx, in vec2 uvDy)
{
    const float a = uvDx.x * uvDx.x + uvDy.x * uvDy.x;
    const float b = uvDx.x * uvDx.y + uvDy.x * uvDy.y;
    const float c = uvDx.y * uvDx.y + uvDy.y * uvDy.y;
    return sqrt(0.5f * (a + c) + sqrt(Squared(0.5f * (a - c)) + b * b));
}

DESCRIPTOR_SET_RESOURCE(PER_FRAME, 11) uniform sampler2DArray layeredCasterDepths;

// Visibility bound from the 2x2 unfiltered caster depths around the lookup, tested against the receiver's plane.
// lightU, lightV and lightZ are the world-space gradients of the shadow map's u, v and depth.
float casterDepthBound(in vec3 coords, in float receiverDepth, in vec3 lightU, in vec3 lightV, in vec3 lightZ,
                       in vec3 lightTravel, in vec3 faceNormal, in float filterTexels)
{
    const vec2 size = vec2(textureSize(layeredCasterDepths, 0).xy);
    // Face the light, so the offset below never moves the receiver into its own caster.
    const vec3 normal = (dot(faceNormal, lightTravel) > 0.f ? -faceNormal : faceNormal) * inversesqrt(max(dot(faceNormal, faceNormal), 1e-30f));
    // Move grazing receivers off their own silhouette texels, by up to one texel along the normal.
    const float uvPerMetre = length(lightU);
    const vec3 offset = normal * CSM_CASTER_NORMAL_OFFSET_TEXELS(dot(normal, -lightTravel)) / (uvPerMetre * size.x);
    const vec2 uv = coords.xy + vec2(dot(lightU, offset), dot(lightV, offset));
    const float depth = receiverDepth + dot(lightZ, offset);

    // Solve the receiver's plane for depth over u and v.
    const vec3 vCrossN = cross(lightV, normal);
    const vec2 depthPerTexel = vec2(dot(lightZ, vCrossN), dot(lightZ, cross(normal, lightU))) / (dot(lightU, vCrossN) * size);
    const vec2 texel = uv * size - 0.5f;
    const vec2 base = floor(texel);
    const vec2 f = texel - base;
    // Gather at the shared corner so the texels match f despite the sampler's subtexel rounding.
    const vec4 depths = textureGather(layeredCasterDepths, vec3((base + 1.f) / size, coords.z), 0);
    // Gather order: (0, 1), (1, 1), (1, 0), (0, 0).
    const vec4 predicted = depth + vec4(dot(depthPerTexel, vec2(-f.x, 1.f - f.y)),
                                        dot(depthPerTexel, vec2(1.f - f.x, 1.f - f.y)),
                                        dot(depthPerTexel, vec2(1.f - f.x, -f.y)),
                                        dot(depthPerTexel, vec2(-f.x, -f.y)));
    const vec4 occlusion = CSM_CASTER_OCCLUSION(predicted, depths, CSM_CASTER_DEPTH_TOLERANCE);
    const float occluded = mix(mix(occlusion.w, occlusion.z, f.x), mix(occlusion.x, occlusion.y, f.x), f.y);
    const float weight = CSM_CASTER_BOUND_WEIGHT(filterTexels);
    // Nearly edge-on to the light, or degenerate (NaN fails the test): leave it to the moments.
    const float slope = abs(depthPerTexel.x) + abs(depthPerTexel.y);
    return slope < CSM_CASTER_MAX_SLOPE && weight > 0.f ? mix(1.f, CSM_CASTER_BOUND(occluded), weight) : 1.f;
}

float directionalPenumbraMetres(in vec4 softness, in vec3 coords, in vec2 uvDx, in vec2 uvDy, in float receiverDepth,
                                in float depthPerMetre, in float uvPerMetre, in float maxPenumbraMetres, in float minVariance)
{
    const float searchMetres = SOFT_SHADOW_PENUMBRA_METRES(softness.x, softness.y, maxPenumbraMetres);
    bool widened;
    const vec2 moments = sampleMomentsOverWidth(coords, uvDx, uvDy, searchMetres * uvPerMetre, widened);
    const float variance = max(moments.y - Squared(moments.x), minVariance);
    const float blockerDepth = SOFT_SHADOW_BLOCKER_DISTANCE(moments.x, variance, receiverDepth, minVariance);
    float blockerMetres = min(blockerDepth / depthPerMetre, softness.y);
    // Depths behind the receiver can drive the search mean up to the receiver and inflate V / d.
    // Where variance dominates, check for a nearer blocker in the pixel's own footprint.
    const float gap = receiverDepth - moments.x;
    if (widened && blockerDepth > 0.f && variance > Squared(gap))
    {
        const vec2 localMoments = textureGrad(layeredDepthMaps, coords, uvDx, uvDy).rg;
        const float localVariance = max(localMoments.y - Squared(localMoments.x), minVariance);
        const float localDepth = SOFT_SHADOW_BLOCKER_DISTANCE(localMoments.x, localVariance, receiverDepth, minVariance);
        if (localDepth > 0.f)
        {
            const float limitMetres = SOFT_SHADOW_LOCAL_LIMIT(blockerMetres, localDepth / depthPerMetre, gap / depthPerMetre);
            const float localVisibility = localVariance / (localVariance + Squared(receiverDepth - localMoments.x));
            const float weight = SOFT_SHADOW_LOCAL_WEIGHT(localVisibility);
            blockerMetres = mix(blockerMetres, limitMetres, CSM_BLEND_SMOOTH_WEIGHT(weight));
        }
    }
    return SOFT_SHADOW_PENUMBRA_METRES(softness.x, blockerMetres, maxPenumbraMetres);
}

bool sampleDirectionalShadow(in CSMShadowProperties properties, in int split, in float TanAcosNdotL,
                             in float referenceGradientSq, in vec4 positionDx, in vec4 positionDy,
                             in float maxPenumbraMetres, out float visibility, out float penumbraMetres)
{
    penumbraMetres = 0.f;
    const mat4 lightVP = properties.dvd_shadowLightVP[split];
    const vec4 sc = lightVP * VAR._vertexW;
    const vec3 shadowCoord = Homogenize(sc);

    if (IsInFrustum(shadowCoord))
    {
        const vec4 crtDetails = properties.dvd_shadowLightDetails;
        // Preserve cascade 0's world-space variance and bias in this orthographic depth range.
        const vec3 depthGradient = vec3(lightVP[0].z, lightVP[1].z, lightVP[2].z);
        const float scaleSq = CSM_DEPTH_SCALE_SQUARED(dot(depthGradient, depthGradient), referenceGradientSq);
        const float baseBias = clamp(crtDetails.z * TanAcosNdotL, 0.f, 0.00001f);
        const float bias = CSM_DEPTH_BIAS_FOR_SCALE(baseBias, sqrt(scaleSq));
        const float currentDepth = shadowCoord.z - bias;
        const vec4 scDx = lightVP * positionDx;
        const vec4 scDy = lightVP * positionDy;
        const vec2 uvDx = (scDx.xy - shadowCoord.xy * scDx.w) / sc.w;
        const vec2 uvDy = (scDy.xy - shadowCoord.xy * scDy.w) / sc.w;
        const vec3 coords = vec3(shadowCoord.xy, crtDetails.y + split);
        const float minVariance = CSM_MIN_VARIANCE_FOR_SCALE(dvd_MinVariance, scaleSq);
        const vec4 softness = properties.dvd_shadowLightSoftness;
        // The moments' filter width along its major axis, which the caster depths must cover.
        float filterUV = footprintMajorUV(uvDx, uvDy);
        vec2 moments;
        if (maxPenumbraMetres > 0.f)
        {
            const float uvPerMetre = CSM_UV_PER_METRE(lightVP);
            penumbraMetres = directionalPenumbraMetres(softness, coords, uvDx, uvDy, currentDepth, sqrt(dot(depthGradient, depthGradient)),
                                                       uvPerMetre, maxPenumbraMetres, minVariance);
            bool widened;
            moments = sampleMomentsOverWidth(coords, uvDx, uvDy, penumbraMetres * uvPerMetre, widened);
            filterUV = max(filterUV, penumbraMetres * uvPerMetre);
        }
        else
        {
            moments = textureGrad(layeredDepthMaps, coords, uvDx, uvDy).rg;
        }
        visibility = chebyshevUpperBound(moments, currentDepth, minVariance);
        // softness.w = 1 once the blur has written the caster depths. Uniform per light.
        if (softness.w > 0.f)
        {
            const vec3 lightU = vec3(lightVP[0].x, lightVP[1].x, lightVP[2].x);
            const vec3 lightV = vec3(lightVP[0].y, lightVP[1].y, lightVP[2].y);
            const vec3 faceNormal = cross(positionDx.xyz, positionDy.xyz);
            const float filterTexels = filterUV * float(textureSize(layeredCasterDepths, 0).x);
            visibility = min(visibility, casterDepthBound(coords, currentDepth, lightU, lightV, depthGradient,
                                                          properties.dvd_shadowLightDirection.xyz, faceNormal, filterTexels));
        }
        return true;
    }

    visibility = 1.f;
    return false;
}
#endif // !DISABLE_SHADOW_MAPPING_CSM

#if !defined(DISABLE_SHADOW_MAPPING_CSM)
// Visibility of an arbitrary world-space point (e.g. a raymarch sample): no surface normal, derivatives or cascade blending.
float getVolumeShadowDirectional(in int shadowIndex, in vec3 positionW)
{
    const float viewDepth = dot(dvd_CSMCameraViewDepthRow, vec4(positionW, 1.f));
    for (int split = 0; split < MAX_CSM_SPLITS_PER_LIGHT; ++split)
    {
        const float splitEnd = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightPosition[split].w;
        if (splitEnd > 0.f && viewDepth > -splitEnd)
        {
            const mat4 lightVP = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightVP[split];
            const vec3 shadowCoord = Homogenize(lightVP * vec4(positionW, 1.f));
            if (!IsInFrustum(shadowCoord))
            {
                return 1.f;
            }

            const vec4 crtDetails = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightDetails;
            const vec3 depthGradient = vec3(lightVP[0].z, lightVP[1].z, lightVP[2].z);
            const mat4 referenceVP = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightVP[0];
            const vec3 referenceGradient = vec3(referenceVP[0].z, referenceVP[1].z, referenceVP[2].z);
            const float scaleSq = CSM_DEPTH_SCALE_SQUARED(dot(depthGradient, depthGradient), max(dot(referenceGradient, referenceGradient), 1e-20f));
            const float bias = CSM_DEPTH_BIAS_FOR_SCALE(crtDetails.z, sqrt(scaleSq));
            const vec2 moments = textureLod(layeredDepthMaps, vec3(shadowCoord.xy, crtDetails.y + split), 0.f).rg;
            const float visibility = chebyshevUpperBound(moments, shadowCoord.z - bias, CSM_MIN_VARIANCE_FOR_SCALE(dvd_MinVariance, scaleSq));
            return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(visibility, crtDetails.w));
        }
    }

    return 1.f;
}
#endif // !DISABLE_SHADOW_MAPPING_CSM

// penumbraFraction: penumbra width over the shared cap, comparable across cascades (SHADOW_PENUMBRA debug view).
float directionalShadowVisibility(in int shadowIndex, in float TanAcosNdotL, in vec4 positionDx, in vec4 positionDy, out float penumbraFraction)
{
    penumbraFraction = 0.f;
#if !defined(DISABLE_SHADOW_MAPPING_CSM)
    const CSMShadowProperties properties = dvd_CSMShadowTransforms[shadowIndex];
    const int split = getCSMSlice(properties.dvd_shadowLightPosition);
    if (split >= MAX_CSM_SPLITS_PER_LIGHT)
    {
        return 1.f;
    }

    const mat4 referenceVP = properties.dvd_shadowLightVP[0];
    const vec3 referenceGradient = vec3(referenceVP[0].z, referenceVP[1].z, referenceVP[2].z);
    const float referenceGradientSq = max(dot(referenceGradient, referenceGradient), 1e-20f);
    // Penumbra cap in metres shared by every cascade (0 if hard), computed per light on the CPU.
    const float maxPenumbraMetres = properties.dvd_shadowLightSoftness.z;
    float visibility;
    float penumbraMetres;
    const bool currentValid = sampleDirectionalShadow(properties, split, TanAcosNdotL, referenceGradientSq,
                                                       positionDx, positionDy, maxPenumbraMetres, visibility, penumbraMetres);

    if (split + 1 < MAX_CSM_SPLITS_PER_LIGHT && properties.dvd_shadowLightPosition[split + 1].w > 0.f)
    {
        const float depth = -dot(dvd_CSMCameraViewDepthRow, VAR._vertexW) / VAR._vertexW.w;
        const float previousEnd = split > 0 ? properties.dvd_shadowLightPosition[split - 1].w : 0.f;
        const float splitEnd = properties.dvd_shadowLightPosition[split].w;
        const float blendStart = CSM_BLEND_START(previousEnd, splitEnd);
        const float linearWeight = CSM_BLEND_LINEAR_WEIGHT(depth, blendStart, splitEnd);
        if (linearWeight > 0.f)
        {
            float nextVisibility;
            float nextPenumbraMetres;
            if (sampleDirectionalShadow(properties, split + 1, TanAcosNdotL, referenceGradientSq,
                                        positionDx, positionDy, maxPenumbraMetres, nextVisibility, nextPenumbraMetres))
            {
                const float weight = CSM_BLEND_SMOOTH_WEIGHT(linearWeight);
                visibility = currentValid ? mix(visibility, nextVisibility, weight) : nextVisibility;
                penumbraMetres = currentValid ? mix(penumbraMetres, nextPenumbraMetres, weight) : nextPenumbraMetres;
            }
        }
    }

    penumbraFraction = maxPenumbraMetres > 0.f ? penumbraMetres / maxPenumbraMetres : 0.f;
    return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(visibility, properties.dvd_shadowLightDetails.w));
#else
    return 1.f;
#endif // !DISABLE_SHADOW_MAPPING_CSM
}

float getShadowMultiplierDirectional(in int shadowIndex, in float TanAcosNdotL, in vec4 positionDx, in vec4 positionDy)
{
    float penumbraFraction;
    return directionalShadowVisibility(shadowIndex, TanAcosNdotL, positionDx, positionDy, penumbraFraction);
}

float getShadowMultiplierSpot(in int shadowIndex, in float TanAcosNdotL, in vec4 positionDx, in vec4 positionDy) {

#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
    const SpotShadowProperties properties = dvd_SpotShadowTransforms[shadowIndex];
    const mat4 lightVP = properties.dvd_shadowLightVP;
    const vec4 sc = lightVP * VAR._vertexW;
    if (!SPOT_SHADOW_INSIDE_FRUSTUM(sc.x, sc.y, sc.z, sc.w))
    {
        return 1.f;
    }
    const vec3 shadowCoord = sc.xyz / sc.w;
    const vec4 crtDetails = properties.dvd_shadowLightDetails;

    const float fragToLight = length(VAR._vertexW.xyz - properties.dvd_shadowLightPosition.xyz);
    const vec4 scDx = lightVP * positionDx;
    const vec4 scDy = lightVP * positionDy;
    const vec2 uvDx = (scDx.xy - shadowCoord.xy * scDx.w) / sc.w;
    const vec2 uvDy = (scDy.xy - shadowCoord.xy * scDy.w) / sc.w;
    const vec2 moments = textureGrad(singleDepthMaps, vec3(shadowCoord.xy, crtDetails.y), uvDx, uvDy).rg;

    const float bias = clamp(crtDetails.z * TanAcosNdotL, 0.f, 0.01f);
    const float farPlane = properties.dvd_shadowLightPosition.w;
    const float currentDepth = (fragToLight / farPlane) - bias;
    const float ret = chebyshevUpperBound(moments, currentDepth, SHADOW_MIN_VARIANCE_HALF_FLOAT(dvd_MinVariance));
    return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(ret, crtDetails.w));
#else // !DISABLE_SHADOW_MAPPING_SPOT
    return 1.f;
#endif // !DISABLE_SHADOW_MAPPING_SPOT
}

float getShadowMultiplierPoint(in int shadowIndex, in float TanAcosNdotL, in vec4 positionDx, in vec4 positionDy) {

#if !defined(DISABLE_SHADOW_MAPPING_POINT)
    const PointShadowProperties properties = dvd_PointShadowTransforms[shadowIndex];

    const vec4 crtDetails = properties.dvd_shadowLightDetails;
    // get vector between fragment position and light position
    const vec3 fragToLight = VAR._vertexW.xyz - properties.dvd_shadowLightPosition.xyz;
    // use the light to fragment vector to sample from the depth map 
    const vec2 moments = textureGrad(cubeDepthMaps, vec4(fragToLight, crtDetails.y), positionDx.xyz, positionDy.xyz).rg;

    const float bias = clamp(crtDetails.z * TanAcosNdotL, 0.f, 0.01f);
    const float farPlane = properties.dvd_shadowLightPosition.w;
    const float currentDepth = (length(fragToLight) / farPlane) - bias;
    const float ret = chebyshevUpperBound(moments, currentDepth, SHADOW_MIN_VARIANCE_HALF_FLOAT(dvd_MinVariance));
    return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(ret, crtDetails.w));
#else // !DISABLE_SHADOW_MAPPING_POINT
    return 1.f;
#endif // !DISABLE_SHADOW_MAPPING_POINT
}

#else //DISABLE_SHADOW_MAPPING

#define getCSMSlice(PROPS) 0
#define getShadowMultiplierDirectional(I, T, DX, DY) 1.f
#define directionalShadowVisibility(I, T, DX, DY, P) 1.f
#define getShadowMultiplierPoint(I, T, DX, DY) 1.f
#define getShadowMultiplierSpot(I, T, DX, DY) 1.f

#endif //DISABLE_SHADOW_MAPPING

#endif //_SHADOW_MAPPING_FRAG_
